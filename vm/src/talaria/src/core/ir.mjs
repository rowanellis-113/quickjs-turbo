// Talaria Ownership-Aware SSA Intermediate Representation (IR)
// Designed for QuickJS-Turbo AOT compilation (QBC v4 & AOT-C backends).

export const TypeKind = Object.freeze({
  BOTTOM: "Bottom",
  INT32: "Int32",         // Unboxed 32-bit signed integer
  FLOAT64: "Float64",     // Unboxed IEEE-754 float64
  BOOL: "Bool",           // Unboxed boolean (0 / 1)
  TYPED_I32: "TypedI32",  // Borrowed Int32Array view
  TYPED_F64: "TypedF64",  // Borrowed Float64Array view
  PLAIN_OBJ: "PlainObj",  // Non-escaping or shaped JS plain object
  ANY_JS: "AnyJS",        // Boxed QuickJS JSValue
});

export const OwnKind = Object.freeze({
  UNBOXED: "Unboxed",     // Raw C scalar in register (zero RC traffic)
  BORROWED: "Borrowed",   // Borrowed JSValue reference (zero dup/free)
  OWNED: "Owned",         // Owned JSValue reference (requires JS_FreeValue)
});

export function isUnboxedType(ty) {
  return ty === TypeKind.INT32 || ty === TypeKind.FLOAT64 || ty === TypeKind.BOOL;
}

export function joinTypes(a, b) {
  if (a === TypeKind.BOTTOM) return b;
  if (b === TypeKind.BOTTOM) return a;
  if (a === b) return a;
  if (
    (a === TypeKind.INT32 && b === TypeKind.FLOAT64) ||
    (a === TypeKind.FLOAT64 && b === TypeKind.INT32)
  ) {
    return TypeKind.FLOAT64;
  }
  return TypeKind.ANY_JS;
}

export class SSAInstr {
  constructor(id, op, args = [], extra = {}) {
    this.id = id;           // Unique virtual register ID: v0, v1, ...
    this.op = op;           // Opcode string
    this.args = args;       // Array of operand instruction IDs (numbers)
    this.extra = extra;     // Immediate payload (const value, prop name, target block, etc.)
    this.type = extra.initType || TypeKind.BOTTOM;
    this.own = extra.initOwn || OwnKind.BORROWED;
    this.blockId = -1;
    this.dead = false;
  }
}

export class BasicBlock {
  constructor(id, label = "") {
    this.id = id;
    this.label = label || `B${id}`;
    this.preds = [];        // Predecessor block IDs
    this.succs = [];        // Successor block IDs
    this.phis = [];         // Array of SSAInstr (op === "Phi", extra.incomings: Map<predId, valId>)
    this.instrs = [];       // Body instructions (excluding phis; last is terminator)
    this.sealed = false;
    this.incompletePhis = new Map(); // varName -> Phi SSAInstr
    this.loopDepth = 0;
    this.isLoopHeader = false;
  }

  terminator() {
    return this.instrs.length > 0 ? this.instrs[this.instrs.length - 1] : null;
  }

  isTerminated() {
    const t = this.terminator();
    return Boolean(t && (t.op === "Jump" || t.op === "Branch" || t.op === "Return"));
  }
}

export class SSAFunction {
  constructor(name, params) {
    this.name = name;
    this.params = params;             // Parameter names
    this.paramHints = new Map();      // paramIndex -> inferred usage hints
    this.blocks = [];                 // BasicBlock[]
    this.instrById = new Map();       // id -> SSAInstr
    this.nextValId = 0;
    this.nextBlockId = 0;
    this.fallbackOnly = false;
    this.fallbackReason = "";
    this.isExported = true;
    this.stats = {
      inlinedCalls: 0,
      sroObjectsEliminated: 0,
      licmHoisted: 0,
      cseEliminated: 0,
      rcOpsElided: 0,
    };
  }

  createBlock(label = "") {
    const b = new BasicBlock(this.nextBlockId++, label);
    this.blocks.push(b);
    return b;
  }

  newInstr(op, args = [], extra = {}) {
    const ins = new SSAInstr(this.nextValId++, op, args, extra);
    this.instrById.set(ins.id, ins);
    return ins;
  }

  emit(block, op, args = [], extra = {}) {
    const ins = this.newInstr(op, args, extra);
    ins.blockId = block.id;
    block.instrs.push(ins);
    return ins;
  }

  emitPhi(block, varName = "") {
    const ins = this.newInstr("Phi", [], {
      varName,
      incomings: new Map(), // predBlockId -> valId
    });
    ins.blockId = block.id;
    block.phis.push(ins);
    return ins;
  }

  addEdge(fromBlock, toBlock) {
    if (!fromBlock.succs.includes(toBlock.id)) fromBlock.succs.push(toBlock.id);
    if (!toBlock.preds.includes(fromBlock.id)) toBlock.preds.push(fromBlock.id);
  }

  blockById(id) {
    return this.blocks.find((b) => b.id === id) || null;
  }

  dump() {
    const lines = [];
    lines.push(
      `fn ${this.name}(${this.params.join(", ")}) [inlined=${this.stats.inlinedCalls}, sro=${this.stats.sroObjectsEliminated}, licm=${this.stats.licmHoisted}, cse=${this.stats.cseEliminated}, rc_elided=${this.stats.rcOpsElided}] {`
    );
    for (const b of this.blocks) {
      const predStr = b.preds.length ? ` (preds: ${b.preds.map((p) => "B" + p).join(", ")})` : "";
      const loopStr = b.isLoopHeader ? " [loop_hdr]" : b.loopDepth > 0 ? ` [depth=${b.loopDepth}]` : "";
      lines.push(`  B${b.id}${ loopStr }${predStr}:`);
      for (const phi of b.phis) {
        if (phi.dead) continue;
        const inc = [...phi.extra.incomings.entries()]
          .map(([pid, vid]) => `B${pid}:v${vid}`)
          .join(", ");
        lines.push(`    v${phi.id}:${phi.type}/${phi.own} = Phi(${inc})`);
      }
      for (const ins of b.instrs) {
        if (ins.dead) continue;
        const argStr = ins.args.map((a) => `v${a}`).join(", ");
        const ex = [];
        if (ins.extra.value !== undefined) ex.push(`val=${JSON.stringify(ins.extra.value)}`);
        if (ins.extra.op !== undefined) ex.push(`op="${ins.extra.op}"`);
        if (ins.extra.prop !== undefined) ex.push(`prop=.${ins.extra.prop}`);
        if (ins.extra.callee !== undefined) ex.push(`callee=${ins.extra.callee}`);
        if (ins.extra.intrinsic !== undefined) ex.push(`math=${ins.extra.intrinsic}`);
        if (ins.extra.keys !== undefined) ex.push(`keys=[${ins.extra.keys.join(",")}]`);
        if (ins.extra.target !== undefined) ex.push(`-> B${ins.extra.target}`);
        if (ins.extra.ifTrue !== undefined) ex.push(`? B${ins.extra.ifTrue} : B${ins.extra.ifFalse}`);
        const exStr = ex.length ? ` {${ex.join(", ")}}` : "";
        if (ins.op === "Jump" || ins.op === "Branch" || ins.op === "Return" || ins.op === "SetProp" || ins.op === "SetElem") {
          lines.push(`    ${ins.op}(${argStr})${exStr}`);
        } else {
          lines.push(`    v${ins.id}:${ins.type}/${ins.own} = ${ins.op}(${argStr})${exStr}`);
        }
      }
    }
    lines.push("}");
    return lines.join("\n");
  }
}
