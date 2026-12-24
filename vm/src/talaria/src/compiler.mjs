// Talaria v7 Whole-Corpus Pure Static Zero-Frame AOT-C Compiler (Zero PGO: v6 + R3 Comparator Specialization & Pure Numeric/String Builtins)
// Upgrades over v1:
//   1. Internal QuickJS-Turbo Zero-Copy ABI (interpreter-private-abi-values.h):
//      - Direct 3-load JSObject u.array pointer/count for TypedArrays (0 refcount churn, ~1.5 ns entry)
//      - Direct JSObject fast_array JSValue* pointer (0-copy read-only & inline scalar writeback)
//      - Direct 0-copy JSString 8-bit/16-bit buffer + Rope flattening for str.charCodeAt(i) & str.length
//   2. Static Hermes (shermes)-style ABA-proof Inline C JSShape* Property IC (TlrPropIC)
//   3. Classic Hermes-style Whole-Bundle Lexical Scope Chain:
//      - Cross-scope immutable constant folding & ancestor helper discovery (including concise arrows)
//      - Multi-level helper inlining + Escape Analysis / Scalar Replacement of Aggregates (SRO)
//   4. Frontend Desugaring:
//      - SwitchStatement (with fallthrough & break/continue separation)
//      - ForOfStatement -> guarded fast_array / TypedArray indexed loop
//      - Inline non-escaping HOF callbacks (.reduce, .forEach, .every, .some) -> fused SSA loop
//   5. Work-Amortized Short-Loop Profitability Guard (_iters * bodyWeight) + 8-Deopt Self-Unlinking Stub

import * as acorn from "acorn";
import { isUnboxedType, joinTypes, OwnKind, SSAFunction, TypeKind } from "./core/ir.mjs";
import { optimizeCFG, scalarizeNonEscapingObjects } from "./core/dfg_passes.mjs";
import { generateTbcBinary } from "./tbc_emit.mjs";

const SEQ_TYPE = "SeqAny"; // TypedArray (0-copy) + Fast JS Array (0-copy RO / direct scalar RW)
const STR_TYPE = "StrSeq"; // Zero-copy 8-bit / 16-bit JSString
const NULL_TYPE = "NullLit"; // P1: Nullable object / string / sequence lattice bottom
const VOID_UNDEF = "VoidUndef"; // P2: Unboxed void return for C-to-C workers
const BOXED_ELEM = "BoxedElem"; // R3: Polymorphic JSValue element for comparator permute/search
const CMP_FN_TYPE = "CmpFnId";  // R3: Unboxed int32 same-bundle comparator tag ID (0 == undefined)
const MATH_CONSTS = new Map([
  ["PI", Math.PI], ["E", Math.E], ["LN2", Math.LN2], ["LN10", Math.LN10],
  ["LOG2E", Math.LOG2E], ["LOG10E", Math.LOG10E], ["SQRT1_2", Math.SQRT1_2], ["SQRT2", Math.SQRT2],
]);
const NUMBER_CONSTS = new Map([
  ["MAX_SAFE_INTEGER", Number.MAX_SAFE_INTEGER], ["MIN_SAFE_INTEGER", Number.MIN_SAFE_INTEGER],
  ["EPSILON", Number.EPSILON], ["MAX_VALUE", Number.MAX_VALUE], ["MIN_VALUE", Number.MIN_VALUE],
  ["POSITIVE_INFINITY", Infinity], ["NEGATIVE_INFINITY", -Infinity], ["NaN", NaN],
]);
function fmtCFloat(val) {
  if (Number.isNaN(val)) return "NAN";
  if (!Number.isFinite(val)) return val > 0 ? "INFINITY" : "(-INFINITY)";
  if (Object.is(val, -0)) return "(-0.0)";
  return Number.isInteger(val) ? `${val}.0` : String(val);
}

function utf8BytesFromString(str) {
  const bytes = [];
  for (let i = 0; i < str.length; i++) {
    let c = str.charCodeAt(i);
    if (c >= 0xd800 && c <= 0xdbff && i + 1 < str.length) {
      const d = str.charCodeAt(i + 1);
      if (d >= 0xdc00 && d <= 0xdfff) { c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00); i++; }
      else c = 0xfffd;
    } else if (c >= 0xdc00 && c <= 0xdfff) c = 0xfffd;
    if (c < 0x80) bytes.push(c);
    else if (c < 0x800) bytes.push(0xc0 | (c >> 6), 0x80 | (c & 0x3f));
    else if (c < 0x10000) bytes.push(0xe0 | (c >> 12), 0x80 | ((c >> 6) & 0x3f), 0x80 | (c & 0x3f));
    else bytes.push(0xf0 | (c >> 18), 0x80 | ((c >> 12) & 0x3f), 0x80 | ((c >> 6) & 0x3f), 0x80 | (c & 0x3f));
  }
  return bytes;
}

function encodeCStringBytesLiteral(str) {
  const buf = utf8BytesFromString(str);
  let s = '"';
  for (let i = 0; i < buf.length; i++) {
    const b = buf[i];
    if (b === 0x22) s += '\\"';
    else if (b === 0x5c) s += "\\\\";
    else if (b === 0x0a) s += "\\n";
    else if (b === 0x0d) s += "\\r";
    else if (b === 0x09) s += "\\t";
    else if (b >= 0x20 && b < 0x7f) s += String.fromCharCode(b);
    else s += "\\x" + b.toString(16).padStart(2, "0") + '""';
  }
  s += '"';
  return { lit: s, byteLen: buf.length };
}


function parseAuto(sourceText) {
  try {
    return {
      ast: acorn.parse(sourceText, { ecmaVersion: "latest", sourceType: "module" }),
      sourceType: "module",
    };
  } catch {
    return {
      ast: acorn.parse(sourceText, { ecmaVersion: "latest", sourceType: "script" }),
      sourceType: "script",
    };
  }
}

const ESTREE_KEYS = {
  Program: ["body"], BlockStatement: ["body"], ExpressionStatement: ["expression"],
  IfStatement: ["test", "consequent", "alternate"], LabeledStatement: ["label", "body"],
  BreakStatement: ["label"], ContinueStatement: ["label"], WithStatement: ["object", "body"],
  SwitchStatement: ["discriminant", "cases"], SwitchCase: ["test", "consequent"],
  ReturnStatement: ["argument"], ThrowStatement: ["argument"],
  TryStatement: ["block", "handler", "finalizer"], CatchClause: ["param", "body"],
  WhileStatement: ["test", "body"], DoWhileStatement: ["body", "test"],
  ForStatement: ["init", "test", "update", "body"],
  ForInStatement: ["left", "right", "body"], ForOfStatement: ["left", "right", "body"],
  FunctionDeclaration: ["id", "params", "body"], FunctionExpression: ["id", "params", "body"],
  ArrowFunctionExpression: ["id", "params", "body"],
  VariableDeclaration: ["declarations"], VariableDeclarator: ["id", "init"],
  ClassDeclaration: ["id", "superClass", "body"], ClassExpression: ["id", "superClass", "body"],
  ClassBody: ["body"], MethodDefinition: ["key", "value"], PropertyDefinition: ["key", "value"],
  StaticBlock: ["body"], ArrayExpression: ["elements"], ObjectExpression: ["properties"],
  Property: ["key", "value"], SequenceExpression: ["expressions"],
  UnaryExpression: ["argument"], BinaryExpression: ["left", "right"],
  AssignmentExpression: ["left", "right"], UpdateExpression: ["argument"],
  LogicalExpression: ["left", "right"], ConditionalExpression: ["test", "consequent", "alternate"],
  CallExpression: ["callee", "arguments"], NewExpression: ["callee", "arguments"],
  MemberExpression: ["object", "property"], ChainExpression: ["expression"],
  TemplateLiteral: ["quasis", "expressions"], TaggedTemplateExpression: ["tag", "quasi"],
  ObjectPattern: ["properties"], ArrayPattern: ["elements"], RestElement: ["argument"],
  AssignmentPattern: ["left", "right"], SpreadElement: ["argument"],
  YieldExpression: ["argument"], AwaitExpression: ["argument"],
  ImportDeclaration: ["specifiers", "source"], ExportNamedDeclaration: ["declaration", "specifiers", "source"],
  ExportDefaultDeclaration: ["declaration"], ExportAllDeclaration: ["exported", "source"],
  Identifier: [], PrivateIdentifier: [], Literal: [], ThisExpression: [], Super: [],
  MetaProperty: [], EmptyStatement: [], DebuggerStatement: [], TemplateElement: [],
};

function getAstKeys(node) {
  const known = ESTREE_KEYS[node.type];
  if (known !== undefined) return known;
  const dyn = [];
  for (const k of Object.keys(node)) {
    if (k !== "type" && k !== "start" && k !== "end" && k !== "loc" && k !== "range" && k[0] !== "_") dyn.push(k);
  }
  ESTREE_KEYS[node.type] = dyn;
  return dyn;
}

function forEachAstChild(node, fn) {
  const keys = getAstKeys(node);
  for (let i = 0; i < keys.length; i++) {
    const ch = node[keys[i]];
    if (!ch) continue;
    if (Array.isArray(ch)) {
      for (let j = 0; j < ch.length; j++) {
        const it = ch[j];
        if (it && typeof it.type === "string") fn(it, keys[i]);
      }
    } else if (typeof ch.type === "string") {
      fn(ch, keys[i]);
    }
  }
}

function isFnNode(n) {
  return Boolean(n && (n.type === "FunctionDeclaration" || n.type === "FunctionExpression" || n.type === "ArrowFunctionExpression"));
}

function walkAst(node, cb, parent = null) {
  if (!node || typeof node !== "object") return;
  cb(node, parent);
  forEachAstChild(node, (ch) => walkAst(ch, cb, node));
}

function walkBodyNoNestedFn(node, cb, parent = null) {
  if (!node || typeof node !== "object") return;
  cb(node, parent);
  forEachAstChild(node, (ch) => { if (!isFnNode(ch)) walkBodyNoNestedFn(ch, cb, node); });
}

const SUPPORTED_MATH_1 = new Set([
  "sqrt", "abs", "floor", "ceil", "round", "trunc", "fround",
  "sin", "cos", "tan", "exp", "log", "clz32", "sign",
  "acos", "asin", "atan", "atanh", "acosh", "asinh", "cosh", "sinh", "tanh", "cbrt", "expm1", "log1p", "log10", "log2"
]);
const SUPPORTED_MATH_2 = new Set(["imul", "min", "max", "pow", "atan2", "hypot"]);
const NUMBER_PREDS = new Set(["isNaN", "isFinite", "isInteger", "isSafeInteger"]);
const TA_ENUM_BY_NAME = new Map([
  ["Uint8ClampedArray", 0], ["Int8Array", 1], ["Uint8Array", 2],
  ["Int16Array", 3], ["Uint16Array", 4], ["Int32Array", 5],
  ["Uint32Array", 6], ["Float32Array", 10], ["Float64Array", 11],
]);
const BUILTIN_GLOBALS = new Set([
  "Math", "Number", "NaN", "Infinity", "String", "Array", "isNaN", "isFinite",
  ...TA_ENUM_BY_NAME.keys(),
]);
function isVoid0Node(n) { return Boolean(n && n.type === "UnaryExpression" && n.operator === "void"); }
function isSimpleDestructId(id) {
  if (id.type === "ObjectPattern") {
    return id.properties.length > 0 && id.properties.every((p) =>
      p.type === "Property" && !p.computed && p.kind === "init" && p.value.type === "Identifier" &&
      (p.key.type === "Identifier" || typeof p.key.value === "string") &&
      /^[A-Za-z_$][A-Za-z0-9_$]*$/.test(p.key.type === "Identifier" ? p.key.name : p.key.value));
  }
  if (id.type === "ArrayPattern") {
    return id.elements.length > 0 && id.elements.length <= 16 && id.elements.every((e) => !e || e.type === "Identifier");
  }
  return false;
}
const INLINE_HOF_NAMES = new Set(["forEach", "reduce", "every", "some"]);

function isRecognizedInlineHofCall(callNode) {
  if (
    !callNode ||
    callNode.type !== "CallExpression" ||
    callNode.callee.type !== "MemberExpression" ||
    callNode.callee.computed ||
    callNode.callee.property.type !== "Identifier"
  ) {
    return false;
  }
  const m = callNode.callee.property.name;
  if (!INLINE_HOF_NAMES.has(m)) return false;
  if (m === "reduce") {
    if (callNode.arguments.length !== 2) return false;
    if (callNode.arguments[1].type === "SpreadElement") return false;
  } else {
    if (callNode.arguments.length !== 1) return false;
  }
  const cb = callNode.arguments[0];
  if (cb.type !== "ArrowFunctionExpression" && cb.type !== "FunctionExpression") return false;
  if (cb.async || cb.generator) return false;
  if (cb.params.length < 1 || cb.params.length > 3) return false;
  for (const p of cb.params) {
    if (p.type !== "Identifier") return false;
  }
  return true;
}

class UniversalSSABuilder {
  constructor(fnNode, fnName, outerConsts, visibleHelperNames, globalStrPool = new Map(), nonConstOuterVars = new Set(), bundleCmpInfo = null, taAliases = TA_ENUM_BY_NAME, assignedSelfName = null, bundleOopInfo = null, scriptGlobals = null) {
    this.globalStrPool = globalStrPool;
    this.nonConstOuterVars = nonConstOuterVars;
    this.bundleCmpInfo = bundleCmpInfo || { list: [], byName: new Map(), bundleIdx: -1, used: false };
    this.taAliases = taAliases || TA_ENUM_BY_NAME;
    this.bundleOopInfo = bundleOopInfo;
    this.scriptGlobals = scriptGlobals; // Set of classic-script top-level var/global names (null in ESM)
    this.isTbcTarget = Boolean(bundleOopInfo || scriptGlobals || (typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true));
    this.usedScriptGlobals = new Set();
    this._globalObjId = null;
    this._globalLexObjId = null;
    this._inlineDepth = 0;
    this._entryCapScopeMap = new Map();
    this.enclosingClasses = fnNode._enclosingClasses || [];
    this.cmpCalleeVars = new Set();
    this.optUndefOnlyParams = new Set();
    this.nullableOptParams = new Set();
    if (fnNode.body) {
      const pSet = new Set(this.origParamNames);
      const derefed = new Set();
      const eqCmped = new Set();
      walkBodyNoNestedFn(fnNode.body, (n) => {
        if (n.type === "MemberExpression" && n.object.type === "Identifier" && pSet.has(n.object.name)) derefed.add(n.object.name);
        if (n.type === "BinaryExpression" && ["==", "!=", "===", "!=="].includes(n.operator)) {
          if (n.left.type === "Identifier" && pSet.has(n.left.name)) eqCmped.add(n.left.name);
          if (n.right.type === "Identifier" && pSet.has(n.right.name)) eqCmped.add(n.right.name);
        }
      });
      for (const pn of eqCmped) if (!derefed.has(pn)) this.nullableOptParams.add(pn);
    }
    this.nullishGuardedAssignParams = new Set();
    this.nullishParamInfo = new Map();
    this.hasSelfCalls = false;
    this.sawValueReturn = false;
    this.undefGuardDepth = 0;
    this.mutatedCaptureSet = new Set();
    this.mutatedCaptureList = [];
    this.hasThrowDeopt = false;
    this.fnNode = fnNode;
    this.fnName = fnName;
    this.outerConsts = outerConsts;
    this.visibleHelperNames = visibleHelperNames;

    this.usesThis = false;
    this.loopCount = 0;
    this.capturedSet = new Set();
    this.hoistedVars = new Set();
    this.localDecls = new Set(); this.localConsts = new Set();
    this.mutatedIds = new Set();
    this.abortedReason = null;
    this.directHelperCalls = [];
    this.isConciseArrow = fnNode.body.type !== "BlockStatement";

    const params = [];
    this.paramDefaults = [];
    this.minArgs = fnNode.params.length;
    for (let pi = 0; pi < fnNode.params.length; pi++) {
      const p = fnNode.params[pi];
      if (p.type === "Identifier") {
        params.push(p.name);
        this.paramDefaults.push(null);
        this.localDecls.add(p.name);
      } else if (p.type === "AssignmentPattern" && p.left.type === "Identifier") {
        if (pi < this.minArgs) this.minArgs = pi;
        params.push(p.left.name);
        this.paramDefaults.push(p.right);
        this.localDecls.add(p.left.name);
      } else {
        this.abortedReason = "non-identifier param";
        break;
      }
    }
    if (fnNode.id?.name) {
      this.selfName = fnNode.id.name;
    } else if (assignedSelfName) {
      this.selfName = assignedSelfName;
    }
    if (fnNode.async || fnNode.generator) {
      this.abortedReason = "async/generator";
    }

    this.origParamNames = params;
    if (!this.abortedReason) {
      this.prescanBody(fnNode.body);
    }
    this.helperCaptureMap = new Map();
    this.helperDefaultConsts = new Map();
    this.finalizeSignature();

    this.currentDef = new Map();
    this.scopeStack = [new Map()];
    this.varCounter = 0;
    this.ctrlStack = []; // { breakBlock, continueBlock }
    this.inlineReturnTarget = null; // { exitBlock, retVarKey }
    this.curBlock = null;
    this.undefIds = new Set();
  }

  finalizeSignature() {
    this.capturedList = [...this.capturedSet];
    this.mutatedCaptureList = this.capturedList.filter((c) => this.mutatedCaptureSet.has(c));
    const allParams = [
      ...(this.usesThis ? ["__this"] : []),
      ...this.origParamNames,
      ...this.capturedList.map((c) => `__cap_${c}`),
    ];
    this.fn = new SSAFunction(this.fnName, allParams);
  }

  prescanBody(rootBody) {
    if (rootBody && rootBody.end - rootBody.start > 40000) { this.abortedReason = "oversized fn"; return; }
    // Allow inline HOF callbacks inside rootBody without aborting!
    const allowedInlineCbs = new Set();
    let activeLabelStack = [];
    const isLoopAst = (nd) => nd && (nd.type === "WhileStatement" || nd.type === "DoWhileStatement" || nd.type === "ForStatement" || nd.type === "ForOfStatement");
    const scanPass1 = (n, parent) => {
      if (this.abortedReason || !n || typeof n !== "object") return;
      if (n.type === "CallExpression" && isRecognizedInlineHofCall(n)) {
        const cb = n.arguments[0];
        allowedInlineCbs.add(cb);
        this.loopCount++;
        for (const p of cb.params) this.localDecls.add(p.name);
        if (cb.type === "FunctionExpression") {
          // Non-arrow FunctionExpression callback inside HOF without thisArg binds undefined/global `this`; reject if it uses `this`
          let cbUsesThis = false;
          walkAst(cb.body, (cn) => {
            if (cn.type === "ThisExpression") cbUsesThis = true;
          });
          if (cbUsesThis) {
            this.abortedReason = "HOF FunctionExpression uses this";
            return;
          }
        }
      }
      if (
        n !== rootBody &&
        !allowedInlineCbs.has(n) &&
        (n.type === "FunctionDeclaration" ||
          n.type === "FunctionExpression" ||
          n.type === "ArrowFunctionExpression" ||
          n.type === "ClassDeclaration" ||
          n.type === "ClassExpression")
      ) {
        this.abortedReason = "contains nested function/class";
        return;
      }
      if (
        n.type === "WithStatement" ||
        n.type === "TryStatement" ||
        n.type === "ForInStatement" ||
        n.type === "YieldExpression" ||
        n.type === "AwaitExpression" ||
        n.type === "Super" ||
        n.type === "MetaProperty" ||
        n.type === "TaggedTemplateExpression" ||
        n.type === "SpreadElement"
      ) {
        this.abortedReason = `unsupported AST ${n.type}`;
        return;
      }
      if (n.type === "NewExpression") {
        if (n.callee.type !== "Identifier" || n.arguments.length > 8 || n.arguments.some((a) => a.type === "SpreadElement")) {
          this.abortedReason = "unsupported NewExpression";
          return;
        }
      }
      if (n.type === "TemplateLiteral") {
        if (n.quasis.some((q) => q.value.cooked === null)) {
          this.abortedReason = "invalid template escape";
          return;
        }
      }
      if (n.type === "ObjectExpression") {
        if (n.properties.length > 16) {
          this.abortedReason = "oversized ObjectExpression";
          return;
        }
        const seenObjKeys = new Set();
        for (const prop of n.properties) {
          if (prop.type !== "Property" || prop.computed || prop.kind !== "init") {
            this.abortedReason = "dynamic ObjectExpression";
            return;
          }
          const kName = prop.key.type === "Identifier" ? prop.key.name : (typeof prop.key.value === "string" ? prop.key.value : null);
          if (!kName || kName === "__proto__" || !/^[A-Za-z_$][A-Za-z0-9_$]*$/.test(kName) || seenObjKeys.has(kName)) {
            this.abortedReason = "unsupported ObjectExpression key";
            return;
          }
          seenObjKeys.add(kName);
        }
      }
      if (n.type === "ChainExpression") {
        const isBoolCtx = Boolean(
          (parent?.type === "IfStatement" && parent.test === n) ||
          (parent?.type === "WhileStatement" && parent.test === n) ||
          (parent?.type === "DoWhileStatement" && parent.test === n) ||
          (parent?.type === "ForStatement" && parent.test === n) ||
          (parent?.type === "ConditionalExpression" && parent.test === n) ||
          (parent?.type === "UnaryExpression" && parent.operator === "!" && parent.argument === n)
        );
        const isNullishLhs = Boolean(parent?.type === "LogicalExpression" && parent.operator === "??" && parent.left === n);
        const isVoidStmt = Boolean(parent?.type === "ExpressionStatement");
        if (!isBoolCtx && !isNullishLhs && !isVoidStmt) {
          this.abortedReason = "unsupported value ChainExpression";
          return;
        }
        n._chainMode = isNullishLhs ? "nullish" : isBoolCtx ? "bool" : "void";
        const hasOpt = (nd) => Boolean(nd && ((nd.type === "MemberExpression" && (nd.optional || hasOpt(nd.object))) || (nd.type === "CallExpression" && (nd.optional || hasOpt(nd.callee)))));
        const steps = [];
        let cur = n.expression;
        while (cur && (cur.type === "MemberExpression" || cur.type === "CallExpression") && hasOpt(cur)) {
          if (cur.type === "MemberExpression") {
            if (!cur.computed && cur.property.type !== "Identifier") { this.abortedReason = "bad chain prop"; return; }
            steps.push({ kind: "member", node: cur, optional: Boolean(cur.optional) });
            cur = cur.object;
          } else {
            steps.push({ kind: "call", node: cur, optional: Boolean(cur.optional) });
            cur = cur.callee;
          }
        }
        steps.reverse();
        if (steps.length === 0) { this.abortedReason = "empty ChainExpression"; return; }
        const firstCallIdx = steps.findIndex((s) => s.kind === "call");
        if (firstCallIdx >= 0 && !isVoidStmt) {
          this.abortedReason = "ChainExpression call in value context";
          return;
        }
        n._chainBase = cur;
        n._chainSteps = steps;
        n._chainFirstCallIdx = firstCallIdx;
        if (firstCallIdx >= 0) {
          this.hasThrowDeopt = true;
          scanPass1(cur, steps[0].node);
          for (let si = 0; si < firstCallIdx; si++) {
            if (steps[si].node.computed) scanPass1(steps[si].node.property, steps[si].node);
          }
          return; // Skip scanning cold-deopt call arguments!
        }
      }
      if (n.type === "ForOfStatement") {
        if (n.await) { this.abortedReason = "for-await-of"; return; }
        if (n.left.type === "VariableDeclaration") {
          if (n.left.declarations.length !== 1 || n.left.declarations[0].id.type !== "Identifier") {
            this.abortedReason = "destructuring for-of"; return;
          }
        } else if (n.left.type !== "Identifier") { this.abortedReason = "non-ident for-of"; return; }
        if (n.right.type === "ArrayExpression" && n.right.elements.length >= 1 && n.right.elements.length <= 8 &&
            !n.right.elements.some((el) => !el || el.type === "SpreadElement")) {
          n._unrollLitForOf = true;
        } else {
          this.loopCount++;
        }
      }
      if (n.type === "ArrayExpression") {
        if (n.elements.length > 16 || n.elements.some((el) => !el || el.type === "SpreadElement")) {
          this.abortedReason = "unsupported ArrayExpression (large/hole/spread)";
          return;
        }
      }
      if (n.type === "ThrowStatement") {
        this.hasThrowDeopt = true;
        return; // Cold throw branch lowers to transactional Deopt; do not scan throw payload!
      }
      if (n.type === "Literal") {
        if (
          typeof n.value !== "number" &&
          typeof n.value !== "boolean" &&
          typeof n.value !== "string" &&
          n.value !== null
        ) {
          this.abortedReason = "unsupported literal (regex/bigint)";
          return;
        }
      }
      if (n.type === "ForStatement" || n.type === "WhileStatement" || n.type === "DoWhileStatement") {
        this.loopCount++;
      }
      if (n.type === "ThisExpression") {
        if (this.fnNode.type === "ArrowFunctionExpression") {
          this.abortedReason = "arrow lexical this";
          return;
        }
        this.usesThis = true;
      }
      if (n.type === "VariableDeclaration") {
        for (const d of n.declarations) {
          if (d.id.type === "Identifier") {
            this.localDecls.add(d.id.name);
            if (n.kind === "const") this.localConsts.add(d.id.name);
            if (n.kind === "var" && !this.insideInlineCb) this.hoistedVars.add(d.id.name);
          } else if (d.init && isSimpleDestructId(d.id)) {
            const bIds = d.id.type === "ObjectPattern" ? d.id.properties.map((p) => p.value) : d.id.elements.filter(Boolean);
            for (const bi of bIds) {
              bi._isPatternBind = true;
              this.localDecls.add(bi.name);
              if (n.kind === "const") this.localConsts.add(bi.name);
              if (n.kind === "var" && !this.insideInlineCb) this.hoistedVars.add(bi.name);
            }
          } else {
            this.abortedReason = "destructuring decl";
            return;
          }
        }
      }
      if (n.type === "BreakStatement") {
        if (n.label) {
          const ln = n.label.name;
          if (!activeLabelStack.some((e) => e.name === ln)) {
            this.abortedReason = `unresolved break label ${ln}`;
            return;
          }
        }
      } else if (n.type === "ContinueStatement") {
        if (n.label) {
          const ln = n.label.name;
          if (!activeLabelStack.some((e) => e.name === ln && e.isLoop)) {
            this.abortedReason = `unresolved continue label ${ln}`;
            return;
          }
        }
      }
      if (n.type === "LabeledStatement") {
        let uw = n.body;
        while (uw && uw.type === "LabeledStatement") uw = uw.body;
        activeLabelStack.push({ name: n.label.name, isLoop: Boolean(isLoopAst(uw)) });
        scanPass1(n.body, n);
        activeLabelStack.pop();
        return;
      }

      const prevInCb = this.insideInlineCb;
      const savedLabels = activeLabelStack;
      if (allowedInlineCbs.has(n)) {
        this.insideInlineCb = true;
        activeLabelStack = [];
      }
      const skipParams = allowedInlineCbs.has(n);
      const skipLabel = n.type === "BreakStatement" || n.type === "ContinueStatement";
      forEachAstChild(n, (ch, k) => {
        if ((skipParams && k === "params") || (skipLabel && k === "label")) return;
        scanPass1(ch, n);
      });
      if (allowedInlineCbs.has(n)) activeLabelStack = savedLabels;
      this.insideInlineCb = prevInCb;
    };
    for (const defEx of this.paramDefaults) if (defEx) scanPass1(defEx, this.fnNode);
    scanPass1(rootBody, this.fnNode);
    if (this.abortedReason) return;

    // Pass 2: Identifier references, free captures, helper calls & mutations
    const scanPass2 = (n, parent) => {
      if (this.abortedReason || !n || typeof n !== "object") return;
      if (n.type === "ThrowStatement") return;
      if (n.type === "ChainExpression" && n._chainFirstCallIdx >= 0) {
        scanPass2(n._chainBase, n._chainSteps[0].node);
        for (let si = 0; si < n._chainFirstCallIdx; si++) {
          if (n._chainSteps[si].node.computed) scanPass2(n._chainSteps[si].node.property, n._chainSteps[si].node);
        }
        return;
      }
      if (n.type === "ForOfStatement" && n.left.type === "Identifier" && (this.localConsts.has(n.left.name) || (!this.localDecls.has(n.left.name) && !this.nonConstOuterVars.has(n.left.name)))) { this.abortedReason = "const for-of"; return; }
      if (n.type === "AssignmentExpression") {
        if (n.left.type === "Identifier") {
          if (this.localConsts.has(n.left.name)) { this.abortedReason = "const assign"; return; }
          if (!this.localDecls.has(n.left.name)) {
            if (this.nonConstOuterVars.has(n.left.name)) {
              this.capturedSet.add(n.left.name);
              this.mutatedCaptureSet.add(n.left.name);
            } else if (this.isAnyScriptGlobal(n.left.name) && !this.scriptGlobals?._constLex?.has(n.left.name)) {
              this.usedScriptGlobals.add(n.left.name);
            } else {
              this.abortedReason = `mutates outer const/global ${n.left.name}`;
              return;
            }
          }
          this.mutatedIds.add(n.left.name);
        }
      } else if (n.type === "UpdateExpression") {
        if (n.argument.type === "Identifier") {
          if (this.localConsts.has(n.argument.name)) { this.abortedReason = "const update"; return; }
          if (!this.localDecls.has(n.argument.name)) {
            if (this.nonConstOuterVars.has(n.argument.name)) {
              this.capturedSet.add(n.argument.name);
              this.mutatedCaptureSet.add(n.argument.name);
            } else if (this.isAnyScriptGlobal(n.argument.name) && !this.scriptGlobals?._constLex?.has(n.argument.name)) {
              this.usedScriptGlobals.add(n.argument.name);
            } else {
              this.abortedReason = `updates outer const/global ${n.argument.name}`;
              return;
            }
          }
          this.mutatedIds.add(n.argument.name);
        }
      } else if (n.type === "Identifier") {
        let skipId = Boolean(n._isPatternBind);
        if (parent) {
          if (parent.type === "MemberExpression" && parent.property === n && !parent.computed) skipId = true;
          if (parent.type === "Property" && parent.key === n && !parent.computed) skipId = true;
          if (parent.type === "VariableDeclarator" && parent.id === n) skipId = true;
          if (parent.type === "AssignmentPattern" && parent.left === n && this.fnNode.params.includes(parent)) skipId = true;
          if (allowedInlineCbs.has(parent) && (parent.params.includes(n) || parent.id === n)) skipId = true;
          if ((parent.type === "LabeledStatement" || parent.type === "BreakStatement" || parent.type === "ContinueStatement") && parent.label === n) skipId = true;
        }
        if (!skipId) {
          if (n.name === "arguments" || n.name === "eval") { this.abortedReason = "uses arguments/eval"; return; }
          if (!this.localDecls.has(n.name) && this.outerConsts?._unsupported?.has(n.name)) { this.abortedReason = `uses unsupported outer const ${n.name}`; return; }
          if (!this.localDecls.has(n.name) && parent?.type === "NewExpression" && parent.callee === n) {
            if (this.taAliases.has(n.name) && parent.arguments.length === 1) {
              // TypedArray constructor
            } else if (n.name === "Array" && (parent.arguments.length === 0 || (this.isTbcTarget && parent.arguments.length === 1))) {
              // new Array() or new Array(len)
            } else if (this.bundleOopInfo?.ctors.has(n.name)) {
              const ctInfo = this.bundleOopInfo.ctors.get(n.name);
              if (parent.arguments.length > ctInfo.params.length) {
                this.abortedReason = `arity mismatch new ${n.name}`;
                return;
              }
              if (this.isAnyScriptGlobal(n.name)) {
                this.usedScriptGlobals.add(n.name);
              } else {
                this.capturedSet.add(n.name);
                if (this.capturedSet.size > 24) { this.abortedReason = "too many free captures"; return; }
              }
            } else {
              this.abortedReason = `unsupported new ${n.name}`;
              return;
            }
          } else if (this.selfName && n.name === this.selfName) {
            if (!this.usesThis && parent?.type === "CallExpression" && parent.callee === n &&
                parent.arguments.length >= this.minArgs && parent.arguments.length <= this.origParamNames.length &&
                !parent.arguments.some((a) => a.type === "SpreadElement")) {
              this.hasSelfCalls = true;
            } else {
              this.abortedReason = "self-reference";
              return;
            }
          } else if (!this.localDecls.has(n.name) && !BUILTIN_GLOBALS.has(n.name) && !this.outerConsts.has(n.name) && !(this.taAliases.has(n.name) && parent?.type === "NewExpression" && parent.callee === n)) {
            if (parent?.type === "CallExpression" && parent.callee === n && this.visibleHelperNames.has(n.name)) {
              this.directHelperCalls.push({ name: n.name, argc: parent.arguments.length });
            } else if (!this.bundleCmpInfo.byName.has(n.name)) {
              if (this.isTbcTarget && n.name === "undefined") {
                // global undefined literal in TBC mode
              } else if (this.isAnyScriptGlobal(n.name)) {
                this.usedScriptGlobals.add(n.name);
              } else {
                this.capturedSet.add(n.name);
                if (this.capturedSet.size > 24) { this.abortedReason = "too many free captures"; return; }
              }
            }
          }
          if (parent?.type === "CallExpression" && parent.callee === n && parent.arguments.length === 2 &&
              !this.visibleHelperNames.has(n.name) && n.name !== this.selfName && !BUILTIN_GLOBALS.has(n.name) &&
              this.bundleCmpInfo.list.length > 0) {
            this.cmpCalleeVars.add(n.name);
          }
        }
      }
      if (n.type === "PrivateIdentifier") {
        if (!this.bundleOopInfo || !(parent?.type === "MemberExpression" && parent.property === n && !parent.computed)) {
          this.abortedReason = "unsupported PrivateIdentifier context";
          return;
        }
        const pKey = "#" + n.name;
        const ownerCls = this.resolvePrivateOwnerClass(pKey);
        if (!ownerCls) { this.abortedReason = `unresolved private ${pKey}`; return; }
        if (this.bundleOopInfo.classPrivMethods.get(ownerCls)?.has(pKey)) {
          const mInfo = this.bundleOopInfo.privMethodMap.get(`${ownerCls}.${pKey}`);
          if (!mInfo) { this.abortedReason = `unknown private method ${ownerCls}.${pKey}`; return; }
          if (!mInfo.inlineExpr && !mInfo.inlineBlock) {
            this.capturedSet.add(pKey);
            if (this.capturedSet.size > 24) { this.abortedReason = "too many free captures"; return; }
          }
        }
        return;
      }
      if (n.type === "MemberExpression" && !n.computed && n.property.type === "PrivateIdentifier") {
        const pKey = "#" + n.property.name;
        const ownerCls = this.resolvePrivateOwnerClass(pKey);
        if (ownerCls && this.bundleOopInfo?.classPrivMethods.get(ownerCls)?.has(pKey) &&
            !(parent?.type === "CallExpression" && parent.callee === n)) {
          this.abortedReason = `first-class private method value ${pKey}`;
          return;
        }
      }
      forEachAstChild(n, (ch) => scanPass2(ch, n));
    };
    for (const defEx of this.paramDefaults) if (defEx) scanPass2(defEx, this.fnNode);
    scanPass2(rootBody, this.fnNode);
    if (this.abortedReason) return;
    // Transitive capture & free-class propagation across inlineable constructors, static methods & instance/private methods
    if (this.bundleOopInfo) {
      const visitedInl = new Set();
      const inlQueue = [];
      const enqueueAstForInl = (astRoot, activeClsList) => {
        walkBodyNoNestedFn(astRoot, (nd) => {
          if (nd.type === "NewExpression" && nd.callee.type === "Identifier") {
            const ct = this.bundleOopInfo.ctors.get(nd.callee.name);
            if (ct && !visitedInl.has(ct)) { visitedInl.add(ct); inlQueue.push({ item: ct, clsList: [nd.callee.name] }); }
          } else if (nd.type === "CallExpression" && nd.callee.type === "MemberExpression" && !nd.callee.computed) {
            const mProp = nd.callee.property;
            if (mProp.type === "PrivateIdentifier") {
              const pKey = "#" + mProp.name;
              const oCls = activeClsList.find((c) => this.bundleOopInfo.classPrivMethods.get(c)?.has(pKey));
              if (oCls) {
                const pm = this.bundleOopInfo.privMethodMap.get(`${oCls}.${pKey}`);
                if (pm && (pm.inlineExpr || pm.inlineBlock)) {
                  if (!visitedInl.has(pm)) { visitedInl.add(pm); inlQueue.push({ item: pm, clsList: [oCls] }); }
                } else if (pm && this.enclosingClasses.includes(oCls)) {
                  this.capturedSet.add(pKey);
                }
              }
            } else if (mProp.type === "Identifier") {
              if (nd.callee.object.type === "Identifier" && this.bundleOopInfo.staticMethods.has(`${nd.callee.object.name}.${mProp.name}`)) {
                const sm = this.bundleOopInfo.staticMethods.get(`${nd.callee.object.name}.${mProp.name}`);
                if (sm && (sm.inlineExpr || sm.inlineBlock) && !visitedInl.has(sm)) {
                  visitedInl.add(sm);
                  inlQueue.push({ item: sm, clsList: [nd.callee.object.name] });
                }
              }
              const mcands = this.bundleOopInfo.methodsByName.get(mProp.name);
              if (mcands && mcands.length === 1 && (mcands[0].inlineExpr || mcands[0].inlineBlock) && !visitedInl.has(mcands[0])) {
                visitedInl.add(mcands[0]);
                inlQueue.push({ item: mcands[0], clsList: [mcands[0].className] });
              }
            }
          }
        });
      };
      enqueueAstForInl(rootBody, this.enclosingClasses);
      while (inlQueue.length > 0) {
        const { item, clsList } = inlQueue.pop();
        for (const fRef of (item.freeRefs || [])) {
          if (this.localDecls.has(fRef) || BUILTIN_GLOBALS.has(fRef) || this.outerConsts.has(fRef)) continue;
          if (this.isAnyScriptGlobal(fRef)) this.usedScriptGlobals.add(fRef);
          else this.capturedSet.add(fRef);
        }
        if (item.inlineExpr) enqueueAstForInl(item.inlineExpr, clsList);
        else if (item.inlineBlock) enqueueAstForInl(item.inlineBlock, clsList);
        else if (item.fields) for (const f of item.fields) if (f.expr) enqueueAstForInl(f.expr, clsList);
      }
      if (this.capturedSet.size > 24) { this.abortedReason = "too many transitive inline captures"; return; }
    }
    if (this.hasSelfCalls && this.mutatedCaptureSet.size > 0) { this.abortedReason = "self-call with mut cap"; return; }
    if (this.isTbcTarget && rootBody.type === "BlockStatement" && this.origParamNames.length > 0) {
      const isUndefExpr = (e) => isVoid0Node(e) || (e?.type === "Identifier" && e.name === "undefined");
      const isNullishGuardTest = (e, pn) => {
        if (!e) return false;
        if (e.type === "LogicalExpression" && e.operator === "||") return isNullishGuardTest(e.left, pn);
        if (e.type === "BinaryExpression" && (e.operator === "==" || e.operator === "===")) {
          const other = (e.left.type === "Identifier" && e.left.name === pn) ? e.right
                      : (e.right.type === "Identifier" && e.right.name === pn) ? e.left : null;
          if (other && (isUndefExpr(other) || (e.operator === "==" && other.type === "Literal" && other.value === null))) return true;
          if (other?.type === "Literal" && other.value === "undefined") {
            const u = e.left === other ? e.right : e.left;
            if (u.type === "UnaryExpression" && u.operator === "typeof" && u.argument.type === "Identifier" && u.argument.name === pn) return true;
          }
        }
        return false;
      };
      const isNullishDefaultAssign = (stmt, pn) => {
        const unwrap = (s) => s?.type === "ExpressionStatement" ? s.expression
                           : (s?.type === "BlockStatement" && s.body.length === 1 && s.body[0].type === "ExpressionStatement" ? s.body[0].expression : s);
        const ex = unwrap(stmt);
        if (stmt.type === "IfStatement" && !stmt.alternate && isNullishGuardTest(stmt.test, pn)) {
          const cx = unwrap(stmt.consequent);
          return Boolean(cx?.type === "AssignmentExpression" && cx.operator === "=" && cx.left.type === "Identifier" && cx.left.name === pn);
        }
        if (!ex) return false;
        if (ex.type === "LogicalExpression" && ex.operator === "&&" && isNullishGuardTest(ex.left, pn)) {
          return Boolean(ex.right.type === "AssignmentExpression" && ex.right.operator === "=" && ex.right.left.type === "Identifier" && ex.right.left.name === pn);
        }
        if (ex.type === "AssignmentExpression" && ex.left.type === "Identifier" && ex.left.name === pn) {
          if (ex.operator === "??=") return true;
          if (ex.operator === "=") {
            if (ex.right.type === "LogicalExpression" && ex.right.operator === "??" && ex.right.left.type === "Identifier" && ex.right.left.name === pn) return true;
            if (ex.right.type === "ConditionalExpression" && isNullishGuardTest(ex.right.test, pn) && ex.right.alternate.type === "Identifier" && ex.right.alternate.name === pn) return true;
          }
        }
        return false;
      };
      const refsIdent = (root, pn) => {
        let hit = false;
        const visit = (nd, par) => {
          if (hit || !nd) return;
          if (nd.type === "Identifier" && nd.name === pn &&
              !(par?.type === "MemberExpression" && par.property === nd && !par.computed) &&
              !(par?.type === "Property" && par.key === nd && !par.computed)) { hit = true; return; }
          forEachAstChild(nd, (ch) => { if (!isFnNode(ch)) visit(ch, nd); });
        };
        visit(root, null);
        return hit;
      };
      const pending = new Set();
      for (let pi = 0; pi < this.origParamNames.length; pi++) {
        const pn = this.origParamNames[pi];
        if (this.mutatedIds.has(pn) && !this.cmpCalleeVars.has(pn) && !this.paramDefaults[pi]) pending.add(pn);
      }
      for (const st of rootBody.body) {
        if (pending.size === 0) break;
        let matchedPn = null;
        for (const pn of pending) {
          if (isNullishDefaultAssign(st, pn)) { matchedPn = pn; break; }
        }
        if (matchedPn) {
          this.nullishGuardedAssignParams.add(matchedPn);
          pending.delete(matchedPn);
          for (const pn of [...pending]) if (refsIdent(st, pn)) pending.delete(pn);
          continue;
        }
        for (const pn of [...pending]) if (refsIdent(st, pn)) pending.delete(pn);
        if (st.type !== "VariableDeclaration" && st.type !== "ExpressionStatement" && st.type !== "IfStatement") break;
      }
    }
    const isBoundIdRef = (nd, par, pn) =>
      nd.type === "Identifier" && nd.name === pn &&
      !(par?.type === "MemberExpression" && par.property === nd && !par.computed) &&
      !(par?.type === "Property" && par.key === nd && !par.computed) &&
      !((par?.type === "LabeledStatement" || par?.type === "BreakStatement" || par?.type === "ContinueStatement") && par.label === nd);
    for (let pi = 0; pi < this.origParamNames.length; pi++) {
      const pn = this.origParamNames[pi];
      if (this.mutatedIds.has(pn) || this.cmpCalleeVars.has(pn) || this.paramDefaults[pi]) continue;
      let sawVoidCmp = false, sawGuardedCall = false, otherUse = false;
      const checkUses = (nd, par, inCond) => {
        if (!nd || otherUse || (nd !== rootBody && isFnNode(nd))) return;
        if (nd.type === "ThrowStatement") return;
        if (isBoundIdRef(nd, par, pn)) {
          if (par?.type === "BinaryExpression" && ["===","!==","==","!="].includes(par.operator) && isVoid0Node(par.left === nd ? par.right : par.left)) sawVoidCmp = true;
          else if (inCond && par?.type === "CallExpression") sawGuardedCall = true;
          else { otherUse = true; return; }
        }
        forEachAstChild(nd, (ch, k) => {
          checkUses(ch, nd, inCond || ((nd.type === "IfStatement" || nd.type === "ConditionalExpression") && k !== "test"));
        });
      };
      checkUses(rootBody, this.fnNode, false);
      if (sawVoidCmp && sawGuardedCall && !otherUse) { this.optUndefOnlyParams.add(pn); continue; }
      let sawNullishRef = false, badNullishUse = false;
      const checkNullishOpt = (nd, par) => {
        if (!nd || badNullishUse || (nd !== rootBody && isFnNode(nd))) return;
        if (nd.type === "ThrowStatement") return;
        if (nd.type === "ChainExpression" && nd._chainFirstCallIdx >= 0) {
          checkNullishOpt(nd._chainBase, nd._chainSteps[0].node);
          for (let si = 0; si < nd._chainFirstCallIdx; si++) {
            if (nd._chainSteps[si].node.computed) checkNullishOpt(nd._chainSteps[si].node.property, nd._chainSteps[si].node);
          }
          return;
        }
        if (nd.type === "IfStatement" || nd.type === "ConditionalExpression") {
          if (nd.test.type === "Identifier" && nd.test.name === pn) {
            checkNullishOpt(nd.test, nd);
            if (nd.alternate) checkNullishOpt(nd.alternate, nd);
            return;
          }
          if (nd.test.type === "UnaryExpression" && nd.test.operator === "!" && nd.test.argument.type === "Identifier" && nd.test.argument.name === pn) {
            checkNullishOpt(nd.test, nd);
            checkNullishOpt(nd.consequent, nd);
            return;
          }
        }
        if (isBoundIdRef(nd, par, pn)) {
          const okOpt = (par?.type === "MemberExpression" && par.object === nd && par.optional === true) ||
                        (par?.type === "CallExpression" && par.callee === nd && par.optional === true) ||
                        (par?.type === "BinaryExpression" && (par.operator === "==" || par.operator === "!=") &&
                         ((par.left === nd && par.right.type === "Literal" && par.right.value === null) ||
                          (par.right === nd && par.left.type === "Literal" && par.left.value === null))) ||
                        (par?.type === "UnaryExpression" && par.operator === "!" && par.argument === nd) ||
                        ((par?.type === "IfStatement" || par?.type === "ConditionalExpression" || par?.type === "WhileStatement" || par?.type === "DoWhileStatement" || par?.type === "ForStatement") && par.test === nd) ||
                        (par?.type === "LogicalExpression" && par.operator === "??" && par.left === nd);
          if (okOpt) sawNullishRef = true;
          else { badNullishUse = true; return; }
        }
        forEachAstChild(nd, (ch) => checkNullishOpt(ch, nd));
      };
      checkNullishOpt(rootBody, this.fnNode);
      if (sawNullishRef && !badNullishUse) this.nullableOptParams.add(pn);
    }
  }

  pushScope() {
    this.scopeStack.push(new Map());
  }
  popScope() {
    this.scopeStack.pop();
  }
  declareVar(name, atRoot = false) {
    const targetMap = atRoot ? this.scopeStack[0] : this.scopeStack[this.scopeStack.length - 1];
    const prev = targetMap.get(name); if (prev && prev !== '__TDZ__') return prev;
    const key = `${name}$${this.varCounter++}`;
    targetMap.set(name, key);
    this.currentDef.set(key, new Map());
    return key;
  }
  resolveVar(name) {
    for (let i = this.scopeStack.length - 1; i >= 0; i--) {
      if (this.scopeStack[i].has(name)) { const v = this.scopeStack[i].get(name); if (v === '__TDZ__') throw new Error('TDZ'); return v; }
    }
    return null;
  }
  writeVariable(varKey, block, valId) {
    if (!this.currentDef.has(varKey)) this.currentDef.set(varKey, new Map());
    this.currentDef.get(varKey).set(block.id, valId);
  }
  readVariable(varKey, block) {
    const defs = this.currentDef.get(varKey);
    if (defs && defs.has(block.id)) return defs.get(block.id);
    return this.readVariableRecursive(varKey, block);
  }
  readVariableRecursive(varKey, block) {
    let valId;
    if (!block.sealed) {
      const phi = this.fn.emitPhi(block, varKey);
      block.incompletePhis.set(varKey, phi);
      valId = phi.id;
    } else if (block.preds.length === 1) {
      valId = this.readVariable(varKey, this.fn.blockById(block.preds[0]));
    } else if (block.preds.length === 0) {
      const u = this.fn.emit(block, "ConstUndef", [], { initType: TypeKind.ANY_JS }).id;
      this.undefIds.add(u);
      valId = u;
    } else {
      const phi = this.fn.emitPhi(block, varKey);
      this.writeVariable(varKey, block, phi.id);
      valId = this.addPhiOperands(varKey, phi);
    }
    this.writeVariable(varKey, block, valId);
    return valId;
  }
  addPhiOperands(varKey, phi) {
    const block = this.fn.blockById(phi.blockId);
    for (const predId of block.preds) {
      const predVal = this.readVariable(varKey, this.fn.blockById(predId));
      phi.extra.incomings.set(predId, predVal);
      if (!phi.args.includes(predVal)) phi.args.push(predVal);
    }
    return this.tryRemoveTrivialPhi(phi);
  }
  tryRemoveTrivialPhi(phi) {
    let same = null;
    for (const opId of phi.extra.incomings.values()) {
      if (opId === same || opId === phi.id) continue;
      if (same !== null) return phi.id;
      same = opId;
    }
    if (same === null) {
      const blk = this.fn.blockById(phi.blockId);
      same = this.fn.emit(blk, "ConstUndef", [], { initType: TypeKind.ANY_JS }).id;
      this.undefIds.add(same);
    }
    phi.dead = true;
    this.replacePhiUses(phi.id, same);
    return same;
  }
  replacePhiUses(oldId, newId) {
    for (const defs of this.currentDef.values()) {
      for (const [bid, vid] of defs.entries()) {
        if (vid === oldId) defs.set(bid, newId);
      }
    }
    for (const b of this.fn.blocks) {
      for (const p of b.phis) {
        if (p.dead) continue;
        let touched = false;
        for (const [predId, vid] of p.extra.incomings.entries()) {
          if (vid === oldId) {
            p.extra.incomings.set(predId, newId);
            touched = true;
          }
        }
        if (touched) p.args = [...new Set(p.extra.incomings.values())];
      }
      for (const ins of b.instrs) {
        if (ins.dead) continue;
        for (let i = 0; i < ins.args.length; i++) {
          if (ins.args[i] === oldId) ins.args[i] = newId;
        }
      }
    }
  }
  sealBlock(block) {
    if (block.sealed) return;
    for (const [varKey, phi] of block.incompletePhis.entries()) {
      this.addPhiOperands(varKey, phi);
    }
    block.incompletePhis.clear();
    block.sealed = true;
  }

  emitConstStr(block, str) {
    let sid = this.globalStrPool.get(str);
    if (sid === undefined) {
      sid = this.globalStrPool.size;
      this.globalStrPool.set(str, sid);
    }
    return this.fn.emit(block, "ConstStr", [], {
      strId: sid,
      value: str,
      initType: STR_TYPE,
      initOwn: OwnKind.BORROWED,
    }).id;
  }

  lowerChainMemberStep(objId, mNode) {
    if (!mNode.computed && mNode.property.type === "Identifier") {
      const pName = mNode.property.name;
      if (!/^[A-Za-z_$][A-Za-z0-9_$]*$/.test(pName)) throw new Error("non-ident prop");
      if (pName === "length") {
        return this.fn.emit(this.curBlock, "GetLen", [objId], {
          initType: TypeKind.INT32,
          initOwn: OwnKind.UNBOXED,
        }).id;
      }
      return this.fn.emit(this.curBlock, "GetProp", [objId], { prop: pName }).id;
    }
    if (mNode.computed) {
      const idx = this.lowerExpr(mNode.property);
      return this.fn.emit(this.curBlock, "GetElem", [objId, idx]).id;
    }
    throw new Error("unsupported chain member");
  }

  lowerChainStepsToTarget(chainEx, onShortBlock) {
    let curVal = this.lowerExpr(chainEx._chainBase);
    const steps = chainEx._chainSteps;
    const firstCallIdx = chainEx._chainFirstCallIdx;
    const limit = firstCallIdx >= 0 ? firstCallIdx : steps.length;
    for (let si = 0; si < limit; si++) {
      const st = steps[si];
      if (st.optional) {
        const nullId = this.fn.emit(this.curBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED }).id;
        const okCond = this.fn.emit(this.curBlock, "CmpOp", [curVal, nullId], {
          op: "!==", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED,
        }).id;
        const okB = this.fn.createBlock("chain_ok");
        okB.loopDepth = this.curBlock.loopDepth;
        this.fn.addEdge(this.curBlock, okB);
        this.fn.addEdge(this.curBlock, onShortBlock);
        this.fn.emit(this.curBlock, "Branch", [okCond], { ifTrue: okB.id, ifFalse: onShortBlock.id });
        this.sealBlock(okB);
        this.curBlock = okB;
      }
      curVal = this.lowerChainMemberStep(curVal, st.node);
    }
    if (firstCallIdx >= 0) {
      const callStep = steps[firstCallIdx];
      if (callStep.optional) {
        const nullId = this.fn.emit(this.curBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED }).id;
        const okCond = this.fn.emit(this.curBlock, "CmpOp", [curVal, nullId], {
          op: "!==", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED,
        }).id;
        const callDeoptB = this.fn.createBlock("chain_call_deopt");
        callDeoptB.loopDepth = this.curBlock.loopDepth;
        this.fn.addEdge(this.curBlock, callDeoptB);
        this.fn.addEdge(this.curBlock, onShortBlock);
        this.fn.emit(this.curBlock, "Branch", [okCond], { ifTrue: callDeoptB.id, ifFalse: onShortBlock.id });
        this.sealBlock(callDeoptB);
        this.curBlock = callDeoptB;
      }
      this.hasThrowDeopt = true;
      this.fn.hasDeopt = true;
      this.fn.emit(this.curBlock, "Deopt", [], { reason: "chain_opt_call" });
      this.curBlock = null;
      return null;
    }
    return curVal;
  }

  emitConstNum(block, num) {
    if (Number.isInteger(num) && !Object.is(num, -0) && num >= -2147483648 && num <= 2147483647) {
      return this.fn.emit(block, "ConstI32", [], {
        value: num | 0,
        initType: TypeKind.INT32,
        initOwn: OwnKind.UNBOXED,
      }).id;
    }
    return this.fn.emit(block, "ConstF64", [], {
      value: num,
      initType: TypeKind.FLOAT64,
      initOwn: OwnKind.UNBOXED,
    }).id;
  }

  build() {
    this.fn.bundleOopInfo = this.bundleOopInfo;
    if (this.abortedReason) {
      this.fn.fallbackOnly = true;
      this.fn.fallbackReason = this.abortedReason;
      return this.fn;
    }
    try {
      this.currentDef = new Map();
      this.scopeStack = [new Map()];
      this.varCounter = 0;
      this.ctrlStack = [];
      this.pendingLabels = null;
      this.inlineReturnTarget = null;
      this.undefIds = new Set();

      const entry = this.fn.createBlock("entry");
      this.sealBlock(entry);
      this.curBlock = entry;

      let pSlot = 0;
      if (this.usesThis) {
        this.thisValId = this.fn.emit(entry, "Param", [], { index: pSlot++, isThis: true }).id;
      }
      const dynDefaults = [];
      for (let i = 0; i < this.origParamNames.length; i++) {
        const pName = this.origParamNames[i];
        const key = this.declareVar(pName, true);
        if (this.optUndefOnlyParams.has(pName)) {
          const pid = this.fn.emit(entry, "Param", [], {
            index: pSlot++, argPos: i, isArgPresentFlag: true, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED,
          }).id;
          this.writeVariable(key, entry, pid);
          continue;
        }
        const isCmpP = this.cmpCalleeVars.has(pName);
        const defNode = this.paramDefaults[i];
        let defConst = undefined, defCmpCid = 0;
        if (defNode) {
          if (isCmpP && defNode.type === "Identifier" && this.bundleCmpInfo.byName.has(defNode.name)) {
            defCmpCid = this.bundleCmpInfo.byName.get(defNode.name);
            defConst = defCmpCid;
          } else if (defNode.type === "Literal" && (defNode.value === null || typeof defNode.value === "string")) defConst = defNode.value;
          else defConst = evalConst(defNode, this.outerConsts);
        }
        const isDynDef = Boolean(defNode && defConst === undefined);
        const isNullishGuarded = !defNode && this.nullishGuardedAssignParams.has(pName);
        const pid = this.fn.emit(entry, "Param", [], {
          index: pSlot++, argPos: i, isCmpFnParam: isCmpP, defaultCmpCid: defCmpCid,
          hasConstDefault: defNode !== null && !isDynDef, defaultConst: defConst,
          hasDynDefault: isDynDef || isNullishGuarded,
          _nullishDef: isNullishGuarded,
          _nullableOptCand: this.nullableOptParams.has(pName),
          ...(isCmpP ? { initType: CMP_FN_TYPE, initOwn: OwnKind.UNBOXED } : {}),
        }).id;
        this.writeVariable(key, entry, pid);
        if (isNullishGuarded) {
          const npId = this.fn.emit(entry, "Param", [], {
            index: pSlot++, argPos: i, isArgPresentFlag: true, isNullishPresentFlag: true,
            targetParamId: pid, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED,
          }).id;
          this.nullishParamInfo.set(pName, { key, pid, npId });
        }
        if (isDynDef) {
          const presId = this.fn.emit(entry, "Param", [], {
            index: pSlot++, argPos: i, isArgPresentFlag: true, targetParamId: pid, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED,
          }).id;
          dynDefaults.push({ key, pid, presId, defNode });
        }
      }
      this._entryCapScopeMap = new Map();
      for (const capName of this.capturedList) {
        const key = this.declareVar(capName, true);
        this._entryCapScopeMap.set(capName, key);
        const isCmpC = this.cmpCalleeVars.has(capName);
        const pid = this.fn.emit(entry, "Param", [], {
          index: pSlot++, isCapture: true, capName, isCmpFnParam: isCmpC,
          ...(isCmpC ? { initType: CMP_FN_TYPE, initOwn: OwnKind.UNBOXED } : {}),
        }).id;
        this.writeVariable(key, entry, pid);
      }
      for (const vName of this.hoistedVars) {
        if (!this.scopeStack[0].has(vName)) {
          const key = this.declareVar(vName, true);
          const u = this.fn.emit(entry, "ConstUndef", [], { initType: TypeKind.ANY_JS }).id;
          this.undefIds.add(u);
          this.writeVariable(key, entry, u);
        }
      }

      for (const dd of dynDefaults) {
        const preB = this.curBlock;
        const defB = this.fn.createBlock("def_arg");
        const joinB = this.fn.createBlock("def_join");
        this.fn.addEdge(preB, joinB);
        this.fn.addEdge(preB, defB);
        this.fn.emit(preB, "Branch", [dd.presId], { ifTrue: joinB.id, ifFalse: defB.id });
        this.sealBlock(defB);
        this.curBlock = defB;
        const dv = this.lowerExpr(dd.defNode);
        this.writeVariable(dd.key, this.curBlock, dv);
        this.fn.addEdge(this.curBlock, joinB);
        this.fn.emit(this.curBlock, "Jump", [], { target: joinB.id });
        this.sealBlock(joinB);
        this.curBlock = joinB;
      }
      if (this.fnNode.body.type === "BlockStatement") {
        this.lowerStmt(this.fnNode.body);
      } else {
        const rv = this.lowerExpr(this.fnNode.body);
        this.sawValueReturn = true;
        const rArgs = [rv];
        for (const mc of this.mutatedCaptureList) rArgs.push(this.readVariable(this.resolveVar(mc), this.curBlock));
        this.fn.emit(this.curBlock, "Return", rArgs);
      }

      if (this.curBlock && !this.isTerminated(this.curBlock)) {
        if (this.sawValueReturn) {
          this.hasThrowDeopt = true;
          this.fn.emit(this.curBlock, "Deopt", [], { reason: "implicit_undef_edge" });
        } else {
          const u = this.emitConstNum(this.curBlock, 0);
          const rArgs = [u];
          for (const mc of this.mutatedCaptureList) rArgs.push(this.readVariable(this.resolveVar(mc), this.curBlock));
          this.fn.emit(this.curBlock, "Return", rArgs, { implicitUndef: true });
        }
      }
      this.fn.hasDeopt = this.hasThrowDeopt;
      for (const b of this.fn.blocks) {
        if (!b.sealed) this.sealBlock(b);
      }
      return this.fn;
    } catch (err) {
      this.fn.fallbackOnly = true;
      this.fn.fallbackReason = err.message;
      return this.fn;
    }
  }

  isTerminated(b) {
    if (!b || b.instrs.length === 0) return false;
    const last = b.instrs[b.instrs.length - 1];
    return last.op === "Jump" || last.op === "Branch" || last.op === "Return" || last.op === "Deopt";
  }

  consumePendingLabels() {
    const lbs = this.pendingLabels;
    this.pendingLabels = null;
    return lbs;
  }
  currentBreakTarget(labelName = null) {
    for (let i = this.ctrlStack.length - 1; i >= 0; i--) {
      const e = this.ctrlStack[i];
      if (labelName) {
        if (e.labels && e.labels.has(labelName) && e.breakBlock) return e.breakBlock;
      } else if (e.unlabeledBreak && e.breakBlock) {
        return e.breakBlock;
      }
    }
    return null;
  }
  currentContinueTarget(labelName = null) {
    for (let i = this.ctrlStack.length - 1; i >= 0; i--) {
      const e = this.ctrlStack[i];
      if (labelName) {
        if (e.labels && e.labels.has(labelName) && e.continueBlock) return e.continueBlock;
      } else if (e.continueBlock) {
        return e.continueBlock;
      }
    }
    return null;
  }

  lowerStmt(stmt) {
    if (!stmt || !this.curBlock || this.isTerminated(this.curBlock)) return;
    if (stmt.type !== "LabeledStatement" && this.pendingLabels &&
        stmt.type !== "SwitchStatement" && stmt.type !== "WhileStatement" &&
        stmt.type !== "DoWhileStatement" && stmt.type !== "ForStatement" && stmt.type !== "ForOfStatement") {
      this.pendingLabels = null;
    }
    switch (stmt.type) {
      case "EmptyStatement":
        return;
      case "LabeledStatement": {
        const lbs = this.pendingLabels || new Set();
        this.pendingLabels = null;
        let cur = stmt;
        while (cur.type === "LabeledStatement") {
          lbs.add(cur.label.name);
          cur = cur.body;
        }
        if (cur.type === "WhileStatement" || cur.type === "DoWhileStatement" ||
            cur.type === "ForStatement" || cur.type === "ForOfStatement" || cur.type === "SwitchStatement") {
          this.pendingLabels = lbs;
          this.lowerStmt(cur);
          return;
        }
        const exitB = this.fn.createBlock("lbl_exit");
        exitB.loopDepth = this.curBlock.loopDepth;
        this.ctrlStack.push({ breakBlock: exitB, continueBlock: null, unlabeledBreak: false, labels: lbs });
        this.lowerStmt(cur);
        this.ctrlStack.pop();
        if (this.curBlock && !this.isTerminated(this.curBlock)) {
          this.fn.addEdge(this.curBlock, exitB);
          this.fn.emit(this.curBlock, "Jump", [], { target: exitB.id });
        }
        this.sealBlock(exitB);
        this.curBlock = exitB.preds.length > 0 ? exitB : null;
        return;
      }
      case "BlockStatement":
        this.pushScope();
        for (const s of stmt.body) if (s.type === "VariableDeclaration" && s.kind !== "var") for (const d of s.declarations) for (const bi of (d.id.type === "Identifier" ? [d.id] : d.id.type === "ObjectPattern" ? d.id.properties.map((p) => p.value) : d.id.elements.filter(Boolean))) this.scopeStack[this.scopeStack.length - 1].set(bi.name, "__TDZ__");
        for (const s of stmt.body) {
          this.lowerStmt(s);
          if (!this.curBlock || this.isTerminated(this.curBlock)) break;
        }
        this.popScope();
        return;
      case "VariableDeclaration":
        for (const d of stmt.declarations) {
          const atRoot = stmt.kind === "var" && !this.inlineReturnTarget;
          if (!atRoot) for (const bi of (d.id.type === "Identifier" ? [d.id] : d.id.type === "ObjectPattern" ? d.id.properties.map((p) => p.value) : d.id.elements.filter(Boolean))) if (!this.scopeStack[this.scopeStack.length - 1].has(bi.name)) this.scopeStack[this.scopeStack.length - 1].set(bi.name, "__TDZ__");
          const declKey = (nm) => (atRoot ? this.resolveVar(nm) || this.declareVar(nm, true) : this.declareVar(nm, false));
          if (d.id.type === "ObjectPattern") {
            const rhs = this.lowerExpr(d.init);
            for (const prop of d.id.properties) {
              const pName = prop.key.type === "Identifier" ? prop.key.name : String(prop.key.value);
              const pv = pName === "length"
                ? this.fn.emit(this.curBlock, "GetLen", [rhs], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED }).id
                : this.fn.emit(this.curBlock, "GetProp", [rhs], { prop: pName }).id;
              this.writeVariable(declKey(prop.value.name), this.curBlock, pv);
            }
          } else if (d.id.type === "ArrayPattern") {
            const rhs = this.lowerExpr(d.init);
            this.fn.emit(this.curBlock, "AssertStdIter", [rhs], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED });
            for (let ix = 0; ix < d.id.elements.length; ix++) {
              const el = d.id.elements[ix];
              if (!el) continue;
              const ev = this.fn.emit(this.curBlock, "GetElem", [rhs, this.emitConstNum(this.curBlock, ix)]).id;
              this.writeVariable(declKey(el.name), this.curBlock, ev);
            }
          } else {
            if (d.init) {
              const v = this.lowerExpr(d.init);
              this.writeVariable(declKey(d.id.name), this.curBlock, v);
            } else {
              const key = declKey(d.id.name);
              if (!atRoot) {
                const u = this.fn.emit(this.curBlock, "ConstUndef", [], { initType: TypeKind.ANY_JS }).id;
                this.undefIds.add(u);
                this.writeVariable(key, this.curBlock, u);
              }
            }
          }
        }
        return;
      case "ExpressionStatement":
        if (stmt.expression.type === "Literal" && typeof stmt.expression.value === "string") return;
        if (stmt.expression.type === "ChainExpression") {
          const doneB = this.fn.createBlock("chain_stmt_done");
          doneB.loopDepth = this.curBlock.loopDepth;
          this.lowerChainStepsToTarget(stmt.expression, doneB);
          if (this.curBlock && !this.isTerminated(this.curBlock)) {
            this.fn.addEdge(this.curBlock, doneB);
            this.fn.emit(this.curBlock, "Jump", [], { target: doneB.id });
          }
          this.sealBlock(doneB);
          this.curBlock = doneB.preds.length > 0 ? doneB : null;
          return;
        }
        this.lowerExpr(stmt.expression);
        return;
      case "ReturnStatement": {
        if (this.inlineReturnTarget) {
          const rv = stmt.argument
            ? this.lowerExpr(stmt.argument)
            : this.emitConstNum(this.curBlock, 0);
          if (!stmt.argument) this.inlineReturnTarget.sawBareReturn = true;
          else this.inlineReturnTarget.sawValReturn = true;
          this.writeVariable(this.inlineReturnTarget.retVarKey, this.curBlock, rv);
          this.fn.addEdge(this.curBlock, this.inlineReturnTarget.exitBlock);
          this.fn.emit(this.curBlock, "Jump", [], { target: this.inlineReturnTarget.exitBlock.id });
          return;
        }
        if (!stmt.argument) {
          const z = this.emitConstNum(this.curBlock, 0);
          const rArgs = [z];
          for (const mc of this.mutatedCaptureList) rArgs.push(this.readVariable(this.resolveVar(mc), this.curBlock));
          this.fn.emit(this.curBlock, "Return", rArgs, { implicitUndef: true });
        } else {
          const v = this.lowerExpr(stmt.argument);
          this.sawValueReturn = true;
          const rArgs = [v];
          for (const mc of this.mutatedCaptureList) rArgs.push(this.readVariable(this.resolveVar(mc), this.curBlock));
          this.fn.emit(this.curBlock, "Return", rArgs);
        }
        return;
      }
      case "ThrowStatement": {
        this.fn.hasDeopt = true;
        this.fn.emit(this.curBlock, "Deopt", [], { reason: "throw" });
        return;
      }
      case "IfStatement": {
        const cond = this.lowerTestBool(stmt.test);
        const preB = this.curBlock;
        const thenB = this.fn.createBlock("if_then");
        const elseB = this.fn.createBlock("if_else");
        const mergeB = this.fn.createBlock("if_merge");
        thenB.loopDepth = preB.loopDepth;
        elseB.loopDepth = preB.loopDepth;
        mergeB.loopDepth = preB.loopDepth;

        this.fn.addEdge(preB, thenB);
        this.fn.addEdge(preB, elseB);
        this.fn.emit(preB, "Branch", [cond], { ifTrue: thenB.id, ifFalse: elseB.id });
        this.sealBlock(thenB);
        this.sealBlock(elseB);

        const vg = this.classifyVoid0Test(stmt.test);
        let reachableMerge = false;
        this.curBlock = thenB;
        if (vg === "then") this.undefGuardDepth++;
        this.lowerStmt(stmt.consequent);
        if (vg === "then") this.undefGuardDepth--;
        if (this.curBlock && !this.isTerminated(this.curBlock)) {
          this.fn.addEdge(this.curBlock, mergeB);
          this.fn.emit(this.curBlock, "Jump", [], { target: mergeB.id });
          reachableMerge = true;
        }

        this.curBlock = elseB;
        if (vg === "else") this.undefGuardDepth++;
        if (stmt.alternate) this.lowerStmt(stmt.alternate);
        if (vg === "else") this.undefGuardDepth--;
        if (this.curBlock && !this.isTerminated(this.curBlock)) {
          this.fn.addEdge(this.curBlock, mergeB);
          this.fn.emit(this.curBlock, "Jump", [], { target: mergeB.id });
          reachableMerge = true;
        }

        this.sealBlock(mergeB);
        this.curBlock = reachableMerge ? mergeB : null;
        return;
      }
      case "SwitchStatement": {
        const disc = this.lowerExpr(stmt.discriminant);
        const baseDepth = this.curBlock.loopDepth;
        const exitB = this.fn.createBlock("sw_exit");
        exitB.loopDepth = baseDepth;

        if (stmt.cases.length === 0) {
          this.fn.addEdge(this.curBlock, exitB);
          this.fn.emit(this.curBlock, "Jump", [], { target: exitB.id });
          this.sealBlock(exitB);
          this.curBlock = exitB;
          return;
        }

        this.pushScope();
        const bodyBlocks = stmt.cases.map((_, idx) => {
          const b = this.fn.createBlock(`sw_case_${idx}`);
          b.loopDepth = baseDepth;
          return b;
        });
        let defaultIdx = -1;
        for (let i = 0; i < stmt.cases.length; i++) {
          if (stmt.cases[i].test === null) {
            if (defaultIdx !== -1) throw new Error("multiple default in switch");
            defaultIdx = i;
          }
        }

        // Dispatch chain evaluating non-default case tests in source order (ECMA-262 14.12)
        for (let i = 0; i < stmt.cases.length; i++) {
          const sc = stmt.cases[i];
          if (sc.test === null) continue;
          const tv = this.lowerExpr(sc.test);
          const eq = this.fn.emit(this.curBlock, "CmpOp", [disc, tv], {
            op: "===",
            initType: TypeKind.BOOL,
            initOwn: OwnKind.UNBOXED,
          }).id;
          const nextTestB = this.fn.createBlock(`sw_test_next_${i}`);
          nextTestB.loopDepth = baseDepth;
          this.fn.addEdge(this.curBlock, bodyBlocks[i]);
          this.fn.addEdge(this.curBlock, nextTestB);
          this.fn.emit(this.curBlock, "Branch", [eq], { ifTrue: bodyBlocks[i].id, ifFalse: nextTestB.id });
          this.sealBlock(nextTestB);
          this.curBlock = nextTestB;
        }
        // If no case matched, jump to default body or exitB
        const fallTarget = defaultIdx >= 0 ? bodyBlocks[defaultIdx] : exitB;
        this.fn.addEdge(this.curBlock, fallTarget);
        this.fn.emit(this.curBlock, "Jump", [], { target: fallTarget.id });

        this.ctrlStack.push({ breakBlock: exitB, continueBlock: null, unlabeledBreak: true, labels: this.consumePendingLabels() });
        for (let i = 0; i < stmt.cases.length; i++) {
          const cb = bodyBlocks[i];
          // Seal cb once any fallthrough from i-1 has been wired!
          this.sealBlock(cb);
          if (cb.preds.length === 0) continue;
          this.curBlock = cb;
          for (const s of stmt.cases[i].consequent) {
            this.lowerStmt(s);
            if (!this.curBlock || this.isTerminated(this.curBlock)) break;
          }
          if (this.curBlock && !this.isTerminated(this.curBlock)) {
            const nxt = i + 1 < stmt.cases.length ? bodyBlocks[i + 1] : exitB;
            this.fn.addEdge(this.curBlock, nxt);
            this.fn.emit(this.curBlock, "Jump", [], { target: nxt.id });
          }
        }
        this.ctrlStack.pop();
        this.popScope();

        this.sealBlock(exitB);
        this.curBlock = exitB.preds.length > 0 ? exitB : null;
        return;
      }
      case "WhileStatement": {
        const loopLabels = this.consumePendingLabels();
        const preB = this.curBlock;
        const hdrB = this.fn.createBlock("while_hdr");
        const bodyB = this.fn.createBlock("while_body");
        const exitB = this.fn.createBlock("while_exit");
        const d = preB.loopDepth + 1;
        hdrB.loopDepth = d;
        hdrB.isLoopHeader = true;
        bodyB.loopDepth = d;
        exitB.loopDepth = preB.loopDepth;

        this.fn.addEdge(preB, hdrB);
        this.fn.emit(preB, "Jump", [], { target: hdrB.id });

        this.curBlock = hdrB;
        const cond = this.lowerTestBool(stmt.test);
        const hdrEnd = this.curBlock;
        this.fn.addEdge(hdrEnd, bodyB);
        this.fn.addEdge(hdrEnd, exitB);
        this.fn.emit(hdrEnd, "Branch", [cond], { ifTrue: bodyB.id, ifFalse: exitB.id });
        this.sealBlock(bodyB);

        this.ctrlStack.push({ breakBlock: exitB, continueBlock: hdrB, unlabeledBreak: true, labels: loopLabels });
        this.curBlock = bodyB;
        this.lowerStmt(stmt.body);
        this.ctrlStack.pop();

        if (this.curBlock && !this.isTerminated(this.curBlock)) {
          this.fn.addEdge(this.curBlock, hdrB);
          this.fn.emit(this.curBlock, "Jump", [], { target: hdrB.id });
        }
        this.sealBlock(hdrB);
        this.sealBlock(exitB);
        this.curBlock = exitB.preds.length > 0 ? exitB : null;
        return;
      }
      case "DoWhileStatement": {
        const loopLabels = this.consumePendingLabels();
        const preB = this.curBlock;
        const bodyHdrB = this.fn.createBlock("do_hdr");
        const condB = this.fn.createBlock("do_cond");
        const exitB = this.fn.createBlock("do_exit");
        const d = preB.loopDepth + 1;
        bodyHdrB.loopDepth = d;
        bodyHdrB.isLoopHeader = true;
        condB.loopDepth = d;
        exitB.loopDepth = preB.loopDepth;

        this.fn.addEdge(preB, bodyHdrB);
        this.fn.emit(preB, "Jump", [], { target: bodyHdrB.id });

        this.ctrlStack.push({ breakBlock: exitB, continueBlock: condB, unlabeledBreak: true, labels: loopLabels });
        this.curBlock = bodyHdrB;
        this.lowerStmt(stmt.body);
        this.ctrlStack.pop();

        if (this.curBlock && !this.isTerminated(this.curBlock)) {
          this.fn.addEdge(this.curBlock, condB);
          this.fn.emit(this.curBlock, "Jump", [], { target: condB.id });
        }
        this.sealBlock(condB);

        if (condB.preds.length > 0) {
          this.curBlock = condB;
          const cond = this.lowerTestBool(stmt.test);
          const cEnd = this.curBlock;
          this.fn.addEdge(cEnd, bodyHdrB);
          this.fn.addEdge(cEnd, exitB);
          this.fn.emit(cEnd, "Branch", [cond], { ifTrue: bodyHdrB.id, ifFalse: exitB.id });
        }
        this.sealBlock(bodyHdrB);
        this.sealBlock(exitB);
        this.curBlock = exitB.preds.length > 0 ? exitB : null;
        return;
      }
      case "ForStatement": {
        const loopLabels = this.consumePendingLabels();
        this.pushScope();
        if (stmt.init) {
          if (stmt.init.type === "VariableDeclaration") this.lowerStmt(stmt.init);
          else this.lowerExpr(stmt.init);
        }
        const preB = this.curBlock;
        const hdrB = this.fn.createBlock("for_hdr");
        const bodyB = this.fn.createBlock("for_body");
        const stepB = this.fn.createBlock("for_step");
        const exitB = this.fn.createBlock("for_exit");
        const d = preB.loopDepth + 1;
        hdrB.loopDepth = d;
        hdrB.isLoopHeader = true;
        bodyB.loopDepth = d;
        stepB.loopDepth = d;
        exitB.loopDepth = preB.loopDepth;

        this.fn.addEdge(preB, hdrB);
        this.fn.emit(preB, "Jump", [], { target: hdrB.id });

        this.curBlock = hdrB;
        if (stmt.test) {
          const cond = this.lowerTestBool(stmt.test);
          const hEnd = this.curBlock;
          this.fn.addEdge(hEnd, bodyB);
          this.fn.addEdge(hEnd, exitB);
          this.fn.emit(hEnd, "Branch", [cond], { ifTrue: bodyB.id, ifFalse: exitB.id });
        } else {
          this.fn.addEdge(hdrB, bodyB);
          this.fn.emit(hdrB, "Jump", [], { target: bodyB.id });
        }
        this.sealBlock(bodyB);

        this.ctrlStack.push({ breakBlock: exitB, continueBlock: stepB, unlabeledBreak: true, labels: loopLabels });
        this.curBlock = bodyB;
        this.lowerStmt(stmt.body);
        this.ctrlStack.pop();

        if (this.curBlock && !this.isTerminated(this.curBlock)) {
          this.fn.addEdge(this.curBlock, stepB);
          this.fn.emit(this.curBlock, "Jump", [], { target: stepB.id });
        }
        this.sealBlock(stepB);

        if (stepB.preds.length > 0) {
          this.curBlock = stepB;
          if (stmt.update) this.lowerExpr(stmt.update);
          if (this.curBlock && !this.isTerminated(this.curBlock)) {
            this.fn.addEdge(this.curBlock, hdrB);
            this.fn.emit(this.curBlock, "Jump", [], { target: hdrB.id });
          }
        }
        this.sealBlock(hdrB);
        this.sealBlock(exitB);
        this.popScope();
        this.curBlock = exitB.preds.length > 0 ? exitB : null;
        return;
      }
      case "ForOfStatement": {
        const loopLabels = this.consumePendingLabels();
        if (stmt._unrollLitForOf) {
          this.fn.emit(this.curBlock, "AssertStdIter", [], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED });
          const vals = stmt.right.elements.map((el) => this.lowerExpr(el));
          this.pushScope();
          let iterKey;
          if (stmt.left.type === "VariableDeclaration") {
            const d0 = stmt.left.declarations[0];
            const atRoot = stmt.left.kind === "var" && !this.inlineReturnTarget;
            iterKey = atRoot ? this.resolveVar(d0.id.name) || this.declareVar(d0.id.name, true) : this.declareVar(d0.id.name, false);
          } else iterKey = this.resolveVar(stmt.left.name);
          const exitB = this.fn.createBlock("forof_lit_exit");
          exitB.loopDepth = this.curBlock.loopDepth;
          for (let ui = 0; ui < vals.length; ui++) {
            if (!this.curBlock || this.isTerminated(this.curBlock)) break;
            const stepB = ui + 1 < vals.length ? this.fn.createBlock(`forof_lit_${ui + 1}`) : exitB;
            stepB.loopDepth = this.curBlock.loopDepth;
            this.writeVariable(iterKey, this.curBlock, vals[ui]);
            this.ctrlStack.push({ breakBlock: exitB, continueBlock: stepB, unlabeledBreak: true, labels: loopLabels });
            this.lowerStmt(stmt.body);
            this.ctrlStack.pop();
            if (this.curBlock && !this.isTerminated(this.curBlock)) {
              this.fn.addEdge(this.curBlock, stepB);
              this.fn.emit(this.curBlock, "Jump", [], { target: stepB.id });
            }
            if (stepB !== exitB) {
              this.sealBlock(stepB);
              this.curBlock = stepB.preds.length > 0 ? stepB : null;
            }
          }
          this.sealBlock(exitB);
          this.popScope();
          this.curBlock = exitB.preds.length > 0 ? exitB : null;
          return;
        }
        const seqId = this.lowerExpr(stmt.right);
        this.fn.emit(this.curBlock, "AssertStdIter", [seqId], {
          initType: TypeKind.INT32,
          initOwn: OwnKind.UNBOXED,
        });
        this.pushScope();
        const idxKey = this.declareVar("__forof_i", false);
        this.writeVariable(idxKey, this.curBlock, this.emitConstNum(this.curBlock, 0));

        let iterVarKey;
        if (stmt.left.type === "VariableDeclaration") {
          const decl = stmt.left.declarations[0];
          const atRoot = stmt.left.kind === "var" && !this.inlineReturnTarget;
          iterVarKey = atRoot
            ? this.resolveVar(decl.id.name) || this.declareVar(decl.id.name, true)
            : this.declareVar(decl.id.name, false);
        } else {
          iterVarKey = this.resolveVar(stmt.left.name);
          if (!iterVarKey) throw new Error("unresolved for-of target");
        }

        const preB = this.curBlock;
        const hdrB = this.fn.createBlock("forof_hdr");
        const bodyB = this.fn.createBlock("forof_body");
        const stepB = this.fn.createBlock("forof_step");
        const exitB = this.fn.createBlock("forof_exit");
        const d = preB.loopDepth + 1;
        hdrB.loopDepth = d;
        hdrB.isLoopHeader = true;
        bodyB.loopDepth = d;
        stepB.loopDepth = d;
        exitB.loopDepth = preB.loopDepth;

        this.fn.addEdge(preB, hdrB);
        this.fn.emit(preB, "Jump", [], { target: hdrB.id });

        this.curBlock = hdrB;
        const curIdx = this.readVariable(idxKey, hdrB);
        const curLen = this.fn.emit(hdrB, "GetLen", [seqId], {
          initType: TypeKind.INT32,
          initOwn: OwnKind.UNBOXED,
        }).id;
        const cond = this.fn.emit(hdrB, "CmpOp", [curIdx, curLen], {
          op: "<",
          initType: TypeKind.BOOL,
          initOwn: OwnKind.UNBOXED,
        }).id;
        this.fn.addEdge(hdrB, bodyB);
        this.fn.addEdge(hdrB, exitB);
        this.fn.emit(hdrB, "Branch", [cond], { ifTrue: bodyB.id, ifFalse: exitB.id });
        this.sealBlock(bodyB);

        this.curBlock = bodyB;
        const elemVal = this.fn.emit(bodyB, "GetElem", [seqId, curIdx]).id;
        this.writeVariable(iterVarKey, bodyB, elemVal);

        this.ctrlStack.push({ breakBlock: exitB, continueBlock: stepB, unlabeledBreak: true, labels: loopLabels });
        this.lowerStmt(stmt.body);
        this.ctrlStack.pop();

        if (this.curBlock && !this.isTerminated(this.curBlock)) {
          this.fn.addEdge(this.curBlock, stepB);
          this.fn.emit(this.curBlock, "Jump", [], { target: stepB.id });
        }
        this.sealBlock(stepB);

        if (stepB.preds.length > 0) {
          this.curBlock = stepB;
          const one = this.emitConstNum(stepB, 1);
          const nxtIdx = this.fn.emit(stepB, "BinOp", [this.readVariable(idxKey, stepB), one], { op: "+" }).id;
          this.writeVariable(idxKey, stepB, nxtIdx);
          this.fn.addEdge(stepB, hdrB);
          this.fn.emit(stepB, "Jump", [], { target: hdrB.id });
        }
        this.sealBlock(hdrB);
        this.sealBlock(exitB);
        this.popScope();
        this.curBlock = exitB.preds.length > 0 ? exitB : null;
        return;
      }
      case "BreakStatement": {
        const brkB = this.currentBreakTarget(stmt.label ? stmt.label.name : null);
        if (!brkB) throw new Error("break outside target");
        this.fn.addEdge(this.curBlock, brkB);
        this.fn.emit(this.curBlock, "Jump", [], { target: brkB.id });
        return;
      }
      case "ContinueStatement": {
        const contB = this.currentContinueTarget(stmt.label ? stmt.label.name : null);
        if (!contB) throw new Error("continue outside loop");
        this.fn.addEdge(this.curBlock, contB);
        this.fn.emit(this.curBlock, "Jump", [], { target: contB.id });
        return;
      }
      default:
        throw new Error(`unsupported stmt ${stmt.type}`);
    }
  }

  lowerInlineHofCall(ex) {
    if (ex.callee.object.type === "ThisExpression") {
      throw new Error("this.hof custom collection receiver");
    }
    const method = ex.callee.property.name;
    const seqId = this.lowerExpr(ex.callee.object);
    this.fn.emit(this.curBlock, "AssertStdIter", [seqId], {
      initType: TypeKind.INT32,
      initOwn: OwnKind.UNBOXED,
    });
    const cb = ex.arguments[0];
    const initVal = method === "reduce" ? this.lowerExpr(ex.arguments[1]) : null;

    this.pushScope();
    const idxKey = this.declareVar("__hof_i", false);
    this.writeVariable(idxKey, this.curBlock, this.emitConstNum(this.curBlock, 0));

    // Snapshot length once before loop per ECMA-262 Array.prototype.{forEach,reduce,every,some}
    const snapLen = this.fn.emit(this.curBlock, "GetLen", [seqId], {
      initType: TypeKind.INT32,
      initOwn: OwnKind.UNBOXED,
    }).id;

    const resKey = this.declareVar("__hof_res", false);
    if (method === "reduce") {
      this.writeVariable(resKey, this.curBlock, initVal);
    } else if (method === "every") {
      this.writeVariable(
        resKey,
        this.curBlock,
        this.fn.emit(this.curBlock, "ConstBool", [], {
          value: true,
          initType: TypeKind.BOOL,
          initOwn: OwnKind.UNBOXED,
        }).id
      );
    } else if (method === "some") {
      this.writeVariable(
        resKey,
        this.curBlock,
        this.fn.emit(this.curBlock, "ConstBool", [], {
          value: false,
          initType: TypeKind.BOOL,
          initOwn: OwnKind.UNBOXED,
        }).id
      );
    } else {
      this.writeVariable(resKey, this.curBlock, this.emitConstNum(this.curBlock, 0));
    }

    const preB = this.curBlock;
    const hdrB = this.fn.createBlock(`hof_${method}_hdr`);
    const bodyB = this.fn.createBlock(`hof_${method}_body`);
    const cbExitB = this.fn.createBlock(`hof_${method}_cbexit`);
    const stepB = this.fn.createBlock(`hof_${method}_step`);
    const exitB = this.fn.createBlock(`hof_${method}_exit`);
    const d = preB.loopDepth + 1;
    hdrB.loopDepth = d;
    hdrB.isLoopHeader = true;
    bodyB.loopDepth = d;
    cbExitB.loopDepth = d;
    stepB.loopDepth = d;
    exitB.loopDepth = preB.loopDepth;

    this.fn.addEdge(preB, hdrB);
    this.fn.emit(preB, "Jump", [], { target: hdrB.id });

    this.curBlock = hdrB;
    const curIdx = this.readVariable(idxKey, hdrB);
    const cond = this.fn.emit(hdrB, "CmpOp", [curIdx, snapLen], {
      op: "<",
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    this.fn.addEdge(hdrB, bodyB);
    this.fn.addEdge(hdrB, exitB);
    this.fn.emit(hdrB, "Branch", [cond], { ifTrue: bodyB.id, ifFalse: exitB.id });
    this.sealBlock(bodyB);

    this.curBlock = bodyB;
    const elemVal = this.fn.emit(bodyB, "GetElem", [seqId, curIdx]).id;

    // Bind callback parameters inside child lexical scope
    this.pushScope();
    if (method === "reduce") {
      const pAcc = this.declareVar(cb.params[0].name, false);
      this.writeVariable(pAcc, bodyB, this.readVariable(resKey, bodyB));
      if (cb.params.length >= 2) {
        const pCur = this.declareVar(cb.params[1].name, false);
        this.writeVariable(pCur, bodyB, elemVal);
      }
      if (cb.params.length >= 3) {
        const pIx = this.declareVar(cb.params[2].name, false);
        this.writeVariable(pIx, bodyB, curIdx);
      }
    } else {
      const pEl = this.declareVar(cb.params[0].name, false);
      this.writeVariable(pEl, bodyB, elemVal);
      if (cb.params.length >= 2) {
        const pIx = this.declareVar(cb.params[1].name, false);
        this.writeVariable(pIx, bodyB, curIdx);
      }
      if (cb.params.length >= 3) {
        const pArr = this.declareVar(cb.params[2].name, false);
        this.writeVariable(pArr, bodyB, seqId);
      }
    }

    const cbRetKey = this.declareVar("__hof_cbret", false);
    if (cb.body.type !== "BlockStatement") {
      const v = this.lowerExpr(cb.body);
      this.writeVariable(cbRetKey, this.curBlock, v);
      this.fn.addEdge(this.curBlock, cbExitB);
      this.fn.emit(this.curBlock, "Jump", [], { target: cbExitB.id });
    } else {
      const prevRetTgt = this.inlineReturnTarget;
      const prevCtrl = this.ctrlStack;
      const prevPending = this.pendingLabels;
      const tgt = { exitBlock: cbExitB, retVarKey: cbRetKey, sawBareReturn: false, sawValReturn: false };
      this.inlineReturnTarget = tgt;
      this.ctrlStack = [];
      this.pendingLabels = null;
      for (const s of cb.body.body) {
        this.lowerStmt(s);
        if (!this.curBlock || this.isTerminated(this.curBlock)) break;
      }
      this.ctrlStack = prevCtrl;
      this.pendingLabels = prevPending;
      this.inlineReturnTarget = prevRetTgt;
      if (this.curBlock && !this.isTerminated(this.curBlock)) {
        if (method === "reduce") throw new Error("reduce callback missing return");
        this.writeVariable(cbRetKey, this.curBlock, this.emitConstNum(this.curBlock, 0));
        this.fn.addEdge(this.curBlock, cbExitB);
        this.fn.emit(this.curBlock, "Jump", [], { target: cbExitB.id });
      }
      if (method === "reduce" && tgt.sawBareReturn) {
        throw new Error("reduce callback bare return");
      }
    }
    this.popScope();
    this.sealBlock(cbExitB);

    if (cbExitB.preds.length === 0) throw new Error("unreachable HOF callback exit");
    this.curBlock = cbExitB;
    const cbVal = this.readVariable(cbRetKey, cbExitB);

    if (method === "reduce") {
      this.writeVariable(resKey, cbExitB, cbVal);
      this.fn.addEdge(cbExitB, stepB);
      this.fn.emit(cbExitB, "Jump", [], { target: stepB.id });
    } else if (method === "forEach") {
      this.fn.addEdge(cbExitB, stepB);
      this.fn.emit(cbExitB, "Jump", [], { target: stepB.id });
    } else if (method === "every") {
      const shortB = this.fn.createBlock("hof_every_false");
      shortB.loopDepth = d;
      this.fn.addEdge(cbExitB, stepB);
      this.fn.addEdge(cbExitB, shortB);
      this.fn.emit(cbExitB, "Branch", [cbVal], { ifTrue: stepB.id, ifFalse: shortB.id });
      this.sealBlock(shortB);
      this.writeVariable(
        resKey,
        shortB,
        this.fn.emit(shortB, "ConstBool", [], {
          value: false,
          initType: TypeKind.BOOL,
          initOwn: OwnKind.UNBOXED,
        }).id
      );
      this.fn.addEdge(shortB, exitB);
      this.fn.emit(shortB, "Jump", [], { target: exitB.id });
    } else if (method === "some") {
      const shortB = this.fn.createBlock("hof_some_true");
      shortB.loopDepth = d;
      this.fn.addEdge(cbExitB, shortB);
      this.fn.addEdge(cbExitB, stepB);
      this.fn.emit(cbExitB, "Branch", [cbVal], { ifTrue: shortB.id, ifFalse: stepB.id });
      this.sealBlock(shortB);
      this.writeVariable(
        resKey,
        shortB,
        this.fn.emit(shortB, "ConstBool", [], {
          value: true,
          initType: TypeKind.BOOL,
          initOwn: OwnKind.UNBOXED,
        }).id
      );
      this.fn.addEdge(shortB, exitB);
      this.fn.emit(shortB, "Jump", [], { target: exitB.id });
    }

    this.sealBlock(stepB);
    if (stepB.preds.length > 0) {
      this.curBlock = stepB;
      const one = this.emitConstNum(stepB, 1);
      const nxt = this.fn.emit(stepB, "BinOp", [this.readVariable(idxKey, stepB), one], { op: "+" }).id;
      this.writeVariable(idxKey, stepB, nxt);
      this.fn.addEdge(stepB, hdrB);
      this.fn.emit(stepB, "Jump", [], { target: hdrB.id });
    }

    this.sealBlock(hdrB);
    this.sealBlock(exitB);
    this.curBlock = exitB;
    const finalRes = this.readVariable(resKey, exitB);
    this.popScope();
    return finalRes;
  }

  lowerExpr(ex) {
    switch (ex.type) {
      case "ThisExpression":
        return this.thisValId;
      case "Literal":
        if (typeof ex.value === "number") return this.emitConstNum(this.curBlock, ex.value);
        if (typeof ex.value === "boolean") {
          return this.fn.emit(this.curBlock, "ConstBool", [], {
            value: ex.value,
            initType: TypeKind.BOOL,
            initOwn: OwnKind.UNBOXED,
          }).id;
        }
        if (ex.value === null) {
          return this.fn.emit(this.curBlock, "ConstNull", [], {
            initType: NULL_TYPE,
            initOwn: OwnKind.BORROWED,
          }).id;
        }
        if (typeof ex.value === "string") return this.emitConstStr(this.curBlock, ex.value);
        throw new Error("unsupported literal");
      case "Identifier": {
        if (ex.name === "NaN") return this.emitConstNum(this.curBlock, NaN);
        if (ex.name === "Infinity") return this.emitConstNum(this.curBlock, Infinity);
        const key = this.resolveVar(ex.name);
        if (key) return this.readVariable(key, this.curBlock);
        if (this.isTbcTarget && ex.name === "undefined") {
          const u = this.fn.emit(this.curBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED, isUndef: true }).id;
          this.undefIds.add(u);
          return u;
        }
        if (this.usedScriptGlobals.has(ex.name) || this.isAnyScriptGlobal(ex.name)) {
          return this.emitGetPropWithHints(this.getScriptGlobalBaseVid(ex.name), ex.name, { mustExist: true });
        }
        if (this.bundleCmpInfo.byName.has(ex.name)) {
          this.bundleCmpInfo.used = true;
          return this.fn.emit(this.curBlock, "ConstCmpFn", [], {
            cid: this.bundleCmpInfo.byName.get(ex.name), initType: CMP_FN_TYPE, initOwn: OwnKind.UNBOXED,
          }).id;
        }
        if (this.outerConsts.has(ex.name)) {
          const cv = this.outerConsts.get(ex.name);
          if (typeof cv === "string") return this.emitConstStr(this.curBlock, cv);
          if (typeof cv === "boolean") {
            return this.fn.emit(this.curBlock, "ConstBool", [], {
              value: cv,
              initType: TypeKind.BOOL,
              initOwn: OwnKind.UNBOXED,
            }).id;
          }
          return this.emitConstNum(this.curBlock, cv);
        }
        throw new Error(`unresolved id ${ex.name}`);
      }
      case "SequenceExpression": {
        let last = null;
        for (const sub of ex.expressions) last = this.lowerExpr(sub);
        return last;
      }
      case "UnaryExpression": {
        if (ex.operator === "void") {
          this.lowerExpr(ex.argument);
          const u = this.isTbcTarget
            ? this.fn.emit(this.curBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED, isUndef: true }).id
            : this.fn.emit(this.curBlock, "ConstUndef", [], { initType: TypeKind.ANY_JS }).id;
          this.undefIds.add(u);
          return u;
        }
        if (ex.operator === "typeof") {
          if (ex.argument.type === "Identifier" && !this.resolveVar(ex.argument.name) && !this.outerConsts.has(ex.argument.name)) {
            throw new Error("typeof undeclared global");
          }
          const arg = this.lowerExpr(ex.argument);
          return this.fn.emit(this.curBlock, "TypeOf", [arg], { initType: STR_TYPE, initOwn: OwnKind.BORROWED }).id;
        }
        const arg = this.lowerExpr(ex.argument);
        if (ex.operator === "+" || ex.operator === "-" || ex.operator === "~" || ex.operator === "!") {
          return this.fn.emit(this.curBlock, "UnaryOp", [arg], { op: ex.operator }).id;
        }
        throw new Error(`unsupported unary ${ex.operator}`);
      }
      case "UpdateExpression": {
        const op = ex.operator === "++" ? "+" : "-";
        const one = this.emitConstNum(this.curBlock, 1);
        if (ex.argument.type === "Identifier") {
          const key = this.resolveVar(ex.argument.name);
          if (!key && (this.usedScriptGlobals.has(ex.argument.name) || this.isAnyScriptGlobal(ex.argument.name))) {
            const gObj = this.getScriptGlobalBaseVid(ex.argument.name);
            const oldVal = this.emitGetPropWithHints(gObj, ex.argument.name, { mustExist: true });
            const newVal = this.fn.emit(this.curBlock, "BinOp", [oldVal, one], { op }).id;
            this.fn.emit(this.curBlock, "SetProp", [gObj, newVal], { prop: ex.argument.name });
            return ex.prefix ? newVal : oldVal;
          }
          if (!key) throw new Error("outer update");
          const oldVal = this.readVariable(key, this.curBlock);
          const newVal = this.fn.emit(this.curBlock, "BinOp", [oldVal, one], { op }).id;
          this.writeVariable(key, this.curBlock, newVal);
          return ex.prefix ? newVal : oldVal;
        }
        if (ex.argument.type === "MemberExpression") {
          const obj = this.lowerExpr(ex.argument.object);
          if (ex.argument.computed) {
            const idx = this.lowerExpr(ex.argument.property);
            const oldVal = this.fn.emit(this.curBlock, "GetElem", [obj, idx]).id;
            const newVal = this.fn.emit(this.curBlock, "BinOp", [oldVal, one], { op }).id;
            this.fn.emit(this.curBlock, "SetElem", [obj, idx, newVal]);
            return ex.prefix ? newVal : oldVal;
          } else if (ex.argument.property.type === "Identifier") {
            const prop = ex.argument.property.name;
            const oldVal = this.emitGetPropWithHints(obj, prop);
            const newVal = this.fn.emit(this.curBlock, "BinOp", [oldVal, one], { op }).id;
            this.fn.emit(this.curBlock, "SetProp", [obj, newVal], { prop });
            return ex.prefix ? newVal : oldVal;
          } else if (ex.argument.property.type === "PrivateIdentifier") {
            const atomProp = this.resolvePrivateFieldAtomProp("#" + ex.argument.property.name);
            const oldVal = this.emitGetPropWithHints(obj, atomProp, { mustExist: true, ownOnly: true });
            const newVal = this.fn.emit(this.curBlock, "BinOp", [oldVal, one], { op }).id;
            this.fn.emit(this.curBlock, "SetProp", [obj, newVal], { prop: atomProp, ownOnly: true });
            return ex.prefix ? newVal : oldVal;
          }
        }
        throw new Error("unsupported update target");
      }
      case "AssignmentExpression": {
        if (ex.left.type === "Identifier") {
          const key = this.resolveVar(ex.left.name);
          if (!key && (this.usedScriptGlobals.has(ex.left.name) || this.isAnyScriptGlobal(ex.left.name))) {
            const gObj = this.getScriptGlobalBaseVid(ex.left.name);
            const cur = ex.operator !== "=" ? this.emitGetPropWithHints(gObj, ex.left.name, { mustExist: true }) : null;
            let rhs = this.lowerExpr(ex.right);
            if (ex.operator !== "=") {
              rhs = this.lowerBinaryOp(ex.operator.slice(0, -1), cur, rhs);
            }
            this.fn.emit(this.curBlock, "SetProp", [gObj, rhs], { prop: ex.left.name });
            return rhs;
          }
          if (!key) throw new Error("outer assign");
          if (ex.operator === "??=" || ex.operator === "||=" || ex.operator === "&&=") {
            const val = this.lowerExpr({ type: "LogicalExpression", operator: ex.operator.slice(0, -1), left: ex.left, right: ex.right });
            this.writeVariable(key, this.curBlock, val);
            return val;
          }
          const cur = ex.operator !== "=" ? this.readVariable(key, this.curBlock) : null;
          let rhs = this.lowerExpr(ex.right);
          if (ex.operator !== "=") rhs = this.lowerBinaryOp(ex.operator.slice(0, -1), cur, rhs);
          this.writeVariable(key, this.curBlock, rhs);
          return rhs;
        }
        if (ex.left.type === "MemberExpression") {
          const obj = this.lowerExpr(ex.left.object);
          if (!ex.left.computed && ex.left.property.type === "Identifier") {
            const prop = ex.left.property.name;
            const cur =
              ex.operator !== "="
                ? this.emitGetPropWithHints(obj, prop)
                : null;
            let rhs = this.lowerExpr(ex.right);
            if (ex.operator !== "=") {
              rhs = this.lowerBinaryOp(ex.operator.slice(0, -1), cur, rhs);
            }
            this.fn.emit(this.curBlock, "SetProp", [obj, rhs], { prop });
            return rhs;
          }
          if (!ex.left.computed && ex.left.property.type === "PrivateIdentifier") {
            const atomProp = this.resolvePrivateFieldAtomProp("#" + ex.left.property.name);
            const cur =
              ex.operator !== "="
                ? this.emitGetPropWithHints(obj, atomProp, { mustExist: true, ownOnly: true })
                : null;
            let rhs = this.lowerExpr(ex.right);
            if (ex.operator !== "=") {
              rhs = this.lowerBinaryOp(ex.operator.slice(0, -1), cur, rhs);
            }
            this.fn.emit(this.curBlock, "SetProp", [obj, rhs], { prop: atomProp, ownOnly: true });
            return rhs;
          }
          if (ex.left.computed) {
            const idx = this.lowerExpr(ex.left.property);
            const cur =
              ex.operator !== "="
                ? this.fn.emit(this.curBlock, "GetElem", [obj, idx]).id
                : null;
            let rhs = this.lowerExpr(ex.right);
            if (ex.operator !== "=") {
              rhs = this.lowerBinaryOp(ex.operator.slice(0, -1), cur, rhs);
            }
            this.fn.emit(this.curBlock, "SetElem", [obj, idx, rhs]);
            return rhs;
          }
        }
        throw new Error("unsupported assignment target");
      }
      case "BinaryExpression": {
        if (this.nullishParamInfo.size > 0 && ["===", "!==", "==", "!="].includes(ex.operator)) {
          const isNullLit = (n) => n.type === "Literal" && n.value === null;
          const lNullish = isVoid0Node(ex.left) || ((ex.operator === "==" || ex.operator === "!=") && isNullLit(ex.left));
          const rNullish = isVoid0Node(ex.right) || ((ex.operator === "==" || ex.operator === "!=") && isNullLit(ex.right));
          if (lNullish || rNullish) {
            const other = lNullish ? ex.right : ex.left;
            if (other.type === "Identifier" && this.nullishParamInfo.has(other.name)) {
              const info = this.nullishParamInfo.get(other.name);
              if (this.resolveVar(other.name) === info.key && this.readVariable(info.key, this.curBlock) === info.pid) {
                const isEq = ex.operator === "===" || ex.operator === "==";
                return isEq
                  ? this.fn.emit(this.curBlock, "UnaryOp", [info.npId], { op: "!", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id
                  : info.npId;
              }
            }
          }
        }
        if (["===", "!==", "==", "!="].includes(ex.operator) && (isVoid0Node(ex.left) || isVoid0Node(ex.right))) {
          const other = isVoid0Node(ex.left) ? ex.right : ex.left;
          const isEq = ex.operator === "===" || ex.operator === "==";
          if (other.type === "Identifier" && this.optUndefOnlyParams.has(other.name)) {
            const pv = this.readVariable(this.resolveVar(other.name), this.curBlock);
            return isEq ? this.fn.emit(this.curBlock, "UnaryOp", [pv], { op: "!", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id : pv;
          }
          if (other.type === "Identifier" && this.cmpCalleeVars.has(other.name)) {
            const pv = this.readVariable(this.resolveVar(other.name), this.curBlock);
            const zc = this.fn.emit(this.curBlock, "ConstCmpFn", [], { cid: 0, initType: CMP_FN_TYPE, initOwn: OwnKind.UNBOXED }).id;
            return this.fn.emit(this.curBlock, "CmpOp", [pv, zc], { op: isEq ? "===" : "!==", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
          }
        }
        if (
          ex.operator === "|" &&
          ex.right.type === "Literal" &&
          ex.right.value === 0 &&
          ex.left.type === "BinaryExpression" &&
          (ex.left.operator === "+" || ex.left.operator === "-" || ex.left.operator === "*")
        ) {
          const l = this.lowerExpr(ex.left.left);
          const r = this.lowerExpr(ex.left.right);
          return this.fn.emit(this.curBlock, "BinOpI32Wrap", [l, r], {
            op: ex.left.operator,
            initType: TypeKind.INT32,
            initOwn: OwnKind.UNBOXED,
          }).id;
        }
        const l = this.lowerExpr(ex.left);
        const r = this.lowerExpr(ex.right);
        return this.lowerBinaryOp(ex.operator, l, r);
      }
      case "LogicalExpression": {
        if (ex.operator === "??") {
          const baseDepth = this.curBlock.loopDepth;
          const rhsB = this.fn.createBlock("coal_rhs");
          const joinB = this.fn.createBlock("coal_join");
          rhsB.loopDepth = baseDepth;
          joinB.loopDepth = baseDepth;
          let lVal;
          if (ex.left.type === "ChainExpression") {
            lVal = this.lowerChainStepsToTarget(ex.left, rhsB);
          } else {
            lVal = this.lowerExpr(ex.left);
          }
          const lBlock = this.curBlock;
          const nullId = this.fn.emit(lBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED }).id;
          const notNull = this.fn.emit(lBlock, "CmpOp", [lVal, nullId], {
            op: this.isTbcTarget ? "!=" : "!==", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED,
          }).id;
          this.fn.addEdge(lBlock, joinB);
          this.fn.addEdge(lBlock, rhsB);
          this.fn.emit(lBlock, "Branch", [notNull], { ifTrue: joinB.id, ifFalse: rhsB.id });
          this.sealBlock(rhsB);
          this.curBlock = rhsB;
          const rVal = this.lowerExpr(ex.right);
          const rhsEnd = this.curBlock;
          if (rhsEnd && !this.isTerminated(rhsEnd)) {
            this.fn.addEdge(rhsEnd, joinB);
            this.fn.emit(rhsEnd, "Jump", [], { target: joinB.id });
          }
          this.sealBlock(joinB);
          this.curBlock = joinB;
          if (!rhsEnd || this.isTerminated(rhsEnd) && !joinB.preds.includes(rhsEnd.id)) return lVal;
          const phi = this.fn.emitPhi(joinB, "coal");
          phi.extra.incomings.set(lBlock.id, lVal);
          phi.extra.incomings.set(rhsEnd.id, rVal);
          phi.args = [lVal, rVal];
          return phi.id;
        }
        if (ex.operator !== "&&" && ex.operator !== "||") throw new Error("unsupported logical op");
        const l = this.lowerExpr(ex.left);
        const preB = this.curBlock;
        const rhsB = this.fn.createBlock("logic_rhs");
        const joinB = this.fn.createBlock("logic_join");
        rhsB.loopDepth = preB.loopDepth;
        joinB.loopDepth = preB.loopDepth;
        if (ex.operator === "&&") {
          this.fn.addEdge(preB, rhsB);
          this.fn.addEdge(preB, joinB);
          this.fn.emit(preB, "Branch", [l], { ifTrue: rhsB.id, ifFalse: joinB.id });
        } else {
          this.fn.addEdge(preB, joinB);
          this.fn.addEdge(preB, rhsB);
          this.fn.emit(preB, "Branch", [l], { ifTrue: joinB.id, ifFalse: rhsB.id });
        }
        this.sealBlock(rhsB);
        this.curBlock = rhsB;
        const r = this.lowerExpr(ex.right);
        const rhsEnd = this.curBlock;
        this.fn.addEdge(rhsEnd, joinB);
        this.fn.emit(rhsEnd, "Jump", [], { target: joinB.id });
        this.sealBlock(joinB);
        this.curBlock = joinB;
        const phi = this.fn.emitPhi(joinB, "logic");
        phi.extra.incomings.set(preB.id, l);
        phi.extra.incomings.set(rhsEnd.id, r);
        phi.args = [l, r];
        return phi.id;
      }
      case "ConditionalExpression": {
        const vg = this.classifyVoid0Test(ex.test);
        const cond = this.lowerTestBool(ex.test);
        const preB = this.curBlock;
        const tB = this.fn.createBlock("tern_t");
        const fB = this.fn.createBlock("tern_f");
        const jB = this.fn.createBlock("tern_join");
        tB.loopDepth = preB.loopDepth; fB.loopDepth = preB.loopDepth; jB.loopDepth = preB.loopDepth;
        this.fn.addEdge(preB, tB); this.fn.addEdge(preB, fB);
        this.fn.emit(preB, "Branch", [cond], { ifTrue: tB.id, ifFalse: fB.id });
        this.sealBlock(tB); this.sealBlock(fB);
        this.curBlock = tB;
        if (vg === "then") this.undefGuardDepth++;
        const tv = this.lowerExpr(ex.consequent);
        if (vg === "then") this.undefGuardDepth--;
        const tEnd = this.curBlock, tLive = Boolean(tEnd && !this.isTerminated(tEnd));
        if (tLive) { this.fn.addEdge(tEnd, jB); this.fn.emit(tEnd, "Jump", [], { target: jB.id }); }
        this.curBlock = fB;
        if (vg === "else") this.undefGuardDepth++;
        const fv = this.lowerExpr(ex.alternate);
        if (vg === "else") this.undefGuardDepth--;
        const fEnd = this.curBlock, fLive = Boolean(fEnd && !this.isTerminated(fEnd));
        if (fLive) { this.fn.addEdge(fEnd, jB); this.fn.emit(fEnd, "Jump", [], { target: jB.id }); }
        this.sealBlock(jB);
        if (!tLive && !fLive) { this.curBlock = null; return tv; }
        this.curBlock = jB;
        if (tLive && !fLive) return tv;
        if (!tLive && fLive) return fv;
        const phi = this.fn.emitPhi(jB, "ternary");
        phi.extra.incomings.set(tEnd.id, tv); phi.extra.incomings.set(fEnd.id, fv);
        phi.args = [tv, fv];
        return phi.id;
      }
      case "ChainExpression": {
        if (ex._chainMode !== "bool") throw new Error("non-bool ChainExpression");
        const baseDepth = this.curBlock.loopDepth;
        const shortB = this.fn.createBlock("chain_false");
        const joinB = this.fn.createBlock("chain_join");
        shortB.loopDepth = baseDepth;
        joinB.loopDepth = baseDepth;
        const cVal = this.lowerChainStepsToTarget(ex, shortB);
        const okEnd = this.curBlock;
        const neg1 = this.fn.emit(okEnd, "UnaryOp", [cVal], { op: "!", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
        const asBoolVal = this.fn.emit(okEnd, "UnaryOp", [neg1], { op: "!", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
        this.fn.addEdge(okEnd, joinB);
        this.fn.emit(okEnd, "Jump", [], { target: joinB.id });
        this.sealBlock(shortB);
        if (shortB.preds.length === 0) {
          this.sealBlock(joinB);
          this.curBlock = joinB;
          return asBoolVal;
        }
        const fVal = this.fn.emit(shortB, "ConstBool", [], { value: false, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
        this.fn.addEdge(shortB, joinB);
        this.fn.emit(shortB, "Jump", [], { target: joinB.id });
        this.sealBlock(joinB);
        this.curBlock = joinB;
        const phi = this.fn.emitPhi(joinB, "chain_b");
        phi.extra.incomings.set(okEnd.id, asBoolVal);
        phi.extra.incomings.set(shortB.id, fVal);
        phi.args = [asBoolVal, fVal];
        return phi.id;
      }
      case "TemplateLiteral": {
        let acc = this.emitConstStr(this.curBlock, ex.quasis[0].value.cooked);
        for (let i = 0; i < ex.expressions.length; i++) {
          const ev = this.lowerExpr(ex.expressions[i]);
          const sv = this.fn.emit(this.curBlock, "ToStr", [ev], {
            initType: STR_TYPE,
            initOwn: OwnKind.BORROWED,
          }).id;
          acc = this.fn.emit(this.curBlock, "BinOp", [acc, sv], { op: "+" }).id;
          const tail = ex.quasis[i + 1].value.cooked;
          if (tail.length > 0) {
            const tv = this.emitConstStr(this.curBlock, tail);
            acc = this.fn.emit(this.curBlock, "BinOp", [acc, tv], { op: "+" }).id;
          }
        }
        return acc;
      }
      case "NewExpression": {
        if (ex.callee.type !== "Identifier" || this.resolveVar(ex.callee.name)) {
          throw new Error("unsupported NewExpression");
        }
        const cName = ex.callee.name;
        if (this.taAliases.has(cName) && ex.arguments.length === 1) {
          const taKind = this.taAliases.get(cName);
          const argId = this.lowerExpr(ex.arguments[0]);
          this.hasThrowDeopt = true;
          return this.fn.emit(this.curBlock, "NewTypedArray", [argId], {
            taKind,
            initType: SEQ_TYPE,
            initOwn: OwnKind.OWNED,
          }).id;
        }
        if (cName === "Array" && (ex.arguments.length === 0 || (this.isTbcTarget && ex.arguments.length === 1))) {
          this.hasThrowDeopt = true;
          if (ex.arguments.length === 0) {
            return this.fn.emit(this.curBlock, "ArrAlloc", [], {
              initType: SEQ_TYPE,
              initOwn: OwnKind.OWNED,
            }).id;
          }
          const lenId = this.lowerExpr(ex.arguments[0]);
          return this.fn.emit(this.curBlock, "ArrAlloc", [lenId], {
            preSized: true,
            initType: SEQ_TYPE,
            initOwn: OwnKind.OWNED,
          }).id;
        }
        const ctInfo = this.bundleOopInfo?.ctors.get(cName);
        if (ctInfo && ex.arguments.length <= ctInfo.params.length) {
          return this.lowerInlineConstructor(cName, ctInfo, ex.arguments);
        }
        throw new Error("unsupported NewExpression");
      }
      case "ArrayExpression": {
        const vals = ex.elements.map((el) => this.lowerExpr(el));
        if (vals.length === 0) {
          this.hasThrowDeopt = true;
          return this.fn.emit(this.curBlock, "ArrAlloc", [], {
            initType: SEQ_TYPE,
            initOwn: OwnKind.OWNED,
          }).id;
        }
        const keys = ex.elements.map((_, ix) => `__el${ix}`);
        return this.fn.emit(this.curBlock, "ObjAlloc", vals, {
          keys,
          isTuple: true,
          tupleLen: vals.length,
          initType: TypeKind.PLAIN_OBJ,
          initOwn: OwnKind.OWNED,
        }).id;
      }
      case "ObjectExpression": {
        const keys = [];
        const vals = [];
        for (const prop of ex.properties) {
          if (prop.type !== "Property" || prop.computed || prop.kind !== "init") {
            throw new Error("dynamic obj prop");
          }
          const kName = prop.key.type === "Identifier" ? prop.key.name : String(prop.key.value);
          if (!/^[A-Za-z_$][A-Za-z0-9_$]*$/.test(kName)) throw new Error("non-ident key");
          keys.push(kName);
          vals.push(this.lowerExpr(prop.value));
        }
        return this.fn.emit(this.curBlock, "ObjAlloc", vals, {
          keys,
          initType: TypeKind.PLAIN_OBJ,
          initOwn: OwnKind.OWNED,
        }).id;
      }
      case "MemberExpression": {
        if (!ex.computed && ex.object.type === "Identifier" && ex.property.type === "Identifier") {
          if (ex.object.name === "Math" && !this.resolveVar("Math") && MATH_CONSTS.has(ex.property.name)) {
            return this.emitConstNum(this.curBlock, MATH_CONSTS.get(ex.property.name));
          }
          if (ex.object.name === "Number" && !this.resolveVar("Number") && NUMBER_CONSTS.has(ex.property.name)) {
            return this.emitConstNum(this.curBlock, NUMBER_CONSTS.get(ex.property.name));
          }
        }
        if (!ex.computed && ex.property.type === "Identifier" && ex.object.type === "CallExpression") {
          ex.object._parentHintProp = ex.property.name;
        }
        const obj = this.lowerExpr(ex.object);
        if (!ex.computed && ex.property.type === "Identifier") {
          const pName = ex.property.name;
          if (!/^[A-Za-z_$][A-Za-z0-9_$]*$/.test(pName)) throw new Error("non-ident prop");
          if (pName === "length") {
            return this.fn.emit(this.curBlock, "GetLen", [obj], {
              initType: TypeKind.INT32,
              initOwn: OwnKind.UNBOXED,
            }).id;
          }
          const objIns = this.fn.instrById.get(obj);
          if (objIns?.op === "ObjAlloc" && objIns.extra?.ctorName && this.bundleOopInfo) {
            const gMap = this.bundleOopInfo.classGetters.get(objIns.extra.ctorName);
            if (gMap && gMap.has(pName)) {
              return this.emitGetPropWithHints(obj, gMap.get(pName), { mustExist: true, ownOnly: true });
            }
          }
          return this.emitGetPropWithHints(obj, pName);
        }
        if (!ex.computed && ex.property.type === "PrivateIdentifier") {
          const atomProp = this.resolvePrivateFieldAtomProp("#" + ex.property.name);
          return this.emitGetPropWithHints(obj, atomProp, { mustExist: true, ownOnly: true });
        }
        if (ex.computed) {
          const idx = this.lowerExpr(ex.property);
          return this.fn.emit(this.curBlock, "GetElem", [obj, idx]).id;
        }
        throw new Error("unsupported member");
      }
      case "CallExpression": {
        // 1. Inline HOF Loop Fusion (.reduce / .forEach / .every / .some)
        if (isRecognizedInlineHofCall(ex)) return this.lowerInlineHofCall(ex);
        const evalArgs = () => ex.arguments.map((a) => { if (a.type === "SpreadElement") throw new Error("spread arg"); return this.lowerExpr(a); });
        // 2. Direct Self-Recursion (both loop-bearing and loop-free tree/AST traversal kernels)
        if (ex.callee.type === "Identifier" && ex.callee.name === this.selfName && this.hasSelfCalls &&
            ex.arguments.length >= this.minArgs && ex.arguments.length <= this.origParamNames.length) {
          const rawArgs = evalArgs();
          while (rawArgs.length < this.origParamNames.length) {
            const defNd = this.paramDefaults[rawArgs.length];
            if (!defNd) throw new Error("missing self default arg");
            rawArgs.push(this.lowerExpr(defNd));
          }
          const fullArgs = [];
          for (const pIns of this.fn.blocks[0].instrs) {
            if (pIns.dead || pIns.op !== "Param") continue;
            if (pIns.extra.isArgPresentFlag) fullArgs.push(this.fn.emit(this.curBlock, "ConstBool", [], { value: true, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id);
            else if (pIns.extra.isCapture) fullArgs.push(this.readVariable(this.resolveVar(pIns.extra.capName), this.curBlock));
            else fullArgs.push(rawArgs[pIns.extra.argPos]);
          }
          this.fn.hasCallSelf = true;
          return this.fn.emit(this.curBlock, "CallSelf", fullArgs).id;
        }
        // 3. Global & Static Builtin Predicates / Constructors (isNaN, isFinite, Array, Number.is*, Array.isArray, String.fromCharCode)
        if (ex.callee.type === "Identifier" && ex.callee.name === "Array" && !this.resolveVar("Array") && (ex.arguments.length === 0 || (this.isTbcTarget && ex.arguments.length === 1)) && !ex.arguments.some((a) => a.type === "SpreadElement")) {
          this.hasThrowDeopt = true;
          if (ex.arguments.length === 0) {
            return this.fn.emit(this.curBlock, "ArrAlloc", [], { initType: SEQ_TYPE, initOwn: OwnKind.OWNED }).id;
          }
          return this.fn.emit(this.curBlock, "ArrAlloc", [this.lowerExpr(ex.arguments[0])], { preSized: true, initType: SEQ_TYPE, initOwn: OwnKind.OWNED }).id;
        }
        if (ex.callee.type === "Identifier" && (ex.callee.name === "isNaN" || ex.callee.name === "isFinite") && !this.resolveVar(ex.callee.name) && ex.arguments.length === 1) {
          return this.fn.emit(this.curBlock, "NumPred", evalArgs(), { pred: ex.callee.name, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
        }
        if (ex.callee.type === "MemberExpression" && !ex.callee.computed && ex.callee.object.type === "Identifier" && ex.callee.property.type === "Identifier") {
          const objNm = ex.callee.object.name, propNm = ex.callee.property.name;
          if (objNm === "Number" && !this.resolveVar("Number") && NUMBER_PREDS.has(propNm) && ex.arguments.length === 1) {
            return this.fn.emit(this.curBlock, "NumPred", evalArgs(), { pred: propNm, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
          }
          if (objNm === "Array" && !this.resolveVar("Array") && propNm === "isArray" && ex.arguments.length === 1) {
            return this.fn.emit(this.curBlock, "ArrayIsArray", evalArgs(), { initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
          }
          if (objNm === "String" && !this.resolveVar("String") && propNm === "fromCharCode" && ex.arguments.length === 1) {
            return this.fn.emit(this.curBlock, "StrFromCharCode", evalArgs(), { initType: STR_TYPE, initOwn: OwnKind.BORROWED }).id;
          }
        }
        // 4. Side-Effect-Free JSString Builtins (charCodeAt, codePointAt, charAt, slice, substring, indexOf, lastIndexOf, startsWith, endsWith, includes)
        if (ex.callee.type === "MemberExpression" && !ex.callee.computed && ex.callee.property.type === "Identifier" &&
            !(ex.callee.object.type === "Identifier" && BUILTIN_GLOBALS.has(ex.callee.object.name) && !this.resolveVar(ex.callee.object.name)) &&
            !ex.arguments.some((a) => a.type === "SpreadElement")) {
          const m = ex.callee.property.name, argc = ex.arguments.length;
          if ((m === "charCodeAt" || m === "codePointAt" || m === "charAt") && argc === 1) {
            const sObj = this.lowerExpr(ex.callee.object), ix = this.lowerExpr(ex.arguments[0]);
            const op = m === "charCodeAt" ? "CharCodeAt" : m === "codePointAt" ? "StrCodePointAt" : "StrCharAt";
            return this.fn.emit(this.curBlock, op, [sObj, ix], {
              initType: m === "charAt" ? STR_TYPE : TypeKind.INT32, initOwn: m === "charAt" ? OwnKind.BORROWED : OwnKind.UNBOXED,
            }).id;
          }
          if ((m === "slice" || m === "substring") && argc >= 1 && argc <= 2) {
            const sObj = this.lowerExpr(ex.callee.object), aArgs = evalArgs();
            return this.fn.emit(this.curBlock, m === "slice" ? "StrSlice" : "StrSubstring", [sObj, ...aArgs], {
              initType: STR_TYPE, initOwn: OwnKind.BORROWED,
            }).id;
          }
          if ((m === "indexOf" || m === "lastIndexOf" || m === "startsWith" || m === "endsWith" || m === "includes") && argc >= 1 && argc <= 2 &&
              !(ex.arguments[0].type === "Literal" && typeof ex.arguments[0].value !== "string")) {
            const sObj = this.lowerExpr(ex.callee.object), aArgs = evalArgs();
            if (m === "indexOf" || m === "lastIndexOf") {
              return this.fn.emit(this.curBlock, m === "indexOf" ? "StrIndexOf" : "StrLastIndexOf", [sObj, ...aArgs], {
                initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED,
              }).id;
            }
            return this.fn.emit(this.curBlock, "StrStartsEnds", [sObj, ...aArgs], {
              mode: m, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED,
            }).id;
          }
          if (m === "push" && argc >= 1 && argc <= 4) {
            const sObj = this.lowerExpr(ex.callee.object), aArgs = evalArgs();
            this.fn.emit(this.curBlock, "AssertStdIter", [sObj], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED });
            const isArr = this.fn.emit(this.curBlock, "ArrayIsArray", [sObj], { initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
            const okB = this.fn.createBlock("push_ok"), deoptB = this.fn.createBlock("push_deopt");
            okB.loopDepth = this.curBlock.loopDepth; deoptB.loopDepth = this.curBlock.loopDepth;
            this.fn.addEdge(this.curBlock, okB); this.fn.addEdge(this.curBlock, deoptB);
            this.fn.emit(this.curBlock, "Branch", [isArr], { ifTrue: okB.id, ifFalse: deoptB.id });
            this.sealBlock(deoptB); this.sealBlock(okB);
            this.hasThrowDeopt = true;
            this.fn.emit(deoptB, "Deopt", [], { reason: "non_array_push" });
            this.curBlock = okB;
            let curLen = this.fn.emit(this.curBlock, "GetLen", [sObj], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED }).id;
            for (const av of aArgs) {
              this.fn.emit(this.curBlock, "SetElem", [sObj, curLen, av]);
              curLen = this.fn.emit(this.curBlock, "BinOp", [curLen, this.emitConstNum(this.curBlock, 1)], { op: "+" }).id;
            }
            return curLen;
          }
        }
        // 5. Math.* Intrinsics
        if (
          ex.callee.type === "MemberExpression" &&
          !ex.callee.computed &&
          ex.callee.object.type === "Identifier" &&
          ex.callee.object.name === "Math" &&
          ex.callee.property.type === "Identifier"
        ) {
          const m = ex.callee.property.name;
          const args = ex.arguments.map((a) => {
            if (a.type === "SpreadElement") throw new Error("spread arg");
            return this.lowerExpr(a);
          });
          if (SUPPORTED_MATH_1.has(m) && args.length === 1) {
            return this.fn.emit(this.curBlock, "MathIntrinsic", args, {
              intrinsic: m,
              initType: m === "clz32" ? TypeKind.INT32 : TypeKind.FLOAT64,
              initOwn: OwnKind.UNBOXED,
            }).id;
          }
          if ((m === "min" || m === "max") && args.length >= 2) {
            let acc = args[0];
            for (let ai = 1; ai < args.length; ai++) {
              acc = this.fn.emit(this.curBlock, "MathIntrinsic", [acc, args[ai]], {
                intrinsic: m,
                initType: TypeKind.FLOAT64,
                initOwn: OwnKind.UNBOXED,
              }).id;
            }
            return acc;
          }
          if (SUPPORTED_MATH_2.has(m) && args.length === 2) {
            return this.fn.emit(this.curBlock, "MathIntrinsic", args, {
              intrinsic: m,
              initType: m === "imul" ? TypeKind.INT32 : TypeKind.FLOAT64,
              initOwn: OwnKind.UNBOXED,
            }).id;
          }
        }
        // 4. Same-scope or enclosing-scope helper CallDirect
        if (ex.callee.type === "Identifier" && this.helperCaptureMap.has(ex.callee.name)) {
          const args = ex.arguments.map((a) => {
            if (a.type === "SpreadElement") throw new Error("spread arg");
            return this.lowerExpr(a);
          });
          const defFill = this.helperDefaultConsts?.get(ex.callee.name);
          if (defFill && args.length < defFill.length) {
            for (let di = args.length; di < defFill.length; di++) {
              args.push(this.lowerExpr(defFill[di]));
            }
          }
          for (const capName of this.helperCaptureMap.get(ex.callee.name)) {
            const cKey = this.resolveVar(capName);
            if (!cKey) throw new Error(`missing helper cap ${capName}`);
            args.push(this.readVariable(cKey, this.curBlock));
          }
          return this.fn.emit(this.curBlock, "CallDirect", args, {
            callee: ex.callee.name,
          }).id;
        }
        // 7. R3-1: Same-Bundle 2-Arg Comparator / Callback Specialized Inline Dispatch
        if (ex.callee.type === "Identifier" && this.cmpCalleeVars.has(ex.callee.name) && ex.arguments.length === 2) {
          const cbKey = this.resolveVar(ex.callee.name);
          if (!cbKey) throw new Error(`unresolved cmp ${ex.callee.name}`);
          const cbVal = this.readVariable(cbKey, this.curBlock);
          const aArgs = evalArgs();
          this.bundleCmpInfo.used = true;
          this.fn.hasCallComparator = true;
          return this.fn.emit(this.curBlock, "CallComparator", [cbVal, aArgs[0], aArgs[1]], {
            bundleIdx: this.bundleCmpInfo.bundleIdx, initType: TypeKind.FLOAT64, initOwn: OwnKind.UNBOXED,
          }).id;
        }
        // 8. Cut 3a, 3b & Phase 10: Static Method Inlining, #private Method Inlining/Dispatch & Prototype Method Inlining/Dispatch
        if (ex.callee.type === "MemberExpression" && !ex.callee.computed &&
            ex.callee.object.type !== "Super" &&
            !ex.arguments.some((a) => a.type === "SpreadElement") && this.bundleOopInfo) {
          if (ex.callee.property.type === "PrivateIdentifier") {
            const pRes = this.tryLowerPrivateMethodCall(ex.callee.object, "#" + ex.callee.property.name, ex.arguments);
            if (pRes !== null) return pRes;
          } else if (ex.callee.property.type === "Identifier" &&
                     !(ex.callee.object.type === "Identifier" && BUILTIN_GLOBALS.has(ex.callee.object.name) && !this.resolveVar(ex.callee.object.name))) {
            const mName = ex.callee.property.name;
            if (ex.callee.object.type === "Identifier" && !this.resolveVar(ex.callee.object.name)) {
              const sKey = `${ex.callee.object.name}.${mName}`;
              const sCand = this.bundleOopInfo.staticMethods.get(sKey);
              if (sCand && !this.bundleOopInfo.mutatedStaticProps.has(sKey) &&
                  ex.arguments.length >= sCand.minArgs && ex.arguments.length <= sCand.params.length) {
                const sArgs = evalArgs();
                const sRes = this.tryInlineCandidateFromVids(sCand, null, sArgs, false);
                if (sRes !== null) return sRes;
              }
            }
            const mRes = this.tryLowerBundleMethodCall(ex.callee.object, mName, ex.arguments, ex._parentHintProp || null);
            if (mRes !== null) return mRes;
          }
        }
        // 9. Guarded cold callback branch (e.g. valueof !== void 0 or compareDefined(compare)) -> Transactional Deopt
        if (this.undefGuardDepth > 0) {
          this.hasThrowDeopt = true;
          this.fn.emit(this.curBlock, "Deopt", [], { reason: "guarded_opt_cb" });
          return this.emitConstNum(this.curBlock, 0);
        }
        throw new Error("external call");
      }
      default:
        throw new Error(`unsupported expr ${ex.type}`);
    }
  }

  isAnyScriptGlobal(name) {
    return Boolean(this.scriptGlobals && (this.scriptGlobals.has(name) || this.scriptGlobals._lex?.has(name)));
  }

  getGlobalObjVid() {
    return this.fn.emit(this.curBlock, "ConstGlobalObj", [], {
      initType: TypeKind.PLAIN_OBJ,
      initOwn: OwnKind.BORROWED,
    }).id;
  }

  getGlobalLexObjVid() {
    return this.fn.emit(this.curBlock, "ConstGlobalLexObj", [], {
      initType: TypeKind.PLAIN_OBJ,
      initOwn: OwnKind.BORROWED,
    }).id;
  }

  getScriptGlobalBaseVid(name) {
    return this.scriptGlobals?._lex?.has(name) ? this.getGlobalLexObjVid() : this.getGlobalObjVid();
  }

  emitGetPropWithHints(objVid, prop, extra = {}) {
    const hObj = Boolean(this.bundleOopInfo?.strictObjFields.has(prop));
    const hBool = !hObj && Boolean(this.bundleOopInfo?.strictBoolFields.has(prop));
    return this.fn.emit(this.curBlock, "GetProp", [objVid], {
      prop,
      ...(hObj ? { hintObj: true } : {}),
      ...(hBool ? { hintBool: true } : {}),
      ...extra,
    }).id;
  }

  resolvePrivateOwnerClass(privKey) {
    if (!this.bundleOopInfo) return null;
    for (let i = this.enclosingClasses.length - 1; i >= 0; i--) {
      const c = this.enclosingClasses[i];
      if (this.bundleOopInfo.classPrivFields.get(c)?.has(privKey) ||
          this.bundleOopInfo.classPrivMethods.get(c)?.has(privKey)) {
        return c;
      }
    }
    return null;
  }

  resolvePrivateFieldAtomProp(privKey) {
    const owner = this.resolvePrivateOwnerClass(privKey);
    if (!owner || !this.bundleOopInfo?.classPrivFields.get(owner)?.has(privKey)) {
      throw new Error(`unknown private field ${privKey}`);
    }
    return `@@priv:${owner}:${privKey}`;
  }

  emitBrandGuard(recvVid, className) {
    const recvIns = this.fn.instrById.get(recvVid);
    if (recvIns?.op === "ObjAlloc" && recvIns.extra?.ctorName === className) return;
    this.hasThrowDeopt = true;
    this.fn.emit(this.curBlock, "GetProp", [recvVid], {
      prop: `@@brand:${className}`,
      ctorName: className,
      isBrandGuard: true,
      mustExist: true,
      ownOnly: true,
      initType: BOXED_ELEM,
      initOwn: OwnKind.BORROWED,
    });
  }

  lowerTestBool(ex) {
    if (ex.type === "LogicalExpression" && (ex.operator === "&&" || ex.operator === "||")) {
      const l = this.lowerTestBool(ex.left);
      const preB = this.curBlock;
      const rhsB = this.fn.createBlock("tlogic_rhs");
      const shortB = this.fn.createBlock("tlogic_short");
      const joinB = this.fn.createBlock("tlogic_join");
      rhsB.loopDepth = preB.loopDepth;
      shortB.loopDepth = preB.loopDepth;
      joinB.loopDepth = preB.loopDepth;
      if (ex.operator === "&&") {
        this.fn.addEdge(preB, rhsB);
        this.fn.addEdge(preB, shortB);
        this.fn.emit(preB, "Branch", [l], { ifTrue: rhsB.id, ifFalse: shortB.id });
      } else {
        this.fn.addEdge(preB, shortB);
        this.fn.addEdge(preB, rhsB);
        this.fn.emit(preB, "Branch", [l], { ifTrue: shortB.id, ifFalse: rhsB.id });
      }
      this.sealBlock(rhsB);
      this.sealBlock(shortB);
      const sv = this.fn.emit(shortB, "ConstBool", [], {
        value: ex.operator === "||",
        initType: TypeKind.BOOL,
        initOwn: OwnKind.UNBOXED,
      }).id;
      this.fn.addEdge(shortB, joinB);
      this.fn.emit(shortB, "Jump", [], { target: joinB.id });
      this.curBlock = rhsB;
      const r = this.lowerTestBool(ex.right);
      const rhsEnd = this.curBlock;
      if (rhsEnd && !this.isTerminated(rhsEnd)) {
        this.fn.addEdge(rhsEnd, joinB);
        this.fn.emit(rhsEnd, "Jump", [], { target: joinB.id });
      }
      this.sealBlock(joinB);
      this.curBlock = joinB;
      if (!rhsEnd || !joinB.preds.includes(rhsEnd.id)) return sv;
      const phi = this.fn.emitPhi(joinB, "tlogic");
      phi.extra.incomings.set(shortB.id, sv);
      phi.extra.incomings.set(rhsEnd.id, r);
      phi.args = [sv, r];
      return phi.id;
    }
    const v = this.lowerExpr(ex);
    const vIns = this.fn.instrById.get(v);
    if (vIns && (vIns.op === "CmpOp" || vIns.op === "ConstBool" || vIns.op === "NumPred" ||
                 vIns.op === "ArrayIsArray" || vIns.op === "StrStartsEnds" ||
                 (vIns.op === "UnaryOp" && vIns.extra.op === "!") ||
                 (vIns.op === "Param" && vIns.extra.isArgPresentFlag))) {
      return v;
    }
    const n1 = this.fn.emit(this.curBlock, "UnaryOp", [v], { op: "!", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
    return this.fn.emit(this.curBlock, "UnaryOp", [n1], { op: "!", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
  }

  getCtorRefVid(ctorName) {
    const vKey = this.resolveVar(ctorName);
    if (vKey) return this.readVariable(vKey, this.curBlock);
    if (this.isAnyScriptGlobal(ctorName)) {
      this.usedScriptGlobals.add(ctorName);
      return this.emitGetPropWithHints(this.getScriptGlobalBaseVid(ctorName), ctorName, { mustExist: true });
    }
    return null;
  }

  canRefCtorInCaller(ctorName) {
    if (this.localDecls.has(ctorName)) return false;
    if (this.resolveVar(ctorName) || this._entryCapScopeMap.has(ctorName)) return true;
    if (this.isAnyScriptGlobal(ctorName)) return true;
    return false;
  }

  evalInlineSubstExpr(nd, substMap, thisVid) {
    if (!nd) return this.fn.emit(this.curBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED, isUndef: true }).id;
    switch (nd.type) {
      case "Literal":
        if (nd.value === null) return this.fn.emit(this.curBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED }).id;
        if (typeof nd.value === "boolean") return this.fn.emit(this.curBlock, "ConstBool", [], { value: nd.value, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
        if (typeof nd.value === "string") return this.emitConstStr(this.curBlock, nd.value);
        return this.emitConstNum(this.curBlock, nd.value);
      case "ThisExpression":
        if (thisVid === null) throw new Error("unexpected this");
        return thisVid;
      case "Identifier":
        if (substMap.has(nd.name)) return substMap.get(nd.name);
        if (nd.name === "undefined") return this.fn.emit(this.curBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED, isUndef: true }).id;
        if (this.outerConsts.has(nd.name)) {
          const cv = this.outerConsts.get(nd.name);
          return typeof cv === "string" ? this.emitConstStr(this.curBlock, cv) : typeof cv === "boolean" ? this.fn.emit(this.curBlock, "ConstBool", [], { value: cv, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id : this.emitConstNum(this.curBlock, cv);
        }
        const cRef = this.getCtorRefVid(nd.name);
        if (cRef !== null) return cRef;
        throw new Error(`unmapped inline id ${nd.name}`);
      case "UnaryExpression": {
        if (nd.operator === "void") {
          this.evalInlineSubstExpr(nd.argument, substMap, thisVid);
          return this.fn.emit(this.curBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED, isUndef: true }).id;
        }
        const a = this.evalInlineSubstExpr(nd.argument, substMap, thisVid);
        return this.fn.emit(this.curBlock, "UnaryOp", [a], { op: nd.operator }).id;
      }
      case "BinaryExpression": {
        const l = this.evalInlineSubstExpr(nd.left, substMap, thisVid);
        const r = this.evalInlineSubstExpr(nd.right, substMap, thisVid);
        return this.lowerBinaryOp(nd.operator, l, r);
      }
      case "ConditionalExpression": {
        const cond = this.evalInlineSubstExpr(nd.test, substMap, thisVid);
        const preB = this.curBlock;
        const tB = this.fn.createBlock("inl_t"), fB = this.fn.createBlock("inl_f"), jB = this.fn.createBlock("inl_j");
        tB.loopDepth = preB.loopDepth; fB.loopDepth = preB.loopDepth; jB.loopDepth = preB.loopDepth;
        this.fn.addEdge(preB, tB); this.fn.addEdge(preB, fB);
        this.fn.emit(preB, "Branch", [cond], { ifTrue: tB.id, ifFalse: fB.id });
        this.sealBlock(tB); this.sealBlock(fB);
        this.curBlock = tB;
        const tv = this.evalInlineSubstExpr(nd.consequent, substMap, thisVid);
        const tEnd = this.curBlock;
        this.fn.addEdge(tEnd, jB); this.fn.emit(tEnd, "Jump", [], { target: jB.id });
        this.curBlock = fB;
        const fv = this.evalInlineSubstExpr(nd.alternate, substMap, thisVid);
        const fEnd = this.curBlock;
        this.fn.addEdge(fEnd, jB); this.fn.emit(fEnd, "Jump", [], { target: jB.id });
        this.sealBlock(jB);
        this.curBlock = jB;
        const phi = this.fn.emitPhi(jB, "inl_tern");
        phi.extra.incomings.set(tEnd.id, tv); phi.extra.incomings.set(fEnd.id, fv);
        phi.args = [tv, fv];
        return phi.id;
      }
      case "MemberExpression": {
        if (!nd.computed && nd.object.type === "Identifier" && nd.object.name === "Math" && nd.property.type === "Identifier" && MATH_CONSTS.has(nd.property.name)) {
          return this.emitConstNum(this.curBlock, MATH_CONSTS.get(nd.property.name));
        }
        const o = this.evalInlineSubstExpr(nd.object, substMap, thisVid);
        if (!nd.computed && nd.property.type === "Identifier") {
          if (nd.property.name === "length") return this.fn.emit(this.curBlock, "GetLen", [o], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED }).id;
          return this.emitGetPropWithHints(o, nd.property.name);
        }
        if (!nd.computed && nd.property.type === "PrivateIdentifier") {
          const atomProp = this.resolvePrivateFieldAtomProp("#" + nd.property.name);
          return this.emitGetPropWithHints(o, atomProp, { mustExist: true, ownOnly: true });
        }
        throw new Error("unsupported inline member");
      }
      case "NewExpression": {
        if (nd.callee.type === "Identifier" && nd.callee.name === "Array" && nd.arguments.length === 0) {
          this.hasThrowDeopt = true;
          return this.fn.emit(this.curBlock, "ArrAlloc", [], { initType: SEQ_TYPE, initOwn: OwnKind.OWNED }).id;
        }
        if (nd.callee.type === "Identifier" && this.bundleOopInfo?.ctors.has(nd.callee.name) && this._inlineDepth < 5 && this.canRefCtorInCaller(nd.callee.name)) {
          const subCt = this.bundleOopInfo.ctors.get(nd.callee.name);
          if (nd.arguments.length <= subCt.params.length) {
            const subArgVids = nd.arguments.map((a) => this.evalInlineSubstExpr(a, substMap, thisVid));
            return this.lowerInlineConstructorFromVids(nd.callee.name, subCt, subArgVids);
          }
        }
        throw new Error("unsupported inline new");
      }
      case "CallExpression": {
        if (nd.callee.type === "MemberExpression" && !nd.callee.computed && nd.callee.object.type === "Identifier" && nd.callee.object.name === "Math" && nd.callee.property.type === "Identifier") {
          const m = nd.callee.property.name;
          const aVids = nd.arguments.map((a) => this.evalInlineSubstExpr(a, substMap, thisVid));
          if (SUPPORTED_MATH_1.has(m) && aVids.length === 1) {
            return this.fn.emit(this.curBlock, "MathIntrinsic", aVids, { intrinsic: m, initType: m === "clz32" ? TypeKind.INT32 : TypeKind.FLOAT64, initOwn: OwnKind.UNBOXED }).id;
          }
          if ((m === "min" || m === "max" || SUPPORTED_MATH_2.has(m)) && aVids.length === 2) {
            return this.fn.emit(this.curBlock, "MathIntrinsic", aVids, { intrinsic: m, initType: m === "imul" ? TypeKind.INT32 : TypeKind.FLOAT64, initOwn: OwnKind.UNBOXED }).id;
          }
        }
        if (nd.callee.type === "MemberExpression" && !nd.callee.computed && this._inlineDepth < 5) {
          if (nd.callee.property.type === "Identifier") {
            const m = nd.callee.property.name;
            if (nd.callee.object.type === "Identifier" && !substMap.has(nd.callee.object.name)) {
              const sKey = `${nd.callee.object.name}.${m}`;
              const sCand = this.bundleOopInfo?.staticMethods.get(sKey);
              if (sCand && !this.bundleOopInfo.mutatedStaticProps.has(sKey) &&
                  nd.arguments.length >= sCand.minArgs && nd.arguments.length <= sCand.params.length) {
                const subArgs = nd.arguments.map((a) => this.evalInlineSubstExpr(a, substMap, thisVid));
                const sRes = this.tryInlineCandidateFromVids(sCand, null, subArgs, false);
                if (sRes !== null) return sRes;
              }
            }
            const subRecv = this.evalInlineSubstExpr(nd.callee.object, substMap, thisVid);
            const subArgs = nd.arguments.map((a) => this.evalInlineSubstExpr(a, substMap, thisVid));
            const subRes = this.tryInlineMethodFromVids(subRecv, m, subArgs, null);
            if (subRes !== null) return subRes;
          } else if (nd.callee.property.type === "PrivateIdentifier") {
            const pKey = "#" + nd.callee.property.name;
            const ownerCls = this.resolvePrivateOwnerClass(pKey);
            const pm = ownerCls ? this.bundleOopInfo?.privMethodMap.get(`${ownerCls}.${pKey}`) : null;
            if (pm && (pm.inlineExpr || pm.inlineBlock) && nd.arguments.length >= pm.minArgs && nd.arguments.length <= pm.params.length) {
              const subRecv = this.evalInlineSubstExpr(nd.callee.object, substMap, thisVid);
              const subArgs = nd.arguments.map((a) => this.evalInlineSubstExpr(a, substMap, thisVid));
              this.emitBrandGuard(subRecv, ownerCls);
              const pRes = this.tryInlineCandidateFromVids(pm, subRecv, subArgs, false);
              if (pRes !== null) return pRes;
            }
          }
        }
        throw new Error("unsupported inline call");
      }
      default:
        throw new Error(`unsupported inline expr ${nd.type}`);
    }
  }

  lowerInlineConstructor(ctorName, ctInfo, argNodes) {
    const argVids = argNodes.map((a) => this.lowerExpr(a));
    return this.lowerInlineConstructorFromVids(ctorName, ctInfo, argVids);
  }

  lowerInlineConstructorFromVids(ctorName, ctInfo, argVids) {
    const ctorVid = this.getCtorRefVid(ctorName);
    if (ctorVid === null) throw new Error(`missing ctor ref ${ctorName}`);
    const subst = new Map();
    const prevCls = this.enclosingClasses;
    this.enclosingClasses = [...prevCls, ctorName];
    this._inlineDepth++;
    const fVals = [];
    try {
      for (let i = 0; i < ctInfo.params.length; i++) {
        if (i < argVids.length) {
          subst.set(ctInfo.params[i], argVids[i]);
        } else if (ctInfo.defaults[i]) {
          subst.set(ctInfo.params[i], this.evalInlineSubstExpr(ctInfo.defaults[i], subst, null));
        } else {
          subst.set(ctInfo.params[i], this.fn.emit(this.curBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED, isUndef: true }).id);
        }
      }
      for (const f of ctInfo.fields) {
        fVals.push(this.evalInlineSubstExpr(f.expr, subst, null));
      }
    } finally {
      this._inlineDepth--;
      this.enclosingClasses = prevCls;
    }
    fVals.push(ctorVid);
    this.hasThrowDeopt = true;
    return this.fn.emit(this.curBlock, "ObjAlloc", fVals, {
      keys: ctInfo.fields.map((f) => f.key),
      ctorName,
      hasCtorArg: true,
      initType: TypeKind.PLAIN_OBJ,
      initOwn: OwnKind.OWNED,
    }).id;
  }

  selectMonomorphicMethodCandidate(recvVid, mName, argc, hintNextProp) {
    const cands = this.bundleOopInfo?.methodsByName.get(mName);
    if (!cands || cands.length === 0) return null;
    const recvIns = this.fn.instrById.get(recvVid);
    const knownClass = recvIns?.op === "ObjAlloc" ? recvIns.extra?.ctorName : null;
    if (knownClass) {
      const exact = cands.filter((c) => c.className === knownClass && argc <= c.params.length && argc >= c.minArgs && this.canRefCtorInCaller(c.className) && !this.bundleOopInfo.subclassedClasses.has(c.className));
      return exact.length === 1 ? exact[0] : null;
    }
    if (cands.length > 1) {
      if (!hintNextProp) return null;
      const byHint = cands.filter((c) => argc <= c.params.length && argc >= c.minArgs && this.canRefCtorInCaller(c.className) && !this.bundleOopInfo.subclassedClasses.has(c.className) && c.retClassName && (
        this.bundleOopInfo.classFields.get(c.retClassName)?.has(hintNextProp) ||
        this.bundleOopInfo.classMethods.get(c.retClassName)?.has(hintNextProp) ||
        this.bundleOopInfo.classGetters.get(c.retClassName)?.has(hintNextProp)
      ));
      return byHint.length === 1 ? byHint[0] : null;
    }
    const single = cands[0];
    if (argc <= single.params.length && argc >= single.minArgs && this.canRefCtorInCaller(single.className) && !this.bundleOopInfo.subclassedClasses.has(single.className)) {
      return single;
    }
    return null;
  }

  tryInlineCandidateFromVids(cand, recvVid, argVids, needProtoGuard) {
    if (this._inlineDepth >= 5 || (!cand.inlineExpr && !cand.inlineBlock)) return null;
    if (needProtoGuard) {
      const ctorVid = this.getCtorRefVid(cand.className);
      if (ctorVid === null) return null;
      const recvIns = this.fn.instrById.get(recvVid);
      if (!(recvIns?.op === "ObjAlloc" && recvIns.extra?.ctorName === cand.className)) {
        this.hasThrowDeopt = true;
        this.fn.emit(this.curBlock, "GuardProto", [recvVid, ctorVid], {
          ctorName: cand.className,
          method: cand.methodName,
        });
      }
    }
    const prevCls = this.enclosingClasses;
    this.enclosingClasses = [...prevCls, cand.className];
    this._inlineDepth++;
    try {
      if (cand.inlineExpr) {
        const subst = new Map();
        for (let i = 0; i < cand.params.length; i++) {
          if (i < argVids.length) subst.set(cand.params[i], argVids[i]);
          else if (cand.defaults[i]) subst.set(cand.params[i], this.evalInlineSubstExpr(cand.defaults[i], subst, recvVid));
          else subst.set(cand.params[i], this.fn.emit(this.curBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED, isUndef: true }).id);
        }
        return this.evalInlineSubstExpr(cand.inlineExpr, subst, recvVid);
      }
      // Multi-statement non-looping BlockStatement inlining via isolated SSA lexical scope + inlineReturnTarget
      const prevScopeStack = this.scopeStack;
      const prevThisValId = this.thisValId;
      const prevRetTgt = this.inlineReturnTarget;
      const prevCtrl = this.ctrlStack;
      const prevPending = this.pendingLabels;
      const inlExitB = this.fn.createBlock("minl_exit");
      inlExitB.loopDepth = this.curBlock.loopDepth;
      this.scopeStack = [new Map(this._entryCapScopeMap), new Map()];
      this.thisValId = recvVid;
      const retKey = this.declareVar("__minl_ret", false);
      for (let i = 0; i < cand.params.length; i++) {
        const pKey = this.declareVar(cand.params[i], false);
        let pVal;
        if (i < argVids.length) pVal = argVids[i];
        else if (cand.defaults[i]) pVal = this.lowerExpr(cand.defaults[i]);
        else pVal = this.fn.emit(this.curBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED, isUndef: true }).id;
        this.writeVariable(pKey, this.curBlock, pVal);
      }
      const tgt = { exitBlock: inlExitB, retVarKey: retKey, sawBareReturn: false, sawValReturn: false };
      this.inlineReturnTarget = tgt;
      this.ctrlStack = [];
      this.pendingLabels = null;
      try {
        for (const s of cand.inlineBlock.body) {
          this.lowerStmt(s);
          if (!this.curBlock || this.isTerminated(this.curBlock)) break;
        }
        if (this.curBlock && !this.isTerminated(this.curBlock)) {
          if (tgt.sawValReturn) throw new Error("mixed value & fallthrough return in inlined method");
          this.writeVariable(retKey, this.curBlock, this.emitConstNum(this.curBlock, 0));
          this.fn.addEdge(this.curBlock, inlExitB);
          this.fn.emit(this.curBlock, "Jump", [], { target: inlExitB.id });
        }
        if (tgt.sawBareReturn && tgt.sawValReturn) throw new Error("mixed bare & value return in inlined method");
      } finally {
        this.ctrlStack = prevCtrl;
        this.pendingLabels = prevPending;
        this.inlineReturnTarget = prevRetTgt;
        this.thisValId = prevThisValId;
        this.scopeStack = prevScopeStack;
      }
      this.sealBlock(inlExitB);
      if (inlExitB.preds.length === 0) throw new Error("unreachable inlined method exit");
      this.curBlock = inlExitB;
      return this.readVariable(retKey, inlExitB);
    } finally {
      this._inlineDepth--;
      this.enclosingClasses = prevCls;
    }
  }

  tryInlineMethodFromVids(recvVid, mName, argVids, hintNextProp) {
    if (this._inlineDepth >= 5) return null;
    const cand = this.selectMonomorphicMethodCandidate(recvVid, mName, argVids.length, hintNextProp);
    if (!cand || (!cand.inlineExpr && !cand.inlineBlock)) return null;
    return this.tryInlineCandidateFromVids(cand, recvVid, argVids, true);
  }

  tryLowerPrivateMethodCall(recvNode, privKey, argNodes) {
    const ownerCls = this.resolvePrivateOwnerClass(privKey);
    if (!ownerCls || !this.bundleOopInfo) return null;
    const fullKey = `${ownerCls}.${privKey}`;
    const pm = this.bundleOopInfo.privMethodMap.get(fullKey);
    if (!pm) return null;
    const recvVid = this.lowerExpr(recvNode);
    const argVids = argNodes.map((a) => this.lowerExpr(a));
    if ((pm.inlineExpr || pm.inlineBlock) && argVids.length >= pm.minArgs && argVids.length <= pm.params.length) {
      this.emitBrandGuard(recvVid, ownerCls);
      const inl = this.tryInlineCandidateFromVids(pm, recvVid, argVids, false);
      if (inl !== null) return inl;
    }
    const hasPrivKernel = this.bundleOopInfo.kernelMethodRetTy.has(fullKey);
    const capVarKey = this.resolveVar(privKey) || this._entryCapScopeMap.get(privKey);
    if (hasPrivKernel && capVarKey && argVids.length <= 16) {
      this.emitBrandGuard(recvVid, ownerCls);
      const fnVid = this.readVariable(capVarKey, this.curBlock);
      const retHint = this.bundleOopInfo.kernelMethodRetTy.get(fullKey);
      this.hasThrowDeopt = true;
      return this.fn.emit(this.curBlock, "CallMethodKernel", [recvVid, ...argVids, fnVid], {
        prop: fullKey,
        isPrivateFn: true,
        retHint,
        initType: retHint,
        initOwn: (retHint === TypeKind.INT32 || retHint === TypeKind.FLOAT64 || retHint === TypeKind.BOOL) ? OwnKind.UNBOXED : OwnKind.BORROWED,
      }).id;
    }
    return null;
  }

  tryLowerBundleMethodCall(recvNode, mName, argNodes, hintNextProp) {
    if (["toString", "valueOf", "hasOwnProperty", "isPrototypeOf", "propertyIsEnumerable", "toLocaleString"].includes(mName)) {
      return null;
    }
    const cand = this.bundleOopInfo?.methodsByName.get(mName);
    const hasKernelMethod = this.bundleOopInfo?.kernelMethodRetTy.has(mName);
    if ((!cand || cand.length === 0) && !hasKernelMethod) return null;
    const recvVid = this.lowerExpr(recvNode);
    const argVids = argNodes.map((a) => this.lowerExpr(a));
    if (cand && cand.length > 0) {
      const inl = this.tryInlineMethodFromVids(recvVid, mName, argVids, hintNextProp);
      if (inl !== null) return inl;
    }
    if (hasKernelMethod && argVids.length <= 16) {
      const retHint = this.bundleOopInfo.kernelMethodRetTy.get(mName);
      this.hasThrowDeopt = true;
      return this.fn.emit(this.curBlock, "CallMethodKernel", [recvVid, ...argVids], {
        prop: mName,
        retHint,
        initType: retHint,
        initOwn: (retHint === TypeKind.INT32 || retHint === TypeKind.FLOAT64 || retHint === TypeKind.BOOL) ? OwnKind.UNBOXED : OwnKind.BORROWED,
      }).id;
    }
    return null;
  }

  classifyVoid0Test(test) {
    if (test?.type === "BinaryExpression" && ["===", "!==", "==", "!="].includes(test.operator) && (isVoid0Node(test.left) || isVoid0Node(test.right))) {
      const id = isVoid0Node(test.left) ? test.right : test.left;
      if (id.type === "Identifier" && (this.optUndefOnlyParams.has(id.name) || this.cmpCalleeVars.has(id.name))) {
        return (test.operator === "===" || test.operator === "==") ? "else" : "then";
      }
    }
    return null;
  }

  lowerBinaryOp(op, l, r) {
    if (op === "**") {
      return this.fn.emit(this.curBlock, "MathIntrinsic", [l, r], {
        intrinsic: "pow",
        initType: TypeKind.FLOAT64,
        initOwn: OwnKind.UNBOXED,
      }).id;
    }
    if (op === "+" || op === "-" || op === "*" || op === "/" || op === "%") {
      return this.fn.emit(this.curBlock, "BinOp", [l, r], { op }).id;
    }
    if (op === "|" || op === "&" || op === "^" || op === "<<" || op === ">>" || op === ">>>") {
      return this.fn.emit(this.curBlock, "BitOp", [l, r], {
        op,
        initType: op === ">>>" ? TypeKind.FLOAT64 : TypeKind.INT32,
        initOwn: OwnKind.UNBOXED,
      }).id;
    }
    if (
      op === "<" ||
      op === "<=" ||
      op === ">" ||
      op === ">=" ||
      op === "===" ||
      op === "!==" ||
      op === "==" ||
      op === "!="
    ) {
      return this.fn.emit(this.curBlock, "CmpOp", [l, r], {
        op,
        initType: TypeKind.BOOL,
        initOwn: OwnKind.UNBOXED,
      }).id;
    }
    throw new Error(`unsupported binop ${op}`);
  }
}

// Type & Ownership Solver Extended for SEQ_TYPE (0-copy TypedArray + Fast JS Array) and STR_TYPE (0-copy JSString)
function joinUniversalTypes(a, b) {
  if (a === TypeKind.BOTTOM) return b;
  if (b === TypeKind.BOTTOM || a === b) return a;
  if ((a === TypeKind.PLAIN_OBJ && b === NULL_TYPE) || (a === NULL_TYPE && b === TypeKind.PLAIN_OBJ)) return TypeKind.PLAIN_OBJ;
  if ((a === STR_TYPE && b === NULL_TYPE) || (a === NULL_TYPE && b === STR_TYPE)) return STR_TYPE;
  if ((a === SEQ_TYPE && b === NULL_TYPE) || (a === NULL_TYPE && b === SEQ_TYPE)) return SEQ_TYPE;
  if ((a === TypeKind.INT32 && b === TypeKind.FLOAT64) || (a === TypeKind.FLOAT64 && b === TypeKind.INT32)) return TypeKind.FLOAT64;
  return TypeKind.ANY_JS;
}

// P2: Deopt-aware helper inliner (supports cold-branch Deopt/Throw inside asserted helpers <= maxInstrs)
function inlineModuleCallsV5(miniMod, entryName, maxInstrs = 160) {
  const fn = miniMod.functions.get(entryName);
  if (!fn || fn.fallbackOnly) return;
  for (let pass = 0; pass < 12; pass++) {
    let inlinedAny = false;
    for (const blk of [...fn.blocks]) {
      for (let ii = 0; ii < blk.instrs.length; ii++) {
        const ins = blk.instrs[ii];
        if (ins.dead || ins.op !== "CallDirect") continue;
        const callee = miniMod.functions.get(ins.extra.callee);
        if (!callee || callee.fallbackOnly || callee.name === fn.name || callee.hasCallSelf) continue;
        let cnt = 0;
        for (const cb of callee.blocks) cnt += cb.instrs.length + cb.phis.length;
        if (cnt > maxInstrs) continue;

        // Split caller block right after CallDirect
        const contB = fn.createBlock(`${blk.label}_cont`);
        contB.loopDepth = blk.loopDepth;
        contB.sealed = true;
        const tailInstrs = blk.instrs.splice(ii + 1);
        ins.dead = true;
        blk.instrs.pop(); // remove CallDirect
        for (const ti of tailInstrs) {
          ti.blockId = contB.id;
          contB.instrs.push(ti);
        }
        const oldSuccs = [...blk.succs];
        blk.succs = [];
        for (const sid of oldSuccs) {
          const sb = fn.blockById(sid);
          sb.preds = sb.preds.map((p) => (p === blk.id ? contB.id : p));
          for (const sp of sb.phis) {
            if (sp.extra.incomings.has(blk.id)) {
              const v = sp.extra.incomings.get(blk.id);
              sp.extra.incomings.delete(blk.id);
              sp.extra.incomings.set(contB.id, v);
            }
          }
          contB.succs.push(sid);
        }

        const blockMap = new Map();
        const valMap = new Map();
        for (const cb of callee.blocks) {
          const nb = fn.createBlock(`inl_${callee.name}_${cb.label}`);
          nb.loopDepth = blk.loopDepth + (cb.loopDepth || 0);
          nb.isLoopHeader = cb.isLoopHeader;
          nb.sealed = true;
          blockMap.set(cb.id, nb);
        }
        const retPhi = fn.emitPhi(contB, `ret_${callee.name}`);
        const clonedPairs = [];
        for (const cb of callee.blocks) {
          const nb = blockMap.get(cb.id);
          for (const cp of cb.phis) {
            if (cp.dead) continue;
            valMap.set(cp.id, fn.emitPhi(nb, cp.extra.varKey || "p").id);
          }
          for (const ci of cb.instrs) {
            if (ci.dead) continue;
            if (ci.op === "Param") { valMap.set(ci.id, ins.args[ci.extra.index]); continue; }
            if (ci.op === "Deopt") { fn.hasDeopt = true; fn.emit(nb, "Deopt", [], { ...ci.extra }); continue; }
            if (ci.op === "Return" || ci.op === "ReturnAgg" || ci.op === "Jump" || ci.op === "Branch") {
              clonedPairs.push({ nb, ci, ni: null });
              continue;
            }
            const ni = fn.emit(nb, ci.op, [...ci.args], { ...ci.extra });
            valMap.set(ci.id, ni.id);
            clonedPairs.push({ nb, ci, ni });
          }
        }
        for (const { nb, ci, ni } of clonedPairs) {
          if (ni) { ni.args = ci.args.map((a) => valMap.get(a) ?? a); continue; }
          if (ci.op === "Return" || ci.op === "ReturnAgg") {
            let rv;
            if (ci.op === "ReturnAgg") {
              const fVals = ci.args.slice(0, ci.extra.fieldCount).map((a) => valMap.get(a) ?? a);
              rv = fn.emit(nb, "ObjAlloc", fVals, {
                keys: [...ci.extra.keys], isTuple: Boolean(ci.extra.isTuple),
                tupleLen: ci.extra.isTuple ? ci.extra.fieldCount : undefined,
                initType: TypeKind.PLAIN_OBJ, initOwn: OwnKind.OWNED,
              }).id;
            } else rv = valMap.get(ci.args[0]) ?? ci.args[0];
            fn.addEdge(nb, contB); fn.emit(nb, "Jump", [], { target: contB.id });
            retPhi.extra.incomings.set(nb.id, rv);
            if (!retPhi.args.includes(rv)) retPhi.args.push(rv);
          } else if (ci.op === "Jump") {
            const tb = blockMap.get(ci.extra.target);
            fn.addEdge(nb, tb); fn.emit(nb, "Jump", [], { target: tb.id });
          } else if (ci.op === "Branch") {
            const tB = blockMap.get(ci.extra.ifTrue), fB = blockMap.get(ci.extra.ifFalse);
            const cv = valMap.get(ci.args[0]) ?? ci.args[0];
            fn.addEdge(nb, tB); fn.addEdge(nb, fB); fn.emit(nb, "Branch", [cv], { ifTrue: tB.id, ifFalse: fB.id });
          }
        }
        for (const cb of callee.blocks) {
          const nb = blockMap.get(cb.id);
          for (let pi = 0; pi < cb.phis.length; pi++) {
            const cp = cb.phis[pi];
            if (cp.dead) continue;
            const np = nb.phis.find((p) => p.id === valMap.get(cp.id));
            for (const [predId, vid] of cp.extra.incomings.entries()) {
              const mPred = blockMap.get(predId).id;
              const mVal = valMap.get(vid) ?? vid;
              np.extra.incomings.set(mPred, mVal);
              if (!np.args.includes(mVal)) np.args.push(mVal);
            }
          }
        }
        const entryCalleeB = blockMap.get(callee.blocks[0].id);
        fn.addEdge(blk, entryCalleeB);
        fn.emit(blk, "Jump", [], { target: entryCalleeB.id });
        if (retPhi.args.length === 0) {
          retPhi.dead = true;
          fn.emit(contB, "Deopt", [], { reason: "noreturn_callee" });
          fn.hasDeopt = true;
        } else {
          for (const b2 of fn.blocks) {
            for (const p2 of b2.phis) {
              for (const [k, v] of p2.extra.incomings.entries()) {
                if (v === ins.id) p2.extra.incomings.set(k, retPhi.id);
              }
              p2.args = [...new Set(p2.extra.incomings.values())];
            }
            for (const i2 of b2.instrs) {
              for (let ai = 0; ai < i2.args.length; ai++) {
                if (i2.args[ai] === ins.id) i2.args[ai] = retPhi.id;
              }
            }
          }
        }
        inlinedAny = true;
        break;
      }
      if (inlinedAny) break;
    }
    if (!inlinedAny) break;
  }
}

function inferUniversalTypes(fn, c2cSigs = new Map()) {
  if (fn.fallbackOnly) return;

  const elemSeqProducers = new Set();
  const lenProducers = new Set();
  const strProducers = new Set();
  const strictStrProducers = new Set();
  const objProducers = new Set();
  const writtenSeqs = new Set();
  const stdIterSeqs = new Set();
  let hasDeopt = Boolean(fn.hasDeopt);

  const survivingTupleIds = new Set();
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (!ins.dead && ins.op === "ObjAlloc" && ins.extra.isTuple) {
        ins.op = "ArrAlloc";
        ins.type = SEQ_TYPE;
        ins.own = OwnKind.OWNED;
        survivingTupleIds.add(ins.id);
        hasDeopt = true;
      }
    }
  }
  if (survivingTupleIds.size > 0) {
    let tc = true;
    while (tc) {
      tc = false;
      for (const b of fn.blocks) {
        for (const phi of b.phis) {
          if (phi.dead || survivingTupleIds.has(phi.id)) continue;
          for (const vid of phi.extra.incomings.values()) {
            if (survivingTupleIds.has(vid)) { survivingTupleIds.add(phi.id); tc = true; break; }
          }
        }
      }
    }
    for (const b of fn.blocks) {
      for (let ii = 0; ii < b.instrs.length; ii++) {
        const ins = b.instrs[ii];
        if (ins.dead || !survivingTupleIds.has(ins.args[0])) continue;
        if ((ins.op === "GetProp" || ins.op === "SetProp") && /^__el\d+$/.test(ins.extra.prop)) {
          const kVal = Number(ins.extra.prop.slice(4)) | 0;
          const kIns = fn.emit(b, "ConstI32", [], { value: kVal, initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED });
          b.instrs.pop();
          b.instrs.splice(ii, 0, kIns);
          ii++;
          if (ins.op === "GetProp") {
            ins.op = "GetElem";
            ins.args = [ins.args[0], kIns.id];
            ins.extra = {};
          } else {
            ins.op = "SetElem";
            ins.args = [ins.args[0], kIns.id, ins.args[1]];
            ins.extra = {};
          }
        }
      }
    }
  }

  const entryParamsByIdx = [];
  for (const ins of fn.blocks[0]?.instrs || []) {
    if (!ins.dead && ins.op === "Param") entryParamsByIdx[ins.extra.index] = ins;
  }

  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "Deopt" || ins.op === "CallComparator" || ins.op === "CallSelf" || ins.op === "ObjAlloc" || ins.op === "ArrAlloc" || ins.op === "NewTypedArray" || ins.op === "ToStr" || ins.op === "GuardProto" || ins.op === "CallMethodKernel" || (ins.op === "GetProp" && ins.extra.mustExist)) hasDeopt = true;
      if (ins.op === "ConstStr" || ins.op === "StrFromCharCode" || ins.op === "StrCharAt" || ins.op === "StrElemAt" || ins.op === "StrSlice" || ins.op === "StrSubstring" || ins.op === "ToStr") {
        strProducers.add(ins.id);
        strictStrProducers.add(ins.id);
      }
      if (ins.op === "ArrAlloc" || ins.op === "NewTypedArray") {
        elemSeqProducers.add(ins.id);
      } else if (ins.op === "ConstGlobalObj" || ins.op === "ConstGlobalLexObj") {
        objProducers.add(ins.id);
      } else if (ins.op === "GuardProto") {
        objProducers.add(ins.args[0]);
        objProducers.add(ins.args[1]);
      } else if (ins.op === "CallMethodKernel") {
        objProducers.add(ins.args[0]);
        if (ins.extra.isPrivateFn && ins.args.length >= 2) objProducers.add(ins.args[ins.args.length - 1]);
        const pObjSet = fn.bundleOopInfo?.kernelMethodParamObj?.get(ins.extra.prop);
        if (pObjSet) {
          const uEnd = ins.extra.isPrivateFn ? ins.args.length - 1 : ins.args.length;
          for (const ui of pObjSet) {
            if (1 + ui < uEnd) {
              const aid = ins.args[1 + ui];
              if (fn.instrById.get(aid)?.op !== "ConstNull") objProducers.add(aid);
            }
          }
        }
        if (ins.extra.retHint === TypeKind.PLAIN_OBJ) objProducers.add(ins.id);
        else if (ins.extra.retHint === STR_TYPE) strProducers.add(ins.id);
        else if (ins.extra.retHint === SEQ_TYPE) elemSeqProducers.add(ins.id);
      } else if (ins.op === "ObjAlloc") {
        objProducers.add(ins.id);
        if (ins.extra.hasCtorArg && ins.args.length > 0) objProducers.add(ins.args[ins.args.length - 1]);
      }
      if (ins.op === "GetElem" || ins.op === "SetElem") {
        elemSeqProducers.add(ins.args[0]);
        if (ins.op === "SetElem") writtenSeqs.add(ins.args[0]);
      } else if (ins.op === "AssertStdIter") {
        if (ins.args.length > 0) { elemSeqProducers.add(ins.args[0]); stdIterSeqs.add(ins.args[0]); }
      } else if (ins.op === "GetLen") {
        lenProducers.add(ins.args[0]);
      } else if (ins.op === "CharCodeAt" || ins.op === "StrCodePointAt" || ins.op === "StrCharAt" || ins.op === "StrElemAt" || ins.op === "StrSlice" || ins.op === "StrSubstring") {
        strProducers.add(ins.args[0]);
        if (ins.op !== "StrSlice") strictStrProducers.add(ins.args[0]);
      } else if (ins.op === "StrIndexOf" || ins.op === "StrLastIndexOf" || ins.op === "StrStartsEnds") {
        strProducers.add(ins.args[0]);
        strProducers.add(ins.args[1]);
        if (ins.op === "StrStartsEnds" && ins.extra.mode !== "includes") strictStrProducers.add(ins.args[0]);
      } else if (ins.op === "GetProp" || ins.op === "SetProp") {
        objProducers.add(ins.args[0]);
      } else if (ins.op === "CmpOp") {
        const i0 = fn.instrById.get(ins.args[0]);
        const i1 = fn.instrById.get(ins.args[1]);
        if (i0?.op === "ConstStr" || i0?.op === "TypeOf") { strProducers.add(ins.args[1]); strictStrProducers.add(ins.args[1]); }
        if (i1?.op === "ConstStr" || i1?.op === "TypeOf") { strProducers.add(ins.args[0]); strictStrProducers.add(ins.args[0]); }
        if (i0?.op === "TypeOf" && i1?.op === "ConstStr") {
          if (i1.extra.value === "string") { strProducers.add(i0.args[0]); strictStrProducers.add(i0.args[0]); }
          else if (i1.extra.value === "object" || i1.extra.value === "function") objProducers.add(i0.args[0]);
        }
        if (i1?.op === "TypeOf" && i0?.op === "ConstStr") {
          if (i0.extra.value === "string") { strProducers.add(i1.args[0]); strictStrProducers.add(i1.args[0]); }
          else if (i0.extra.value === "object" || i0.extra.value === "function") objProducers.add(i1.args[0]);
        }
      } else if (ins.op === "CallDirect") {
        const cs = c2cSigs.get(ins.extra.callee);
        if (cs) {
          cs.paramTypes.forEach((pt, idx) => {
            const aid = ins.args[idx];
            if (pt === STR_TYPE) strProducers.add(aid);
            else if (pt === SEQ_TYPE) { elemSeqProducers.add(aid); writtenSeqs.add(aid); }
            else if (pt === TypeKind.PLAIN_OBJ) objProducers.add(aid);
          });
        }
      }
    }
  }
  fn.hasDeopt = hasDeopt;

  // Apply strictObjFields hint on GetProp when no conflicting scalar/string/sequence consumer exists
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead || ins.op !== "GetProp" || !ins.extra.hintObj) continue;
      if (strProducers.has(ins.id) || elemSeqProducers.has(ins.id) || lenProducers.has(ins.id)) continue;
      let scalarUse = false;
      for (const b2 of fn.blocks) {
        for (const u of b2.instrs) {
          if (u.dead || !u.args.includes(ins.id)) continue;
          if (["BinOp", "BinOpI32Wrap", "BitOp", "MathIntrinsic", "NumPred"].includes(u.op) ||
              (u.op === "UnaryOp" && u.extra.op !== "!")) {
            scalarUse = true;
            break;
          }
        }
        if (scalarUse) break;
      }
      if (!scalarUse) objProducers.add(ins.id);
    }
  }

  // Bidirectional Phi category closure (propagates PLAIN_OBJ / STR_TYPE / SEQ_TYPE across loop Phis & ConstNull!)
  let catChanged = true;
  let catIter = 0;
  while (catChanged && catIter++ < 16) {
    catChanged = false;
    for (const b of fn.blocks) {
      for (const phi of b.phis) {
        if (phi.dead) continue;
        const ids = [phi.id, ...phi.extra.incomings.values()];
        const nonNullIds = ids.filter((id) => fn.instrById.get(id)?.op !== "ConstNull");
        for (const catSet of [objProducers, strProducers, strictStrProducers, elemSeqProducers]) {
          if (ids.some((id) => catSet.has(id))) {
            for (const id of nonNullIds) {
              if (!catSet.has(id)) {
                catSet.add(id);
                catChanged = true;
              }
            }
          }
        }
        for (const mutSet of [writtenSeqs, stdIterSeqs]) {
          if (mutSet.has(phi.id)) {
            for (const id of nonNullIds) {
              if (!mutSet.has(id)) {
                mutSet.add(id);
                catChanged = true;
              }
            }
          }
        }
      }
      for (const ins of b.instrs) {
        if (ins.dead) continue;
        if (ins.op === "CallSelf") {
          for (let ai = 0; ai < ins.args.length; ai++) {
            const pId = entryParamsByIdx[ai]?.id;
            const aId = ins.args[ai];
            const aIns = fn.instrById.get(aId);
            if (pId === undefined || aId === undefined) continue;
            for (const catSet of [objProducers, strProducers, elemSeqProducers]) {
              if (catSet.has(pId) && aIns?.op !== "ConstNull" && !catSet.has(aId)) { catSet.add(aId); catChanged = true; }
              if (catSet.has(aId) && !catSet.has(pId)) { catSet.add(pId); catChanged = true; }
            }
            for (const mutSet of [writtenSeqs, stdIterSeqs]) {
              if (mutSet.has(pId) && aIns?.op !== "ConstNull" && !mutSet.has(aId)) { mutSet.add(aId); catChanged = true; }
            }
          }
          continue;
        }
        if (ins.op !== "CmpOp") continue;
        const [a, c] = ins.args;
        const ia = fn.instrById.get(a);
        const ic = fn.instrById.get(c);
        if (strProducers.has(a) && ic?.op !== "ConstNull" && !strProducers.has(c)) { strProducers.add(c); catChanged = true; }
        if (strProducers.has(c) && ia?.op !== "ConstNull" && !strProducers.has(a)) { strProducers.add(a); catChanged = true; }
        if (objProducers.has(a) && ic?.op !== "ConstNull" && !objProducers.has(c)) { objProducers.add(c); catChanged = true; }
        if (objProducers.has(c) && ia?.op !== "ConstNull" && !objProducers.has(a)) { objProducers.add(a); catChanged = true; }
      }
    }
  }

  // Rewrite read-only bracket indexing `str[i]` on strictly-proven STR_TYPE values into StrElemAt
  let strElemRewritten = false;
  for (const id of [...strictStrProducers]) {
    if (elemSeqProducers.has(id) && !writtenSeqs.has(id) && !stdIterSeqs.has(id) && !objProducers.has(id)) {
      for (const b of fn.blocks) {
        for (const ins of b.instrs) {
          if (!ins.dead && ins.op === "GetElem" && ins.args[0] === id) {
            ins.op = "StrElemAt";
            strProducers.add(ins.id);
            fn.hasDeopt = true;
            strElemRewritten = true;
          }
        }
      }
      elemSeqProducers.delete(id);
    }
  }
  if (strElemRewritten) {
    let sc = true, si = 0;
    while (sc && si++ < 8) {
      sc = false;
      for (const b of fn.blocks) {
        for (const phi of b.phis) {
          if (phi.dead) continue;
          const ids = [phi.id, ...phi.extra.incomings.values()];
          if (ids.some((x) => strProducers.has(x))) {
            for (const x of ids) if (fn.instrById.get(x)?.op !== "ConstNull" && !strProducers.has(x)) { strProducers.add(x); sc = true; }
          }
        }
      }
    }
  }

  for (const id of strProducers) {
    if (elemSeqProducers.has(id) || objProducers.has(id)) {
      fn.fallbackOnly = true;
      fn.fallbackReason = "mixed str & seq/obj receiver";
      return;
    }
  }
  const seqProducers = new Set([...elemSeqProducers]);
  for (const id of lenProducers) {
    if (!strProducers.has(id)) seqProducers.add(id);
  }
  for (const id of seqProducers) {
    if (objProducers.has(id)) {
      fn.fallbackOnly = true;
      fn.fallbackReason = "mixed seq & prop receiver";
      return;
    }
  }

  const cmpElemIds = new Set();
  const boxedElemSeqs = new Set();
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (!ins.dead && ins.op === "CallComparator") { cmpElemIds.add(ins.args[1]); cmpElemIds.add(ins.args[2]); }
    }
  }
  if (cmpElemIds.size > 0) {
    let ceChanged = true, ceIter = 0;
    while (ceChanged && ceIter++ < 16) {
      ceChanged = false;
      for (const b of fn.blocks) {
        for (const phi of b.phis) {
          if (phi.dead) continue;
          const pIds = [phi.id, ...phi.extra.incomings.values()];
          if (pIds.some((x) => cmpElemIds.has(x))) {
            for (const x of pIds) if (!cmpElemIds.has(x)) { cmpElemIds.add(x); ceChanged = true; }
          }
        }
        for (const ins of b.instrs) {
          if (ins.dead) continue;
          if (ins.op === "GetElem" && (cmpElemIds.has(ins.id) || boxedElemSeqs.has(ins.args[0]))) {
            if (!boxedElemSeqs.has(ins.args[0])) { boxedElemSeqs.add(ins.args[0]); ceChanged = true; }
            if (!cmpElemIds.has(ins.id)) { cmpElemIds.add(ins.id); ceChanged = true; }
          } else if (ins.op === "SetElem" && (cmpElemIds.has(ins.args[2]) || boxedElemSeqs.has(ins.args[0]))) {
            if (!boxedElemSeqs.has(ins.args[0])) { boxedElemSeqs.add(ins.args[0]); ceChanged = true; }
            if (!cmpElemIds.has(ins.args[2])) { cmpElemIds.add(ins.args[2]); ceChanged = true; }
          }
        }
      }
    }
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (ins.dead) continue;
        if (["BinOp", "BinOpI32Wrap", "BitOp", "MathIntrinsic", "NumPred"].includes(ins.op) && ins.args.some((a) => cmpElemIds.has(a))) {
          fn.fallbackOnly = true; fn.fallbackReason = "boxed cmp elem in arith"; return;
        }
      }
    }
  }
  fn.writtenSeqs = writtenSeqs;
  fn.stdIterSeqs = stdIterSeqs;
  fn.boxedElemSeqs = boxedElemSeqs;

  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "Param") {
        if (ins.extra.isArgPresentFlag) {
          ins.type = TypeKind.BOOL; ins.own = OwnKind.UNBOXED;
        } else if (ins.extra.isCmpFnParam) {
          ins.type = CMP_FN_TYPE; ins.own = OwnKind.UNBOXED;
        } else if (cmpElemIds.has(ins.id)) {
          ins.type = BOXED_ELEM; ins.own = OwnKind.BORROWED;
        } else if (ins.extra.hasConstDefault && typeof ins.extra.defaultConst === "boolean") {
          ins.type = TypeKind.BOOL; ins.own = OwnKind.UNBOXED;
          let hasUseB = false, truthyOnlyB = true;
          for (const b2 of fn.blocks) {
            for (const p2 of b2.phis) if (!p2.dead && p2.args.includes(ins.id)) truthyOnlyB = false;
            for (const u of b2.instrs) {
              if (u.dead || !u.args.includes(ins.id)) continue;
              hasUseB = true;
              if (u.op !== "Branch" && !(u.op === "UnaryOp" && u.extra.op === "!")) truthyOnlyB = false;
            }
          }
          if (hasUseB && truthyOnlyB) ins.extra._truthyParam = true;
        } else if (ins.extra.hasConstDefault && typeof ins.extra.defaultConst === "string") {
          ins.type = STR_TYPE; ins.own = OwnKind.BORROWED;
        } else if (strProducers.has(ins.id)) {
          ins.type = STR_TYPE; ins.own = OwnKind.BORROWED;
        } else if (seqProducers.has(ins.id)) {
          ins.type = SEQ_TYPE; ins.own = OwnKind.BORROWED;
        } else if (objProducers.has(ins.id) || ins.extra.isThis) {
          ins.type = TypeKind.PLAIN_OBJ; ins.own = OwnKind.BORROWED;
        } else {
          const reach = new Set([ins.id]);
          let rChanged = true;
          while (rChanged) {
            rChanged = false;
            for (const b2 of fn.blocks) {
              for (const p2 of b2.phis) {
                if (p2.dead || reach.has(p2.id)) continue;
                for (const vid of p2.extra.incomings.values()) {
                  if (reach.has(vid)) { reach.add(p2.id); rChanged = true; break; }
                }
              }
              for (const u of b2.instrs) {
                if (u.dead || reach.has(u.id)) continue;
                if (u.op === "BinOp" && (u.extra.op === "+" || u.extra.op === "-")) {
                  const a0 = fn.instrById.get(u.args[0]);
                  const a1 = fn.instrById.get(u.args[1]);
                  if ((reach.has(u.args[0]) && a1?.op === "ConstI32") || (reach.has(u.args[1]) && a0?.op === "ConstI32")) {
                    reach.add(u.id); rChanged = true;
                  }
                }
              }
            }
          }
          let usedInt = false, usedIndexOrCmpOnly = true, hasIndexOrStep = false, usedFloat = false;
          for (const b2 of fn.blocks) {
            for (const p2 of b2.phis) {
              if (p2.dead || !reach.has(p2.id)) continue;
              for (const vid of p2.extra.incomings.values()) {
                if (reach.has(vid)) continue;
                const vin = fn.instrById.get(vid);
                if (!vin) continue;
                if (vin.op === "BitOp" || vin.op === "BinOpI32Wrap" || vin.op === "ConstI32" || vin.op === "GetLen" || vin.op === "CharCodeAt") usedInt = true;
                else if (vin.op === "ConstF64") usedFloat = true;
              }
            }
            for (const u of b2.instrs) {
              if (u.dead) continue;
              if (!u.args.some((aid) => reach.has(aid))) continue;
              if (u.op === "BitOp" || u.op === "BinOpI32Wrap") usedInt = true;
              else if ((u.op === "GetElem" || u.op === "SetElem" || u.op === "CharCodeAt" || u.op === "StrElemAt") && reach.has(u.args[1]) && !reach.has(u.args[0]) && (u.op !== "SetElem" || !reach.has(u.args[2]))) hasIndexOrStep = true;
              else if (u.op === "BinOp" && (u.extra.op === "+" || u.extra.op === "-") && reach.has(u.id)) hasIndexOrStep = true;
              else if (u.op === "CmpOp") {
                const oId = reach.has(u.args[0]) ? u.args[1] : u.args[0];
                const oIns = fn.instrById.get(oId);
                if (oIns && (oIns.op === "ConstI32" || oIns.op === "GetLen" || reach.has(oId))) hasIndexOrStep = true;
                else usedIndexOrCmpOnly = false;
              } else if (u.op === "CallSelf") {
                // Self-recursive passthrough (e.g. `ln(n.l, l, d + 1)`) counts as step/passthrough, not float-forcing!
                u.args.forEach((aid, ai) => {
                  if (reach.has(aid) && entryParamsByIdx[ai] && !reach.has(entryParamsByIdx[ai].id)) {
                    hasIndexOrStep = true;
                  }
                });
              } else if (u.op === "CallDirect") {
                const cs = c2cSigs.get(u.extra.callee);
                if (cs) {
                  u.args.forEach((aid, ai) => {
                    if (reach.has(aid)) {
                      if (cs.paramTypes[ai] === TypeKind.INT32) usedInt = true;
                      else if (cs.paramTypes[ai] === TypeKind.FLOAT64) usedFloat = true;
                    }
                  });
                } else usedIndexOrCmpOnly = false;
              } else if (u.op !== "Return") {
                usedIndexOrCmpOnly = false;
                if (u.op === "BinOp" && u.extra.op === "/") usedFloat = true;
                if (u.op === "BinOp" && (fn.instrById.get(u.args[0])?.op === "ConstF64" || fn.instrById.get(u.args[1])?.op === "ConstF64")) usedFloat = true;
                if (u.op === "MathIntrinsic" && u.extra.intrinsic !== "imul" && u.extra.intrinsic !== "clz32") usedFloat = true;
                if (u.op === "NumPred") usedFloat = true;
              }
            }
          }
          // R1b: Detect truthy-only boolean parameter (used strictly in Branch / UnaryOp(!)) -> JS_ToBool zero-deopt!
          let hasAnyUse = false, truthyUsesOnly = true;
          for (const b2 of fn.blocks) {
            for (const p2 of b2.phis) if (!p2.dead && p2.args.includes(ins.id) && !reach.has(p2.id)) truthyUsesOnly = false;
            for (const u of b2.instrs) {
              if (u.dead || !u.args.some((aid) => reach.has(aid))) continue;
              hasAnyUse = true;
              if (u.op !== "Branch" && !(u.op === "UnaryOp" && u.extra.op === "!")) truthyUsesOnly = false;
            }
          }
          if (hasAnyUse && truthyUsesOnly && !ins.extra.hasConstDefault && !ins.extra.hasDynDefault) {
            ins.type = TypeKind.BOOL;
            ins.extra._truthyParam = true;
            ins.own = OwnKind.UNBOXED;
          } else {
            const inferAsI32 = !usedFloat && (usedInt || (hasIndexOrStep && usedIndexOrCmpOnly));
            ins.type = inferAsI32 ? TypeKind.INT32 : TypeKind.FLOAT64;
            ins.own = OwnKind.UNBOXED;
          }
        }
      } else if (ins.op === "GetProp") {
        if (ins.extra.isBrandGuard) { ins.type = BOXED_ELEM; ins.own = OwnKind.BORROWED; }
        else if (strProducers.has(ins.id)) { ins.type = STR_TYPE; ins.own = OwnKind.BORROWED; }
        else if (seqProducers.has(ins.id)) { ins.type = SEQ_TYPE; ins.own = OwnKind.BORROWED; }
        else if (objProducers.has(ins.id)) { ins.type = TypeKind.PLAIN_OBJ; ins.own = OwnKind.BORROWED; }
        else if (ins.extra.hintBool) { ins.type = TypeKind.BOOL; ins.own = OwnKind.UNBOXED; }
        else { ins.type = TypeKind.FLOAT64; ins.own = OwnKind.UNBOXED; }
      }
    }
  }

  let changed = true, iter = 0;
  while (changed && iter++ < 28) {
    changed = false;
    for (const b of fn.blocks) {
      for (const phi of b.phis) {
        if (phi.dead) continue;
        let acc = TypeKind.BOTTOM;
        for (const vid of phi.extra.incomings.values()) {
          const vIns = fn.instrById.get(vid);
          if (!vIns || vIns.type === TypeKind.BOTTOM) continue;
          acc = joinUniversalTypes(acc, vIns.type);
        }
        if (acc !== TypeKind.BOTTOM && acc !== phi.type) {
          phi.type = acc;
          phi.own = isUnboxedType(acc) ? OwnKind.UNBOXED : OwnKind.BORROWED;
          changed = true;
        }
      }
      for (const ins of b.instrs) {
        if (ins.dead) continue;
        let nextTy = ins.type;
        switch (ins.op) {
          case "ConstUndef": nextTy = TypeKind.ANY_JS; break;
          case "ConstNull": nextTy = NULL_TYPE; break;
          case "ConstCmpFn": nextTy = CMP_FN_TYPE; break;
          case "ConstStr":
          case "TypeOf":
          case "StrFromCharCode":
          case "StrCharAt":
          case "StrElemAt":
          case "StrSlice":
          case "StrSubstring":
          case "ToStr": nextTy = STR_TYPE; break;
          case "ArrAlloc":
          case "NewTypedArray": nextTy = SEQ_TYPE; break;
          case "ConstGlobalObj":
          case "ConstGlobalLexObj":
          case "ObjAlloc": nextTy = TypeKind.PLAIN_OBJ; break;
          case "CallMethodKernel": nextTy = ins.extra.retHint || TypeKind.FLOAT64; break;
          case "ConstI32":
          case "GetLen":
          case "CharCodeAt":
          case "StrCodePointAt":
          case "StrIndexOf":
          case "StrLastIndexOf":
          case "AssertStdIter":
          case "BinOpI32Wrap": nextTy = TypeKind.INT32; break;
          case "ConstF64":
          case "CallComparator": nextTy = TypeKind.FLOAT64; break;
          case "NumPred":
          case "ArrayIsArray":
          case "StrStartsEnds": nextTy = TypeKind.BOOL; break;
          case "CallSelf": {
            let srt = TypeKind.BOTTOM;
            for (const b2 of fn.blocks) for (const i2 of b2.instrs) {
              if (!i2.dead && i2.op === "Return" && !i2.extra.implicitUndef) {
                const rt = fn.instrById.get(i2.args[0])?.type || TypeKind.BOTTOM;
                if (rt !== TypeKind.BOTTOM) srt = joinUniversalTypes(srt, rt);
              }
            }
            nextTy = srt === TypeKind.BOTTOM ? TypeKind.INT32 : srt;
            break;
          }
          case "CallDirect": {
            const cs = c2cSigs.get(ins.extra.callee);
            nextTy = cs ? (cs.retType === VOID_UNDEF ? TypeKind.INT32 : cs.retType) : TypeKind.ANY_JS;
            break;
          }
          case "GetElem": {
            if (cmpElemIds.has(ins.id)) { nextTy = BOXED_ELEM; break; }
            if (objProducers.has(ins.id)) { nextTy = TypeKind.PLAIN_OBJ; break; }
            if (strProducers.has(ins.id)) { nextTy = STR_TYPE; break; }
            if (seqProducers.has(ins.id)) { nextTy = SEQ_TYPE; break; }
            let hasUse = false, allBitUses = true;
            for (const b2 of fn.blocks) {
              for (const p2 of b2.phis) if (!p2.dead && p2.args.includes(ins.id)) allBitUses = false;
              for (const u of b2.instrs) {
                if (u.dead || !u.args.includes(ins.id)) continue;
                hasUse = true;
                if (u.op !== "BitOp" && u.op !== "BinOpI32Wrap" && !(u.op === "UnaryOp" && u.extra.op === "~")) allBitUses = false;
              }
            }
            if (hasUse && allBitUses) { ins.extra._bitI32Elem = true; nextTy = TypeKind.INT32; }
            else nextTy = TypeKind.FLOAT64;
            break;
          }
          case "ConstBool":
          case "CmpOp": nextTy = TypeKind.BOOL; break;
          case "BitOp": {
            if (ins.extra.op === ">>>") {
              const rhs = fn.instrById.get(ins.args[1]);
              nextTy = rhs && rhs.op === "ConstI32" && (rhs.extra.value & 31) > 0 ? TypeKind.INT32 : TypeKind.FLOAT64;
            } else nextTy = TypeKind.INT32;
            break;
          }
          case "UnaryOp": {
            const aTy = fn.instrById.get(ins.args[0])?.type || TypeKind.BOTTOM;
            if (ins.extra.op === "!") nextTy = TypeKind.BOOL;
            else if (ins.extra.op === "~") nextTy = TypeKind.INT32;
            else nextTy = aTy === TypeKind.INT32 ? TypeKind.INT32 : TypeKind.FLOAT64;
            break;
          }
          case "BinOp": {
            const lTy = fn.instrById.get(ins.args[0])?.type || TypeKind.BOTTOM;
            const rTy = fn.instrById.get(ins.args[1])?.type || TypeKind.BOTTOM;
            if (lTy === TypeKind.BOTTOM || rTy === TypeKind.BOTTOM) break;
            const isStrCoercible = (t) => t === STR_TYPE || t === TypeKind.INT32 || t === TypeKind.FLOAT64 || t === TypeKind.BOOL || t === NULL_TYPE;
            if (ins.extra.op === "+" && (lTy === STR_TYPE || rTy === STR_TYPE) && isStrCoercible(lTy) && isStrCoercible(rTy)) { nextTy = STR_TYPE; strProducers.add(ins.id); break; }
            const lIns = fn.instrById.get(ins.args[0]), rIns = fn.instrById.get(ins.args[1]);
            const lI = lTy === TypeKind.INT32 || lTy === TypeKind.BOOL, rI = rTy === TypeKind.INT32 || rTy === TypeKind.BOOL;
            const mulMayOverflowI32 = ins.extra.op === "*" && (
              (lIns?.op === "ConstI32" && Math.abs(lIns.extra.value) > 32767) ||
              (rIns?.op === "ConstI32" && Math.abs(rIns.extra.value) > 32767) ||
              lIns?.op === "BitOp" || rIns?.op === "BitOp");
            if (ins.extra.op === "/" || (lI && rI && mulMayOverflowI32)) nextTy = TypeKind.FLOAT64;
            else if (lI && rI) nextTy = TypeKind.INT32;
            else if ((lI || lTy === TypeKind.FLOAT64) && (rI || rTy === TypeKind.FLOAT64)) nextTy = TypeKind.FLOAT64;
            else nextTy = TypeKind.ANY_JS;
            break;
          }
          case "MathIntrinsic":
            nextTy = ins.extra.intrinsic === "imul" || ins.extra.intrinsic === "clz32" ? TypeKind.INT32 : TypeKind.FLOAT64;
            break;
          default: break;
        }
        if (nextTy !== TypeKind.BOTTOM && nextTy !== ins.type) {
          ins.type = nextTy;
          ins.own = isUnboxedType(nextTy) ? OwnKind.UNBOXED : OwnKind.BORROWED;
          changed = true;
        }
      }
    }
  }

  // P3 + P8b: Propagate non-numeric SetElem sequences (including pre-sized ArrAlloc) and upgrade pure value-forwarding GetProp/GetElem -> BOXED_ELEM!
  const _isTbcInferEarly = Boolean(typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true);
  const nonNumSetSeqs = new Set();
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead || ins.op !== "SetElem") continue;
      const vt = fn.instrById.get(ins.args[2])?.type;
      if (vt && vt !== TypeKind.INT32 && vt !== TypeKind.FLOAT64) {
        nonNumSetSeqs.add(ins.args[0]);
      }
    }
  }
  const propagateNonNumSeqs = () => {
    if (nonNumSetSeqs.size === 0) return;
    let bChanged = true;
    while (bChanged) {
      bChanged = false;
      for (const b of fn.blocks) {
        for (const phi of b.phis) {
          if (phi.dead || !nonNumSetSeqs.has(phi.id)) continue;
          for (const vid of phi.extra.incomings.values()) {
            if (!nonNumSetSeqs.has(vid)) { nonNumSetSeqs.add(vid); bChanged = true; }
          }
        }
        for (const ins of b.instrs) {
          if (ins.dead || ins.op !== "CallSelf") continue;
          for (let ai = 0; ai < ins.args.length; ai++) {
            const pId = entryParamsByIdx[ai]?.id;
            if (pId !== undefined && nonNumSetSeqs.has(pId) && !nonNumSetSeqs.has(ins.args[ai])) {
              nonNumSetSeqs.add(ins.args[ai]);
              bChanged = true;
            }
          }
        }
      }
    }
    for (const sid of nonNumSetSeqs) {
      const defIns = fn.instrById.get(sid);
      if (defIns && !(defIns.op === "ArrAlloc" && !defIns.extra.preSized) && defIns.op !== "NewTypedArray") {
        boxedElemSeqs.add(sid);
      }
    }
  };
  propagateNonNumSeqs();
  if (_isTbcInferEarly) {
    let p8bChanged = true;
    while (p8bChanged) {
      p8bChanged = false;
      for (const b of fn.blocks) {
        for (const ins of b.instrs) {
          const isBoxParam = ins.op === "Param" && !ins.extra.isThis && !ins.extra.isArgPresentFlag &&
            !ins.extra.isCmpFnParam && !ins.extra.hasConstDefault && !ins.extra.hasDynDefault &&
            !ins.extra._nullishDef && !ins.extra._nullableOptParam;
          if (ins.dead || (ins.op !== "GetProp" && ins.op !== "GetElem" && !isBoxParam) || ins.type !== TypeKind.FLOAT64) continue;
          if (ins.op === "GetProp" && ins.extra.isBrandGuard) continue;
          let hasCons = false, onlyBoxFwd = true;
          const setElemDsts = [];
          for (const b2 of fn.blocks) {
            for (const p2 of b2.phis) {
              if (!p2.dead && p2.args.includes(ins.id)) { onlyBoxFwd = false; break; }
            }
            if (!onlyBoxFwd) break;
            for (const u of b2.instrs) {
              if (u.dead || !u.args.includes(ins.id)) continue;
              hasCons = true;
              let okT = u.op === "Branch" || (u.op === "UnaryOp" && u.extra.op === "!") || u.op === "ArrayIsArray" ||
                        (u.op === "ArrAlloc" && !u.extra.preSized) ||
                        (u.op === "ObjAlloc" && (!u.extra.hasCtorArg || u.args.slice(0, -1).includes(ins.id)));
              if (!okT && u.op === "SetProp" && u.args[1] === ins.id && u.args[0] !== ins.id) {
                okT = ins.op === "GetProp" || nonNumSetSeqs.has(ins.args[0]) || boxedElemSeqs.has(ins.args[0]);
              }
              if (!okT && u.op === "SetElem" && u.args[2] === ins.id && u.args[0] !== ins.id && u.args[1] !== ins.id) {
                const dSeq = u.args[0], dDef = fn.instrById.get(dSeq);
                let canBox = nonNumSetSeqs.has(dSeq) || boxedElemSeqs.has(dSeq) || dDef?.op === "ArrAlloc";
                if (!canBox && isBoxParam && dDef?.op !== "NewTypedArray" && !fn.stdIterSeqs.has(dSeq)) {
                  canBox = true;
                  for (const b3 of fn.blocks) {
                    for (const u3 of b3.instrs) {
                      if (u3.dead || u3.args[0] !== dSeq) continue;
                      if (u3.op === "GetElem" && (u3.type === TypeKind.INT32 || u3.type === TypeKind.FLOAT64)) canBox = false;
                      else if (u3.op === "SetElem" && u3.args[2] !== ins.id) {
                        const ovt = fn.instrById.get(u3.args[2])?.type;
                        if (ovt === TypeKind.INT32 || ovt === TypeKind.FLOAT64) canBox = false;
                      }
                    }
                  }
                }
                if (canBox) { okT = true; setElemDsts.push(dSeq); }
              }
              if (!okT) { onlyBoxFwd = false; break; }
            }
            if (!onlyBoxFwd) break;
          }
          if (hasCons && onlyBoxFwd) {
            ins.type = BOXED_ELEM;
            ins.own = OwnKind.BORROWED;
            p8bChanged = true;
            let addedSeq = false;
            for (const dSeq of setElemDsts) {
              if (!nonNumSetSeqs.has(dSeq)) { nonNumSetSeqs.add(dSeq); addedSeq = true; }
            }
            if (ins.op === "GetElem" && fn.writtenSeqs.has(ins.args[0]) && !nonNumSetSeqs.has(ins.args[0])) {
              nonNumSetSeqs.add(ins.args[0]);
              addedSeq = true;
            }
            if (addedSeq) propagateNonNumSeqs();
          }
        }
      }
    }
  }

  // P8a: In TBC mode, upgrade hoisted ConstUndef that flows strictly into PLAIN_OBJ Phis / CmpOp / Return into ConstNull({ isUndef: true })
  if (typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true) {
    let upgradedUndef = false;
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (ins.dead || ins.op !== "ConstUndef") continue;
        let hasObjPeer = false, badConsumer = false;
        for (const ub of fn.blocks) {
          for (const up of ub.phis) {
            if (up.dead || !up.args.includes(ins.id)) continue;
            for (const aid of up.args) {
              if (aid === ins.id || aid === up.id) continue;
              const aty = fn.instrById.get(aid)?.type || fn.findPhiById?.(aid)?.type;
              if (aty === TypeKind.PLAIN_OBJ || aty === NULL_TYPE) hasObjPeer = true;
              else if (aty && aty !== TypeKind.ANY_JS && aty !== TypeKind.BOTTOM) badConsumer = true;
            }
          }
          for (const ui of ub.instrs) {
            if (ui.dead || !ui.args.includes(ins.id)) continue;
            if (ui.op === "CmpOp") {
              const other = ui.args[0] === ins.id ? ui.args[1] : ui.args[0];
              const oty = fn.instrById.get(other)?.type;
              if (oty === TypeKind.PLAIN_OBJ || oty === NULL_TYPE) hasObjPeer = true;
              else badConsumer = true;
            } else if (ui.op === "Branch" || ui.op === "Return" || (ui.op === "SetProp" && ui.args[1] === ins.id) || ui.op === "ObjAlloc") {
              // compatible with PLAIN_OBJ ConstNull(isUndef)
            } else {
              badConsumer = true;
            }
          }
        }
        if (hasObjPeer && !badConsumer) {
          ins.op = "ConstNull";
          ins.extra.isUndef = true;
          ins.type = NULL_TYPE;
          upgradedUndef = true;
        }
      }
    }
    if (upgradedUndef) {
      for (const b of fn.blocks) {
        for (const p of b.phis) if (!p.dead && p.type === TypeKind.ANY_JS) p.type = TypeKind.BOTTOM;
        for (const ins of b.instrs) if (!ins.dead && ins.type === TypeKind.ANY_JS && ins.op !== "ConstUndef") ins.type = TypeKind.BOTTOM;
      }
      inferUniversalTypes(fn, c2cSigs);
      return;
    }
  }
  // P8: Enable _coerceStrParam on STR_TYPE parameters whose uses are strictly string concatenation or ToStr (TBC mode)
  const _isTbcInfer = Boolean(typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true);
  for (const pIns of (_isTbcInfer ? (fn.blocks[0]?.instrs || []) : [])) {
    if (!pIns || pIns.dead || pIns.op !== "Param" || pIns.extra.isThis || pIns.extra.isArgPresentFlag || pIns.extra.isCmpFnParam) continue;
    if (pIns.type !== STR_TYPE && pIns.type !== TypeKind.FLOAT64 && pIns.type !== TypeKind.INT32) continue;
    if (pIns.extra.hasConstDefault && typeof pIns.extra.defaultConst !== "string") continue;
    let onlyConcat = true, sawConcat = false;
    for (const b of fn.blocks) {
      for (const phi of b.phis) {
        if (!phi.dead && phi.args.includes(pIns.id)) onlyConcat = false;
      }
      for (const ins of b.instrs) {
        if (ins.dead || !ins.args.includes(pIns.id)) continue;
        if (ins.op === "ToStr" || (ins.op === "BinOp" && ins.extra.op === "+" && ins.type === STR_TYPE)) {
          sawConcat = true;
        } else if (ins.op === "CallSelf" && ins.args[pIns.extra.index] === pIns.id && ins.args.filter((x) => x === pIns.id).length === 1) {
          // recursive pass-through (e.g. GeneratePayloadTree(depth - 1, tag))!
        } else {
          onlyConcat = false;
        }
      }
    }
    if (onlyConcat && sawConcat) {
      pIns.type = STR_TYPE;
      pIns.own = OwnKind.BORROWED;
      pIns.extra._coerceStrParam = true;
    }
  }
  // (P8b moved above alongside P3 so SetElem / pre-sized ArrAlloc sync boxedElemSeqs cleanly)
  // P4: Enable _nullableOptParam on PLAIN_OBJ / STR_TYPE / SEQ_TYPE optional parameters whose uses treat undefined identically to null
  for (const pIns of entryParamsByIdx) {
    if (pIns && pIns.extra._nullableOptCand && (pIns.type === TypeKind.PLAIN_OBJ || pIns.type === STR_TYPE || pIns.type === SEQ_TYPE)) {
      pIns.extra._nullableOptParam = true;
    }
  }

  // P1a: Mark INT32 UnaryOp("-") whose results are strictly consumed by 32-bit ToInt32 ops (`a & -(b & 1)`)
  const isToI32Consumer = (u, vid) => {
    if (u.op === "BitOp") return true;
    if (u.op === "UnaryOp" && (u.extra.op === "~" || (u.extra.op === "-" && u.extra._bitNegWrap))) return true;
    if (u.op === "MathIntrinsic" && (u.extra.intrinsic === "imul" || u.extra.intrinsic === "clz32")) return true;
    if (u.op === "BinOpI32Wrap" && (u.extra.op === "+" || u.extra.op === "-")) return true;
    if (u.op === "CallDirect") {
      const cs = c2cSigs.get(u.extra.callee);
      if (!cs || !cs.bitOnlyParams) return false;
      for (let ai = 0; ai < u.args.length; ai++) {
        if (u.args[ai] === vid && !cs.bitOnlyParams[ai]) return false;
      }
      return true;
    }
    return false;
  };
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead || ins.op !== "UnaryOp" || ins.extra.op !== "-" || ins.type !== TypeKind.INT32) continue;
      let hasU = false, okU = true;
      for (const b2 of fn.blocks) {
        for (const p2 of b2.phis) if (!p2.dead && p2.args.includes(ins.id)) okU = false;
        for (const u of b2.instrs) {
          if (u.dead || !u.args.includes(ins.id)) continue;
          hasU = true;
          if (!isToI32Consumer(u, ins.id)) okU = false;
        }
      }
      if (hasU && okU) ins.extra._bitNegWrap = true;
    }
  }

  // P1b: Mark INT32 Params used strictly in 32-bit ToInt32 ops (_bitOnlyParam) and BoolOrNumber Params (_allowBoolNum)
  for (const b of fn.blocks) {
    for (const pIns of b.instrs) {
      if (pIns.dead || pIns.op !== "Param" || pIns.extra.isArgPresentFlag || pIns.extra.isCmpFnParam) continue;
      if (pIns.type !== TypeKind.INT32 && pIns.type !== TypeKind.FLOAT64) continue;
      const web = new Set([pIns.id]);
      let wc = true;
      while (wc) {
        wc = false;
        for (const b2 of fn.blocks) {
          for (const phi of b2.phis) {
            if (phi.dead || web.has(phi.id)) continue;
            for (const vid of phi.extra.incomings.values()) {
              if (web.has(vid)) { web.add(phi.id); wc = true; break; }
            }
          }
        }
      }
      if (pIns.type === TypeKind.INT32) {
        let phisAllI32 = true;
        for (const wid of web) {
          if (wid !== pIns.id && fn.instrById.get(wid)?.type !== TypeKind.INT32) phisAllI32 = false;
        }
        let hasBitUse = false, allBit = phisAllI32;
        if (allBit) {
          for (const b2 of fn.blocks) {
            for (const u of b2.instrs) {
              if (u.dead) continue;
              for (let ai = 0; ai < u.args.length; ai++) {
                if (web.has(u.args[ai])) {
                  hasBitUse = true;
                  if (!isToI32Consumer(u, u.args[ai])) allBit = false;
                }
              }
            }
          }
        }
        if (hasBitUse && allBit) {
          pIns.extra._bitOnlyParam = true;
          continue;
        }
      }
      let hasNumUse = false, boolSafe = true;
      for (const b2 of fn.blocks) {
        for (const u of b2.instrs) {
          if (u.dead || !u.args.some((a) => web.has(a))) continue;
          hasNumUse = true;
          if ((u.op === "CmpOp" && (u.extra.op === "===" || u.extra.op === "!==")) ||
              u.op === "TypeOf" || u.op === "NumPred" || u.op === "ArrayIsArray" ||
              u.op === "Return" || u.op === "ReturnAgg" || u.op === "CallComparator" || u.op === "CallSelf" || u.op === "CallMethodKernel" ||
              (u.op === "SetProp" && web.has(u.args[1])) ||
              (u.op === "SetElem" && web.has(u.args[2]))) {
            boolSafe = false;
            break;
          }
          if (u.op === "CallDirect") {
            const cs = c2cSigs.get(u.extra.callee);
            if (!cs || !cs.allowBoolParams) { boolSafe = false; break; }
            for (let ai = 0; ai < u.args.length; ai++) {
              if (web.has(u.args[ai]) && !cs.allowBoolParams[ai] && !cs.bitOnlyParams?.[ai]) { boolSafe = false; break; }
            }
            if (!boolSafe) break;
          }
        }
        if (!boolSafe) break;
      }
      if (hasNumUse && boolSafe) pIns.extra._allowBoolNum = true;
    }
  }
}

function hasAnyLoopHeader(fn) {
  for (const b of fn.blocks) if (b.isLoopHeader) return true;
  return false;
}

function computeLoopBodyWeight(fn) {
  let w = 0;
  for (const b of fn.blocks) {
    if (b.loopDepth > 0) w += b.instrs.filter((i) => !i.dead).length;
  }
  if (w === 0 && fn.hasCallSelf) {
    for (const b of fn.blocks) w += b.instrs.filter((i) => !i.dead).length;
  }
  return Math.max(1, Math.min(256, w));
}

function computeStraightLineWork(fn) {
  let ops = 0;
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (["BinOp","BinOpI32Wrap","BitOp","MathIntrinsic","NumPred","GetElem","SetElem","GetProp","SetProp","CharCodeAt","StrCodePointAt","StrCharAt","StrElemAt","StrSlice","StrSubstring","StrIndexOf","StrLastIndexOf","StrStartsEnds","StrFromCharCode","ToStr","ObjAlloc","ArrAlloc","NewTypedArray","CallDirect","CallSelf","CallComparator","CallMethodKernel"].includes(ins.op)) ops++;
    }
  }
  return ops;
}

// P0: Disjoint-receiver alias-safe Property Scalar Promotion (SROA)
function selectSroaProperties(fn, c2cSigs = new Map()) {
  const entryIds = new Set();
  if (fn.blocks.length === 0) return new Map();
  for (const ins of fn.blocks[0].instrs) {
    if (!ins.dead && ins.op === "Param" && ins.type === TypeKind.PLAIN_OBJ) entryIds.add(ins.id);
  }
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (!ins.dead && ins.op === "CallMethodKernel") return new Map();
    }
  }
  // Abort SROA on recursive functions or if any CallDirect passes a PLAIN_OBJ (could alias & mutate properties inside callee)
  if (fn.hasCallSelf) return new Map();
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (!ins.dead && ins.op === "CallDirect") {
        const cs = c2cSigs.get(ins.extra.callee);
        if (!cs || cs.paramTypes.some((t) => t === TypeKind.PLAIN_OBJ)) return new Map();
      }
    }
  }
  const propReceivers = new Map(); // prop -> Set(objId)
  const propInfo = new Map(); // `${objId}:${prop}` -> { objId, prop, valType, hasWrite, loopTouches }
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead || (ins.op !== "GetProp" && ins.op !== "SetProp")) continue;
      const prop = ins.extra.prop;
      const objId = ins.args[0];
      if (!propReceivers.has(prop)) propReceivers.set(prop, new Set());
      propReceivers.get(prop).add(objId);
      if (!entryIds.has(objId)) continue;
      const key = `${objId}:${prop}`;
      let rec = propInfo.get(key);
      if (!rec) {
        rec = { sid: propInfo.size, objId, prop, valType: TypeKind.BOTTOM, hasWrite: false, loopTouches: 0, unsafe: false };
        propInfo.set(key, rec);
      }
      if (b.loopDepth > 0) rec.loopTouches++;
      if (ins.op === "GetProp") {
        if (ins.type === SEQ_TYPE) rec.unsafe = true;
        else rec.valType = joinUniversalTypes(rec.valType, ins.type);
      } else {
        rec.hasWrite = true;
        const vTy = fn.instrById.get(ins.args[1])?.type || TypeKind.BOTTOM;
        const promoted = vTy === TypeKind.INT32 ? TypeKind.FLOAT64 : vTy;
        rec.valType = joinUniversalTypes(rec.valType, promoted);
      }
    }
  }
  const res = new Map();
  for (const [key, rec] of propInfo.entries()) {
    if (rec.unsafe || rec.loopTouches === 0 || !rec.hasWrite) continue;
    if (propReceivers.get(rec.prop)?.size !== 1) continue; // Disjoint-receiver alias safety!
    if (rec.valType !== TypeKind.FLOAT64 && rec.valType !== TypeKind.BOOL && rec.valType !== TypeKind.PLAIN_OBJ && rec.valType !== STR_TYPE) continue;
    res.set(key, rec);
  }
  return res;
}

const AGG_RET = "AggReturn";
function computeFunctionC2CSig(fn) {
  const paramTypes = [];
  const bitOnlyParams = [];
  const allowBoolParams = [];
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (!ins.dead && ins.op === "Param") {
        paramTypes[ins.extra.index] = ins.type;
        bitOnlyParams[ins.extra.index] = Boolean(ins.extra._bitOnlyParam);
        allowBoolParams[ins.extra.index] = Boolean(ins.extra._allowBoolNum || ins.extra._bitOnlyParam);
      }
    }
  }
  if (paramTypes.some((t) => !t || t === TypeKind.BOTTOM || t === TypeKind.ANY_JS)) return null;
  let retType = VOID_UNDEF;
  let sawExplicit = false, sawImplicit = false, aggMeta = null;
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "ReturnAgg") {
        if (sawExplicit && retType !== AGG_RET) return null;
        sawExplicit = true;
        retType = AGG_RET;
        const fTypes = ins.args.slice(0, ins.extra.fieldCount).map((id) => fn.instrById.get(id)?.type || TypeKind.BOTTOM);
        if (fTypes.some((t) => t === TypeKind.BOTTOM || t === TypeKind.ANY_JS)) return null;
        if (!aggMeta) {
          aggMeta = { isTuple: Boolean(ins.extra.isTuple), keys: [...ins.extra.keys], fieldTypes: fTypes };
        } else {
          if (aggMeta.isTuple !== Boolean(ins.extra.isTuple) || aggMeta.keys.join(",") !== ins.extra.keys.join(",")) return null;
          for (let i = 0; i < fTypes.length; i++) {
            aggMeta.fieldTypes[i] = joinUniversalTypes(aggMeta.fieldTypes[i], fTypes[i]);
            if (aggMeta.fieldTypes[i] === TypeKind.ANY_JS) return null;
          }
        }
      } else if (ins.op === "Return") {
        if (aggMeta) return null;
        if (ins.extra.implicitUndef) sawImplicit = true;
        else {
          sawExplicit = true;
          const rt = fn.instrById.get(ins.args[0])?.type || TypeKind.BOTTOM;
          retType = retType === VOID_UNDEF ? rt : joinUniversalTypes(retType, rt);
        }
      }
    }
  }
  if (sawExplicit && sawImplicit) return null;
  if (sawExplicit && retType !== AGG_RET && (retType === TypeKind.BOTTOM || retType === TypeKind.ANY_JS)) return null;
  return { paramTypes, retType, aggMeta, bitOnlyParams, allowBoolParams };
}

const isStressAdmission = () => (typeof globalThis !== 'undefined' && (globalThis.__TALARIA_STRESS_ADMISSION === true || (typeof process !== 'undefined' && process && process.env && process.env.TALARIA_STRESS_ADMISSION === '1')));
const getMinSlWork = () => isStressAdmission() ? 1 : 96;
function isProfitableLoopFreeCandidate(fn) {
  const slWork = computeStraightLineWork(fn);
  if (isStressAdmission()) return slWork >= 1;
  if (slWork < 48) return false;
  let hasObjParam = false;
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "Param") {
        if (ins.type === BOXED_ELEM) return false;
        if (ins.type === TypeKind.PLAIN_OBJ) hasObjParam = true;
      }
      if (ins.op === "SetProp" || ins.op === "ObjAlloc" || ins.op === "ArrAlloc" ||
          ins.op === "NewTypedArray" || ins.op === "ReturnAgg" || ins.op === "ToStr") return false;
      if (ins.op === "BinOp" && ins.type === STR_TYPE) return false;
    }
  }
  if (hasObjParam && slWork < 120) return false;
  return true;
}
function hasProfitableHotPayload(fn) {
  let loopHeaders = 0, inLoopReturns = 0, f64Ops = 0, mathOps = 0, aluOps = 0;
  let elemReads = 0, elemWrites = 0, propWrites = 0, allocs = 0, calls = 0, strOps = 0;
  const hasLoops = hasAnyLoopHeader(fn);
  for (const b of fn.blocks) {
    if (b.isLoopHeader) loopHeaders++;
    if (hasLoops && b.loopDepth <= 0) continue;
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "Return" || ins.op === "ReturnAgg") inLoopReturns++;
      else if (ins.op === "MathIntrinsic" || ins.op === "NumPred") mathOps++;
      else if (ins.op === "BinOp" || ins.op === "BinOpI32Wrap" || ins.op === "BitOp") {
        if (ins.type === TypeKind.FLOAT64) f64Ops++;
        else if (ins.type === STR_TYPE) strOps++;
        else aluOps++;
      } else if (ins.op === "GetElem" || ins.op === "CharCodeAt" || ins.op === "StrCharAt" || ins.op === "StrCodePointAt" || ins.op === "StrElemAt") elemReads++;
      else if (ins.op === "SetElem") elemWrites++;
      else if (ins.op === "SetProp") propWrites++;
      else if (ins.op === "ObjAlloc" || ins.op === "ArrAlloc" || ins.op === "NewTypedArray") allocs++;
      else if (ins.op === "CallDirect" || ins.op === "CallComparator" || ins.op === "CallMethodKernel") calls++;
      else if (ins.op.startsWith("Str") || ins.op === "ToStr") strOps++;
    }
  }
  const netAlu = hasLoops ? Math.max(0, aluOps - loopHeaders) : aluOps;
  const dataPayload = f64Ops + mathOps + netAlu + elemReads + elemWrites + allocs + strOps;
  if (dataPayload === 0 && (calls === 0 || propWrites >= 8)) return false;
  if (hasLoops && !fn.hasCallSelf && inLoopReturns > 0 && elemWrites === 0 && allocs === 0 && calls === 0 && mathOps === 0 && strOps === 0 && dataPayload <= 3) {
    return false;
  }
  return true;
}

function validateCompiledFunction(fn, c2cSigs = new Map(), requireHotWork = true, checkParamAnchors = requireHotWork) {
  if (fn.fallbackOnly) return false;
  if (requireHotWork) {
    if (!hasAnyLoopHeader(fn)) {
      if (!fn.hasCallSelf) {
        if (!isProfitableLoopFreeCandidate(fn)) return false;
      } else if (!isStressAdmission()) {
        if (!hasProfitableHotPayload(fn)) return false;
        let sawObjAlloc = false, sawArrAlloc = false;
        for (const b of fn.blocks) {
          for (const ins of b.instrs) {
            if (ins.dead) continue;
            if (ins.op === "SetProp") return false;
            if (ins.op === "ObjAlloc") sawObjAlloc = true;
            if (ins.op === "ArrAlloc") sawArrAlloc = true;
          }
        }
        if (sawObjAlloc && sawArrAlloc) return false;
      }
    } else if (!isStressAdmission() && !fn.hasCallSelf) {
      if (!hasProfitableHotPayload(fn)) return false;
    }
  }
  const okType = (t) =>
    t === TypeKind.INT32 || t === TypeKind.FLOAT64 || t === TypeKind.BOOL ||
    t === TypeKind.PLAIN_OBJ || t === NULL_TYPE || t === SEQ_TYPE || t === STR_TYPE ||
    t === BOXED_ELEM || t === CMP_FN_TYPE;
  const selfParams = [];
  if (fn.hasCallSelf) {
    for (const ins of fn.blocks[0]?.instrs || []) if (!ins.dead && ins.op === "Param") selfParams[ins.extra.index] = ins.type;
  }
  for (const b of fn.blocks) {
    for (const phi of b.phis) if (!phi.dead && !okType(phi.type)) return false;
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "ConstUndef") return false;
      if (ins.op === "ConstNull" && ins.extra.isUndef) {
        for (const cb of fn.blocks) {
          for (const cp of cb.phis) {
            if (!cp.dead && cp.args.includes(ins.id) && (cp.type === STR_TYPE || cp.type === SEQ_TYPE)) return false;
          }
          for (const ci of cb.instrs) {
            if (ci.dead || !ci.args.includes(ins.id)) continue;
            if ((ci.op === "BinOp" && ci.type === STR_TYPE) || ci.op === "ToStr" || ci.op.startsWith("Str") || ci.op === "CharCodeAt") return false;
            if ((ci.op === "GetLen" || ci.op === "GetElem" || ci.op === "SetElem") && ci.args[0] === ins.id) return false;
          }
        }
      }
      if (ins.op === "ConstGlobalObj" || ins.op === "ConstGlobalLexObj") {
        if (ins.type !== TypeKind.PLAIN_OBJ) return false;
        continue;
      }
      if (ins.op === "GuardProto") {
        if (ins.args.length !== 2 || fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ || fn.instrById.get(ins.args[1])?.type !== TypeKind.PLAIN_OBJ) return false;
        continue;
      }
      if (ins.op === "CallMethodKernel") {
        const minL = ins.extra.isPrivateFn ? 2 : 1;
        const maxL = ins.extra.isPrivateFn ? 18 : 17;
        if (ins.args.length < minL || ins.args.length > maxL || fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ) return false;
        if (ins.extra.isPrivateFn && fn.instrById.get(ins.args[ins.args.length - 1])?.type !== TypeKind.PLAIN_OBJ) return false;
        const userArgs = ins.extra.isPrivateFn ? ins.args.slice(1, -1) : ins.args.slice(1);
        if (userArgs.some((a) => { const t = fn.instrById.get(a)?.type; return t !== NULL_TYPE && !okType(t); })) return false;
        if (ins.type !== VOID_UNDEF && !okType(ins.type)) return false;
        continue;
      }
      if (ins.op === "ObjAlloc") {
        const fCnt = ins.extra.hasCtorArg ? ins.args.length - 1 : ins.args.length;
        if (ins.extra.isTuple || ins.type !== TypeKind.PLAIN_OBJ || fCnt < 0 || fCnt > 16 || fCnt !== ins.extra.keys?.length) return false;
        if (ins.extra.hasCtorArg && fn.instrById.get(ins.args[fCnt])?.type !== TypeKind.PLAIN_OBJ) return false;
        if (ins.args.some((a) => !okType(fn.instrById.get(a)?.type))) return false;
        continue;
      }
      if (ins.op === "ArrAlloc") {
        if (ins.type !== SEQ_TYPE) return false;
        if (ins.extra.preSized) {
          if (ins.args.length !== 1) return false;
          const lt = fn.instrById.get(ins.args[0])?.type;
          if (lt !== TypeKind.INT32 && lt !== TypeKind.FLOAT64) return false;
          continue;
        }
        if (ins.args.length > 16 || ins.args.some((a) => !okType(fn.instrById.get(a)?.type))) return false;
        continue;
      }
      if (ins.op === "NewTypedArray") {
        if (ins.type !== SEQ_TYPE || ins.args.length !== 1) return false;
        const at = fn.instrById.get(ins.args[0])?.type;
        if (at !== TypeKind.INT32 && at !== TypeKind.FLOAT64 && at !== SEQ_TYPE && at !== TypeKind.PLAIN_OBJ && at !== BOXED_ELEM) return false;
        continue;
      }
      if (ins.op === "ToStr") {
        if (ins.type !== STR_TYPE || ins.args.length !== 1) return false;
        const at = fn.instrById.get(ins.args[0])?.type;
        if (at !== STR_TYPE && at !== TypeKind.INT32 && at !== TypeKind.FLOAT64 && at !== TypeKind.BOOL && at !== NULL_TYPE) return false;
        continue;
      }
      if (ins.op === "CallDirect" || ins.op === "CallSelf") {
        const pList = ins.op === "CallSelf" ? selfParams : c2cSigs.get(ins.extra.callee)?.paramTypes;
        if (!pList || pList.length !== ins.args.length) return false;
        for (let i = 0; i < ins.args.length; i++) {
          const at = fn.instrById.get(ins.args[i])?.type, pt = pList[i];
          if (at !== pt &&
              !(pt === TypeKind.FLOAT64 && at === TypeKind.INT32) &&
              !(pt === TypeKind.PLAIN_OBJ && at === NULL_TYPE) &&
              !(pt === STR_TYPE && at === NULL_TYPE) &&
              !(pt === SEQ_TYPE && at === NULL_TYPE)) return false;
        }
        continue;
      }
      if (ins.op === "CallComparator") {
        if (fn.instrById.get(ins.args[0])?.type !== CMP_FN_TYPE) return false;
        const t1 = fn.instrById.get(ins.args[1])?.type, t2 = fn.instrById.get(ins.args[2])?.type;
        if (!okType(t1) || !okType(t2) || t1 === SEQ_TYPE || t2 === SEQ_TYPE || t1 === STR_TYPE || t2 === STR_TYPE) return false;
        continue;
      }
      if (ins.type === TypeKind.ANY_JS || ins.type === TypeKind.BOTTOM) {
        if (!["Jump", "Branch", "Return", "ReturnAgg", "Deopt", "SetElem", "SetProp", "AssertStdIter", "GuardProto", "CallMethodKernel", "CallSelf"].includes(ins.op)) return false;
      }
      const isNumTy = (t) => t === TypeKind.INT32 || t === TypeKind.FLOAT64;
      const isNumOrBool = (t) => isNumTy(t) || t === TypeKind.BOOL;
      if (ins.op === "CmpOp") {
        const lTy = fn.instrById.get(ins.args[0])?.type, rTy = fn.instrById.get(ins.args[1])?.type;
        const eqOnly = ins.extra.op === "===" || ins.extra.op === "!==" || ins.extra.op === "==" || ins.extra.op === "!=";
        if (isNumTy(lTy) && isNumTy(rTy)) continue;
        if (lTy === TypeKind.BOOL && rTy === TypeKind.BOOL && eqOnly) continue;
        if (lTy === CMP_FN_TYPE && rTy === CMP_FN_TYPE && eqOnly) continue;
        if (((isNumOrBool(lTy) && rTy === NULL_TYPE) || (lTy === NULL_TYPE && isNumOrBool(rTy))) && eqOnly) continue;
        if ((lTy === STR_TYPE || lTy === NULL_TYPE) && (rTy === STR_TYPE || rTy === NULL_TYPE) && (lTy === STR_TYPE || rTy === STR_TYPE || eqOnly)) continue;
        if ((lTy === TypeKind.PLAIN_OBJ || lTy === NULL_TYPE) && (rTy === TypeKind.PLAIN_OBJ || rTy === NULL_TYPE) && eqOnly) continue;
        if ((lTy === SEQ_TYPE || lTy === NULL_TYPE) && (rTy === SEQ_TYPE || rTy === NULL_TYPE) && eqOnly) continue;
        return false;
      }
      if (ins.op === "AssertStdIter") { if (ins.args.length > 0 && fn.instrById.get(ins.args[0])?.type !== SEQ_TYPE) return false; continue; }
      if (ins.op === "GetElem" || ins.op === "SetElem") {
        if (fn.instrById.get(ins.args[0])?.type !== SEQ_TYPE) return false;
        if (ins.op !== "AssertStdIter" && !isNumTy(fn.instrById.get(ins.args[1])?.type)) return false;
        if (ins.op === "SetElem") {
          const vt = fn.instrById.get(ins.args[2])?.type;
          if (!okType(vt) || vt === CMP_FN_TYPE) return false;
        }
      }
      if ((ins.op === "CharCodeAt" || ins.op === "StrCodePointAt" || ins.op === "StrCharAt" || ins.op === "StrElemAt") &&
          (fn.instrById.get(ins.args[0])?.type !== STR_TYPE || !isNumTy(fn.instrById.get(ins.args[1])?.type))) return false;
      if ((ins.op === "StrSlice" || ins.op === "StrSubstring") &&
          (fn.instrById.get(ins.args[0])?.type !== STR_TYPE || ins.args.slice(1).some((a) => !isNumTy(fn.instrById.get(a)?.type)))) return false;
      if ((ins.op === "StrIndexOf" || ins.op === "StrLastIndexOf" || ins.op === "StrStartsEnds") &&
          (fn.instrById.get(ins.args[0])?.type !== STR_TYPE || fn.instrById.get(ins.args[1])?.type !== STR_TYPE ||
           (ins.args.length === 3 && !isNumTy(fn.instrById.get(ins.args[2])?.type)))) return false;
      if ((ins.op === "StrFromCharCode" || ins.op === "NumPred") && !isNumTy(fn.instrById.get(ins.args[0])?.type)) return false;
      if (ins.op === "ArrayIsArray" && !okType(fn.instrById.get(ins.args[0])?.type)) return false;
      if (ins.op === "BinOp") {
        const lt = fn.instrById.get(ins.args[0])?.type, rt = fn.instrById.get(ins.args[1])?.type;
        const isStrC = (t) => t === STR_TYPE || isNumOrBool(t) || t === NULL_TYPE;
        if (!(ins.extra.op === "+" && (lt === STR_TYPE || rt === STR_TYPE) && isStrC(lt) && isStrC(rt)) && (!isNumOrBool(lt) || !isNumOrBool(rt))) return false;
      }
      if (["BinOpI32Wrap", "BitOp", "MathIntrinsic"].includes(ins.op) && ins.args.some((a) => !isNumOrBool(fn.instrById.get(a)?.type))) return false;
      if (ins.op === "UnaryOp" && ins.extra.op !== "!" && !isNumOrBool(fn.instrById.get(ins.args[0])?.type)) return false;
      if (ins.op === "GetLen") {
        const sTy = fn.instrById.get(ins.args[0])?.type;
        if (sTy !== SEQ_TYPE && sTy !== STR_TYPE) return false;
      }
      if ((ins.op === "GetProp" || ins.op === "SetProp") && fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ) return false;
    }
  }
  if (requireHotWork && !hasAnyLoopHeader(fn) && !fn.hasCallSelf) {
    // Reject loop-free polymorphic comparator/property thin wrappers with zero real arithmetic/string/array ops
    let hasCompute = false;
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (!ins.dead && ["BinOp","BinOpI32Wrap","BitOp","MathIntrinsic","SetElem","CharCodeAt","StrCodePointAt","StrCharAt","StrElemAt","StrSlice","StrSubstring","StrIndexOf","StrLastIndexOf","StrStartsEnds","StrFromCharCode","ToStr","ObjAlloc","ArrAlloc","NewTypedArray","CallDirect","CallSelf"].includes(ins.op)) {
          hasCompute = true; break;
        }
      }
      if (hasCompute) break;
    }
    if (!hasCompute) return false;
  }
  if (checkParamAnchors) {
    // Reject unanchored fallback-FLOAT64 parameters (used strictly in polymorphic === / SetProp / Return / CallMethodKernel with zero numeric evidence)
    const isConcreteNumProducer = (x) => Boolean(x && (
      x.type === TypeKind.INT32 ||
      ["ConstI32","ConstF64","BinOp","BinOpI32Wrap","BitOp","MathIntrinsic","GetLen","CharCodeAt","StrCodePointAt","StrIndexOf","StrLastIndexOf","CallComparator"].includes(x.op) ||
      (x.op === "UnaryOp" && x.extra.op !== "!")));
    for (const ins of fn.blocks[0]?.instrs || []) {
      if (ins.dead || ins.op !== "Param" || ins.type !== TypeKind.FLOAT64) continue;
      if (ins.extra.hasConstDefault && typeof ins.extra.defaultConst === "number") continue;
      const comp = new Set([ins.id]);
      let cc = true;
      while (cc) {
        cc = false;
        for (const b2 of fn.blocks) {
          for (const p2 of b2.phis) {
            if (p2.dead || comp.has(p2.id)) continue;
            for (const vid of p2.extra.incomings.values()) {
              if (comp.has(vid)) { comp.add(p2.id); cc = true; break; }
            }
          }
        }
      }
      let anchored = false, hasAnyRef = false;
      for (const b2 of fn.blocks) {
        for (const p2 of b2.phis) {
          if (p2.dead || !comp.has(p2.id)) continue;
          for (const vid of p2.extra.incomings.values()) {
            if (!comp.has(vid) && isConcreteNumProducer(fn.instrById.get(vid))) anchored = true;
          }
        }
        for (const u of b2.instrs) {
          if (u.dead || !u.args.some((a) => comp.has(a))) continue;
          hasAnyRef = true;
          if (["BinOp","BinOpI32Wrap","BitOp","MathIntrinsic","NumPred","StrFromCharCode","ToStr","NewTypedArray","CallDirect","CallSelf"].includes(u.op) ||
              (u.op === "UnaryOp" && u.extra.op !== "!") ||
              (u.op === "SetElem" && (comp.has(u.args[1]) || !fn.boxedElemSeqs?.has(u.args[0]))) ||
              (["GetElem","CharCodeAt","StrCodePointAt","StrCharAt","StrElemAt"].includes(u.op) && comp.has(u.args[1])) ||
              ((u.op === "StrSlice" || u.op === "StrSubstring") && (comp.has(u.args[1]) || (u.args.length === 3 && comp.has(u.args[2])))) ||
              (["StrIndexOf","StrLastIndexOf","StrStartsEnds"].includes(u.op) && u.args.length === 3 && comp.has(u.args[2]))) {
            anchored = true; break;
          }
          if (u.op === "CmpOp") {
            const isEq = u.extra.op === "===" || u.extra.op === "!==" || u.extra.op === "==" || u.extra.op === "!=";
            if (!isEq) { anchored = true; break; }
            const otherId = comp.has(u.args[0]) ? u.args[1] : u.args[0];
            if (!comp.has(otherId) && isConcreteNumProducer(fn.instrById.get(otherId))) { anchored = true; break; }
          }
        }
        if (anchored) break;
      }
      if (hasAnyRef && !anchored) return false;
    }
  }
  return computeFunctionC2CSig(fn) !== null;
}

function cTypeFor(ty) {
  if (ty === TypeKind.INT32 || ty === CMP_FN_TYPE) return "int32_t";
  if (ty === TypeKind.FLOAT64) return "double";
  if (ty === TypeKind.BOOL) return "int";
  if (ty === SEQ_TYPE) return "TlrSeqDesc *";
  if (ty === STR_TYPE) return "TlrStrDesc *";
  return "JSValue";
}

function emitWorkerPrototypeC(uid, sig, mutCapTypes, singleCaller) {
  const params = [`JSContext *ctx`, `TlrFrameState *_fsp`, `uint32_t *_iters_acc`];
  sig.paramTypes.forEach((pt, ix) => params.push(`${cTypeFor(pt)} _arg_${ix}`));
  if (sig.retType === AGG_RET) {
    sig.aggMeta.fieldTypes.forEach((ft, fi) => params.push(`${cTypeFor(ft)} *_out_agg_${fi}`));
  } else if (sig.retType !== VOID_UNDEF) {
    params.push(`${cTypeFor(sig.retType)} *_out_val`);
  }
  mutCapTypes.forEach((ct, ix) => params.push(`${cTypeFor(ct)} *_out_cap_${ix}`));
  const inl = singleCaller ? "static TLR_ALWAYS_INLINE int" : "static int";
  return `${inl} __tlr_raw_${uid}(${params.join(", ")})`;
}

function emitRawWorkerC(uid, builder, sig, atomSet, c2cTargetMap, singleCaller, shapeIcCounterRef = { val: 0 }) {
  const fn = builder.fn;
  let picCounter = 0;
  const sroaMap = selectSroaProperties(fn, c2cTargetMap.sigs);
  for (const sr of sroaMap.values()) atomSet.add(sr.prop);

  // P0: Entry non-aliasing local sequence register hoisting (_sk_<id>, _sr_<id>, _sj_<id>, _sl_<id>)
  const cachedSeqIds = new Set();
  if (!fn.hasCallSelf && fn.blocks.length > 0) {
    const seqCands = fn.blocks[0].instrs.filter((ins) => !ins.dead && ins.op === "Param" && ins.type === SEQ_TYPE && !fn.boxedElemSeqs?.has(ins.id));
    if (fn.writtenSeqs.size === 0 || seqCands.length <= 1) {
      for (const ins of seqCands) cachedSeqIds.add(ins.id);
    }
  }

  const mutCapTypes = [];
  for (let ci = 0; ci < builder.mutatedCaptureList.length; ci++) {
    let acc = TypeKind.BOTTOM;
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        const capBase = ins.op === "ReturnAgg" ? ins.extra.fieldCount : 1;
        if (!ins.dead && (ins.op === "Return" || ins.op === "ReturnAgg") && ins.args.length > capBase + ci) {
          const cIns = fn.instrById.get(ins.args[capBase + ci]);
          if (cIns) acc = joinUniversalTypes(acc, cIns.type);
        }
      }
    }
    mutCapTypes.push(acc === TypeKind.BOTTOM ? TypeKind.FLOAT64 : acc);
  }
  if (typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true) {
    let cmpBody = "";
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (!ins.dead && ins.op === "CallComparator") { cmpBody = `__tlr_bcmp_${ins.extra.bundleIdx}(`; break; }
      }
      if (cmpBody) break;
    }
    return { proto: "", body: cmpBody, mutCapTypes };
  }

  const asF64 = (vid) => {
    const ins = fn.instrById.get(vid);
    if (!ins || ins.type === TypeKind.FLOAT64) return `v${vid}`;
    if (ins.type === TypeKind.INT32 || ins.type === TypeKind.BOOL) return `((double)v${vid})`;
    return "0.0";
  };
  const asI32 = (vid) => {
    const ins = fn.instrById.get(vid);
    if (!ins || ins.type === TypeKind.INT32 || ins.type === TypeKind.BOOL) return `((int32_t)v${vid})`;
    return `tlr_f64_to_i32(v${vid})`;
  };
  const asBool = (vid) => {
    const ins = fn.instrById.get(vid);
    if (!ins || ins.type === TypeKind.BOOL || ins.type === TypeKind.INT32 || ins.type === CMP_FN_TYPE) return `(v${vid} != 0)`;
    if (ins.type === BOXED_ELEM) return `(JS_ToBool(ctx, v${vid}) > 0)`;
    if (ins.type === NULL_TYPE) return `0`;
    if (ins.type === STR_TYPE) return `(v${vid} != NULL && v${vid}->len != 0u)`;
    if (ins.type === SEQ_TYPE) return `(v${vid} != NULL)`;
    if (ins.type === TypeKind.PLAIN_OBJ) return `(JS_VALUE_GET_TAG(v${vid}) != JS_TAG_NULL)`;
    return `(v${vid} != 0.0 && !isnan(v${vid}))`;
  };
  const coerceVal = (srcExpr, sTy, dTy) => {
    if (sTy === dTy) return srcExpr;
    if (dTy === TypeKind.FLOAT64 && (sTy === TypeKind.INT32 || sTy === TypeKind.BOOL)) return `((double)${srcExpr})`;
    if (dTy === TypeKind.INT32 && sTy === TypeKind.FLOAT64) return `tlr_f64_to_i32(${srcExpr})`;
    if (dTy === TypeKind.PLAIN_OBJ && sTy === NULL_TYPE) return `JS_NULL`;
    if ((dTy === STR_TYPE || dTy === SEQ_TYPE) && sTy === NULL_TYPE) return `NULL`;
    return srcExpr;
  };
  const boxOwnedExpr = (vid) => {
    const ins = fn.instrById.get(vid);
    const ty = ins?.type;
    if (ty === TypeKind.INT32) return `JS_NewInt32(ctx, v${vid})`;
    if (ty === TypeKind.FLOAT64) return `tlr_box_num(ctx, v${vid})`;
    if (ty === TypeKind.BOOL) return `JS_NewBool(ctx, v${vid})`;
    if (ty === NULL_TYPE) return `JS_NULL`;
    if (ty === TypeKind.PLAIN_OBJ || ty === BOXED_ELEM) return `JS_DupValue(ctx, v${vid})`;
    if (ty === STR_TYPE) return `tlr_dup_str_desc(ctx, _fsp, v${vid})`;
    if (ty === SEQ_TYPE) return `(!v${vid} ? JS_NULL : (v${vid}->kind == TLR_SEQ_STRING ? tlr_dup_str_desc(ctx, _fsp, (TlrStrDesc *)v${vid}->raw_ptr) : JS_DupValue(ctx, v${vid}->obj)))`;
    return `JS_UNDEFINED`;
  };
  const toStrDescExpr = (vid) => {
    const ins = fn.instrById.get(vid);
    const ty = ins?.type;
    if (ty === STR_TYPE) return `(v${vid} ? v${vid} : &__tlr_null_str)`;
    if (ty === NULL_TYPE) return `(&__tlr_null_str)`;
    if (ty === TypeKind.BOOL) return `(v${vid} ? &__tlr_true_str : &__tlr_false_str)`;
    if (ty === TypeKind.INT32) return `tlr_str_from_i32(v${vid})`;
    return `tlr_str_from_f64(ctx, _fsp, ${asF64(vid)})`;
  };
  const emitPhis = (fromId, toBlk, indent) => {
    const cps = [];
    for (const p of toBlk.phis) {
      if (p.dead) continue;
      const s = p.extra.incomings.get(fromId);
      if (s === undefined || s === p.id) continue;
      cps.push({ dst: p.id, src: s, dTy: p.type, sTy: fn.instrById.get(s)?.type || p.type });
    }
    if (cps.length === 0) return "";
    const ls = [];
    cps.forEach((c, ix) => ls.push(`${indent}${cTypeFor(c.dTy)} _pt_${fromId}_${toBlk.id}_${ix} = ${coerceVal(`v${c.src}`, c.sTy, c.dTy)};`));
    cps.forEach((c, ix) => ls.push(`${indent}v${c.dst} = _pt_${fromId}_${toBlk.id}_${ix};`));
    return ls.join("\n");
  };

  const hasSelf = Boolean(fn.hasCallSelf);
  const retExcStmt = hasSelf ? "{ _rec_d--; return 1; }" : "return 1;";
  const lines = [];
  lines.push(`${emitWorkerPrototypeC(uid, sig, mutCapTypes, singleCaller && !hasSelf)} {`);
  lines.push(`    (void)ctx; (void)_fsp;`);
  if (hasSelf) {
    lines.push(`    static TLR_THREAD uint32_t _rec_d = 0u; if (TLR_UNLIKELY(_rec_d >= 128u)) return -1; _rec_d++;`);
    lines.push(`    if (_rec_d > 1u && TLR_UNLIKELY(((++(*_iters_acc)) & 63u) == 0u)) { int _irc = JS_TalariaPollInterrupt(ctx); if (_fsp->saved_rt) { __tlr_ts->cur_rt = _fsp->saved_rt; _fsp->saved_rt->ctx = _fsp->saved_ctx; } if (_irc) { _rec_d--; return 1; } }`);
  }
  for (const sr of sroaMap.values()) {
    const zInit = sr.valType === TypeKind.PLAIN_OBJ ? "JS_NULL" : sr.valType === STR_TYPE ? "NULL" : "0";
    lines.push(`    uint8_t _ps_st_${sr.sid} = 0u; ${cTypeFor(sr.valType)} _ps_v_${sr.sid} = ${zInit}; static TLR_THREAD TlrPropIC _ps_ic_${sr.sid} = { NULL, 0u };`);
  }
  for (const b of fn.blocks) {
    for (const phi of b.phis) {
      if (!phi.dead) {
        const ct = cTypeFor(phi.type);
        lines.push(`    ${ct} v${phi.id} = ${ct === "JSValue" ? "JS_NULL" : ct.endsWith("*") ? "NULL" : "0"};`);
      }
    }
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (["Jump", "Branch", "Return", "ReturnAgg", "Deopt", "SetElem", "SetProp", "AssertStdIter"].includes(ins.op) || (ins.op === "CallSelf" && sig.retType === VOID_UNDEF)) {
        if (ins.op === "SetProp" && !sroaMap.has(`${ins.args[0]}:${ins.extra.prop}`)) {
          atomSet.add(ins.extra.prop);
          ins.extra._picId = picCounter++;
          lines.push(`    static TLR_THREAD TlrPropIC _pic_${ins.extra._picId} = { NULL, 0u };`);
        }
        continue;
      }
      if (ins.op === "GetProp" && !sroaMap.has(`${ins.args[0]}:${ins.extra.prop}`)) {
        atomSet.add(ins.extra.prop);
        ins.extra._picId = picCounter++;
        lines.push(`    static TLR_THREAD TlrPropIC _pic_${ins.extra._picId} = { NULL, 0u };`);
      }
      const ct = cTypeFor(ins.type);
      lines.push(`    ${ct} v${ins.id} = ${ct === "JSValue" ? "JS_NULL" : ct.endsWith("*") ? "NULL" : "0"};`);
      if (cachedSeqIds.has(ins.id)) {
        lines.push(`    uint32_t _sk_${ins.id} = 0u; void *_sr_${ins.id} = NULL; JSValue *_sj_${ins.id} = NULL; uint32_t _sl_${ins.id} = 0u;`);
      }
    }
  }

  for (const b of fn.blocks) {
    lines.push(`B${b.id}:;`);
    if (b.isLoopHeader) lines.push(`    if (TLR_UNLIKELY(((++(*_iters_acc)) & 63u) == 0u)) { int _irc = JS_TalariaPollInterrupt(ctx); if (_fsp->saved_rt) { __tlr_ts->cur_rt = _fsp->saved_rt; _fsp->saved_rt->ctx = _fsp->saved_ctx; } if (_irc) ${retExcStmt} }`);
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      switch (ins.op) {
        case "Param":
          lines.push(`    v${ins.id} = _arg_${ins.extra.index};`);
          if (cachedSeqIds.has(ins.id)) {
            lines.push(`    if (TLR_UNLIKELY(!v${ins.id})) goto deopt_fallback;`);
            lines.push(`    _sk_${ins.id} = v${ins.id}->kind; _sr_${ins.id} = v${ins.id}->raw_ptr; _sj_${ins.id} = v${ins.id}->js_vals; _sl_${ins.id} = v${ins.id}->cur_len;`);
          }
          break;
        case "AssertStdIter": if (ins.args.length === 0) lines.push(`    if (TLR_UNLIKELY(!JS_TalariaDefaultArrayIterOk(ctx))) goto deopt_fallback;`); break;
        case "Deopt": lines.push(`    goto deopt_fallback;`); break;
        case "ConstNull": lines.push(`    v${ins.id} = JS_NULL;`); break;
        case "ConstCmpFn": lines.push(`    v${ins.id} = ${ins.extra.cid | 0};`); break;
        case "ConstStr": lines.push(`    v${ins.id} = &__tlr_cstr_${ins.extra.strId};`); break;
        case "TypeOf": {
          const aTy = fn.instrById.get(ins.args[0])?.type;
          if (aTy === TypeKind.INT32 || aTy === TypeKind.FLOAT64) lines.push(`    v${ins.id} = &__tlr_cstr_${c2cTargetMap.typeofStrIds.number};`);
          else if (aTy === TypeKind.BOOL) lines.push(`    v${ins.id} = &__tlr_cstr_${c2cTargetMap.typeofStrIds.boolean};`);
          else if (aTy === NULL_TYPE) lines.push(`    v${ins.id} = &__tlr_cstr_${c2cTargetMap.typeofStrIds.object};`);
          else if (aTy === STR_TYPE) lines.push(`    v${ins.id} = (v${ins.args[0]} != NULL) ? &__tlr_cstr_${c2cTargetMap.typeofStrIds.string} : &__tlr_cstr_${c2cTargetMap.typeofStrIds.object};`);
          else lines.push(`    v${ins.id} = (JS_VALUE_GET_TAG(v${ins.args[0]}) == JS_TAG_OBJECT && JS_IsFunction(ctx, v${ins.args[0]})) ? &__tlr_cstr_${c2cTargetMap.typeofStrIds.function} : &__tlr_cstr_${c2cTargetMap.typeofStrIds.object};`);
          break;
        }
        case "ConstI32":
          lines.push(`    v${ins.id} = ${ins.extra.value === -2147483648 ? "(-2147483647 - 1)" : ins.extra.value};`);
          break;
        case "ConstF64":
          lines.push(`    v${ins.id} = ${fmtCFloat(ins.extra.value)};`);
          break;
        case "ConstBool": lines.push(`    v${ins.id} = ${ins.extra.value ? 1 : 0};`); break;
        case "UnaryOp": {
          const a = ins.args[0];
          if (ins.extra.op === "!") lines.push(`    v${ins.id} = !(${asBool(a)});`);
          else if (ins.extra.op === "~") lines.push(`    v${ins.id} = ~${asI32(a)};`);
          else if (ins.extra.op === "-") {
            if (ins.type === TypeKind.INT32) {
              if (ins.extra._bitNegWrap) {
                lines.push(`    v${ins.id} = (int32_t)(0u - (uint32_t)${asI32(a)});`);
              } else {
                lines.push(`    if (TLR_UNLIKELY(v${a} == 0 || v${a} == (-2147483647 - 1))) goto deopt_fallback;`);
                lines.push(`    v${ins.id} = -v${a};`);
              }
            } else lines.push(`    v${ins.id} = -${asF64(a)};`);
          } else if (ins.extra.op === "+") lines.push(`    v${ins.id} = ${ins.type === TypeKind.INT32 ? asI32(a) : asF64(a)};`);
          break;
        }
        case "BinOpI32Wrap":
          lines.push(`    v${ins.id} = (int32_t)((uint32_t)${asI32(ins.args[0])} ${ins.extra.op} (uint32_t)${asI32(ins.args[1])});`);
          break;
        case "BitOp": {
          const l = asI32(ins.args[0]), r = asI32(ins.args[1]);
          if (ins.extra.op === "<<") lines.push(`    v${ins.id} = (int32_t)((uint32_t)${l} << ((uint32_t)${r} & 31u));`);
          else if (ins.extra.op === ">>") lines.push(`    v${ins.id} = ${l} >> ((uint32_t)${r} & 31u);`);
          else if (ins.extra.op === ">>>") {
            lines.push(`    v${ins.id} = (${ins.type === TypeKind.INT32 ? "int32_t" : "double"})((uint32_t)${l} >> ((uint32_t)${r} & 31u));`);
          } else lines.push(`    v${ins.id} = (int32_t)((uint32_t)${l} ${ins.extra.op} (uint32_t)${r});`);
          break;
        }
        case "BinOp": {
          const op = ins.extra.op;
          if (ins.type === STR_TYPE) {
            lines.push(`    { TlrStrDesc *_sl = ${toStrDescExpr(ins.args[0])}; if (TLR_UNLIKELY(!_sl)) goto deopt_fallback; TlrStrDesc *_sr = ${toStrDescExpr(ins.args[1])}; if (TLR_UNLIKELY(!_sr)) goto deopt_fallback; v${ins.id} = tlr_str_concat(_sl, _sr); if (TLR_UNLIKELY(!v${ins.id})) goto deopt_fallback; }`);
            break;
          }
          if (ins.type === TypeKind.INT32) {
            const l = asI32(ins.args[0]), r = asI32(ins.args[1]);
            if (op === "+" || op === "-" || op === "*") {
              const nz = op === "*" ? ` || (_t == 0 && (${l} < 0 || ${r} < 0))` : "";
              lines.push(`    { int64_t _t = (int64_t)${l} ${op} (int64_t)${r}; if (TLR_UNLIKELY(_t < INT32_MIN || _t > INT32_MAX${nz})) goto deopt_fallback; v${ins.id} = (int32_t)_t; }`);
            } else if (op === "%") {
              lines.push(`    if (TLR_UNLIKELY(${r} == 0 || ${l} <= 0)) goto deopt_fallback; v${ins.id} = ${l} % ${r};`);
            }
          } else {
            const l = asF64(ins.args[0]), r = asF64(ins.args[1]);
            if (op === "%") lines.push(`    v${ins.id} = tlr_js_fmod(${l}, ${r});`);
            else lines.push(`    v${ins.id} = ${l} ${op} ${r};`);
          }
          break;
        }
        case "MathIntrinsic": {
          const m = ins.extra.intrinsic;
          if (m === "imul") lines.push(`    v${ins.id} = (int32_t)((uint32_t)${asI32(ins.args[0])} * (uint32_t)${asI32(ins.args[1])});`);
          else if (m === "clz32") lines.push(`    { uint32_t _u = (uint32_t)${asI32(ins.args[0])}; v${ins.id} = _u ? tlr_clz32(_u) : 32; }`);
          else if (m === "sign") lines.push(`    { double _d = ${asF64(ins.args[0])}; v${ins.id} = (isnan(_d) || _d == 0.0) ? _d : (_d > 0.0 ? 1.0 : -1.0); }`);
          else if (m === "abs") lines.push(`    v${ins.id} = fabs(${asF64(ins.args[0])});`);
          else if (m === "fround") lines.push(`    v${ins.id} = (double)(float)(${asF64(ins.args[0])});`);
          else if (m === "round") lines.push(`    v${ins.id} = tlr_js_round(${asF64(ins.args[0])});`);
          else if (m === "min" || m === "max") {
            const l = asF64(ins.args[0]), r = asF64(ins.args[1]);
            lines.push(`    if (TLR_UNLIKELY(isnan(${l}) || isnan(${r}) || (${l} == 0.0 && ${r} == 0.0))) goto deopt_fallback;`);
            lines.push(`    v${ins.id} = (${l} ${m === "min" ? "<" : ">"} ${r}) ? ${l} : ${r};`);
          } else if (SUPPORTED_MATH_1.has(m)) lines.push(`    v${ins.id} = ${m}(${asF64(ins.args[0])});`);
          else if (m === "pow" || m === "atan2" || m === "hypot") lines.push(`    v${ins.id} = ${m}(${asF64(ins.args[0])}, ${asF64(ins.args[1])});`);
          break;
        }
        case "NumPred": {
          const aIns = fn.instrById.get(ins.args[0]), p = ins.extra.pred;
          if (aIns?.type === TypeKind.INT32) lines.push(`    v${ins.id} = ${p === "isNaN" ? 0 : 1};`);
          else if (p === "isNaN") lines.push(`    v${ins.id} = isnan(v${ins.args[0]}) ? 1 : 0;`);
          else if (p === "isFinite") lines.push(`    v${ins.id} = isfinite(v${ins.args[0]}) ? 1 : 0;`);
          else if (p === "isInteger") lines.push(`    v${ins.id} = (isfinite(v${ins.args[0]}) && floor(v${ins.args[0]}) == v${ins.args[0]}) ? 1 : 0;`);
          else lines.push(`    v${ins.id} = (isfinite(v${ins.args[0]}) && floor(v${ins.args[0]}) == v${ins.args[0]} && fabs(v${ins.args[0]}) <= 9007199254740991.0) ? 1 : 0;`);
          break;
        }
        case "ToStr":
          lines.push(`    v${ins.id} = ${toStrDescExpr(ins.args[0])}; if (TLR_UNLIKELY(!v${ins.id})) goto deopt_fallback;`);
          break;
        case "ObjAlloc": {
          const cnt = ins.args.length;
          if (cnt === 0) {
            lines.push(`    v${ins.id} = JS_NewObject(ctx); if (TLR_UNLIKELY(JS_IsException(v${ins.id}))) ${retExcStmt} if (TLR_UNLIKELY(!tlr_frame_keep_val(_fsp, v${ins.id}))) { JS_FreeValue(ctx, v${ins.id}); goto deopt_fallback; }`);
          } else {
            const sic = shapeIcCounterRef.val++;
            for (const k of ins.extra.keys) atomSet.add(k);
            lines.push(`    { JSAtom _oa_at[${cnt}] = { ${ins.extra.keys.map((k) => `__tlr_atom_${k}`).join(", ")} }; JSValue _oa_v[${cnt}];`);
            for (let fi = 0; fi < cnt; fi++) {
              const freePrev = Array.from({ length: fi }, (_, j) => `JS_FreeValue(ctx, _oa_v[${j}]);`).join(" ");
              lines.push(`      _oa_v[${fi}] = ${boxOwnedExpr(ins.args[fi])}; if (TLR_UNLIKELY(JS_IsException(_oa_v[${fi}]))) { ${freePrev} ${retExcStmt} }`);
            }
            lines.push(`      v${ins.id} = JS_TalariaNewShapedObject(ctx, &__tlr_ts->cur_rt->shape_tmpls[${sic}], ${cnt}, _oa_at, _oa_v);`);
            lines.push(`      if (TLR_UNLIKELY(JS_IsException(v${ins.id}))) ${retExcStmt}`);
            lines.push(`      if (TLR_UNLIKELY(!tlr_frame_keep_val(_fsp, v${ins.id}))) { JS_FreeValue(ctx, v${ins.id}); goto deopt_fallback; }`);
            lines.push(`    }`);
          }
          break;
        }
        case "ArrAlloc": {
          const cnt = ins.args.length;
          lines.push(`    if (TLR_UNLIKELY(__tlr_roseq_top >= TLR_ROSEQ_ARENA_CAP)) goto deopt_fallback;`);
          lines.push(`    { JSValue _aa_obj;`);
          if (cnt === 0) {
            lines.push(`      _aa_obj = JS_NewArray(ctx);`);
          } else {
            lines.push(`      JSValue _aa_v[${cnt}];`);
            for (let fi = 0; fi < cnt; fi++) {
              const freePrev = Array.from({ length: fi }, (_, j) => `JS_FreeValue(ctx, _aa_v[${j}]);`).join(" ");
              lines.push(`      _aa_v[${fi}] = ${boxOwnedExpr(ins.args[fi])}; if (TLR_UNLIKELY(JS_IsException(_aa_v[${fi}]))) { ${freePrev} ${retExcStmt} }`);
            }
            lines.push(`      _aa_obj = JS_NewArrayFrom(ctx, ${cnt}, _aa_v);`);
          }
          lines.push(`      if (TLR_UNLIKELY(JS_IsException(_aa_obj))) ${retExcStmt}`);
          lines.push(`      if (TLR_UNLIKELY(!tlr_frame_keep_val(_fsp, _aa_obj))) { JS_FreeValue(ctx, _aa_obj); goto deopt_fallback; }`);
          lines.push(`      void *_ident = JS_VALUE_GET_PTR(_aa_obj); const uint8_t *_p = (const uint8_t *)_ident;`);
          lines.push(`      if (TLR_UNLIKELY(!(_p[QJS_ABI_OFF_JSObject_flags] & 0x10u))) goto deopt_fallback;`);
          lines.push(`      TlrSeqDesc *_rs = &__tlr_roseq_arena[__tlr_roseq_top++]; memset(_rs, 0, sizeof(*_rs));`);
          lines.push(`      _rs->kind = TLR_SEQ_LOCAL_ARR; _rs->js_vals = *(JSValue *const *)(_p + QJS_ABI_OFF_JSObject_u_array_u_values);`);
          lines.push(`      _rs->obj = _aa_obj; _rs->obj_identity = _ident; _rs->init_len = _rs->cur_len = ${cnt}u;`);
          lines.push(`      _rs->cap = *(const uint32_t *)(_p + QJS_ABI_OFF_JSObject_u_array_u1); v${ins.id} = _rs;`);
          lines.push(`    }`);
          break;
        }
        case "NewTypedArray": {
          const argId = ins.args[0], aTy = fn.instrById.get(argId)?.type, tk = ins.extra.taKind;
          lines.push(`    if (TLR_UNLIKELY(__tlr_roseq_top >= TLR_ROSEQ_ARENA_CAP)) goto deopt_fallback;`);
          lines.push(`    { JSValue _nta_arg;`);
          if (aTy === TypeKind.INT32) {
            lines.push(`      if (TLR_UNLIKELY(v${argId} < 0 || v${argId} > (16 << 20))) goto deopt_fallback; _nta_arg = JS_NewInt32(ctx, v${argId});`);
          } else if (aTy === TypeKind.FLOAT64) {
            lines.push(`      if (TLR_UNLIKELY(!(v${argId} >= 0.0 && v${argId} <= (double)(16 << 20)))) goto deopt_fallback; int32_t _il = (int32_t)v${argId}; if (TLR_UNLIKELY((double)_il != v${argId})) goto deopt_fallback; _nta_arg = JS_NewInt32(ctx, _il);`);
          } else if (aTy === SEQ_TYPE) {
            lines.push(`      if (TLR_UNLIKELY(!v${argId} || v${argId}->kind == TLR_SEQ_STRING || v${argId}->kind == TLR_SEQ_FASTARRAY_RW || v${argId}->kind == TLR_SEQ_SLOWARRAY_RW || v${argId}->jstage != NULL)) goto deopt_fallback; _nta_arg = v${argId}->obj;`);
          } else {
            lines.push(`      _nta_arg = v${argId};`);
          }
          lines.push(`      JSValue _ta = JS_NewTypedArray(ctx, 1, &_nta_arg, (JSTypedArrayEnum)${tk});`);
          lines.push(`      if (TLR_UNLIKELY(JS_IsException(_ta))) { JS_FreeValue(ctx, JS_GetException(ctx)); goto deopt_fallback; }`);
          lines.push(`      if (TLR_UNLIKELY(!tlr_frame_keep_val(_fsp, _ta))) { JS_FreeValue(ctx, _ta); goto deopt_fallback; }`);
          lines.push(`      void *_ident = JS_VALUE_GET_PTR(_ta); const uint8_t *_p = (const uint8_t *)_ident;`);
          lines.push(`      TlrSeqDesc *_rs = &__tlr_roseq_arena[__tlr_roseq_top++]; memset(_rs, 0, sizeof(*_rs));`);
          lines.push(`      _rs->kind = *(const uint16_t *)(_p + QJS_ABI_OFF_JSObject_class_id); _rs->raw_ptr = *(void *const *)(_p + QJS_ABI_OFF_JSObject_u_array_u);`);
          lines.push(`      _rs->obj = _ta; _rs->obj_identity = _ident; _rs->init_len = _rs->cur_len = _rs->cap = *(const uint32_t *)(_p + QJS_ABI_OFF_JSObject_u_array_count);`);
          lines.push(`      v${ins.id} = _rs;`);
          lines.push(`    }`);
          break;
        }
        case "ArrayIsArray": {
          const aTy = fn.instrById.get(ins.args[0])?.type;
          if (aTy === SEQ_TYPE) lines.push(`    v${ins.id} = (v${ins.args[0]} != NULL && ((v${ins.args[0]}->kind >= TLR_SEQ_FASTARRAY_RO && v${ins.args[0]}->kind <= TLR_SEQ_FASTARRAY_JSVAL) || v${ins.args[0]}->kind == TLR_SEQ_LOCAL_ARR)) ? 1 : 0;`);
          else if (aTy === TypeKind.PLAIN_OBJ || aTy === BOXED_ELEM) lines.push(`    v${ins.id} = (JS_VALUE_GET_TAG(v${ins.args[0]}) == JS_TAG_OBJECT && JS_IsArray(v${ins.args[0]}) == 1) ? 1 : 0;`);
          else lines.push(`    v${ins.id} = 0;`);
          break;
        }
        case "CmpOp": {
          const lIns = fn.instrById.get(ins.args[0]), rIns = fn.instrById.get(ins.args[1]);
          const lTy = lIns?.type, rTy = rIns?.type;
          const isEq = ins.extra.op === "===" || ins.extra.op === "==";
          const isNeq = ins.extra.op === "!==" || ins.extra.op === "!=";
          const cop = isEq ? "==" : isNeq ? "!=" : ins.extra.op;
          if ((lTy === STR_TYPE || lTy === NULL_TYPE) && (rTy === STR_TYPE || rTy === NULL_TYPE) && (lTy === STR_TYPE || rTy === STR_TYPE)) {
            const lp = lTy === NULL_TYPE ? "NULL" : `v${ins.args[0]}`;
            const rp = rTy === NULL_TYPE ? "NULL" : `v${ins.args[1]}`;
            if (isEq || isNeq) {
              if (lTy === NULL_TYPE || rTy === NULL_TYPE) lines.push(`    v${ins.id} = (${lp} ${cop} ${rp});`);
              else lines.push(`    v${ins.id} = ${isNeq ? "!" : ""}tlr_str_eq(${lp}, ${rp});`);
            } else {
              lines.push(`    if (TLR_UNLIKELY(!${lp} || !${rp})) goto deopt_fallback;`);
              lines.push(`    v${ins.id} = (tlr_str_cmp(${lp}, ${rp}) ${cop} 0);`);
            }
          } else if ((lTy === TypeKind.PLAIN_OBJ || lTy === NULL_TYPE) && (rTy === TypeKind.PLAIN_OBJ || rTy === NULL_TYPE)) {
            const lp = lTy === NULL_TYPE ? "NULL" : `(JS_VALUE_GET_TAG(v${ins.args[0]}) == JS_TAG_NULL ? NULL : JS_VALUE_GET_PTR(v${ins.args[0]}))`;
            const rp = rTy === NULL_TYPE ? "NULL" : `(JS_VALUE_GET_TAG(v${ins.args[1]}) == JS_TAG_NULL ? NULL : JS_VALUE_GET_PTR(v${ins.args[1]}))`;
            lines.push(`    v${ins.id} = (${lp} ${cop} ${rp});`);
          } else if ((lTy === SEQ_TYPE || lTy === NULL_TYPE) && (rTy === SEQ_TYPE || rTy === NULL_TYPE)) {
            if (lTy === SEQ_TYPE && rTy === SEQ_TYPE) {
              lines.push(`    if (TLR_UNLIKELY((v${ins.args[0]} && v${ins.args[0]}->kind == TLR_SEQ_STRING) || (v${ins.args[1]} && v${ins.args[1]}->kind == TLR_SEQ_STRING))) goto deopt_fallback;`);
            }
            const lp = lTy === NULL_TYPE ? "NULL" : `(v${ins.args[0]} ? v${ins.args[0]}->obj_identity : NULL)`;
            const rp = rTy === NULL_TYPE ? "NULL" : `(v${ins.args[1]} ? v${ins.args[1]}->obj_identity : NULL)`;
            lines.push(`    v${ins.id} = (${lp} ${cop} ${rp});`);
          } else if (lTy === NULL_TYPE || rTy === NULL_TYPE) {
            lines.push(`    v${ins.id} = ${isEq ? 0 : 1};`);
          } else if ((lTy === TypeKind.INT32 && rTy === TypeKind.INT32) || (lTy === TypeKind.BOOL && rTy === TypeKind.BOOL) || (lTy === CMP_FN_TYPE && rTy === CMP_FN_TYPE)) {
            lines.push(`    v${ins.id} = (v${ins.args[0]} ${cop} v${ins.args[1]});`);
          } else {
            lines.push(`    v${ins.id} = (${asF64(ins.args[0])} ${cop} ${asF64(ins.args[1])});`);
          }
          break;
        }
        case "GetLen": {
          const tIns = fn.instrById.get(ins.args[0]);
          if (tIns?.type === STR_TYPE) {
            lines.push(`    if (TLR_UNLIKELY(!v${ins.args[0]})) goto deopt_fallback; v${ins.id} = (int32_t)v${ins.args[0]}->len;`);
          } else if (cachedSeqIds.has(ins.args[0])) {
            lines.push(`    v${ins.id} = (int32_t)_sl_${ins.args[0]};`);
          } else {
            lines.push(`    if (TLR_UNLIKELY(!v${ins.args[0]})) goto deopt_fallback; v${ins.id} = (int32_t)v${ins.args[0]}->cur_len;`);
          }
          break;
        }
        case "CharCodeAt": {
          const strId = ins.args[0], idxIns = fn.instrById.get(ins.args[1]);
          lines.push(`    if (TLR_UNLIKELY(!v${strId})) goto deopt_fallback;`);
          if (idxIns?.type === TypeKind.INT32) lines.push(`    if (TLR_UNLIKELY(!tlr_str_char_code_at(v${strId}, v${ins.args[1]}, &v${ins.id}))) goto deopt_fallback;`);
          else lines.push(`    if (TLR_UNLIKELY(!tlr_str_char_code_at_fidx(v${strId}, v${ins.args[1]}, &v${ins.id}))) goto deopt_fallback;`);
          break;
        }
        case "StrCodePointAt":
          lines.push(`    if (TLR_UNLIKELY(!v${ins.args[0]} || !tlr_str_code_point_at(v${ins.args[0]}, ${asF64(ins.args[1])}, &v${ins.id}))) goto deopt_fallback;`);
          break;
        case "StrCharAt":
          lines.push(`    if (TLR_UNLIKELY(!v${ins.args[0]})) goto deopt_fallback; v${ins.id} = tlr_str_char_at(v${ins.args[0]}, ${asF64(ins.args[1])}); if (TLR_UNLIKELY(!v${ins.id})) goto deopt_fallback;`);
          break;
        case "StrElemAt": {
          const idxIns = fn.instrById.get(ins.args[1]);
          const isI32Idx = idxIns?.type === TypeKind.INT32;
          const idxEx = isI32Idx ? `v${ins.args[1]}` : `tlr_f64_to_i32(v${ins.args[1]})`;
          if (!isI32Idx) lines.push(`    if (TLR_UNLIKELY((double)(${idxEx}) != v${ins.args[1]} || (${idxEx}) < 0)) goto deopt_fallback;`);
          lines.push(`    v${ins.id} = tlr_str_elem_at(v${ins.args[0]}, ${idxEx}); if (TLR_UNLIKELY(!v${ins.id})) goto deopt_fallback;`);
          break;
        }
        case "StrFromCharCode":
          lines.push(`    v${ins.id} = tlr_str_from_char_code(${asI32(ins.args[0])}); if (TLR_UNLIKELY(!v${ins.id})) goto deopt_fallback;`);
          break;
        case "StrSlice":
        case "StrSubstring": {
          const fnC = ins.op === "StrSlice" ? "tlr_str_slice" : "tlr_str_substring";
          const hasEnd = ins.args.length === 3 ? 1 : 0;
          const endEx = hasEnd ? asF64(ins.args[2]) : "0.0";
          lines.push(`    if (TLR_UNLIKELY(!v${ins.args[0]})) goto deopt_fallback; v${ins.id} = ${fnC}(v${ins.args[0]}, ${asF64(ins.args[1])}, ${hasEnd}, ${endEx}); if (TLR_UNLIKELY(!v${ins.id})) goto deopt_fallback;`);
          break;
        }
        case "StrIndexOf":
        case "StrLastIndexOf": {
          const isLast = ins.op === "StrLastIndexOf" ? 1 : 0;
          const hasPos = ins.args.length === 3 ? 1 : 0;
          const posEx = hasPos ? asF64(ins.args[2]) : "0.0";
          lines.push(`    if (TLR_UNLIKELY(!v${ins.args[0]} || !v${ins.args[1]})) goto deopt_fallback; v${ins.id} = tlr_str_find(v${ins.args[0]}, v${ins.args[1]}, ${hasPos}, ${posEx}, ${isLast});`);
          break;
        }
        case "StrStartsEnds": {
          const mCode = ins.extra.mode === "startsWith" ? 0 : ins.extra.mode === "endsWith" ? 1 : 2;
          const hasPos = ins.args.length === 3 ? 1 : 0;
          const posEx = hasPos ? asF64(ins.args[2]) : "0.0";
          lines.push(`    if (TLR_UNLIKELY(!v${ins.args[0]} || !v${ins.args[1]})) goto deopt_fallback; v${ins.id} = tlr_str_match_sub(v${ins.args[0]}, v${ins.args[1]}, ${hasPos}, ${posEx}, ${mCode});`);
          break;
        }
        case "GetElem": {
          const seqId = ins.args[0], idxIns = fn.instrById.get(ins.args[1]);
          const isI32Idx = idxIns?.type === TypeKind.INT32;
          const idxEx = isI32Idx ? `v${ins.args[1]}` : `tlr_f64_to_i32(v${ins.args[1]})`;
          if (!isI32Idx) lines.push(`    if (TLR_UNLIKELY((double)(${idxEx}) != v${ins.args[1]} || (${idxEx}) < 0)) goto deopt_fallback;`);
          if (ins.type === BOXED_ELEM) {
            lines.push(`    if (TLR_UNLIKELY(!tlr_seq_get_any(ctx, v${seqId}, ${idxEx}, &v${ins.id}))) goto deopt_fallback;`);
          } else if (ins.type === TypeKind.PLAIN_OBJ) {
            lines.push(`    if (TLR_UNLIKELY(!tlr_seq_get_obj(v${seqId}, ${idxEx}, &v${ins.id}))) goto deopt_fallback;`);
          } else if (ins.type === STR_TYPE) {
            lines.push(`    if (TLR_UNLIKELY(!tlr_seq_get_str(ctx, _fsp, v${seqId}, ${idxEx}, &v${ins.id}))) goto deopt_fallback;`);
          } else if (ins.type === SEQ_TYPE) {
            const isRo = fn.writtenSeqs.has(ins.id) ? 0 : 1;
            const reqIter = fn.stdIterSeqs.has(ins.id) ? 1 : 0;
            const snap = !isRo && fn.hasDeopt ? 1 : 0;
            const isBox = fn.boxedElemSeqs?.has(ins.id) ? 1 : 0;
            lines.push(`    v${ins.id} = tlr_seq_get_subseq(ctx, _fsp, v${seqId}, ${idxEx}, ${isRo}, ${reqIter}, ${snap}, ${isBox});`);
            lines.push(`    if (TLR_UNLIKELY(!v${ins.id})) goto deopt_fallback;`);
          } else if (ins.extra._bitI32Elem) {
            if (cachedSeqIds.has(seqId)) lines.push(`    if (TLR_UNLIKELY(!tlr_seq_get_i32_bit_cached(ctx, v${seqId}, _sk_${seqId}, _sr_${seqId}, _sj_${seqId}, _sl_${seqId}, ${idxEx}, &v${ins.id}))) goto deopt_fallback;`);
            else lines.push(`    if (TLR_UNLIKELY(!v${seqId} || !tlr_seq_get_i32_bit_cached(ctx, v${seqId}, v${seqId}->kind, v${seqId}->raw_ptr, v${seqId}->js_vals, v${seqId}->cur_len, ${idxEx}, &v${ins.id}))) goto deopt_fallback;`);
          } else {
            if (cachedSeqIds.has(seqId)) lines.push(`    if (TLR_UNLIKELY(!tlr_seq_get_f64_cached(ctx, v${seqId}, _sk_${seqId}, _sr_${seqId}, _sj_${seqId}, _sl_${seqId}, ${idxEx}, &v${ins.id}))) goto deopt_fallback;`);
            else lines.push(`    if (TLR_UNLIKELY(!v${seqId} || !tlr_seq_get_f64_cached(ctx, v${seqId}, v${seqId}->kind, v${seqId}->raw_ptr, v${seqId}->js_vals, v${seqId}->cur_len, ${idxEx}, &v${ins.id}))) goto deopt_fallback;`);
          }
          break;
        }
        case "SetElem": {
          const seqId = ins.args[0], idxIns = fn.instrById.get(ins.args[1]), valIns = fn.instrById.get(ins.args[2]);
          const isI32Idx = idxIns?.type === TypeKind.INT32;
          const idxEx = isI32Idx ? `v${ins.args[1]}` : `tlr_f64_to_i32(v${ins.args[1]})`;
          if (!isI32Idx) lines.push(`    if (TLR_UNLIKELY((double)(${idxEx}) != v${ins.args[1]} || (${idxEx}) < 0)) goto deopt_fallback;`);
          if (valIns?.type === BOXED_ELEM || valIns?.type === TypeKind.PLAIN_OBJ || valIns?.type === NULL_TYPE) {
            lines.push(`    if (TLR_UNLIKELY(!tlr_seq_set_any(ctx, v${seqId}, ${idxEx}, ${valIns?.type === NULL_TYPE ? "JS_NULL" : `v${ins.args[2]}`}))) goto deopt_fallback;`);
          } else if (valIns?.type === STR_TYPE || valIns?.type === SEQ_TYPE || valIns?.type === TypeKind.BOOL) {
            lines.push(`    if (TLR_UNLIKELY(!tlr_seq_set_any_owned(ctx, v${seqId}, ${idxEx}, ${boxOwnedExpr(ins.args[2])}))) goto deopt_fallback;`);
          } else if (valIns?.type === TypeKind.INT32) {
            if (cachedSeqIds.has(seqId)) lines.push(`    if (TLR_UNLIKELY(!tlr_seq_set_i32_cached(ctx, _fsp, v${seqId}, &_sk_${seqId}, _sr_${seqId}, _sj_${seqId}, &_sl_${seqId}, ${idxEx}, ${asI32(ins.args[2])}))) goto deopt_fallback;`);
            else lines.push(`    if (TLR_UNLIKELY(!v${seqId} || !tlr_seq_set_i32_cached(ctx, _fsp, v${seqId}, &v${seqId}->kind, v${seqId}->raw_ptr, v${seqId}->js_vals, &v${seqId}->cur_len, ${idxEx}, ${asI32(ins.args[2])}))) goto deopt_fallback;`);
          } else {
            if (cachedSeqIds.has(seqId)) lines.push(`    if (TLR_UNLIKELY(!tlr_seq_set_f64_cached(ctx, _fsp, v${seqId}, &_sk_${seqId}, _sr_${seqId}, _sj_${seqId}, &_sl_${seqId}, ${idxEx}, ${asF64(ins.args[2])}))) goto deopt_fallback;`);
            else lines.push(`    if (TLR_UNLIKELY(!v${seqId} || !tlr_seq_set_f64_cached(ctx, _fsp, v${seqId}, &v${seqId}->kind, v${seqId}->raw_ptr, v${seqId}->js_vals, &v${seqId}->cur_len, ${idxEx}, ${asF64(ins.args[2])}))) goto deopt_fallback;`);
          }
          break;
        }
        case "GetProp": {
          const objId = ins.args[0], prop = ins.extra.prop;
          const sr = sroaMap.get(`${objId}:${prop}`);
          if (sr) {
            const sid = sr.sid;
            lines.push(`    if (TLR_UNLIKELY(_ps_st_${sid} == 0u)) {`);
            lines.push(`      if (TLR_UNLIKELY(JS_VALUE_GET_TAG(v${objId}) != JS_TAG_OBJECT)) goto deopt_fallback;`);
            lines.push(`      JSValue _pv; int _rc = tlr_frame_get_prop_ic(ctx, _fsp, v${objId}, __tlr_atom_${prop}, &_ps_ic_${sid}, &_pv);`);
            lines.push(`      if (TLR_UNLIKELY(_rc <= 0)) { if (_rc < 0) ${retExcStmt} goto deopt_fallback; }`);
            if (sr.valType === TypeKind.FLOAT64) lines.push(`      if (TLR_UNLIKELY(!tlr_try_unbox_f64(_pv, &_ps_v_${sid}))) goto deopt_fallback;`);
            else if (sr.valType === TypeKind.BOOL) lines.push(`      if (TLR_UNLIKELY(JS_VALUE_GET_TAG(_pv) != JS_TAG_BOOL)) goto deopt_fallback; _ps_v_${sid} = JS_VALUE_GET_BOOL(_pv);`);
            else if (sr.valType === STR_TYPE) lines.push(`      if (JS_VALUE_GET_TAG(_pv) == JS_TAG_NULL) _ps_v_${sid} = NULL; else { _ps_v_${sid} = tlr_bind_str(ctx, _fsp, _pv); if (TLR_UNLIKELY(!_ps_v_${sid})) goto deopt_fallback; }`);
            else lines.push(`      if (TLR_UNLIKELY(JS_VALUE_GET_TAG(_pv) != JS_TAG_OBJECT && JS_VALUE_GET_TAG(_pv) != JS_TAG_NULL)) goto deopt_fallback; _ps_v_${sid} = _pv;`);
            lines.push(`      _ps_st_${sid} = 1u;`);
            lines.push(`    }`);
            lines.push(`    v${ins.id} = _ps_v_${sid};`);
            break;
          }
          const pic = `_pic_${ins.extra._picId}`;
          lines.push(`    if (TLR_UNLIKELY(JS_VALUE_GET_TAG(v${objId}) != JS_TAG_OBJECT)) goto deopt_fallback;`);
          lines.push(`    { JSValue _pv; int _rc = tlr_frame_get_prop_ic(ctx, _fsp, v${objId}, __tlr_atom_${prop}, &${pic}, &_pv);`);
          lines.push(`      if (TLR_UNLIKELY(_rc <= 0)) { if (_rc < 0) ${retExcStmt} goto deopt_fallback; }`);
          if (ins.type === SEQ_TYPE) {
            const isRo = fn.writtenSeqs.has(ins.id) ? 0 : 1;
            const reqIter = fn.stdIterSeqs.has(ins.id) ? 1 : 0;
            const snap = !isRo && fn.hasDeopt ? 1 : 0;
            const isBox = fn.boxedElemSeqs?.has(ins.id) ? 1 : 0;
            if (isRo) {
              lines.push(`      if (JS_VALUE_GET_TAG(_pv) == JS_TAG_NULL) v${ins.id} = NULL; else { v${ins.id} = tlr_bind_seq(ctx, _fsp, _pv, 1, ${reqIter}, 0, ${isBox}); if (TLR_UNLIKELY(!v${ins.id})) goto deopt_fallback; }`);
            } else {
              lines.push(`      v${ins.id} = tlr_bind_seq(ctx, _fsp, _pv, 0, ${reqIter}, ${snap}, ${isBox});`);
              lines.push(`      if (TLR_UNLIKELY(!v${ins.id})) goto deopt_fallback;`);
            }
          } else if (ins.type === STR_TYPE) {
            lines.push(`      if (JS_VALUE_GET_TAG(_pv) == JS_TAG_NULL) v${ins.id} = NULL; else { v${ins.id} = tlr_bind_str(ctx, _fsp, _pv); if (TLR_UNLIKELY(!v${ins.id})) goto deopt_fallback; }`);
          } else if (ins.type === TypeKind.PLAIN_OBJ) {
            lines.push(`      if (TLR_UNLIKELY(JS_VALUE_GET_TAG(_pv) != JS_TAG_OBJECT && JS_VALUE_GET_TAG(_pv) != JS_TAG_NULL)) goto deopt_fallback; v${ins.id} = _pv;`);
          } else if (ins.type === TypeKind.BOOL) {
            lines.push(`      if (TLR_UNLIKELY(JS_VALUE_GET_TAG(_pv) != JS_TAG_BOOL)) goto deopt_fallback; v${ins.id} = JS_VALUE_GET_BOOL(_pv);`);
          } else {
            lines.push(`      if (TLR_UNLIKELY(!tlr_try_unbox_f64(_pv, &v${ins.id}))) goto deopt_fallback;`);
          }
          lines.push(`    }`);
          break;
        }
        case "SetProp": {
          const objId = ins.args[0], prop = ins.extra.prop, vIns = fn.instrById.get(ins.args[1]);
          const sr = sroaMap.get(`${objId}:${prop}`);
          if (sr) {
            const sid = sr.sid;
            lines.push(`    if (TLR_UNLIKELY(_ps_st_${sid} != 2u)) {`);
            lines.push(`      if (TLR_UNLIKELY(JS_VALUE_GET_TAG(v${objId}) != JS_TAG_OBJECT || !tlr_ic_verify_own_writable(v${objId}, __tlr_atom_${prop}, &_ps_ic_${sid}))) goto deopt_fallback;`);
            lines.push(`      _ps_st_${sid} = 2u;`);
            lines.push(`    }`);
            lines.push(`    _ps_v_${sid} = ${coerceVal(`v${ins.args[1]}`, vIns?.type, sr.valType)};`);
            break;
          }
          const pic = `_pic_${ins.extra._picId}`;
          lines.push(`    if (TLR_UNLIKELY(JS_VALUE_GET_TAG(v${objId}) != JS_TAG_OBJECT)) goto deopt_fallback;`);
          lines.push(`    { int _drc = tlr_frame_defer_set_prop_val(ctx, _fsp, v${objId}, __tlr_atom_${prop}, &${pic}, ${boxOwnedExpr(ins.args[1])}); if (TLR_UNLIKELY(_drc <= 0)) { if (_drc < 0) ${retExcStmt} goto deopt_fallback; } }`);
          break;
        }
        case "CallDirect": {
          const cUid = c2cTargetMap.uids.get(ins.extra.callee);
          const cs = c2cTargetMap.sigs.get(ins.extra.callee);
          const cArgs = [`ctx`, `_fsp`, `_iters_acc`];
          cs.paramTypes.forEach((pt, ix) => {
            const aIns = fn.instrById.get(ins.args[ix]);
            cArgs.push(coerceVal(`v${ins.args[ix]}`, aIns?.type, pt));
          });
          if (cs.retType !== VOID_UNDEF) cArgs.push(`&v${ins.id}`);
          lines.push(`    { int _crc = __tlr_raw_${cUid}(${cArgs.join(", ")}); if (TLR_UNLIKELY(_crc != 0)) { if (_crc > 0) ${retExcStmt} goto deopt_fallback; } }`);
          break;
        }
        case "CallSelf": {
          const sArgs = [`ctx`, `_fsp`, `_iters_acc`];
          sig.paramTypes.forEach((pt, ix) => {
            const aIns = fn.instrById.get(ins.args[ix]);
            sArgs.push(coerceVal(`v${ins.args[ix]}`, aIns?.type, pt));
          });
          lines.push(`    if (TLR_UNLIKELY(((++(*_iters_acc)) & 63u) == 0u)) { int _irc = JS_TalariaPollInterrupt(ctx); if (_fsp->saved_rt) { __tlr_ts->cur_rt = _fsp->saved_rt; _fsp->saved_rt->ctx = _fsp->saved_ctx; } if (TLR_UNLIKELY(_irc != 0)) ${retExcStmt} }`);
          if (sig.retType !== VOID_UNDEF) {
            lines.push(`    { int _src = __tlr_raw_${uid}(${sArgs.join(", ")}, &v${ins.id}); if (TLR_UNLIKELY(_src != 0)) { if (_src > 0) ${retExcStmt} goto deopt_fallback; } }`);
          } else {
            lines.push(`    { int _src = __tlr_raw_${uid}(${sArgs.join(", ")}); if (TLR_UNLIKELY(_src != 0)) { if (_src > 0) ${retExcStmt} goto deopt_fallback; } }`);
          }
          break;
        }
        case "CallComparator": {
          const boxCmpArg = (aid) => {
            const at = fn.instrById.get(aid)?.type;
            if (at === BOXED_ELEM || at === TypeKind.PLAIN_OBJ) return `v${aid}`;
            if (at === NULL_TYPE) return `JS_NULL`;
            if (at === TypeKind.INT32) return `JS_NewInt32(ctx, v${aid})`;
            if (at === TypeKind.BOOL) return `JS_NewBool(ctx, v${aid})`;
            return `JS_NewFloat64(ctx, v${aid})`;
          };
          lines.push(`    { int _krc = __tlr_bcmp_${ins.extra.bundleIdx}(ctx, _fsp, _iters_acc, v${ins.args[0]}, ${boxCmpArg(ins.args[1])}, ${boxCmpArg(ins.args[2])}, &v${ins.id}); if (TLR_UNLIKELY(_krc != 0)) { if (_krc > 0) ${retExcStmt} goto deopt_fallback; } }`);
          break;
        }
        case "Jump": {
          const tgt = fn.blockById(ins.extra.target);
          const cp = emitPhis(b.id, tgt, "    ");
          if (cp) lines.push(cp);
          lines.push(`    goto B${tgt.id};`);
          break;
        }
        case "Branch": {
          const tB = fn.blockById(ins.extra.ifTrue), fB = fn.blockById(ins.extra.ifFalse);
          const tcp = emitPhis(b.id, tB, "        "), fcp = emitPhis(b.id, fB, "        ");
          lines.push(`    if (${asBool(ins.args[0])}) {`);
          if (tcp) lines.push(tcp);
          lines.push(`        goto B${tB.id};`);
          lines.push(`    } else {`);
          if (fcp) lines.push(fcp);
          lines.push(`        goto B${fB.id};`);
          lines.push(`    }`);
          break;
        }
        case "Return":
        case "ReturnAgg": {
          for (const sr of sroaMap.values()) {
            const sid = sr.sid;
            let bExpr = "JS_UNDEFINED";
            if (sr.valType === TypeKind.FLOAT64) bExpr = `tlr_box_num(ctx, _ps_v_${sid})`;
            else if (sr.valType === TypeKind.BOOL) bExpr = `JS_NewBool(ctx, _ps_v_${sid})`;
            else if (sr.valType === TypeKind.PLAIN_OBJ) bExpr = `JS_DupValue(ctx, _ps_v_${sid})`;
            else if (sr.valType === STR_TYPE) bExpr = `tlr_dup_str_desc(ctx, _fsp, _ps_v_${sid})`;
            lines.push(`    if (_ps_st_${sid} == 2u) {`);
            lines.push(`      { int _drc = tlr_frame_defer_set_prop_val(ctx, _fsp, v${sr.objId}, __tlr_atom_${sr.prop}, &_ps_ic_${sid}, ${bExpr}); if (TLR_UNLIKELY(_drc <= 0)) { if (_drc < 0) ${retExcStmt} goto deopt_fallback; } }`);
            lines.push(`    }`);
          }
          if (ins.op === "ReturnAgg") {
            if (!sig.aggMeta.isTuple) for (const k of sig.aggMeta.keys) atomSet.add(k);
            sig.aggMeta.fieldTypes.forEach((ft, fi) => {
              const fIns = fn.instrById.get(ins.args[fi]);
              lines.push(`    *_out_agg_${fi} = ${coerceVal(`v${ins.args[fi]}`, fIns?.type, ft)};`);
            });
            for (let ci = 0; ci < mutCapTypes.length; ci++) {
              const cIns = fn.instrById.get(ins.args[ins.extra.fieldCount + ci]);
              lines.push(`    *_out_cap_${ci} = ${coerceVal(`v${ins.args[ins.extra.fieldCount + ci]}`, cIns?.type, mutCapTypes[ci])};`);
            }
          } else {
            if (sig.retType !== VOID_UNDEF && !ins.extra.implicitUndef) {
              const rIns = fn.instrById.get(ins.args[0]);
              lines.push(`    *_out_val = ${coerceVal(`v${ins.args[0]}`, rIns?.type, sig.retType)};`);
            }
            for (let ci = 0; ci < mutCapTypes.length; ci++) {
              const cIns = fn.instrById.get(ins.args[1 + ci]);
              lines.push(`    *_out_cap_${ci} = ${coerceVal(`v${ins.args[1 + ci]}`, cIns?.type, mutCapTypes[ci])};`);
            }
          }
          lines.push(hasSelf ? `    _rec_d--; return 0;` : `    return 0;`);
          break;
        }
        default: break;
      }
    }
  }
  lines.push(`deopt_fallback:`);
  lines.push(hasSelf ? `    _rec_d--; return -1;` : `    return -1;`);
  lines.push(`}`);
  return { proto: `${emitWorkerPrototypeC(uid, sig, mutCapTypes, singleCaller && !hasSelf)};`, body: lines.join("\n"), mutCapTypes };
}

function emitZeroFrameShellC(kid, uid, builder, sig, mutCapTypes, globalStrPool, shapeIcCounterRef = { val: 0 }) {
  if (typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true) return "";
  const fn = builder.fn;
  const bodyWeight = (!hasAnyLoopHeader(fn) && fn.hasCallSelf)
    ? Math.max(4, Math.min(128, computeStraightLineWork(fn)))
    : computeLoopBodyWeight(fn);
  const entryWeight = (hasAnyLoopHeader(fn) || fn.hasCallSelf) ? (fn.hasCallComparator ? 24 : 0) : Math.min(512, computeStraightLineWork(fn));
  const lines = [];
  lines.push(`static int __tlr_k${kid}(JSContext *ctx, void *b_unused, void *func_obj_ptr, JSValue this_val, int argc, const JSValue *argv, const uint16_t *cap_map, JSValue *out_ret) {`);
  lines.push(`    (void)b_unused; (void)func_obj_ptr; (void)this_val; (void)argc; (void)argv; (void)cap_map;`);
  lines.push(`    static TLR_THREAD uint32_t _pcalls = 0; static TLR_THREAD uint64_t _pwork = 0; static TLR_THREAD uint64_t _piters = 0;`);
  lines.push(`    uint32_t _iters = 0;`);
  lines.push(`    if (TLR_UNLIKELY(!__tlr_ts || !__tlr_ts->cur_rt || __tlr_ts->cur_rt->ctx != ctx)) { if (!tlr_ensure_ctx(ctx)) return -1; }`);
  lines.push(`    if (TLR_UNLIKELY(__tlr_fs_depth >= 32u)) return -1;`);
  lines.push(`    TlrFrameState *_fsp = &__tlr_fs_pool[__tlr_fs_depth++]; tlr_frame_begin(_fsp);`);

  const paramInstrs = [];
  if (fn.blocks.length > 0) {
    for (const ins of fn.blocks[0].instrs) if (!ins.dead && ins.op === "Param") paramInstrs[ins.extra.index] = ins;
  }
  sig.paramTypes.forEach((pt, ix) => {
    const ct = cTypeFor(pt);
    const zVal = ct === "JSValue" ? "JS_NULL" : ct.endsWith("*") ? "NULL" : "0";
    lines.push(`    ${ct} _arg_${ix} = ${zVal};`);
    const pIns = paramInstrs[ix];
    if (pIns?.extra.isArgPresentFlag) {
      const aPos = pIns.extra.argPos;
      lines.push(`    _arg_${ix} = (${aPos} < argc && !JS_IsUndefined(argv[${aPos}])) ? 1 : 0;`);
      return;
    }
    lines.push(`    { JSValue _p_src; bool _skip_unbox = false;`);
    if (pIns?.extra.isThis) {
      lines.push(`      _p_src = this_val;`);
    } else if (pIns?.extra.isCapture) {
      const capSlot = builder.capturedList.indexOf(pIns.extra.capName);
      const reqMut = builder.mutatedCaptureSet.has(pIns.extra.capName) ? 1 : 0;
      lines.push(`      if (TLR_UNLIKELY(!tlr_read_capture(func_obj_ptr, cap_map[${capSlot}], ${reqMut}, &_p_src))) goto shell_deopt;`);
    } else {
      const pIdx = pIns?.extra.argPos !== undefined ? pIns.extra.argPos : (builder.usesThis ? ix - 1 : ix);
      lines.push(`      _p_src = (${pIdx} < argc) ? argv[${pIdx}] : JS_UNDEFINED;`);
      if (pIns?.extra.hasDynDefault) {
        lines.push(`      if (JS_IsUndefined(_p_src)) _skip_unbox = true;`);
      } else if (pIns?.extra.hasConstDefault) {
        const dc = pIns.extra.defaultConst;
        let dcExpr = zVal;
        if (typeof dc === "boolean") dcExpr = dc ? "1" : "0";
        else if (typeof dc === "number") dcExpr = (pt === TypeKind.INT32 || pt === CMP_FN_TYPE) ? `${dc | 0}` : fmtCFloat(dc);
        else if (typeof dc === "string") {
          let sid = globalStrPool.get(dc);
          if (sid === undefined) { sid = globalStrPool.size; globalStrPool.set(dc, sid); }
          dcExpr = `&__tlr_cstr_${sid}`;
        }
        lines.push(`      if (JS_IsUndefined(_p_src)) { _arg_${ix} = ${dcExpr}; _skip_unbox = true; }`);
      } else if (pIns?.extra._nullableOptParam) {
        lines.push(`      if (JS_IsUndefined(_p_src)) { _arg_${ix} = ${zVal}; _skip_unbox = true; }`);
      }
    }
    lines.push(`      if (!_skip_unbox) {`);
    if (pt === CMP_FN_TYPE) {
      lines.push(`        if (JS_IsUndefined(_p_src)) _arg_${ix} = 0; else { _arg_${ix} = tlr_extract_cmp_id(_p_src); if (TLR_UNLIKELY(_arg_${ix} == 0)) goto shell_deopt; }`);
    } else if (pt === BOXED_ELEM) {
      lines.push(`        _arg_${ix} = _p_src;`);
    } else if (pt === TypeKind.INT32) {
      const fnU = pIns?.extra._bitOnlyParam ? "tlr_try_unbox_i32_bit" : pIns?.extra._allowBoolNum ? "tlr_try_unbox_i32_or_bool" : "tlr_try_unbox_i32";
      lines.push(`        if (TLR_UNLIKELY(!${fnU}(_p_src, &_arg_${ix}))) goto shell_deopt;`);
    } else if (pt === TypeKind.FLOAT64) {
      const fnU = pIns?.extra._allowBoolNum ? "tlr_try_unbox_f64_or_bool" : "tlr_try_unbox_f64";
      lines.push(`        if (TLR_UNLIKELY(!${fnU}(_p_src, &_arg_${ix}))) goto shell_deopt;`);
    }
    else if (pt === TypeKind.BOOL) {
      if (pIns?.extra._truthyParam) {
        lines.push(`        int _tb = JS_ToBool(ctx, _p_src); if (TLR_UNLIKELY(_tb < 0)) goto shell_deopt; _arg_${ix} = _tb;`);
      } else {
        lines.push(`        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(_p_src) != JS_TAG_BOOL)) goto shell_deopt; _arg_${ix} = JS_VALUE_GET_BOOL(_p_src);`);
      }
    } else if (pt === SEQ_TYPE) {
      const isRo = pIns && fn.writtenSeqs.has(pIns.id) ? 0 : 1;
      const reqIter = pIns && fn.stdIterSeqs.has(pIns.id) ? 1 : 0;
      const snap = !isRo && fn.hasDeopt ? 1 : 0;
      const isBox = pIns && fn.boxedElemSeqs?.has(pIns.id) ? 1 : 0;
      lines.push(`        if (JS_VALUE_GET_TAG(_p_src) == JS_TAG_NULL) _arg_${ix} = NULL; else { _arg_${ix} = tlr_bind_seq(ctx, _fsp, _p_src, ${isRo}, ${reqIter}, ${snap}, ${isBox}); if (TLR_UNLIKELY(!_arg_${ix})) goto shell_deopt; }`);
    } else if (pt === STR_TYPE) {
      lines.push(`        if (JS_VALUE_GET_TAG(_p_src) == JS_TAG_NULL) _arg_${ix} = NULL; else { _arg_${ix} = tlr_bind_str(ctx, _fsp, _p_src); if (TLR_UNLIKELY(!_arg_${ix})) goto shell_deopt; }`);
    } else {
      lines.push(`        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(_p_src) != JS_TAG_OBJECT && JS_VALUE_GET_TAG(_p_src) != JS_TAG_NULL)) goto shell_deopt; _arg_${ix} = _p_src;`);
    }
    lines.push(`      }`);
    lines.push(`    }`);
  });

  if (sig.retType === AGG_RET) {
    sig.aggMeta.fieldTypes.forEach((ft, fi) => {
      const fct = cTypeFor(ft);
      lines.push(`    ${fct} _agg_f_${fi} = ${fct === "JSValue" ? "JS_NULL" : fct.endsWith("*") ? "NULL" : "0"};`);
    });
  } else if (sig.retType !== VOID_UNDEF) {
    const rct = cTypeFor(sig.retType);
    lines.push(`    ${rct} _raw_ret = ${rct === "JSValue" ? "JS_NULL" : rct.endsWith("*") ? "NULL" : "0"};`);
  }
  mutCapTypes.forEach((ct, ci) => {
    const mct = cTypeFor(ct);
    lines.push(`    ${mct} _cap_final_${ci} = ${mct === "JSValue" ? "JS_NULL" : mct.endsWith("*") ? "NULL" : "0"};`);
  });

  const callArgs = [`ctx`, `_fsp`, `&_iters`, ...sig.paramTypes.map((_, ix) => `_arg_${ix}`)];
  if (sig.retType === AGG_RET) sig.aggMeta.fieldTypes.forEach((_, fi) => callArgs.push(`&_agg_f_${fi}`));
  else if (sig.retType !== VOID_UNDEF) callArgs.push(`&_raw_ret`);
  mutCapTypes.forEach((_, ci) => callArgs.push(`&_cap_final_${ci}`));
  lines.push(`    int _wrc = __tlr_raw_${uid}(${callArgs.join(", ")}); if (_fsp->saved_rt) { __tlr_ts->cur_rt = _fsp->saved_rt; _fsp->saved_rt->ctx = _fsp->saved_ctx; }`);
  lines.push(`    if (TLR_UNLIKELY(_wrc != 0)) { if (_wrc > 0) { tlr_frame_abort(ctx, _fsp); TLR_INC64(&__tlr_aot_hits); *out_ret = JS_EXCEPTION; return 1; } goto shell_deopt; }`);

  const boxShellVal = (expr, ty) => {
    if (ty === TypeKind.INT32) return `JS_NewInt32(ctx, ${expr})`;
    if (ty === TypeKind.BOOL) return `JS_NewBool(ctx, ${expr})`;
    if (ty === TypeKind.FLOAT64) return `tlr_box_num(ctx, ${expr})`;
    if (ty === NULL_TYPE) return `JS_NULL`;
    if (ty === TypeKind.PLAIN_OBJ || ty === BOXED_ELEM) return `JS_DupValue(ctx, ${expr})`;
    if (ty === STR_TYPE) return `tlr_dup_str_desc(ctx, _fsp, ${expr})`;
    if (ty === SEQ_TYPE) return `(!${expr} ? JS_NULL : (${expr}->kind == TLR_SEQ_STRING ? tlr_dup_str_desc(ctx, _fsp, (TlrStrDesc *)${expr}->raw_ptr) : JS_DupValue(ctx, ${expr}->obj)))`;
    return `JS_UNDEFINED`;
  };
  if (sig.retType === AGG_RET) {
    const fCnt = sig.aggMeta.fieldTypes.length;
    lines.push(`    JSValue _boxed_ret;`);
    if (fCnt === 0) {
      lines.push(`    _boxed_ret = ${sig.aggMeta.isTuple ? "JS_NewArray(ctx)" : "JS_NewObject(ctx)"};`);
    } else {
      lines.push(`    { JSValue _afv[${fCnt}];`);
      sig.aggMeta.fieldTypes.forEach((ft, fi) => {
        const freePrev = Array.from({ length: fi }, (_, j) => `JS_FreeValue(ctx, _afv[${j}]);`).join(" ");
        lines.push(`      _afv[${fi}] = ${boxShellVal(`_agg_f_${fi}`, ft)}; if (TLR_UNLIKELY(JS_IsException(_afv[${fi}]))) { ${freePrev} tlr_frame_abort(ctx, _fsp); *out_ret = JS_EXCEPTION; return 1; }`);
      });
      if (sig.aggMeta.isTuple) {
        lines.push(`      _boxed_ret = JS_NewArrayFrom(ctx, ${fCnt}, _afv);`);
      } else {
        const sic = shapeIcCounterRef.val++;
        lines.push(`      JSAtom _afa[${fCnt}] = { ${sig.aggMeta.keys.map((k) => `__tlr_atom_${k}`).join(", ")} };`);
        lines.push(`      _boxed_ret = JS_TalariaNewShapedObject(ctx, &__tlr_ts->cur_rt->shape_tmpls[${sic}], ${fCnt}, _afa, _afv);`);
      }
      lines.push(`    }`);
    }
    lines.push(`    if (TLR_UNLIKELY(JS_IsException(_boxed_ret))) { tlr_frame_abort(ctx, _fsp); *out_ret = JS_EXCEPTION; return 1; }`);
  } else {
    lines.push(`    JSValue _boxed_ret = ${boxShellVal("_raw_ret", sig.retType)}; if (TLR_UNLIKELY(JS_IsException(_boxed_ret))) { tlr_frame_abort(ctx, _fsp); *out_ret = JS_EXCEPTION; return 1; }`);
  }
  for (let ci = 0; ci < builder.mutatedCaptureList.length; ci++) {
    const freePrev = ["JS_FreeValue(ctx, _boxed_ret);", ...Array.from({ length: ci }, (_, k) => `JS_FreeValue(ctx, _boxed_cap_${k});`)].join(" ");
    lines.push(`    JSValue _boxed_cap_${ci} = ${boxShellVal(`_cap_final_${ci}`, mutCapTypes[ci])}; if (TLR_UNLIKELY(JS_IsException(_boxed_cap_${ci}))) { ${freePrev} tlr_frame_abort(ctx, _fsp); *out_ret = JS_EXCEPTION; return 1; }`);
  }
  lines.push(`    bool _has_rw_arr = ${fn.hasCallComparator ? "false" : "_fsp->has_rw_jsarray"};`);
  lines.push(`    bool _has_prop_c = (_fsp->prop_write_count > 0);`);
  lines.push(`    bool _has_commit_c = _has_rw_arr || _has_prop_c || (_fsp->saved_kept_top != __tlr_kept_top);`);
  lines.push(`    if (TLR_UNLIKELY(!tlr_frame_commit(ctx, _fsp))) {`);
  lines.push(`        JS_FreeValue(ctx, _boxed_ret);`);
  for (let ci = 0; ci < builder.mutatedCaptureList.length; ci++) lines.push(`        JS_FreeValue(ctx, _boxed_cap_${ci});`);
  lines.push(`        *out_ret = JS_EXCEPTION; return 1;`);
  lines.push(`    }`);
  for (let ci = 0; ci < builder.mutatedCaptureList.length; ci++) {
    const capSlot = builder.capturedList.indexOf(builder.mutatedCaptureList[ci]);
    lines.push(`    tlr_write_capture(ctx, func_obj_ptr, cap_map[${capSlot}], _boxed_cap_${ci});`);
  }
  lines.push(`    TLR_INC64(&__tlr_aot_hits);`);
  lines.push(`    int _rc_ok = 0;`);
  lines.push(`    if (TLR_UNLIKELY(_pcalls < (__tlr_jit_mode ? 8u : 12u) && tlr_prof_should_unbind(_has_rw_arr, _has_prop_c, _has_commit_c, &_pcalls, &_pwork, &_piters, _iters, ${bodyWeight}u, ${entryWeight}u))) _rc_ok = -2;`);
  lines.push(`    *out_ret = _boxed_ret;`);
  lines.push(`    return _rc_ok;`);
  lines.push(`shell_deopt:`);
  lines.push(`    tlr_frame_abort(ctx, _fsp);`);
  lines.push(`    TLR_INC64(&__tlr_deopt_hits);`);
  lines.push(`    return -1;`);
  lines.push(`}`);
  return lines.join("\n");
}

function evalConst(node, map) {
  if (!node) return undefined;
  if (node.type === "Literal") {
    if (typeof node.value === "number" || typeof node.value === "boolean" || (typeof node.value === "string" && node.value.length <= 4096)) return node.value;
    return undefined;
  }
  if (node.type === "Identifier") {
    if (node.name === "Infinity") return Infinity;
    if (node.name === "NaN") return NaN;
    return map.get(node.name);
  }
  if (node.type === "MemberExpression" && !node.computed && node.object.type === "Identifier" && node.property.type === "Identifier") {
    if (node.object.name === "Math" && MATH_CONSTS.has(node.property.name)) return MATH_CONSTS.get(node.property.name);
    if (node.object.name === "Number" && NUMBER_CONSTS.has(node.property.name)) return NUMBER_CONSTS.get(node.property.name);
  }
  if (node.type === "UnaryExpression") {
    const v = evalConst(node.argument, map);
    if (v === undefined) return undefined;
    if (node.operator === "-") return -v;
    if (node.operator === "+") return +v;
    if (node.operator === "~") return ~v;
    if (node.operator === "!") return !v;
  }
  if (node.type === "BinaryExpression") {
    const l = evalConst(node.left, map), r = evalConst(node.right, map);
    if (l === undefined || r === undefined) return undefined;
    switch (node.operator) {
      case "+":
        if (typeof l === "number" && typeof r === "number") return l + r;
        if (typeof l === "string" && typeof r === "string" && l.length + r.length <= 4096) return l + r;
        return undefined;
      case "-": return l - r;
      case "*": return l * r;
      case "/": return l / r;
      case "%": return l % r;
      case "<<": return l << r;
      case ">>": return l >> r;
      case ">>>": return l >>> r;
      case "|": return l | r;
      case "&": return l & r;
      case "^": return l ^ r;
      default: return undefined;
    }
  }
  return undefined;
}

export function compileJsFileSelectiveAot(sourceText, fileLabel, nextKidRef, globalAtomSet, globalStrPool = new Map(), nextUidRef = { val: 0 }, nextCidRef = { val: 1 }, nextBundleIdxRef = { val: 0 }, shapeIcCounterRef = { val: 0 }) {
  let parsed;
  try {
    parsed = parseAuto(sourceText);
  } catch {
    return { transformedJs: null, kernels: [], rawWorkers: [], compiledCount: 0 };
  }
  const { ast } = parsed;

  // Intern typeof canonical literals up front
  const internStr = (s) => {
    let id = globalStrPool.get(s);
    if (id === undefined) { id = globalStrPool.size; globalStrPool.set(s, id); }
    return id;
  };
  const typeofStrIds = {
    number: internStr("number"),
    boolean: internStr("boolean"),
    string: internStr("string"),
    object: internStr("object"),
    function: internStr("function"),
    undefined: internStr("undefined"),
  };

  const globalMutated = new Set();
  const declCounts = new Map();
  const nonConstBindings = new Set();
  const unsupportedOuterConsts = new Set();
  const rawBigIntDecls = [];
  const isBigIntInitNode = (nd) => {
    if (!nd) return false;
    if (nd.type === "Literal" && (typeof nd.value === "bigint" || Boolean(nd.bigint))) return true;
    if (nd.type === "CallExpression" && nd.callee?.type === "Identifier" && nd.callee.name === "BigInt") return true;
    if (nd.type === "Identifier" && unsupportedOuterConsts.has(nd.name)) return true;
    if (nd.type === "UnaryExpression" && isBigIntInitNode(nd.argument)) return true;
    if (nd.type === "BinaryExpression" && (isBigIntInitNode(nd.left) || isBigIntInitNode(nd.right))) return true;
    return false;
  };
  let fileHasDirectEval = false;

  walkAst(ast, (n) => {
    if (n.type === "CallExpression" && n.callee?.type === "Identifier" && n.callee.name === "eval") fileHasDirectEval = true;
    if (n.type === "WithStatement") fileHasDirectEval = true;
    if (n.type === "AssignmentExpression") {
      if (n.left.type === "Identifier") globalMutated.add(n.left.name);
      else walkAst(n.left, (ln) => { if (ln.type === "Identifier") globalMutated.add(ln.name); });
    }
    if (n.type === "UpdateExpression" && n.argument.type === "Identifier") globalMutated.add(n.argument.name);
    if (n.type === "ForInStatement" || n.type === "ForOfStatement") {
      walkAst(n.left, (ln) => { if (ln.type === "Identifier") globalMutated.add(ln.name); });
    }
    if (n.type === "VariableDeclaration") {
      for (const d of n.declarations) {
        if (d.id.type === "Identifier") {
          declCounts.set(d.id.name, (declCounts.get(d.id.name) || 0) + 1);
          if (!d.init) globalMutated.add(d.id.name);
          if (n.kind !== "const") nonConstBindings.add(d.id.name);
          if (d.init) rawBigIntDecls.push(d);
        }
      }
    }
    if ((n.type === "FunctionDeclaration" || n.type === "ClassDeclaration") && n.id?.name) {
      declCounts.set(n.id.name, (declCounts.get(n.id.name) || 0) + 1);
    }
    if (isFnNode(n)) {
      for (const p of n.params) {
        walkAst(p.type === "AssignmentPattern" ? p.left : p, (pn) => {
          if (pn.type === "Identifier") {
            declCounts.set(pn.name, (declCounts.get(pn.name) || 0) + 1);
            nonConstBindings.add(pn.name);
          }
        });
      }
    }
  });

  for (let _bp = 0; _bp < 3; _bp++) {
    let added = false;
    for (const d of rawBigIntDecls) {
      if (!globalMutated.has(d.id.name) && !unsupportedOuterConsts.has(d.id.name) && isBigIntInitNode(d.init)) {
        unsupportedOuterConsts.add(d.id.name);
        added = true;
      }
    }
    if (!added) break;
  }
  const constsMap = new Map();
  constsMap._unsupported = unsupportedOuterConsts;
  const taAliases = new Map(TA_ENUM_BY_NAME);
  if (!fileHasDirectEval && sourceText.length <= 350000) {
    walkAst(ast, (n) => {
      if (n.type === "VariableDeclaration") {
        for (const d of n.declarations) {
          if (d.id.type === "Identifier" && d.init && !globalMutated.has(d.id.name) && declCounts.get(d.id.name) === 1) {
            if (d.init.type === "Identifier" && taAliases.has(d.init.name)) {
              taAliases.set(d.id.name, taAliases.get(d.init.name));
            } else {
              const val = evalConst(d.init, constsMap);
              if (val !== undefined) constsMap.set(d.id.name, val);
            }
          }
        }
      }
    });
  }

  const isTbcTarget = Boolean(typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true);
  const hasModuleDecl = (ast.body || []).some((s) =>
    s.type === "ImportDeclaration" ||
    s.type === "ExportNamedDeclaration" ||
    s.type === "ExportDefaultDeclaration" ||
    s.type === "ExportAllDeclaration"
  );
  const isClassicScript = !globalThis.__TALARIA_FORCE_MODULE && !hasModuleDecl && !String(fileLabel || "").endsWith(".mjs");
  const scriptGlobals = (isTbcTarget && isClassicScript && !fileHasDirectEval) ? new Set() : null;
  if (scriptGlobals) {
    scriptGlobals._lex = new Set();
    scriptGlobals._constLex = new Set();
    for (const stmt of ast.body || []) {
      if (stmt.type === "VariableDeclaration") {
        for (const d of stmt.declarations) {
          if (d.id.type === "Identifier" && !BUILTIN_GLOBALS.has(d.id.name) && !constsMap.has(d.id.name) && !unsupportedOuterConsts.has(d.id.name)) {
            if (stmt.kind === "var") {
              scriptGlobals.add(d.id.name);
            } else {
              scriptGlobals._lex.add(d.id.name);
              if (stmt.kind === "const") scriptGlobals._constLex.add(d.id.name);
            }
          }
        }
      } else if (stmt.type === "FunctionDeclaration" && stmt.id?.name) {
        if (!BUILTIN_GLOBALS.has(stmt.id.name)) scriptGlobals.add(stmt.id.name);
      } else if (stmt.type === "ClassDeclaration" && stmt.id?.name) {
        if (!BUILTIN_GLOBALS.has(stmt.id.name)) scriptGlobals._lex.add(stmt.id.name);
      }
    }
    // Also include top-level undeclared assigned globals (like BI_DB, BI_DM, BI_DV in V8 crypto.js)
    for (const gName of globalMutated) {
      if (!BUILTIN_GLOBALS.has(gName) && !unsupportedOuterConsts.has(gName) && (declCounts.get(gName) || 0) === 0) {
        scriptGlobals.add(gName);
      }
    }
  }

  // Annotate every AST function node inside ClassDeclaration / ClassExpression with its lexical enclosing class chain!
  const annotateClassScopes = (node, clsStack, parent = null) => {
    if (!node || typeof node !== "object") return;
    let nextStack = clsStack;
    if (node.type === "ClassDeclaration" || node.type === "ClassExpression") {
      const cn = node.id?.name || (parent?.type === "VariableDeclarator" && parent.id.type === "Identifier" ? parent.id.name : null);
      if (cn) nextStack = [...clsStack, cn];
    }
    if (isFnNode(node) && nextStack.length > 0) node._enclosingClasses = nextStack;
    forEachAstChild(node, (ch) => annotateClassScopes(ch, nextStack, node));
  };
  annotateClassScopes(ast, []);

  // Harvest Same-Bundle Pure Constructors, ES2022 #private Fields/Getters/Methods & Prototype/Static Methods
  const bundleOopInfo = isTbcTarget && !fileHasDirectEval ? {
    ctors: new Map(),             // className -> { params, defaults, fields: [{key, expr}], freeRefs }
    methodsByName: new Map(),     // methodName -> [{ className, methodName, params, defaults, minArgs, inlineExpr, inlineBlock, retClassName, fnNode, freeRefs }]
    staticMethods: new Map(),     // `${className}.${mName}` -> candidate
    mutatedStaticProps: new Set(),// `${className}.${prop}` mutated via assignment
    privMethodMap: new Map(),     // `${className}.#${name}` -> candidate
    classFields: new Map(),       // className -> Set(fieldName)
    classMethods: new Map(),      // className -> Set(methodName)
    classPrivFields: new Map(),   // className -> Set("#field")
    classPrivMethods: new Map(),  // className -> Set("#method")
    classGetters: new Map(),      // className -> Map(pubName -> "@@priv:Owner:#field")
    brandedClasses: new Set(),    // classes declaring instance private methods
    subclassedClasses: new Set(), // base classes extended via `extends Base`
    superClassOf: new Map(),      // derivedClass -> baseClass
    allClassNames: new Set(),
    strictObjFields: new Set(),
    strictBoolFields: new Set(),
    callableKernelNodes: new Set(),
    fnNodeToKernelKey: new Map(),
    rawMethodNodes: [],           // [{ className, methodName, kernelKey, isPrivate, fnNode }]
    kernelMethodRetTy: new Map(), // methodName or `${className}.#${name}` -> retType
    kernelMethodParamObj: new Map(), // kernelKey -> Set<userArgIdx> expecting PLAIN_OBJ
  } : null;

  if (bundleOopInfo) {
    // Pass 0: Collect all class names, inheritance links, private fields/methods, trivial private getters & mutated static props
    walkAst(ast, (stmt, parent) => {
      if (stmt.type === "AssignmentExpression" && stmt.left.type === "MemberExpression" && !stmt.left.computed &&
          stmt.left.object.type === "Identifier" && stmt.left.property.type === "Identifier") {
        bundleOopInfo.mutatedStaticProps.add(`${stmt.left.object.name}.${stmt.left.property.name}`);
      }
      if (stmt.type === "ClassDeclaration" || stmt.type === "ClassExpression") {
        const cName = stmt.id?.name || (parent?.type === "VariableDeclarator" && parent.id.type === "Identifier" ? parent.id.name : null);
        if (!cName) return;
        bundleOopInfo.allClassNames.add(cName);
        if (stmt.superClass?.type === "Identifier") {
          bundleOopInfo.subclassedClasses.add(stmt.superClass.name);
          bundleOopInfo.superClassOf.set(cName, stmt.superClass.name);
        }
        const pFields = new Set();
        const pMethods = new Set();
        const gMap = new Map();
        for (const el of stmt.body?.body || []) {
          if (el.type === "PropertyDefinition" && el.key?.type === "PrivateIdentifier") {
            pFields.add("#" + el.key.name);
          } else if (el.type === "MethodDefinition" && el.key?.type === "PrivateIdentifier") {
            if (el.kind === "method") {
              pMethods.add("#" + el.key.name);
              if (!el.static) bundleOopInfo.brandedClasses.add(cName);
            }
          } else if (el.type === "MethodDefinition" && !el.static && !el.computed && el.kind === "get" && el.key?.type === "Identifier") {
            const gb = el.value?.body?.body;
            if (gb && gb.length === 1 && gb[0].type === "ReturnStatement" &&
                gb[0].argument?.type === "MemberExpression" && !gb[0].argument.computed &&
                gb[0].argument.object.type === "ThisExpression" &&
                gb[0].argument.property.type === "PrivateIdentifier") {
              gMap.set(el.key.name, `@@priv:${cName}:#${gb[0].argument.property.name}`);
            }
          }
        }
        bundleOopInfo.classPrivFields.set(cName, pFields);
        bundleOopInfo.classPrivMethods.set(cName, pMethods);
        bundleOopInfo.classGetters.set(cName, gMap);
      }
    });
    // Propagate inherited trivial private getters down derived classes
    for (const cName of bundleOopInfo.allClassNames) {
      const gMap = bundleOopInfo.classGetters.get(cName);
      let sup = bundleOopInfo.superClassOf.get(cName);
      while (sup && gMap) {
        const sg = bundleOopInfo.classGetters.get(sup);
        if (sg) for (const [gk, gv] of sg.entries()) if (!gMap.has(gk)) gMap.set(gk, gv);
        sup = bundleOopInfo.superClassOf.get(sup);
      }
    }

    const collectFreeRefs = (rootNd, localNames) => {
      const refs = new Set();
      if (!rootNd) return refs;
      walkAst(rootNd, (n, par) => {
        if (n.type !== "Identifier" || localNames.has(n.name) || BUILTIN_GLOBALS.has(n.name) || n.name === "undefined") return;
        if (par?.type === "MemberExpression" && par.property === n && !par.computed) return;
        if (par?.type === "Property" && par.key === n && !par.computed) return;
        if (par?.type === "VariableDeclarator" && par.id === n) return;
        refs.add(n.name);
      });
      return refs;
    };

    const isSafeInlineExpr = (nd, allowedIds, ownerClass = null, depth = 0) => {
      if (!nd || depth > 9) return false;
      switch (nd.type) {
        case "Literal":
          return typeof nd.value === "number" || typeof nd.value === "boolean" || typeof nd.value === "string" || nd.value === null;
        case "ThisExpression":
          return true;
        case "Identifier":
          return allowedIds.has(nd.name) || nd.name === "undefined" || constsMap.has(nd.name) || bundleOopInfo.allClassNames.has(nd.name);
        case "UnaryExpression":
          return ["-", "+", "!", "~", "void"].includes(nd.operator) && isSafeInlineExpr(nd.argument, allowedIds, ownerClass, depth + 1);
        case "BinaryExpression":
          return ["+", "-", "*", "/", "%", "**", "<<", ">>", ">>>", "|", "&", "^", "===", "!==", "==", "!=", "<", "<=", ">", ">="].includes(nd.operator) &&
                 isSafeInlineExpr(nd.left, allowedIds, ownerClass, depth + 1) && isSafeInlineExpr(nd.right, allowedIds, ownerClass, depth + 1);
        case "ConditionalExpression":
          return isSafeInlineExpr(nd.test, allowedIds, ownerClass, depth + 1) &&
                 isSafeInlineExpr(nd.consequent, allowedIds, ownerClass, depth + 1) &&
                 isSafeInlineExpr(nd.alternate, allowedIds, ownerClass, depth + 1);
        case "MemberExpression":
          if (nd.computed) return false;
          if (nd.property.type === "PrivateIdentifier") {
            return Boolean(ownerClass && bundleOopInfo.classPrivFields.get(ownerClass)?.has("#" + nd.property.name)) &&
                   isSafeInlineExpr(nd.object, allowedIds, ownerClass, depth + 1);
          }
          if (nd.property.type !== "Identifier") return false;
          if (nd.object.type === "Identifier" && nd.object.name === "Math") return MATH_CONSTS.has(nd.property.name);
          return isSafeInlineExpr(nd.object, allowedIds, ownerClass, depth + 1);
        case "NewExpression":
          if (nd.callee.type !== "Identifier" || nd.arguments.some((a) => a.type === "SpreadElement")) return false;
          if (nd.callee.name === "Array" && nd.arguments.length === 0) return true;
          return nd.arguments.length <= 6 && nd.arguments.every((a) => isSafeInlineExpr(a, allowedIds, ownerClass, depth + 1));
        case "CallExpression":
          if (nd.arguments.some((a) => a.type === "SpreadElement") || nd.arguments.length > 6) return false;
          if (nd.callee.type === "MemberExpression" && !nd.callee.computed) {
            if (nd.callee.property.type === "PrivateIdentifier") {
              return Boolean(ownerClass && bundleOopInfo.classPrivMethods.get(ownerClass)?.has("#" + nd.callee.property.name)) &&
                     isSafeInlineExpr(nd.callee.object, allowedIds, ownerClass, depth + 1) &&
                     nd.arguments.every((a) => isSafeInlineExpr(a, allowedIds, ownerClass, depth + 1));
            }
            if (nd.callee.property.type === "Identifier") {
              if (nd.callee.object.type === "Identifier" && nd.callee.object.name === "Math") {
                const m = nd.callee.property.name;
                return (SUPPORTED_MATH_1.has(m) || SUPPORTED_MATH_2.has(m) || m === "min" || m === "max") &&
                       nd.arguments.every((a) => isSafeInlineExpr(a, allowedIds, ownerClass, depth + 1));
              }
              return isSafeInlineExpr(nd.callee.object, allowedIds, ownerClass, depth + 1) &&
                     nd.arguments.every((a) => isSafeInlineExpr(a, allowedIds, ownerClass, depth + 1));
            }
          }
          return false;
        default:
          return false;
      }
    };

    const isSafeInlineBlock = (blockNd, paramsList, ownerClass, selfMethodName) => {
      if (!blockNd || blockNd.type !== "BlockStatement" || blockNd.body.length === 0 || blockNd.body.length > 10) return false;
      if (blockNd.end - blockNd.start > 900) return false;
      let bad = false;
      let stmtCnt = 0;
      const localNames = new Set(paramsList);
      walkAst(blockNd, (n, par) => {
        if (bad) return;
        if (n.type === "ForStatement" || n.type === "WhileStatement" || n.type === "DoWhileStatement" ||
            n.type === "ForOfStatement" || n.type === "ForInStatement" || n.type === "SwitchStatement" ||
            n.type === "TryStatement" || n.type === "ThrowStatement" || n.type === "WithStatement" ||
            n.type === "Super" || n.type === "YieldExpression" || n.type === "AwaitExpression" ||
            n.type === "SpreadElement" || n.type === "ChainExpression" ||
            (n !== blockNd && (isFnNode(n) || n.type === "ClassDeclaration" || n.type === "ClassExpression"))) {
          bad = true;
          return;
        }
        if (n.type === "VariableDeclaration") {
          if (n.kind === "var") { bad = true; return; }
          for (const d of n.declarations) {
            if (d.id.type !== "Identifier") { bad = true; return; }
            localNames.add(d.id.name);
          }
        }
        if (n.type === "ExpressionStatement" || n.type === "ReturnStatement" || n.type === "IfStatement" || n.type === "VariableDeclaration") {
          stmtCnt++;
          if (stmtCnt > 14) { bad = true; return; }
        }
        if (n.type === "CallExpression") {
          if (n.arguments.some((a) => a.type === "SpreadElement")) { bad = true; return; }
          if (n.callee.type === "MemberExpression" && !n.callee.computed) {
            const pNm = n.callee.property.type === "PrivateIdentifier" ? ("#" + n.callee.property.name) : n.callee.property.name;
            if (pNm === selfMethodName) { bad = true; return; }
          } else {
            bad = true;
            return;
          }
        }
        if (n.type === "PrivateIdentifier") {
          if (!(par?.type === "MemberExpression" && par.property === n && !par.computed) || !ownerClass) { bad = true; return; }
          const pk = "#" + n.name;
          if (!bundleOopInfo.classPrivFields.get(ownerClass)?.has(pk) &&
              !bundleOopInfo.classPrivMethods.get(ownerClass)?.has(pk)) {
            bad = true;
          }
        }
      });
      return !bad ? localNames : null;
    };

    const extractParams = (fnNd, ownerClass = null) => {
      const params = [], defaults = [];
      let minArgs = 0;
      for (let i = 0; i < fnNd.params.length; i++) {
        const p = fnNd.params[i];
        if (p.type === "Identifier") {
          params.push(p.name); defaults.push(null);
          if (defaults.every((d) => d === null)) minArgs = i + 1;
        } else if (p.type === "AssignmentPattern" && p.left.type === "Identifier" && isSafeInlineExpr(p.right, new Set(params), ownerClass)) {
          params.push(p.left.name); defaults.push(p.right);
        } else {
          return null;
        }
      }
      return { params, defaults, minArgs };
    };

    const abortedCtors = new Set();
    const tryHarvestCtor = (cName, fnNd, propDefs = []) => {
      if (!cName || globalMutated.has(cName) || abortedCtors.has(cName)) return;
      if (bundleOopInfo.ctors.has(cName)) { abortedCtors.add(cName); bundleOopInfo.ctors.delete(cName); return; }
      const pInfo = fnNd ? extractParams(fnNd, cName) : { params: [], defaults: [], minArgs: 0 };
      if (!pInfo || pInfo.params.length > 8) return;
      if (fnNd && (fnNd.async || fnNd.generator || fnNd.body?.type !== "BlockStatement")) return;
      const stmts = fnNd ? fnNd.body.body : [];
      if ((stmts.length === 0 && propDefs.length === 0) || stmts.length + propDefs.length > 14) return;
      const allowed = new Set(pInfo.params);
      const fieldMap = new Map();
      // Prepend ES2022 private brand at slot 0 to match QuickJS `<class_fields_init>` exact JSShape!
      if (bundleOopInfo.brandedClasses.has(cName)) {
        fieldMap.set(`@@brand:${cName}`, { type: "Identifier", name: "undefined" });
      }
      for (const pd of propDefs) {
        if (!pd.key || pd.key === "__proto__") return;
        if (pd.init && !isSafeInlineExpr(pd.init, new Set(), cName)) return;
        fieldMap.set(pd.key, pd.init || { type: "Identifier", name: "undefined" });
      }
      for (const st of stmts) {
        if (st.type !== "ExpressionStatement" || st.expression.type !== "AssignmentExpression" || st.expression.operator !== "=") return;
        const lhs = st.expression.left, rhs = st.expression.right;
        if (lhs.type !== "MemberExpression" || lhs.computed || lhs.object.type !== "ThisExpression") return;
        let k = null;
        if (lhs.property.type === "Identifier") k = lhs.property.name;
        else if (lhs.property.type === "PrivateIdentifier") k = `@@priv:${cName}:#${lhs.property.name}`;
        if (!k || k === "__proto__") return;
        let usesThisInRhs = false;
        walkAst(rhs, (rn) => { if (rn.type === "ThisExpression") usesThisInRhs = true; });
        if (usesThisInRhs || !isSafeInlineExpr(rhs, allowed, cName)) return;
        fieldMap.set(k, rhs);
      }
      if (fieldMap.size === 0 || fieldMap.size > 12) return;
      const fields = [...fieldMap.entries()].map(([key, expr]) => ({ key, expr }));
      const freeRefs = new Set([cName]);
      for (const f of fields) for (const r of collectFreeRefs(f.expr, allowed)) freeRefs.add(r);
      bundleOopInfo.ctors.set(cName, { params: pInfo.params, defaults: pInfo.defaults, fields, freeRefs });
      bundleOopInfo.classFields.set(cName, new Set(fieldMap.keys()));
    };

    const recordMethod = (cName, mName, fnNd, { isStatic = false, isPrivate = false } = {}) => {
      if (!cName || !mName || mName === "constructor" || !fnNd || fnNd.async || fnNd.generator) return;
      let usesSuper = false;
      walkAst(fnNd.body, (n) => { if (n.type === "Super") usesSuper = true; });
      if (usesSuper) return;
      const kernelKey = isPrivate ? `${cName}.${mName}` : mName;
      if (!isStatic) {
        if (!bundleOopInfo.classMethods.has(cName)) bundleOopInfo.classMethods.set(cName, new Set());
        bundleOopInfo.classMethods.get(cName).add(mName);
        bundleOopInfo.rawMethodNodes.push({ className: cName, methodName: mName, kernelKey, isPrivate, fnNode: fnNd });
        bundleOopInfo.fnNodeToKernelKey.set(fnNd, kernelKey);
      }
      const pInfo = extractParams(fnNd, cName);
      if (!pInfo || pInfo.params.length > 6) return;
      let inlineExpr = null;
      let inlineBlock = null;
      if (fnNd.body?.type !== "BlockStatement") {
        inlineExpr = fnNd.body;
      } else if (fnNd.body.body.length === 1 && fnNd.body.body[0].type === "ReturnStatement" && fnNd.body.body[0].argument) {
        inlineExpr = fnNd.body.body[0].argument;
      }
      const allowed = new Set(pInfo.params);
      if (inlineExpr && !isSafeInlineExpr(inlineExpr, allowed, cName)) inlineExpr = null;
      let localNames = allowed;
      if (!inlineExpr && sourceText.length <= 120000 && fnNd.body?.type === "BlockStatement") {
        const blkLocals = isSafeInlineBlock(fnNd.body, pInfo.params, cName, mName);
        if (blkLocals) {
          inlineBlock = fnNd.body;
          localNames = blkLocals;
        }
      }
      const retClassName = (inlineExpr?.type === "NewExpression" && inlineExpr.callee.type === "Identifier") ? inlineExpr.callee.name : null;
      const freeRefs = collectFreeRefs(inlineExpr || inlineBlock, localNames);
      if (!isStatic && !isPrivate) freeRefs.add(cName);
      const cand = {
        className: cName,
        methodName: mName,
        isStatic,
        isPrivate,
        params: pInfo.params,
        defaults: pInfo.defaults,
        minArgs: pInfo.minArgs,
        inlineExpr,
        inlineBlock,
        retClassName,
        fnNode: fnNd,
        freeRefs,
      };
      if (isStatic) {
        if (!isPrivate) bundleOopInfo.staticMethods.set(`${cName}.${mName}`, cand);
      } else if (isPrivate) {
        bundleOopInfo.privMethodMap.set(`${cName}.${mName}`, cand);
      } else {
        if (!bundleOopInfo.methodsByName.has(mName)) bundleOopInfo.methodsByName.set(mName, []);
        bundleOopInfo.methodsByName.get(mName).push(cand);
      }
    };

    const topFnByName = new Map();
    walkAst(ast, (stmt, parent) => {
      if (stmt.type === "FunctionDeclaration" && stmt.id?.name) {
        if (!topFnByName.has(stmt.id.name)) topFnByName.set(stmt.id.name, stmt);
        else topFnByName.set(stmt.id.name, null);
        tryHarvestCtor(stmt.id.name, stmt);
      } else if (stmt.type === "ClassDeclaration" || stmt.type === "ClassExpression") {
        const cName = stmt.id?.name || (parent?.type === "VariableDeclarator" && parent.id.type === "Identifier" ? parent.id.name : null);
        if (!cName) return;
        const propDefs = [];
        let ctorFn = null;
        for (const el of stmt.body?.body || []) {
          if (el.type === "PropertyDefinition" && !el.static && !el.computed) {
            if (el.key?.type === "Identifier") propDefs.push({ key: el.key.name, init: el.value });
            else if (el.key?.type === "PrivateIdentifier") propDefs.push({ key: `@@priv:${cName}:#${el.key.name}`, init: el.value });
            else propDefs.push({ key: null, init: null });
          } else if (el.type === "PropertyDefinition" && !el.static) {
            propDefs.push({ key: null, init: null });
          } else if (el.type === "MethodDefinition" && !el.computed) {
            if (!el.static && el.kind === "constructor" && el.key?.type === "Identifier") {
              ctorFn = el.value;
            } else if (el.kind === "method") {
              if (el.key?.type === "Identifier") {
                recordMethod(cName, el.key.name, el.value, { isStatic: Boolean(el.static), isPrivate: false });
              } else if (el.key?.type === "PrivateIdentifier") {
                recordMethod(cName, "#" + el.key.name, el.value, { isStatic: Boolean(el.static), isPrivate: true });
              }
            }
          }
        }
        if (!stmt.superClass && (ctorFn || propDefs.length > 0)) {
          tryHarvestCtor(cName, ctorFn, propDefs);
        }
      }
    });
    for (const [k, v] of [...topFnByName.entries()]) if (!v) topFnByName.delete(k);

    // Harvest ES5 prototype methods
    const protoDynSlots = new Set();
    walkAst(ast, (n) => {
      if (n.type !== "AssignmentExpression" || n.operator !== "=") return;
      const lhs = n.left, rhs = n.right;
      if (lhs.type === "MemberExpression" && !lhs.computed && lhs.property.type === "Identifier" &&
          lhs.object.type === "MemberExpression" && !lhs.object.computed &&
          lhs.object.object.type === "Identifier" && lhs.object.property.type === "Identifier" &&
          lhs.object.property.name === "prototype") {
        const cName = lhs.object.object.name;
        const mName = lhs.property.name;
        if (isFnNode(rhs)) {
          recordMethod(cName, mName, rhs);
        } else if (rhs.type === "Identifier" && topFnByName.has(rhs.name) && !globalMutated.has(rhs.name)) {
          recordMethod(cName, mName, topFnByName.get(rhs.name));
        } else {
          protoDynSlots.add(mName);
        }
      } else if (lhs.type === "MemberExpression" && !lhs.computed &&
                 lhs.object.type === "Identifier" && lhs.property.type === "Identifier" &&
                 lhs.property.name === "prototype" && rhs.type === "ObjectExpression") {
        const cName = lhs.object.name;
        for (const pr of rhs.properties) {
          if (pr.type === "Property" && !pr.computed && pr.kind === "init" && pr.key.type === "Identifier" && isFnNode(pr.value)) {
            recordMethod(cName, pr.key.name, pr.value);
          }
        }
      }
    });

    // Validate NewExpression references inside harvested inlineExprs & inlineBlocks
    const validateCandNew = (item) => {
      const root = item.inlineExpr || item.inlineBlock;
      if (!root) return;
      let badNew = false;
      walkAst(root, (nd) => {
        if (nd.type === "NewExpression") {
          const cn = nd.callee?.name;
          if (cn !== "Array" && !bundleOopInfo.ctors.has(cn)) badNew = true;
        }
      });
      if (badNew) {
        item.inlineExpr = null;
        item.inlineBlock = null;
      }
    };
    for (const list of bundleOopInfo.methodsByName.values()) for (const item of list) validateCandNew(item);
    for (const item of bundleOopInfo.staticMethods.values()) validateCandNew(item);
    for (const item of bundleOopInfo.privMethodMap.values()) validateCandNew(item);

    // Whole-bundle co-inductive constructor/method/local/field static type classifier (strictObjFields & strictBoolFields)
    {
      const ctorCallArgs = new Map();   // className -> Array<Array<{ expr, fnNode, className }>>
      const methodCallArgs = new Map(); // methodKey -> Array<Array<{ expr, fnNode, className }>>
      const fnLocalAssigns = new Map(); // fnNode -> Map<varName, Array<expr>>
      const fnParamIndex = new Map();   // fnNode -> Map<paramName, index>
      const fnMeta = new Map();         // fnNode -> { className, isCtor, methodKey }

      const addCallArg = (map, key, idx, item) => {
        if (!key || !item?.expr) return;
        if (!map.has(key)) map.set(key, []);
        const arr = map.get(key);
        while (arr.length <= idx) arr.push([]);
        arr[idx].push(item);
      };

      const fieldAssigns = new Map();
      const recAssign = (propKey, expr, fnNode = null, className = null) => {
        if (!propKey || propKey === "__proto__" || propKey === "prototype") return;
        let list = fieldAssigns.get(propKey);
        if (!list) { list = []; fieldAssigns.set(propKey, list); }
        list.push({ expr, fnNode, className });
      };
      const indexOopDataFlow = (node, curFn = null, curCls = null, parent = null) => {
        if (!node || typeof node !== "object") return;
        let nextCls = curCls;
        if (node.type === "ClassDeclaration" || node.type === "ClassExpression") {
          const cn = node.id?.name || (parent?.type === "VariableDeclarator" && parent.id.type === "Identifier" ? parent.id.name : null);
          if (cn) nextCls = cn;
        }
        let nextFn = curFn;
        if (isFnNode(node)) {
          nextFn = node;
          const pMap = new Map(), lMap = new Map();
          (node.params || []).forEach((pr, pi) => {
            if (pr.type === "Identifier") pMap.set(pr.name, pi);
            else if (pr.type === "AssignmentPattern" && pr.left.type === "Identifier") {
              pMap.set(pr.left.name, pi);
              lMap.set(pr.left.name, [pr.right]);
            }
          });
          fnParamIndex.set(node, pMap);
          fnLocalAssigns.set(node, lMap);
          let isCtor = false, methodKey = null;
          if (parent?.type === "MethodDefinition" && !parent.computed && nextCls) {
            if (parent.kind === "constructor") isCtor = true;
            else if (parent.kind === "method") methodKey = parent.key?.type === "PrivateIdentifier" ? `${nextCls}.#${parent.key.name}` : parent.key?.name;
          } else if (node.type === "FunctionDeclaration" && node.id?.name && bundleOopInfo.ctors.has(node.id.name)) {
            isCtor = true; nextCls = node.id.name;
          }
          fnMeta.set(node, { className: nextCls, isCtor, methodKey });
        } else if (curFn) {
          const lMap = fnLocalAssigns.get(curFn), pMap = fnParamIndex.get(curFn);
          if (node.type === "VariableDeclarator" && node.id.type === "Identifier" && !pMap.has(node.id.name)) {
            if (!lMap.has(node.id.name)) lMap.set(node.id.name, []);
            lMap.get(node.id.name).push(node.init || { type: "Identifier", name: "undefined" });
          } else if (node.type === "AssignmentExpression" && node.left.type === "Identifier") {
            pMap.delete(node.left.name);
            if (!lMap.has(node.left.name)) lMap.set(node.left.name, []);
            lMap.get(node.left.name).push(node.operator === "=" ? node.right : null);
          } else if (node.type === "UpdateExpression" && node.argument.type === "Identifier") {
            pMap.delete(node.argument.name);
            if (!lMap.has(node.argument.name)) lMap.set(node.argument.name, []);
            lMap.get(node.argument.name).push(null);
          }
        }
        if (node.type === "NewExpression" && node.callee.type === "Identifier" && bundleOopInfo.allClassNames.has(node.callee.name)) {
          node.arguments.forEach((a, ix) => { if (a.type !== "SpreadElement") addCallArg(ctorCallArgs, node.callee.name, ix, { expr: a, fnNode: nextFn, className: nextCls }); });
        } else if (node.type === "CallExpression") {
          if (node.callee.type === "Super" && nextCls) {
            const supName = bundleOopInfo.superClassOf.get(nextCls);
            if (supName) node.arguments.forEach((sa, si) => { if (sa.type !== "SpreadElement") addCallArg(ctorCallArgs, supName, si, { expr: sa, fnNode: nextFn, className: nextCls }); });
          } else if (node.callee.type === "MemberExpression" && !node.callee.computed) {
            const mKey = node.callee.property.type === "Identifier" ? node.callee.property.name
                       : (node.callee.property.type === "PrivateIdentifier" && nextCls ? `${nextCls}.#${node.callee.property.name}` : null);
            if (mKey) node.arguments.forEach((ma, mi) => { if (ma.type !== "SpreadElement") addCallArg(methodCallArgs, mKey, mi, { expr: ma, fnNode: nextFn, className: nextCls }); });
          }
        } else if (node.type === "PropertyDefinition" && !node.computed && nextCls) {
          const pk = node.key?.type === "Identifier" ? node.key.name : (node.key?.type === "PrivateIdentifier" ? `@@priv:${nextCls}:#${node.key.name}` : null);
          if (pk) recAssign(pk, node.value || { type: "Identifier", name: "undefined" }, null, nextCls);
        } else if (node.type === "AssignmentExpression" && node.left.type === "MemberExpression" && !node.left.computed) {
          const rhs = node.operator === "=" ? node.right : null;
          if (node.left.property.type === "Identifier") recAssign(node.left.property.name, rhs, nextFn, nextCls);
          else if (node.left.property.type === "PrivateIdentifier") {
            const pf = "#" + node.left.property.name;
            if (nextCls && bundleOopInfo.classPrivFields.get(nextCls)?.has(pf)) recAssign(`@@priv:${nextCls}:${pf}`, rhs, nextFn, nextCls);
            else for (const cName of bundleOopInfo.allClassNames) if (bundleOopInfo.classPrivFields.get(cName)?.has(pf)) recAssign(`@@priv:${cName}:${pf}`, rhs, nextFn, cName);
          }
        } else if (node.type === "UpdateExpression" && node.argument.type === "MemberExpression" && !node.argument.computed) {
          if (node.argument.property.type === "Identifier") recAssign(node.argument.property.name, null, nextFn, nextCls);
          else if (node.argument.property.type === "PrivateIdentifier") {
            const pf = "#" + node.argument.property.name;
            for (const cName of bundleOopInfo.allClassNames) if (bundleOopInfo.classPrivFields.get(cName)?.has(pf)) recAssign(`@@priv:${cName}:${pf}`, null, nextFn, cName);
          }
        } else if (node.type === "ObjectExpression") {
          for (const pr of node.properties) if (pr.type === "Property" && !pr.computed && pr.kind === "init" && pr.key.type === "Identifier") recAssign(pr.key.name, pr.value, nextFn, nextCls);
        }
        forEachAstChild(node, (ch) => indexOopDataFlow(ch, nextFn, nextCls, node));
      };
      indexOopDataFlow(ast);

      const knownObj = new Set();
      const knownBool = new Set();

      const mergeObjTags = (tags) => {
        if (tags.length === 0) return "OTHER";
        if (tags.some((t) => t !== "OBJ" && t !== "NULL" && t !== "SELF")) return "OTHER";
        if (tags.some((t) => t === "OBJ")) return "OBJ";
        if (tags.some((t) => t === "SELF")) return "SELF";
        return "NULL";
      };
      const mergeBoolTags = (tags) => {
        if (tags.length === 0) return "OTHER";
        if (tags.some((t) => t !== "BOOL" && t !== "SELF")) return "OTHER";
        return tags.some((t) => t === "BOOL") ? "BOOL" : "SELF";
      };

      let _visCounter = 1;
      const fnUidMap = new WeakMap();
      const getFnUid = (f) => {
        if (!f) return 0;
        if (!fnUidMap.has(f)) fnUidMap.set(f, _visCounter++);
        return fnUidMap.get(f);
      };

      let roundMemo = new Map();
      const evalKeyMemo = (vKey, visiting, computeFn) => {
        if (visiting.has(vKey)) return "SELF";
        if (roundMemo.has(vKey)) return roundMemo.get(vKey);
        visiting.add(vKey);
        const res = computeFn();
        visiting.delete(vKey);
        if (res !== "SELF") roundMemo.set(vKey, res);
        return res;
      };
      const classifyExpr = (ex, fnNode, cName, mode, visiting, depth = 0) => {
        if (!ex || depth > 8) return "OTHER";
        if (ex.type === "Literal") {
          if (ex.value === null) return "NULL";
          if (typeof ex.value === "boolean") return "BOOL";
          return "OTHER";
        }
        if (ex.type === "ObjectExpression" || ex.type === "ThisExpression") return "OBJ";
        if (ex.type === "NewExpression" && ex.callee.type === "Identifier") {
          if (!["Array", "Number", "String", "Boolean", "BigInt", "Symbol"].includes(ex.callee.name) && !taAliases.has(ex.callee.name)) return "OBJ";
          return "OTHER";
        }
        if (ex.type === "UnaryExpression" && ex.operator === "!") return "BOOL";
        if (ex.type === "BinaryExpression" && ["===", "!==", "==", "!=", "<", "<=", ">", ">="].includes(ex.operator)) return "BOOL";
        if (ex.type === "ConditionalExpression") {
          const t1 = classifyExpr(ex.consequent, fnNode, cName, mode, visiting, depth + 1);
          const t2 = classifyExpr(ex.alternate, fnNode, cName, mode, visiting, depth + 1);
          return mode === "OBJ" ? mergeObjTags([t1, t2]) : mergeBoolTags([t1, t2]);
        }
        if (ex.type === "Identifier" && fnNode) {
          const pMap = fnParamIndex.get(fnNode);
          const meta = fnMeta.get(fnNode);
          if (pMap?.has(ex.name) && meta) {
            const pIdx = pMap.get(ex.name);
            const vKey = `${mode}:P:${getFnUid(fnNode)}:${pIdx}`;
            const callSites = meta.isCtor
              ? ctorCallArgs.get(meta.className)?.[pIdx]
              : (meta.methodKey ? methodCallArgs.get(meta.methodKey)?.[pIdx] : null);
            if (!callSites || callSites.length === 0 || callSites.length > 64) return "OTHER";
            return evalKeyMemo(vKey, visiting, () => {
              const tags = callSites.map((cs) => classifyExpr(cs.expr, cs.fnNode, cs.className, mode, visiting, depth + 1));
              return mode === "OBJ" ? mergeObjTags(tags) : mergeBoolTags(tags);
            });
          }
          const lMap = fnLocalAssigns.get(fnNode);
          if (lMap?.has(ex.name)) {
            const vKey = `${mode}:L:${getFnUid(fnNode)}:${ex.name}`;
            const rhsList = lMap.get(ex.name);
            if (!rhsList || rhsList.length === 0 || rhsList.length > 64) return "OTHER";
            return evalKeyMemo(vKey, visiting, () => {
              const tags = rhsList.map((re) => classifyExpr(re, fnNode, cName, mode, visiting, depth + 1));
              return mode === "OBJ" ? mergeObjTags(tags) : mergeBoolTags(tags);
            });
          }
          return "OTHER";
        }
        if (ex.type === "MemberExpression" && !ex.computed) {
          let fk = null;
          if (ex.property.type === "Identifier") fk = ex.property.name;
          else if (ex.property.type === "PrivateIdentifier" && cName) fk = `@@priv:${cName}:#${ex.property.name}`;
          if (!fk) return "OTHER";
          if (mode === "OBJ" && knownObj.has(fk)) return "OBJ";
          if (mode === "BOOL" && knownBool.has(fk)) return "BOOL";
          const vKey = `${mode}:F:${fk}`;
          if (visiting.has(vKey)) return "SELF";
          if (fieldAssigns.has(fk) && depth <= 6) {
            const list = fieldAssigns.get(fk);
            if (list.length > 0 && list.length <= 64) {
              return evalKeyMemo(vKey, visiting, () => {
                const tags = list.map((it) => classifyExpr(it.expr, it.fnNode, it.className, mode, visiting, depth + 1));
                return mode === "OBJ" ? mergeObjTags(tags) : mergeBoolTags(tags);
              });
            }
          }
          return "OTHER";
        }
        if (ex.type === "CallExpression" && ex.callee.type === "MemberExpression" && !ex.callee.computed) {
          const evalFnBody = (fnNd, clsNm) => {
            if (!fnNd?.body) return "OTHER";
            const vKey = `${mode}:M:${getFnUid(fnNd)}`;
            return evalKeyMemo(vKey, visiting, () => {
              if (fnNd.body.type !== "BlockStatement") {
                return classifyExpr(fnNd.body, fnNd, clsNm, mode, visiting, depth + 1);
              }
              const rets = [];
              let sawImplicit = false;
              walkBodyNoNestedFn(fnNd.body, (rn) => {
                if (rn.type === "ReturnStatement") {
                  if (rn.argument) rets.push(rn.argument);
                  else sawImplicit = true;
                }
              });
              if (!sawImplicit && rets.length > 0 && rets.length <= 32) {
                const tags = rets.map((ra) => classifyExpr(ra, fnNd, clsNm, mode, visiting, depth + 1));
                return mode === "OBJ" ? mergeObjTags(tags) : mergeBoolTags(tags);
              }
              return "OTHER";
            });
          };
          if (ex.callee.property.type === "PrivateIdentifier" && cName) {
            const pm = bundleOopInfo.privMethodMap.get(`${cName}.#${ex.callee.property.name}`);
            return pm ? evalFnBody(pm.fnNode, pm.className) : "OTHER";
          }
          if (ex.callee.property.type === "Identifier") {
            const m = ex.callee.property.name;
            if (ex.callee.object.type === "Identifier") {
              const sm = bundleOopInfo.staticMethods.get(`${ex.callee.object.name}.${m}`);
              if (sm) return evalFnBody(sm.fnNode, sm.className);
            }
            const mc = bundleOopInfo.methodsByName.get(m);
            if (mc && mc.length >= 1) {
              // Ignore abstract base methods that only throw or return null when concrete overrides exist
              const activeMc = mc.length > 1
                ? mc.filter((c) => !bundleOopInfo.subclassedClasses.has(c.className))
                : mc;
              if (activeMc.length >= 1) {
                const tags = activeMc.map((c) => c.retClassName ? "OBJ" : evalFnBody(c.fnNode, c.className));
                return mode === "OBJ" ? mergeObjTags(tags) : mergeBoolTags(tags);
              }
            }
          }
        }
        return "OTHER";
      };

      // Also cap 4-round pre-compilation on huge bundles (>120 rawMethodNodes runs max 2 rounds)
      const maxClsRounds = fieldAssigns.size > 400 ? 2 : 3;
      for (let round = 0; round < maxClsRounds; round++) {
        roundMemo = new Map();
        for (const [pk, list] of fieldAssigns.entries()) {
          if (list.length === 0 || list.length > 64) continue;
          const vObj = new Set([`OBJ:F:${pk}`]);
          const oTags = list.map((it) => classifyExpr(it.expr, it.fnNode, it.className, "OBJ", vObj, 0));
          if (mergeObjTags(oTags) === "OBJ") knownObj.add(pk);
          else knownObj.delete(pk);

          const vBool = new Set([`BOOL:F:${pk}`]);
          const bTags = list.map((it) => classifyExpr(it.expr, it.fnNode, it.className, "BOOL", vBool, 0));
          if (mergeBoolTags(bTags) === "BOOL") knownBool.add(pk);
          else knownBool.delete(pk);
        }
        const getterVotesObj = new Map();
        const getterVotesBool = new Map();
        for (const gMap of bundleOopInfo.classGetters.values()) {
          for (const [pubName, privAtom] of gMap.entries()) {
            if (!getterVotesObj.has(pubName)) getterVotesObj.set(pubName, []);
            getterVotesObj.get(pubName).push(knownObj.has(privAtom));
            if (!getterVotesBool.has(pubName)) getterVotesBool.set(pubName, []);
            getterVotesBool.get(pubName).push(knownBool.has(privAtom));
          }
        }
        for (const [pubName, arr] of getterVotesObj.entries()) {
          if (arr.length > 0 && arr.every(Boolean) && !fieldAssigns.has(pubName)) knownObj.add(pubName);
        }
        for (const [pubName, arr] of getterVotesBool.entries()) {
          if (arr.length > 0 && arr.every(Boolean) && !fieldAssigns.has(pubName)) knownBool.add(pubName);
        }
      }
      bundleOopInfo.strictObjFields = knownObj;
      bundleOopInfo.strictBoolFields = knownBool;
    }

    // Identify polymorphic & non-inlined callable kernel methods (admitted even when short straight-line overrides, e.g. SolidMaterial.getColor)
    for (const [mName, cands] of bundleOopInfo.methodsByName.entries()) {
      const needKernel = cands.length > 1 || cands.some((c) => !c.inlineExpr && !c.inlineBlock);
      if (needKernel) {
        for (const rm of bundleOopInfo.rawMethodNodes) {
          if (!rm.isPrivate && rm.methodName === mName) bundleOopInfo.callableKernelNodes.add(rm.fnNode);
        }
      }
    }
    for (const [pFull, pm] of bundleOopInfo.privMethodMap.entries()) {
      if (!pm.inlineExpr && !pm.inlineBlock) bundleOopInfo.callableKernelNodes.add(pm.fnNode);
    }

    const isPureDeoptStub = (fn) => {
      if (!fn.blocks || fn.blocks.length === 0) return true;
      return fn.blocks[0].instrs.some((i) => !i.dead && i.op === "Deopt") &&
             !fn.blocks.some((b) => b.instrs.some((i) => !i.dead && i.op === "Return"));
    };

    const guessSelfMethodRet = (fnNd, clsName) => {
      let sawObjRet = false;
      walkBodyNoNestedFn(fnNd.body, (n) => {
        if (n.type === "ReturnStatement" && n.argument) {
          const a = n.argument;
          if (a.type === "NewExpression" || a.type === "ObjectExpression" || a.type === "ThisExpression") sawObjRet = true;
          else if (a.type === "CallExpression" && a.callee.type === "MemberExpression" && !a.callee.computed &&
                   a.callee.property.type === "Identifier" && ["limit", "normalize", "add", "subtract", "multiply", "multiplyScalar", "addScalar", "blend", "getRay"].includes(a.callee.property.name)) sawObjRet = true;
          else if (a.type === "MemberExpression" && !a.computed) {
            const pk = a.property.type === "Identifier" ? a.property.name : (a.property.type === "PrivateIdentifier" ? `@@priv:${clsName}:#${a.property.name}` : null);
            if (pk && bundleOopInfo.strictObjFields.has(pk)) sawObjRet = true;
          }
        }
      });
      return sawObjRet ? TypeKind.PLAIN_OBJ : TypeKind.FLOAT64;
    };

    // Pre-seed known dynamic numeric prototype hooks (BigInteger.prototype.am = am3 -> INT32)
    if (protoDynSlots.has("am") && topFnByName.has("am3")) {
      bundleOopInfo.kernelMethodRetTy.set("am", TypeKind.INT32);
    }

    // 4-round fixed-point pre-compilation of class/prototype methods with full bundleOopInfo!
    const maxVoteRounds = bundleOopInfo.rawMethodNodes.length > 100 ? 2 : 4;
    for (let round = 0; round < maxVoteRounds; round++) {
      const expectedConcreteCnt = new Map(); // kernelKey -> total concrete non-subclassed method count
      for (const rm of bundleOopInfo.rawMethodNodes) {
        if (bundleOopInfo.subclassedClasses.has(rm.className)) continue;
        expectedConcreteCnt.set(rm.kernelKey, (expectedConcreteCnt.get(rm.kernelKey) || 0) + 1);
      }
      const compiledConcreteCnt = new Map(); // kernelKey -> compiled concrete count
      const methodRetVotes = new Map(); // kernelKey -> Set of retTypes
      const methodParamVotes = new Map(); // kernelKey -> Map<uIdx, Array<TypeKind>>
      for (const rm of bundleOopInfo.rawMethodNodes) {
        if (rm.fnNode.end - rm.fnNode.start > 8000) continue;
        const hadPrev = bundleOopInfo.kernelMethodRetTy.has(rm.kernelKey);
        if (!hadPrev) {
          // Tentatively seed self-recursive method calls (e.g. this.rayTrace / this.#rayTrace)
          let hasSelfMethodCall = false;
          walkBodyNoNestedFn(rm.fnNode.body, (n) => {
            if (n.type === "CallExpression" && n.callee.type === "MemberExpression" && !n.callee.computed) {
              const nm = n.callee.property.type === "PrivateIdentifier" ? ("#" + n.callee.property.name) : n.callee.property.name;
              if (nm === rm.methodName) hasSelfMethodCall = true;
            }
          });
          if (hasSelfMethodCall) {
            bundleOopInfo.kernelMethodRetTy.set(rm.kernelKey, guessSelfMethodRet(rm.fnNode, rm.className));
          }
        }
        const mb = new UniversalSSABuilder(rm.fnNode, rm.methodName, constsMap, new Set(), globalStrPool, new Set(), null, TA_ENUM_BY_NAME, null, bundleOopInfo, scriptGlobals);
        if (mb.abortedReason) {
          if (!hadPrev) bundleOopInfo.kernelMethodRetTy.delete(rm.kernelKey);
          continue;
        }
        mb.finalizeSignature();
        const mfn = mb.build();
        if (!hadPrev) bundleOopInfo.kernelMethodRetTy.delete(rm.kernelKey);
        if (mfn.fallbackOnly || isPureDeoptStub(mfn)) continue;
        scalarizeNonEscapingObjects(mfn);
        inferUniversalTypes(mfn);
        optimizeCFG(mfn);
        const isCallableTarget = bundleOopInfo.callableKernelNodes.has(rm.fnNode);
        if (!isCallableTarget && !hasAnyLoopHeader(mfn) && !mfn.hasCallSelf && computeStraightLineWork(mfn) < getMinSlWork()) continue;
        if (!validateCompiledFunction(mfn, new Map(), !isCallableTarget, true)) continue;
        const hasRealBodyOp = mfn.blocks.some((b) => b.instrs.some((i) => !i.dead && i.op !== "Param" && i.op !== "Return" && !(i.op === "ConstF64" && i.extra?.value === 0) && !(i.op === "ConstI32" && i.extra?.value === 0)));
        if (!hasRealBodyOp) continue;
        const msig = computeFunctionC2CSig(mfn);
        if (!msig) continue;
        const rt = msig.retType === AGG_RET ? (msig.aggMeta?.isTuple ? null : TypeKind.PLAIN_OBJ) : msig.retType;
        if (!rt) continue;
        if (!bundleOopInfo.subclassedClasses.has(rm.className)) {
          compiledConcreteCnt.set(rm.kernelKey, (compiledConcreteCnt.get(rm.kernelKey) || 0) + 1);
        }
        if (!methodRetVotes.has(rm.kernelKey)) methodRetVotes.set(rm.kernelKey, new Set());
        methodRetVotes.get(rm.kernelKey).add(rt);
        const pStart = mb.usesThis ? 1 : 0;
        const uCnt = mb.origParamNames.length;
        if (!methodParamVotes.has(rm.kernelKey)) methodParamVotes.set(rm.kernelKey, new Map());
        const pmv = methodParamVotes.get(rm.kernelKey);
        for (let ui = 0; ui < uCnt && (pStart + ui) < msig.paramTypes.length; ui++) {
          if (!pmv.has(ui)) pmv.set(ui, []);
          pmv.get(ui).push(msig.paramTypes[pStart + ui]);
        }
      }
      let changedVotes = false;
      for (const [kKey, rSet] of methodRetVotes.entries()) {
        if (protoDynSlots.has(kKey)) continue;
        const expCnt = expectedConcreteCnt.get(kKey) || 0;
        const gotCnt = compiledConcreteCnt.get(kKey) || 0;
        if (expCnt > 0 && gotCnt < expCnt) {
          if (bundleOopInfo.kernelMethodRetTy.has(kKey)) {
            bundleOopInfo.kernelMethodRetTy.delete(kKey);
            bundleOopInfo.kernelMethodParamObj.delete(kKey);
            changedVotes = true;
          }
          continue;
        }
        let nextRt = null;
        if (rSet.size === 1) nextRt = [...rSet][0];
        else if (rSet.size === 2 && rSet.has(TypeKind.INT32) && rSet.has(TypeKind.FLOAT64)) nextRt = TypeKind.FLOAT64;
        if (nextRt && bundleOopInfo.kernelMethodRetTy.get(kKey) !== nextRt) {
          bundleOopInfo.kernelMethodRetTy.set(kKey, nextRt);
          changedVotes = true;
        }
      }
      for (const [kKey, pmv] of methodParamVotes.entries()) {
        if (protoDynSlots.has(kKey) || !bundleOopInfo.kernelMethodRetTy.has(kKey)) continue;
        const objIdxSet = new Set();
        for (const [ui, tys] of pmv.entries()) {
          if (tys.length > 0 && tys.every((t) => t === TypeKind.PLAIN_OBJ)) objIdxSet.add(ui);
        }
        const prevSet = bundleOopInfo.kernelMethodParamObj.get(kKey);
        const prevKey = prevSet ? [...prevSet].join(",") : "";
        const nextKey = [...objIdxSet].join(",");
        if (nextKey !== prevKey) {
          if (objIdxSet.size > 0) bundleOopInfo.kernelMethodParamObj.set(kKey, objIdxSet);
          else bundleOopInfo.kernelMethodParamObj.delete(kKey);
          changedVotes = true;
        }
      }
      if (!changedVotes) break;
    }
  }

  const edits = [];
  const emittedKernels = [];
  const emittedRawWorkers = [];
  internStr("");

  // R3-1: Harvest all pure 0/2-arg comparator functions & methods in the bundle
  const bundleCmpInfo = { list: [], byName: new Map(), bundleIdx: nextBundleIdxRef.val++, used: false };
  const cmpNameCounts = new Map();
  const rawCmpCandidates = [];
  if (!fileHasDirectEval) {
    walkAst(ast, (n, parent) => {
      if (!isFnNode(n) || n.async || n.generator) return;
      if (parent && parent.type === "MethodDefinition" && parent.kind !== "method") return;
      if (parent && parent.type === "Property" && (parent.kind === "get" || parent.kind === "set")) return;
      if (n.end - n.start > 600 || (n.params.length !== 2 && n.params.length !== 0)) return;
      if (n.params.some((p) => p.type !== "Identifier")) return;
      let nm = n.id?.name || null;
      if (!nm && parent?.type === "VariableDeclarator" && parent.id.type === "Identifier" && !globalMutated.has(parent.id.name)) nm = parent.id.name;
      else if (!nm && parent && (parent.type === "MethodDefinition" || parent.type === "Property") && !parent.computed && parent.key?.name) nm = parent.key.name;

      const cbld = new UniversalSSABuilder(n, nm || "__cmp", constsMap, new Set(), globalStrPool, new Set(), null);
      if (cbld.abortedReason || cbld.usesThis || cbld.capturedList.length > 0 || cbld.directHelperCalls.length > 0) return;
      const cfn = cbld.build();
      if (cfn.fallbackOnly) return;
      scalarizeNonEscapingObjects(cfn);
      if (hasAnyLoopHeader(cfn) || computeStraightLineWork(cfn) >= 32) return;
      inferUniversalTypes(cfn);
      optimizeCFG(cfn);
      if (!validateCompiledFunction(cfn, new Map(), false)) return;
      const csig = computeFunctionC2CSig(cfn);
      if (!csig || (csig.retType !== TypeKind.INT32 && csig.retType !== TypeKind.FLOAT64)) return;
      if (csig.paramTypes.some((pt) => pt !== TypeKind.INT32 && pt !== TypeKind.FLOAT64 && pt !== TypeKind.PLAIN_OBJ)) return;
      rawCmpCandidates.push({ fnNode: n, parent, nm, bld: cbld, sig: csig });
      const isMethod = Boolean(parent && (parent.type === "MethodDefinition" || parent.type === "Property"));
      if (nm && !isMethod && !globalMutated.has(nm) && declCounts.get(nm) === 1) cmpNameCounts.set(nm, (cmpNameCounts.get(nm) || 0) + 1);
    });
    for (const rc of rawCmpCandidates) {
      const cid = nextCidRef.val++;
      rc.cid = cid;
      bundleCmpInfo.list.push(rc);
      const isMethod = Boolean(rc.parent && (rc.parent.type === "MethodDefinition" || rc.parent.type === "Property"));
      if (rc.nm && !isMethod && cmpNameCounts.get(rc.nm) === 1) bundleCmpInfo.byName.set(rc.nm, cid);
    }
  }

  function processScopeContainer(scopeNode, fnOwner, ancestorHelpers, ancestorNonConstVars) {
    let scopeHasDirectEval = false;
    const localDeclsInScope = new Set();
    const localNonConstVars = new Set(ancestorNonConstVars);
    if (fnOwner) {
      for (const p of fnOwner.params) {
        walkAst(p, (pn) => {
          if (pn.type === "Identifier") { localDeclsInScope.add(pn.name); localNonConstVars.add(pn.name); }
        });
      }
    }
    walkBodyNoNestedFn(scopeNode, (n) => {
      if (n.type === "WithStatement") scopeHasDirectEval = true;
      if (n.type === "CallExpression" && n.callee?.type === "Identifier" && n.callee.name === "eval") scopeHasDirectEval = true;
      if (n.type === "VariableDeclaration") {
        for (const d of n.declarations) {
          if (d.id.type === "Identifier") {
            localDeclsInScope.add(d.id.name);
            if (n.kind !== "const") localNonConstVars.add(d.id.name);
            else localNonConstVars.delete(d.id.name);
          }
        }
      }
      if ((n.type === "FunctionDeclaration" || n.type === "ClassDeclaration") && n.id?.name) {
        localDeclsInScope.add(n.id.name);
      }
    });

    const candidateFnNodes = [];
    const directNamedHelpers = new Map();
    function collectChildFunctions(node, parent) {
      if (!node || typeof node !== "object") return;
      if (node !== scopeNode && isFnNode(node)) {
        if (parent && parent.type === "CallExpression" && isRecognizedInlineHofCall(parent) && parent.arguments[0] === node) return;
        let assignedName = node.id?.name || null;
        if (!assignedName && parent && parent.type === "VariableDeclarator" && parent.id.type === "Identifier" && !globalMutated.has(parent.id.name)) {
          assignedName = parent.id.name;
        }
        candidateFnNodes.push({ fnNode: node, parent, assignedName });
        if (assignedName && !globalMutated.has(assignedName)) directNamedHelpers.set(assignedName, node);
        return;
      }
      forEachAstChild(node, (ch) => collectChildFunctions(ch, node));
    }
    collectChildFunctions(scopeNode, null);

    const visibleHelpers = new Map();
    for (const [hName, hBld] of ancestorHelpers.entries()) {
      if (localDeclsInScope.has(hName)) continue;
      let capShadowed = false;
      for (const hc of hBld.capturedSet) if (localDeclsInScope.has(hc)) { capShadowed = true; break; }
      if (!capShadowed) visibleHelpers.set(hName, hBld);
    }
    const nextVisibleForChildren = new Map(visibleHelpers);

    if (!scopeHasDirectEval && candidateFnNodes.length > 0) {
      const visibleHelperNames = new Set([...visibleHelpers.keys(), ...directNamedHelpers.keys()]);
      const builders = new Map();
      const declBuilders = new Map(visibleHelpers);
      // Note: top-level module/script var/let bindings are Only JSVarRef when inside a parent function scope (fnOwner !== null)!
      const lexicalVarRefEligible = fnOwner ? localNonConstVars : new Set();

      for (let idx = 0; idx < candidateFnNodes.length; idx++) {
        const { fnNode, parent, assignedName } = candidateFnNodes[idx];
        const name = assignedName || `__anon_${idx}`;
        const safeSelfName = (assignedName && !globalMutated.has(assignedName) && declCounts.get(assignedName) === 1) ? assignedName : null;
        const bld = new UniversalSSABuilder(fnNode, name, constsMap, visibleHelperNames, globalStrPool, lexicalVarRefEligible, bundleCmpInfo, taAliases, safeSelfName, bundleOopInfo, scriptGlobals);
        builders.set(fnNode, { bld, parent, name });
        if (assignedName && directNamedHelpers.get(assignedName) === fnNode && !bld.abortedReason && !bld.usesThis && bld.mutatedCaptureSet.size === 0) {
          declBuilders.set(assignedName, bld);
        }
      }

      let capChanged = true, capIter = 0;
      while (capChanged && capIter++ < 8) {
        capChanged = false;
        for (const { bld } of builders.values()) {
          if (bld.abortedReason || bld.directHelperCalls.length === 0) continue;
          for (const call of bld.directHelperCalls) {
            const hb = declBuilders.get(call.name);
            if (!hb || hb.abortedReason || hb.mutatedCaptureSet.size > 0 || call.argc < hb.minArgs || call.argc > hb.origParamNames.length || hb.paramDefaults.some((d) => d && evalConst(d, constsMap) === undefined && !(d.type === "Literal" && (d.value === null || typeof d.value === "string")))) {
              if (bld.cmpCalleeVars.size > 0 || bld.optUndefOnlyParams.size > 0) continue;
              bld.abortedReason = `uninlineable helper ${call.name}`;
              if (declBuilders.get(bld.fnName) === bld) declBuilders.delete(bld.fnName);
              capChanged = true; break;
            }
            for (const hc of hb.capturedSet) {
              if (bld.localDecls.has(hc)) {
                bld.abortedReason = `shadowed helper capture ${hc}`;
                if (declBuilders.get(bld.fnName) === bld) declBuilders.delete(bld.fnName);
                capChanged = true; break;
              }
              if (!bld.capturedSet.has(hc)) { bld.capturedSet.add(hc); capChanged = true; }
            }
            if (bld.abortedReason) break;
            if (bld.capturedSet.size > 24) {
              bld.abortedReason = "too many transitive captures";
              if (declBuilders.get(bld.fnName) === bld) declBuilders.delete(bld.fnName);
              capChanged = true; break;
            }
          }
        }
      }

      for (const { bld } of builders.values()) bld.finalizeSignature();
      for (const { bld } of builders.values()) {
        if (bld.abortedReason || bld.directHelperCalls.length === 0) continue;
        for (const call of bld.directHelperCalls) {
          const hb = declBuilders.get(call.name);
          if (hb && !hb.abortedReason) {
            bld.helperCaptureMap.set(call.name, [...hb.capturedList]);
            if (hb.minArgs < hb.origParamNames.length) bld.helperDefaultConsts.set(call.name, hb.paramDefaults);
          }
        }
      }
      for (const [hName, hBld] of declBuilders.entries()) {
        if (!hBld.abortedReason && !hBld.usesThis && hBld.mutatedCaptureSet.size === 0) nextVisibleForChildren.set(hName, hBld);
      }
      // P2: Discover transitively called helpers BEFORE building SSA IR so trivial loop-free non-helpers skip SSA construction!
      const calledHelpers = new Set();
      const _chQ = [];
      for (const { bld } of builders.values()) {
        if (bld.abortedReason) continue;
        for (const hName of bld.helperCaptureMap.keys()) {
          if (!calledHelpers.has(hName)) { calledHelpers.add(hName); _chQ.push(hName); }
        }
      }
      while (_chQ.length > 0) {
        const cur = _chQ.pop();
        const hb = declBuilders.get(cur);
        if (!hb || hb.abortedReason) continue;
        for (const sub of hb.helperCaptureMap.keys()) {
          if (!calledHelpers.has(sub)) { calledHelpers.add(sub); _chQ.push(sub); }
        }
      }
      const stressAdm = isStressAdmission();
      for (const [fnNode, { bld, name }] of builders.entries()) {
        if (bld.abortedReason) { bld.fn.fallbackOnly = true; continue; }
        if (!stressAdm && bld.loopCount === 0 && !bld.hasSelfCalls && bld.directHelperCalls.length === 0 &&
            !calledHelpers.has(name) && !bundleOopInfo?.callableKernelNodes.has(fnNode) &&
            (fnNode.end - fnNode.start) < 240) {
          bld.fn.fallbackOnly = true;
          continue;
        }
        bld.build();
      }
      const c2cTargetMap = { sigs: new Map(), uids: new Map(), workersByName: new Map(), typeofStrIds };
      const c2cLeafFailed = new Set();
      for (let _c2cPass = 0; _c2cPass < 3; _c2cPass++) {
        let c2cAdded = false;
        for (const hName of calledHelpers) {
          if (c2cTargetMap.sigs.has(hName) || c2cLeafFailed.has(hName)) continue;
          const hBld = declBuilders.get(hName);
          if (!hBld || hBld.abortedReason || hBld.mutatedCaptureList.length > 0) { c2cLeafFailed.add(hName); continue; }
          if (_c2cPass > 0) {
            let anyCalleeResolved = false;
            for (const sub of hBld.helperCaptureMap.keys()) if (c2cTargetMap.sigs.has(sub)) { anyCalleeResolved = true; break; }
            if (!anyCalleeResolved) continue;
          }
          const cbld = new UniversalSSABuilder(hBld.fnNode, hName, constsMap, hBld.visibleHelperNames, globalStrPool, new Set(), bundleCmpInfo, taAliases, hBld.selfName || null, bundleOopInfo, scriptGlobals);
          cbld.capturedSet = new Set(hBld.capturedSet);
          cbld.finalizeSignature();
          cbld.helperCaptureMap = new Map(hBld.helperCaptureMap);
          cbld.helperDefaultConsts = new Map(hBld.helperDefaultConsts);
          const cfn = cbld.build();
          if (cfn.fallbackOnly) { c2cLeafFailed.add(hName); continue; }
          scalarizeNonEscapingObjects(cfn);
          inferUniversalTypes(cfn, c2cTargetMap.sigs);
          optimizeCFG(cfn);
          const hasDynDefParam = cfn.blocks[0]?.instrs.some((i) => !i.dead && i.op === "Param" && i.extra.isArgPresentFlag);
          if (!hasDynDefParam && validateCompiledFunction(cfn, c2cTargetMap.sigs, false)) {
            const csig = computeFunctionC2CSig(cfn);
            if (csig && csig.retType !== AGG_RET) {
              c2cTargetMap.sigs.set(hName, csig);
              c2cTargetMap.workersByName.set(hName, { bld: cbld, sig: csig, uid: null, callers: 0 });
              c2cAdded = true;
              continue;
            }
          }
          if (hBld.helperCaptureMap.size === 0) c2cLeafFailed.add(hName);
        }
        if (!c2cAdded) break;
      }

      const preparedEntries = [];
      for (const [fnNode, info] of builders.entries()) {
        const { bld, parent, name } = info;
        const fn = bld.fn;
        if (fn.fallbackOnly) continue;
        if (fnNode.generator || fnNode.async) continue;
        if (parent && parent.type === "CallExpression" && parent.callee === fnNode) continue;
        if (parent && parent.type === "MethodDefinition" && parent.kind !== "method") continue;
        if (parent && parent.type === "Property" && (parent.kind === "get" || parent.kind === "set")) continue;
        if (bld.helperCaptureMap.size > 0) {
          const neededHelpers = new Set();
          const _nhQ = [...bld.helperCaptureMap.keys()];
          while (_nhQ.length > 0) {
            const curH = _nhQ.pop();
            if (curH === fn.name || neededHelpers.has(curH)) continue;
            const hBld = declBuilders.get(curH);
            if (!hBld || hBld.abortedReason) continue;
            neededHelpers.add(curH);
            for (const subH of hBld.helperCaptureMap.keys()) {
              if (subH !== fn.name && !neededHelpers.has(subH)) _nhQ.push(subH);
            }
          }
          if (neededHelpers.size > 0) {
            const miniMod = { functions: new Map() };
            for (const hName of neededHelpers) {
              const hBld = declBuilders.get(hName);
              const cloneBld = new UniversalSSABuilder(hBld.fnNode, hName, constsMap, hBld.visibleHelperNames, globalStrPool, new Set(), bundleCmpInfo, taAliases, hBld.selfName || null, bundleOopInfo, scriptGlobals);
              cloneBld.capturedSet = new Set(hBld.capturedSet);
              cloneBld.finalizeSignature();
              cloneBld.helperCaptureMap = new Map(hBld.helperCaptureMap);
              cloneBld.helperDefaultConsts = new Map(hBld.helperDefaultConsts);
              const hFn = cloneBld.build();
              if (!hFn.fallbackOnly) miniMod.functions.set(hName, hFn);
            }
            miniMod.functions.set(fn.name, fn);
            inlineModuleCallsV5(miniMod, fn.name, 160);
          }
        }
        const isPureDeoptEntry = fn.blocks.length > 0 && fn.blocks[0].instrs.some((i) => !i.dead && i.op === "Deopt") &&
                                 !fn.blocks.some((b) => b.instrs.some((i) => !i.dead && i.op === "Return"));
        if (isPureDeoptEntry) continue;
        const candOop = Boolean(bundleOopInfo?.callableKernelNodes.has(fnNode));
        const meetsSlWork = hasAnyLoopHeader(fn) || fn.hasCallSelf || computeStraightLineWork(fn) >= getMinSlWork();
        if (!meetsSlWork && !candOop) continue;
        scalarizeNonEscapingObjects(fn);
        const meetsPostSroaWork = hasAnyLoopHeader(fn) || fn.hasCallSelf || computeStraightLineWork(fn) >= getMinSlWork();
        if (!meetsPostSroaWork && !candOop) continue;
        inferUniversalTypes(fn, c2cTargetMap.sigs);
        optimizeCFG(fn);
        const hotValid = meetsPostSroaWork && validateCompiledFunction(fn, c2cTargetMap.sigs, true, true);
        const oopValid = !hotValid && candOop && validateCompiledFunction(fn, c2cTargetMap.sigs, false, true);
        if (!hotValid && !oopValid) continue;
        const sig = computeFunctionC2CSig(fn);
        if (!sig) continue;
        preparedEntries.push({ fnNode, bld, parent, name, sig, fn, hotValid, kKey: bundleOopInfo?.fnNodeToKernelKey.get(fnNode) || null });
      }

      // Transitively retain short polymorphic OOP overrides ONLY when targeted by a live CallMethodKernel with compatible arity!
      const liveCmkArities = new Map(); // kKey -> Set<argc>
      const matchesLiveCmk = (pe) => {
        if (!pe.kKey) return false;
        const arSet = liveCmkArities.get(pe.kKey);
        if (!arSet) return false;
        for (const ac of arSet) {
          if (ac >= pe.bld.minArgs) return true;
        }
        return false;
      };
      let cmkChanged = true;
      while (cmkChanged) {
        cmkChanged = false;
        for (const pe of preparedEntries) {
          if (!pe.hotValid && !matchesLiveCmk(pe)) continue;
          for (const b of pe.fn.blocks) {
            for (const ins of b.instrs) {
              if (!ins.dead && ins.op === "CallMethodKernel" && ins.extra.prop) {
                const ac = ins.extra.isPrivateFn ? (ins.args.length - 2) : (ins.args.length - 1);
                let arSet = liveCmkArities.get(ins.extra.prop);
                if (!arSet) { arSet = new Set(); liveCmkArities.set(ins.extra.prop, arSet); }
                if (!arSet.has(ac)) { arSet.add(ac); cmkChanged = true; }
              }
            }
          }
        }
      }

      const readyEntries = [];
      for (const pe of preparedEntries) {
        if (!pe.hotValid && !matchesLiveCmk(pe)) continue;
        const { fnNode, bld, parent, name, sig, fn } = pe;

        // Materialize any C2C helper targets still called via CallDirect after inlining!
        const _matQ = [fn];
        while (_matQ.length > 0) {
          const _cf = _matQ.pop();
          for (const b of _cf.blocks) {
            for (const ins of b.instrs) {
              if (!ins.dead && ins.op === "CallDirect") {
                const wrec = c2cTargetMap.workersByName.get(ins.extra.callee);
                if (wrec) {
                  if (wrec.uid === null) {
                    wrec.uid = nextUidRef.val++;
                    c2cTargetMap.uids.set(ins.extra.callee, wrec.uid);
                    _matQ.push(wrec.bld.fn);
                  }
                  wrec.callers++;
                }
              }
            }
          }
        }
        readyEntries.push({ fnNode, bld, parent, name, sig });
      }

      // Emit C2C helper workers used by CallDirect
      for (const [hName, wrec] of c2cTargetMap.workersByName.entries()) {
        if (wrec.uid !== null) {
          const wOut = emitRawWorkerC(wrec.uid, wrec.bld, wrec.sig, globalAtomSet, c2cTargetMap, false, shapeIcCounterRef);
          emittedRawWorkers.push({ uid: wrec.uid, proto: wOut.proto, body: wOut.body, fileLabel, fnName: hName, bld: wrec.bld, sig: wrec.sig, mutCapTypes: wOut.mutCapTypes, c2cTargetMap });
        }
      }

      // Emit Zero-Frame kernels + their raw workers (fusing single-caller raw worker via TLR_ALWAYS_INLINE!)
      for (const ent of readyEntries) {
        const { fnNode, bld, parent, name, sig } = ent;
        const existingW = c2cTargetMap.workersByName.get(name);
        let uid;
        let mutCapTypes;
        if (existingW && existingW.uid !== null) {
          uid = existingW.uid;
          mutCapTypes = [];
        } else {
          uid = nextUidRef.val++;
          const wOut = emitRawWorkerC(uid, bld, sig, globalAtomSet, c2cTargetMap, true, shapeIcCounterRef);
          mutCapTypes = wOut.mutCapTypes;
          emittedRawWorkers.push({ uid, proto: wOut.proto, body: wOut.body, fileLabel, fnName: name, bld, sig, mutCapTypes, c2cTargetMap });
        }
        const kid = nextKidRef.val++;
        const shellCSrc = emitZeroFrameShellC(kid, uid, bld, sig, mutCapTypes, globalStrPool, shapeIcCounterRef);
        const methodLabel =
          parent && (parent.type === "MethodDefinition" || parent.type === "Property") && !parent.computed && parent.key?.name
            ? (parent.key.type === "PrivateIdentifier" ? ("#" + parent.key.name) : parent.key.name)
            : name;
        emittedKernels.push({ kid, uid, cSrc: shellCSrc, fileLabel, fnName: methodLabel, captures: [...bld.capturedList], bld, sig, mutCapTypes });

        const privKeepAlive = (fnNode._enclosingClasses?.length > 0)
          ? bld.capturedList.filter((c) => c.startsWith("#"))
          : [];
        const keepAliveJs = privKeepAlive.length > 0
          ? ` if (0) { ${privKeepAlive.map((c) => `this.${c};`).join(" ")} }`
          : "";
        if (fnNode.body.type === "BlockStatement") {
          let dirInsertPos = fnNode.body.start + 1;
          for (const st of fnNode.body.body) {
            if (st.type === "ExpressionStatement" && st.expression.type === "Literal" && typeof st.expression.value === "string") {
              dirInsertPos = st.end;
            } else break;
          }
          edits.push({ start: dirInsertPos, end: dirInsertPos, replacement: ` "use tlr:${kid + 1}";${keepAliveJs}` });
        } else {
          const origExprSrc = sourceText.slice(fnNode.body.start, fnNode.body.end);
          const sFrom = fnNode.params.length ? fnNode.params[fnNode.params.length - 1].end : fnNode.start;
          const arw = sourceText.indexOf("=>", sFrom);
          edits.push({ start: arw >= 0 ? arw + 2 : fnNode.body.start, end: fnNode.end, replacement: ` { "use tlr:${kid + 1}"; return (${origExprSrc}); }` });
        }
      }
    }

    for (const { fnNode } of candidateFnNodes) {
      if (fnNode.body.type === "BlockStatement") {
        processScopeContainer(fnNode.body, fnNode, nextVisibleForChildren, localNonConstVars);
      }
    }
  }

  processScopeContainer(ast, null, new Map(), new Set());
  if (emittedKernels.length === 0) return { transformedJs: null, kernels: [], rawWorkers: [], cmpDispatchC: null, cmpEntries: [], compiledCount: 0 };

  let cmpDispatchC = null;
  const cmpEntries = [];
  const actuallyUsedCmp = emittedRawWorkers.some((rw) => rw.body.includes(`__tlr_bcmp_${bundleCmpInfo.bundleIdx}(`));
  if (actuallyUsedCmp && bundleCmpInfo.list.length > 0) {
    const emptyC2C = { sigs: new Map(), uids: new Map(), workersByName: new Map(), typeofStrIds };
    const dLines = [`static TLR_ALWAYS_INLINE int __tlr_bcmp_${bundleCmpInfo.bundleIdx}(JSContext *ctx, TlrFrameState *_fsp, uint32_t *_iters_acc, int32_t _cid, JSValue _ja, JSValue _jb, double *_out) {`, `    (void)_ja; (void)_jb;`, `    switch (_cid) {`];
    for (const rc of bundleCmpInfo.list) {
      const cuid = nextUidRef.val++;
      const wOut = emitRawWorkerC(cuid, rc.bld, rc.sig, globalAtomSet, emptyC2C, true, shapeIcCounterRef);
      emittedRawWorkers.unshift({ uid: cuid, proto: wOut.proto, body: wOut.body, fileLabel, fnName: `cmp_${rc.nm || rc.cid}`, bld: rc.bld, sig: rc.sig, mutCapTypes: wOut.mutCapTypes, c2cTargetMap: emptyC2C });
      cmpEntries.push({ cid: rc.cid, uid: cuid, sig: rc.sig });
      dLines.push(`        case ${rc.cid}: {`);
      const callA = [`ctx`, `_fsp`, `_iters_acc`];
      if (rc.sig.paramTypes.length === 2) {
        ["a", "b"].forEach((ch, ix) => {
          const pt = rc.sig.paramTypes[ix];
          if (pt === TypeKind.INT32) dLines.push(`            int32_t _u${ch}; if (TLR_UNLIKELY(!tlr_try_unbox_i32(_j${ch}, &_u${ch}))) return -1;`);
          else if (pt === TypeKind.FLOAT64) dLines.push(`            double _u${ch}; if (TLR_UNLIKELY(!tlr_try_unbox_f64(_j${ch}, &_u${ch}))) return -1;`);
          else dLines.push(`            JSValue _u${ch} = _j${ch}; if (TLR_UNLIKELY(JS_VALUE_GET_TAG(_u${ch}) != JS_TAG_OBJECT)) return -1;`);
          callA.push(`_u${ch}`);
        });
      }
      if (rc.sig.retType === TypeKind.INT32) {
        dLines.push(`            int32_t _ri = 0; int _rc = __tlr_raw_${cuid}(${callA.join(", ")}, &_ri); *_out = (double)_ri; return _rc;`);
      } else {
        dLines.push(`            return __tlr_raw_${cuid}(${callA.join(", ")}, _out);`);
      }
      dLines.push(`        }`);
      if (rc.fnNode.body.type === "BlockStatement") {
        let dp = rc.fnNode.body.start + 1;
        for (const st of rc.fnNode.body.body) {
          if (st.type === "ExpressionStatement" && st.expression.type === "Literal" && typeof st.expression.value === "string") dp = st.end;
          else break;
        }
        edits.push({ start: dp, end: dp, replacement: ` "use tlr_c:${rc.cid}";` });
      } else {
        const origEx = sourceText.slice(rc.fnNode.body.start, rc.fnNode.body.end);
        const sFrom = rc.fnNode.params.length ? rc.fnNode.params[rc.fnNode.params.length - 1].end : rc.fnNode.start;
        const arw = sourceText.indexOf("=>", sFrom);
        edits.push({ start: arw >= 0 ? arw + 2 : rc.fnNode.body.start, end: rc.fnNode.end, replacement: ` { "use tlr_c:${rc.cid}"; return (${origEx}); }` });
      }
    }
    dLines.push(`        default: return -1;`, `    }`, `}`);
    cmpDispatchC = { proto: `static TLR_ALWAYS_INLINE int __tlr_bcmp_${bundleCmpInfo.bundleIdx}(JSContext *ctx, TlrFrameState *_fsp, uint32_t *_iters_acc, int32_t _cid, JSValue _ja, JSValue _jb, double *_out);`, body: dLines.join("\n") };
  }

  edits.sort((a, b) => b.start - a.start);
  let outJs = sourceText;
  for (const ed of edits) outJs = outJs.slice(0, ed.start) + ed.replacement + outJs.slice(ed.end);

  return { transformedJs: outJs, kernels: emittedKernels, rawWorkers: emittedRawWorkers, cmpDispatchC, cmpEntries, compiledCount: emittedKernels.length };
}

export function generateAotRegistryC(allKernels, atomSet, allRawWorkers = [], globalStrPool = new Map(), allCmpDispatches = [], opts = {}) {
  const initFnName = opts.initFnName || 'qjsc_talaria_init';
  const registerDefault = opts.registerDefault !== false;
  if (!allKernels || allKernels.length === 0) {
    return '#include "quickjs.h"\n#if defined(__has_feature)\n#if __has_feature(address_sanitizer) && !defined(__SANITIZE_ADDRESS__)\n#define __SANITIZE_ADDRESS__ 1\n#endif\n#endif\n#if defined(__SANITIZE_ADDRESS__) && (defined(__GNUC__) || defined(__clang__)) && !defined(_WIN32)\n__attribute__((weak, visibility("default"))) const char *__asan_default_options(void) { return "detect_stack_use_after_return=0"; }\n#endif\nvoid ' + initFnName + '(JSContext *ctx) { (void)ctx; }\n';
  }
  const out = [];
  out.push(`/* Auto-generated Talaria v5 Pure Static Zero-Frame AOT-C Registry (Zero PGO) */`);
  out.push(`#ifndef _GNU_SOURCE`);
  out.push(`#define _GNU_SOURCE`);
  out.push(`#endif`);
  out.push(`#include <math.h>`);
  out.push(`#include <stdbool.h>`);
  out.push(`#include <stdint.h>`);
  out.push(`#include <stdio.h>`);
  out.push(`#include <stdlib.h>`);
  out.push(`#include <string.h>`);
  out.push(`#ifdef _WIN32\n#ifndef WIN32_LEAN_AND_MEAN\n#define WIN32_LEAN_AND_MEAN\n#endif\n#include <windows.h>\n#elif defined(__wasi__) && !defined(_REENTRANT)\n#define TLR_SINGLE_THREAD_TLS 1\n#else\n#include <pthread.h>\n#endif`);
  out.push(`#if defined(_MSC_VER) && !defined(__clang__)\n#include <intrin.h>\n#endif`);
  out.push(`#include "quickjs.h"`);
  out.push(`#if defined(__clang__)\n#pragma clang diagnostic ignored "-Wunused-parameter"\n#pragma clang diagnostic ignored "-Wunused-label"\n#pragma clang diagnostic ignored "-Wunused-function"\n#pragma clang diagnostic ignored "-Wunused-variable"\n#pragma clang diagnostic ignored "-Wunused-but-set-variable"\n#pragma clang diagnostic ignored "-Wunused-value"\n#pragma clang diagnostic ignored "-Wtautological-compare"\n#elif defined(__GNUC__)\n#pragma GCC diagnostic ignored "-Wunused-parameter"\n#pragma GCC diagnostic ignored "-Wunused-label"\n#pragma GCC diagnostic ignored "-Wunused-function"\n#pragma GCC diagnostic ignored "-Wunused-variable"\n#pragma GCC diagnostic ignored "-Wunused-but-set-variable"\n#pragma GCC diagnostic ignored "-Wunused-value"\n#pragma GCC diagnostic ignored "-Wtautological-compare"\n#pragma GCC diagnostic ignored "-Wmisleading-indentation"\n#elif defined(_MSC_VER)\n#pragma warning(disable: 4100 4101 4102 4189 4505 4244 4267)\n#endif\n#ifndef JS_EXTERN\n#define JS_EXTERN extern\n#endif\n#if defined(__has_feature)\n#if __has_feature(address_sanitizer) && !defined(__SANITIZE_ADDRESS__)\n#define __SANITIZE_ADDRESS__ 1\n#endif\n#endif\n#if defined(__SANITIZE_ADDRESS__) && (defined(__GNUC__) || defined(__clang__)) && !defined(_WIN32)\n__attribute__((weak, visibility("default"))) const char *__asan_default_options(void) { return "detect_stack_use_after_return=0"; }\n#endif`);
  out.push(`JS_EXTERN int JS_TalariaPollInterrupt(JSContext *ctx);`);
  out.push(`JS_EXTERN int JS_TalariaDefaultArrayIterOk(JSContext *ctx);`);
  out.push(`JS_EXTERN int32_t JS_TalariaGetComparatorId(const void *bc_ptr);`);
  out.push(`JS_EXTERN uint32_t JS_TalariaGetStringHeaderSize(void);`);
  out.push(`JS_EXTERN JSValue JS_TalariaNewShapedObject(JSContext *ctx, JSValue *p_tmpl, int count, const JSAtom *atoms, const JSValue *values);`);
  out.push(`#define QJS_ABI_CONST_JS_CLASS_BYTECODE_FUNCTION (13)`);
  out.push(`#define QJS_ABI_OFF_JSArrayBuffer_immutable (9)`);
  out.push(`#if INTPTR_MAX == INT64_MAX`);
  for (const [k, v] of [
    ["QJS_ABI_OFF_JSObject_flags", 16], ["QJS_ABI_OFF_JSObject_class_id", 18],
    ["QJS_ABI_OFF_JSObject_prop", 32], ["QJS_ABI_OFF_JSObject_shape", 24],
    ["QJS_ABI_OFF_JSObject_u_array_buffer", 48], ["QJS_ABI_OFF_JSObject_u_array_count", 64],
    ["QJS_ABI_OFF_JSObject_u_array_u", 56], ["QJS_ABI_OFF_JSObject_u_array_u1", 48],
    ["QJS_ABI_OFF_JSObject_u_array_u_values", 56], ["QJS_ABI_OFF_JSObject_u_func_function_bytecode", 48],
    ["QJS_ABI_OFF_JSObject_u_func_var_refs", 56], ["QJS_ABI_OFF_JSObject_u_typed_array", 48],
    ["QJS_ABI_OFF_JSShape_hash_table", 56], ["QJS_ABI_OFF_JSShape_prop_count", 32],
    ["QJS_ABI_OFF_JSShape_prop_hash_mask", 24], ["QJS_ABI_OFF_JSShape_proto", 48],
    ["QJS_ABI_OFF_JSTypedArray_buffer", 24], ["QJS_ABI_OFF_JSVarRef_is_const", 18],
    ["QJS_ABI_OFF_JSVarRef_pvalue", 24], ["QJS_ABI_SIZE_JSString", 24],
  ]) out.push(`#ifndef ${k}\n#define ${k} (${v})\n#endif`);
  out.push(`#else`);
  for (const [k, v] of [
    ["QJS_ABI_OFF_JSObject_flags", 8], ["QJS_ABI_OFF_JSObject_class_id", 10],
    ["QJS_ABI_OFF_JSObject_prop", 16], ["QJS_ABI_OFF_JSObject_shape", 12],
    ["QJS_ABI_OFF_JSObject_u_array_buffer", 24], ["QJS_ABI_OFF_JSObject_u_array_count", 32],
    ["QJS_ABI_OFF_JSObject_u_array_u", 28], ["QJS_ABI_OFF_JSObject_u_array_u1", 24],
    ["QJS_ABI_OFF_JSObject_u_array_u_values", 28], ["QJS_ABI_OFF_JSObject_u_func_function_bytecode", 24],
    ["QJS_ABI_OFF_JSObject_u_func_var_refs", 28], ["QJS_ABI_OFF_JSObject_u_typed_array", 24],
    ["QJS_ABI_OFF_JSShape_hash_table", 40], ["QJS_ABI_OFF_JSShape_prop_count", 24],
    ["QJS_ABI_OFF_JSShape_prop_hash_mask", 16], ["QJS_ABI_OFF_JSShape_proto", 36],
    ["QJS_ABI_OFF_JSTypedArray_buffer", 12], ["QJS_ABI_OFF_JSVarRef_is_const", 10],
    ["QJS_ABI_OFF_JSVarRef_pvalue", 12], ["QJS_ABI_SIZE_JSString", 16],
  ]) out.push(`#ifndef ${k}\n#define ${k} (${v})\n#endif`);
  out.push(`#endif`);
  out.push(``);
  out.push(`#if defined(__GNUC__) || defined(__clang__)`);
  out.push(`#define TLR_LIKELY(x)     __builtin_expect(!!(x), 1)`);
  out.push(`#define TLR_UNLIKELY(x)   __builtin_expect(!!(x), 0)`);
  out.push(`#define TLR_UNUSED        __attribute__((unused))`);
  out.push(`#define TLR_ALWAYS_INLINE inline __attribute__((always_inline))`);
  out.push(`#define TLR_NOINLINE      __attribute__((noinline))`);
  out.push(`#define TLR_THREAD        __thread`);
  out.push(`#elif defined(_MSC_VER)`);
  out.push(`#define TLR_LIKELY(x)     (x)`);
  out.push(`#define TLR_UNLIKELY(x)   (x)`);
  out.push(`#define TLR_UNUSED`);
  out.push(`#define TLR_ALWAYS_INLINE __forceinline`);
  out.push(`#define TLR_NOINLINE      __declspec(noinline)`);
  out.push(`#define TLR_THREAD        __declspec(thread)`);
  out.push(`#else`);
  out.push(`#define TLR_LIKELY(x)     (x)`);
  out.push(`#define TLR_UNLIKELY(x)   (x)`);
  out.push(`#define TLR_UNUSED`);
  out.push(`#define TLR_ALWAYS_INLINE inline`);
  out.push(`#define TLR_NOINLINE`);
  out.push(`#define TLR_THREAD        _Thread_local`);
  out.push(`#endif`);
  out.push(`#ifdef _WIN32\n#define TLR_INC64(p) InterlockedIncrement64((volatile LONG64 *)(p))\n#define TLR_CAS32(p, o, n) (InterlockedCompareExchange((volatile LONG *)(p), (n), (o)) == (o))\n#else\n#define TLR_INC64(p) __atomic_fetch_add((p), 1ULL, __ATOMIC_RELAXED)\n#define TLR_CAS32(p, o, n) __sync_bool_compare_and_swap((p), (o), (n))\n#endif`);
  out.push(`static TLR_ALWAYS_INLINE int32_t tlr_clz32(uint32_t u) {\n#if defined(_MSC_VER) && !defined(__clang__)\n    unsigned long idx = 0; _BitScanReverse(&idx, u); return (int32_t)(31u - idx);\n#else\n    return (int32_t)__builtin_clz(u);\n#endif\n}`);
  out.push(``);
  out.push(`#define TLR_CLS_OBJECT        1u`);
  out.push(`#define TLR_CLS_ARRAY         2u`);
  out.push(`#define TLR_CLS_UINT8C_ARRAY  22u`);
  out.push(`#define TLR_CLS_INT8_ARRAY    23u`);
  out.push(`#define TLR_CLS_UINT8_ARRAY   24u`);
  out.push(`#define TLR_CLS_INT16_ARRAY   25u`);
  out.push(`#define TLR_CLS_UINT16_ARRAY  26u`);
  out.push(`#define TLR_CLS_INT32_ARRAY   27u`);
  out.push(`#define TLR_CLS_UINT32_ARRAY  28u`);
  out.push(`#define TLR_CLS_FLOAT32_ARRAY 32u`);
  out.push(`#define TLR_CLS_FLOAT64_ARRAY 33u`);
  out.push(`#define TLR_SEQ_FASTARRAY_RO     100u`);
  out.push(`#define TLR_SEQ_FASTARRAY_RW     101u`);
  out.push(`#define TLR_SEQ_SLOWARRAY_RW     102u`);
  out.push(`#define TLR_SEQ_FASTARRAY_DIRECT 103u`);
  out.push(`#define TLR_SEQ_FASTARRAY_JSVAL  104u`);
  out.push(`#define TLR_SEQ_STRING           105u`);
  out.push(`#define TLR_SEQ_LOCAL_ARR        106u`);
  out.push(`#define TLR_DIRECT_CAP_UNPROBED  0xFFFFFFFEu`);
  out.push(`#define TLR_TAG_STRING_ROPE      (-6)`);
  out.push(``);
  const atomList = ["length", ...[...atomSet].filter((a) => a !== "length").sort()];
  out.push(`static uint64_t __tlr_aot_hits = 0;`);
  out.push(`static uint64_t __tlr_deopt_hits = 0;`);
  out.push(`static uint32_t __tlr_str_hdr_sz = QJS_ABI_SIZE_JSString;`);
  out.push(`#if INTPTR_MAX == INT64_MAX`);
  out.push(`#define TLR_ARENA_DOUBLES   (1 << 20)`);
  out.push(`#define TLR_ARENA_BYTES     (4 << 20)`);
  out.push(`#define TLR_ROSEQ_ARENA_CAP 4096`);
  out.push(`#define TLR_STR_ARENA_CAP   131072`);
  out.push(`#define TLR_KEPT_ARENA_CAP  8192`);
  out.push(`#define TLR_UNDO_CAP        (1 << 17)`);
  out.push(`#else`);
  out.push(`#define TLR_ARENA_DOUBLES   (1 << 17)`);
  out.push(`#define TLR_ARENA_BYTES     (1 << 19)`);
  out.push(`#define TLR_ROSEQ_ARENA_CAP 1024`);
  out.push(`#define TLR_STR_ARENA_CAP   16384`);
  out.push(`#define TLR_KEPT_ARENA_CAP  8192`);
  out.push(`#define TLR_UNDO_CAP        16384`);
  out.push(`#endif`);
  const shapeIcCnt = Math.max(1, opts.shapeIcCount || 1);
  out.push(`#define TLR_ATOM_CNT        ${atomList.length}`);
  out.push(`#define TLR_SHAPE_IC_CNT    ${shapeIcCnt}`);
  out.push(`typedef struct { JSValue *slot; JSValue old_val; void *seq_ident; uint32_t idx; uint8_t owns_rc; } TlrUndoEntry;`);
  out.push(`typedef struct { const void *shape; uint32_t slot; } TlrPropIC;`);
  out.push(`typedef struct {`);
  out.push(`    uint32_t kind; void *raw_ptr; JSValue *js_vals; JSValue obj; void *obj_identity;`);
  out.push(`    uint32_t init_len, cur_len, cap, dirty_min, dirty_max;`);
  out.push(`    double *vals; uint8_t *state; uint8_t *ta_snap; uint32_t ta_snap_bytes;`);
  out.push(`    uint64_t saved_bits[4]; uint32_t direct_cap; int32_t init_prop0_len;`);
  out.push(`    JSValue *jstage; uint32_t jstage_cap;`);
  out.push(`    bool heap_backed; bool ta_snap_heap;`);
  out.push(`} TlrSeqDesc;`);
  out.push(`typedef struct { JSValue obj; const uint8_t *raw; const char *lazy_utf8; uint32_t len; uint32_t lazy_blen; uint8_t is_wide; } TlrStrDesc;`);
  out.push(`typedef struct TlrFrameState TlrFrameState;`);
  out.push(`typedef struct { JSValue obj; JSAtom atom; TlrPropIC *ic; JSValue bval; } TlrPropWrite;`);
  out.push(`typedef struct { JSRuntime *rt; JSContext *ctx; uint32_t active; const void *arr_proto_ptr, *arr_proto_shape, *arr_push_ptr, *ta_proto_shape; JSAtom arr_push_atom; TlrPropIC arr_push_ic; JSAtom atoms[TLR_ATOM_CNT]; JSValue shape_tmpls[TLR_SHAPE_IC_CNT]; } TlrRtSlot;`);
  out.push(`struct TlrFrameState {`);
  out.push(`    size_t saved_f64_top, saved_u8_top, saved_undo_top, saved_str_top, saved_roseq_top, saved_kept_top; TlrRtSlot *saved_rt; JSContext *saved_ctx;`);
  out.push(`    uint64_t prop_write_bloom; int seq_count; bool has_rw_jsarray; TlrSeqDesc seqs[32]; int prop_write_count; TlrPropWrite prop_writes[64];`);
  out.push(`};`);
  out.push(`typedef struct {`);
  out.push(`    double f64_arena[TLR_ARENA_DOUBLES]; uint8_t u8_arena[TLR_ARENA_BYTES]; JSValue kept_arena[TLR_KEPT_ARENA_CAP];`);
  out.push(`    TlrUndoEntry undo_arena[TLR_UNDO_CAP]; TlrSeqDesc roseq_arena[TLR_ROSEQ_ARENA_CAP]; TlrStrDesc str_arena[TLR_STR_ARENA_CAP];`);
  out.push(`    TlrFrameState fs_pool[32]; JSValue *kept_ext; size_t kept_ext_cap; size_t f64_top, u8_top, kept_top, undo_top, roseq_top, str_top;`);
  out.push(`    uint32_t fs_depth; uint32_t evict_rr; int jit_mode; TlrRtSlot rts[8]; TlrRtSlot *cur_rt;`);
  out.push(`} TlrThreadState;`);
  out.push(`static TLR_THREAD TlrThreadState *__tlr_ts = NULL;`);
  out.push(`static bool tlr_ensure_ctx(JSContext *ctx);`);
  out.push(`#define __tlr_f64_arena      (__tlr_ts->f64_arena)`);
  out.push(`#define __tlr_u8_arena       (__tlr_ts->u8_arena)`);
  out.push(`#define __tlr_kept_arena     (__tlr_ts->kept_arena)`);
  out.push(`#define __tlr_undo_arena     (__tlr_ts->undo_arena)`);
  out.push(`#define __tlr_roseq_arena    (__tlr_ts->roseq_arena)`);
  out.push(`#define __tlr_str_arena      (__tlr_ts->str_arena)`);
  out.push(`#define __tlr_fs_pool        (__tlr_ts->fs_pool)`);
  out.push(`#define __tlr_f64_top        (__tlr_ts->f64_top)`);
  out.push(`#define __tlr_u8_top         (__tlr_ts->u8_top)`);
  out.push(`#define __tlr_kept_top       (__tlr_ts->kept_top)`);
  out.push(`#define __tlr_undo_top       (__tlr_ts->undo_top)`);
  out.push(`#define __tlr_roseq_top      (__tlr_ts->roseq_top)`);
  out.push(`#define __tlr_str_top        (__tlr_ts->str_top)`);
  out.push(`#define __tlr_fs_depth       (__tlr_ts->fs_depth)`);
  out.push(`#define __tlr_jit_mode       (__tlr_ts->jit_mode)`);
  out.push(`#define __tlr_arr_proto_ptr   (__tlr_ts->cur_rt->arr_proto_ptr)`);
  out.push(`#define __tlr_arr_proto_shape (__tlr_ts->cur_rt->arr_proto_shape)`);
  out.push(`#define __tlr_ta_proto_shape  (__tlr_ts->cur_rt->ta_proto_shape)`);
  atomList.forEach((a, idx) => out.push(`#define __tlr_atom_${a} (__tlr_ts->cur_rt->atoms[${idx}])`));
  out.push(`#if defined(JS_NAN_BOXING) && JS_NAN_BOXING\n#define TLR_STATIC_JS_UNDEF JS_MKVAL(JS_TAG_UNDEFINED, 0)\n#else\n#define TLR_STATIC_JS_UNDEF { { .uint64 = 0 }, JS_TAG_UNDEFINED }\n#endif`);
  out.push(`static const uint8_t __tlr_ascii_ro_bytes[256] = { ${Array.from({ length: 128 }, (_, i) => `${i}u,0u`).join(",")} };`);
  out.push(`static TlrStrDesc __tlr_empty_str = { TLR_STATIC_JS_UNDEF, (const uint8_t *)"", "", 0u, 0u, 0u };`);
  out.push(`static TlrStrDesc __tlr_true_str  = { TLR_STATIC_JS_UNDEF, (const uint8_t *)"true", "true", 4u, 4u, 0u };`);
  out.push(`static TlrStrDesc __tlr_false_str = { TLR_STATIC_JS_UNDEF, (const uint8_t *)"false", "false", 5u, 5u, 0u };`);
  out.push(`static TlrStrDesc __tlr_null_str  = { TLR_STATIC_JS_UNDEF, (const uint8_t *)"null", "null", 4u, 4u, 0u };`);
  out.push(`static TlrStrDesc __tlr_ascii_chars[128] = {`);
  for (let i = 0; i < 128; i++) out.push(`    { TLR_STATIC_JS_UNDEF, &__tlr_ascii_ro_bytes[${i * 2}], (const char *)&__tlr_ascii_ro_bytes[${i * 2}], 1u, 1u, 0u },`);
  out.push(`};`);
  const sortedPool = [...globalStrPool.entries()].sort((a, b) => a[1] - b[1]);
  for (const [sVal, sid] of sortedPool) {
    let allAscii = true, isWide = false;
    for (let i = 0; i < sVal.length; i++) { const u = sVal.charCodeAt(i); if (u >= 128) allAscii = false; if (u >= 256) isWide = true; }
    if (allAscii) {
      const { lit, byteLen } = encodeCStringBytesLiteral(sVal);
      out.push(`static TlrStrDesc __tlr_cstr_${sid} = { TLR_STATIC_JS_UNDEF, (const uint8_t *)${lit}, ${lit}, ${byteLen}u, ${byteLen}u, 0u };`);
    } else if (!isWide) {
      const arr = Array.from({ length: sVal.length }, (_, i) => `${sVal.charCodeAt(i)}u`).join(",");
      out.push(`static const uint8_t __tlr_csb_${sid}[${sVal.length || 1}] = { ${arr || "0u"} };`);
      out.push(`static TlrStrDesc __tlr_cstr_${sid} = { TLR_STATIC_JS_UNDEF, __tlr_csb_${sid}, NULL, ${sVal.length}u, 0xFFFFFFFFu, 0u };`);
    } else {
      const arr = Array.from({ length: sVal.length }, (_, i) => `${sVal.charCodeAt(i)}u`).join(",");
      out.push(`static const uint16_t __tlr_csw_${sid}[${sVal.length}] = { ${arr} };`);
      out.push(`static TlrStrDesc __tlr_cstr_${sid} = { TLR_STATIC_JS_UNDEF, (const uint8_t *)__tlr_csw_${sid}, NULL, ${sVal.length}u, 0xFFFFFFFFu, 1u };`);
    }
  }
  out.push(`static inline bool tlr_frame_keep_val(TlrFrameState *fs, JSValue v);`);
  out.push(``);
  out.push(`static TLR_ALWAYS_INLINE void tlr_frame_begin(TlrFrameState *fs) {`);
  out.push(`    fs->saved_f64_top = __tlr_f64_top; fs->saved_u8_top = __tlr_u8_top; fs->saved_undo_top = __tlr_undo_top;`);
  out.push(`    fs->saved_str_top = __tlr_str_top; fs->saved_roseq_top = __tlr_roseq_top; fs->saved_kept_top = __tlr_kept_top;`);
  out.push(`    fs->prop_write_bloom = 0ULL; fs->seq_count = 0; fs->has_rw_jsarray = false; fs->prop_write_count = 0; fs->saved_rt = __tlr_ts->cur_rt; fs->saved_ctx = fs->saved_rt ? fs->saved_rt->ctx : NULL; if (fs->saved_rt) fs->saved_rt->active++;`);
  out.push(`}`);
  out.push(`static inline bool tlr_frame_keep_val(TlrFrameState *fs, JSValue v) {`);
  out.push(`    (void)fs; if (TLR_LIKELY(__tlr_kept_top < TLR_KEPT_ARENA_CAP)) { __tlr_kept_arena[__tlr_kept_top++] = v; return true; }`);
  out.push(`    size_t eix = __tlr_kept_top - TLR_KEPT_ARENA_CAP;`);
  out.push(`    if (TLR_UNLIKELY(eix >= __tlr_ts->kept_ext_cap)) { size_t ncap = __tlr_ts->kept_ext_cap ? __tlr_ts->kept_ext_cap * 2u : 8192u; if (TLR_UNLIKELY(ncap > (4u << 20))) return false; JSValue *ne = (JSValue *)realloc(__tlr_ts->kept_ext, ncap * sizeof(JSValue)); if (!ne) return false; __tlr_ts->kept_ext = ne; __tlr_ts->kept_ext_cap = ncap; }`);
  out.push(`    __tlr_ts->kept_ext[eix] = v; __tlr_kept_top++; return true;`);
  out.push(`}`);
  out.push(`static inline void tlr_pop_kept_vals(JSContext *ctx, size_t saved_top) {`);
  out.push(`    while (__tlr_kept_top > saved_top) { --__tlr_kept_top; JSValue kv = (__tlr_kept_top < TLR_KEPT_ARENA_CAP) ? __tlr_kept_arena[__tlr_kept_top] : __tlr_ts->kept_ext[__tlr_kept_top - TLR_KEPT_ARENA_CAP]; JS_FreeValue(ctx, kv); }`);
  out.push(`    if (__tlr_kept_top == 0u && TLR_UNLIKELY(__tlr_ts->kept_ext != NULL)) { free(__tlr_ts->kept_ext); __tlr_ts->kept_ext = NULL; __tlr_ts->kept_ext_cap = 0u; }`);
  out.push(`}`);
  out.push(`static JSValue tlr_materialize_slice_str(JSContext *ctx, const TlrStrDesc *d) {`);
  out.push(`    if (!d->is_wide) {`);
  out.push(`        bool ascii = true; for (uint32_t i = 0; i < d->len; i++) if (d->raw[i] >= 0x80u) { ascii = false; break; }`);
  out.push(`        if (TLR_LIKELY(ascii)) return JS_NewStringLen(ctx, (const char *)d->raw, d->len);`);
  out.push(`        char *buf = (char *)malloc((size_t)d->len * 2u + 1u); if (!buf) return JS_EXCEPTION; size_t o = 0;`);
  out.push(`        for (uint32_t i = 0; i < d->len; i++) { uint8_t c = d->raw[i]; if (c < 0x80u) buf[o++] = (char)c; else { buf[o++] = (char)(0xC0u | (c >> 6)); buf[o++] = (char)(0x80u | (c & 0x3Fu)); } }`);
  out.push(`        JSValue sv = JS_NewStringLen(ctx, buf, o); free(buf); return sv;`);
  out.push(`    }`);
  out.push(`    const uint16_t *w = (const uint16_t *)d->raw; char *buf = (char *)malloc((size_t)d->len * 3u + 1u); if (!buf) return JS_EXCEPTION; size_t o = 0;`);
  out.push(`    for (uint32_t i = 0; i < d->len; i++) {`);
  out.push(`        uint32_t c = w[i];`);
  out.push(`        if (c < 0x80u) buf[o++] = (char)c;`);
  out.push(`        else if (c < 0x800u) { buf[o++] = (char)(0xC0u | (c >> 6)); buf[o++] = (char)(0x80u | (c & 0x3Fu)); }`);
  out.push(`        else if (c >= 0xD800u && c <= 0xDBFFu && i + 1u < d->len && w[i + 1u] >= 0xDC00u && w[i + 1u] <= 0xDFFFu) {`);
  out.push(`            uint32_t cp = 0x10000u + (((c - 0xD800u) << 10) | (w[++i] - 0xDC00u));`);
  out.push(`            buf[o++] = (char)(0xF0u | (cp >> 18)); buf[o++] = (char)(0x80u | ((cp >> 12) & 0x3Fu)); buf[o++] = (char)(0x80u | ((cp >> 6) & 0x3Fu)); buf[o++] = (char)(0x80u | (cp & 0x3Fu));`);
  out.push(`        } else { buf[o++] = (char)(0xE0u | (c >> 12)); buf[o++] = (char)(0x80u | ((c >> 6) & 0x3Fu)); buf[o++] = (char)(0x80u | (c & 0x3Fu)); }`);
  out.push(`    }`);
  out.push(`    JSValue sv = JS_NewStringLen(ctx, buf, o); free(buf); return sv;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE JSValue tlr_dup_str_desc(JSContext *ctx, TlrFrameState *fs, TlrStrDesc *d) {`);
  out.push(`    if (!d) return JS_NULL;`);
  out.push(`    if (TLR_LIKELY(!JS_IsUndefined(d->obj))) return JS_DupValue(ctx, d->obj);`);
  out.push(`    if (d->lazy_utf8) return JS_NewStringLen(ctx, d->lazy_utf8, d->lazy_blen);`);
  out.push(`    JSValue sv = tlr_materialize_slice_str(ctx, d);`);
  out.push(`    if (d->lazy_blen != 0xFFFFFFFFu && TLR_LIKELY(!JS_IsException(sv) && tlr_frame_keep_val(fs, sv))) { d->obj = sv; return JS_DupValue(ctx, sv); }`);
  out.push(`    return sv;`);
  out.push(`}`);
  out.push(`static inline void tlr_probe_direct_cap_lazy(TlrSeqDesc *s) {`);
  out.push(`    const uint8_t *p = (const uint8_t *)s->obj_identity;`);
  out.push(`    const uint8_t *sh = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape);`);
  out.push(`    uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count);`);
  out.push(`    uint32_t mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);`);
  out.push(`    const uint8_t *sp0 = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);`);
  out.push(`    JSValue *props = *(JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop);`);
  out.push(`    if ((p[QJS_ABI_OFF_JSObject_flags] & 0x02u) && pcnt > 0 && ((*(const uint32_t *)sp0 >> 26) & 0x32u) == 0x02u && JS_VALUE_GET_TAG(props[0]) == JS_TAG_INT) {`);
  out.push(`        s->direct_cap = *(const uint32_t *)(p + QJS_ABI_OFF_JSObject_u_array_u1);`);
  out.push(`        s->init_prop0_len = JS_VALUE_GET_INT(props[0]);`);
  out.push(`    } else { s->direct_cap = 0xFFFFFFFFu; s->init_prop0_len = (int32_t)s->init_len; }`);
  out.push(`}`);
  out.push(`static inline void tlr_frame_abort(JSContext *ctx, TlrFrameState *fs) {`);
  out.push(`    while (__tlr_undo_top > fs->saved_undo_top) { __tlr_undo_top--; TlrUndoEntry *_ue = &__tlr_undo_arena[__tlr_undo_top]; if (_ue->owns_rc) JS_FreeValue(ctx, *_ue->slot); *_ue->slot = _ue->old_val; }`);
  out.push(`    for (int i = 0; i < fs->seq_count; i++) {`);
  out.push(`        TlrSeqDesc *s = &fs->seqs[i];`);
  out.push(`        if (s->ta_snap && s->raw_ptr && s->ta_snap_bytes > 0u) { memcpy(s->raw_ptr, s->ta_snap, s->ta_snap_bytes); if (s->ta_snap_heap) free(s->ta_snap); }`);
  out.push(`        if (s->kind == TLR_SEQ_FASTARRAY_DIRECT && s->cur_len != s->init_len) {`);
  out.push(`            uint8_t *p = (uint8_t *)s->obj_identity; *(uint32_t *)(p + QJS_ABI_OFF_JSObject_u_array_count) = s->init_len;`);
  out.push(`            (*(JSValue **)(p + QJS_ABI_OFF_JSObject_prop))[0] = JS_NewInt32(ctx, s->init_prop0_len);`);
  out.push(`        }`);
  out.push(`        if (s->jstage) { uint32_t nst = (s->cur_len > s->init_len) ? (s->cur_len - s->init_len) : 0u; for (uint32_t k = 0; k < nst; k++) JS_FreeValue(ctx, s->jstage[k]); free(s->jstage); s->jstage = NULL; s->jstage_cap = 0u; }`);
  out.push(`        if (s->heap_backed) { free(s->vals); free(s->state); }`);
  out.push(`    }`);
  out.push(`    for (int i = 0; i < fs->prop_write_count; i++) { JS_FreeValue(ctx, fs->prop_writes[i].bval); JS_FreeValue(ctx, fs->prop_writes[i].obj); }`);
  out.push(`    tlr_pop_kept_vals(ctx, fs->saved_kept_top);`);
  out.push(`    __tlr_f64_top = fs->saved_f64_top; __tlr_u8_top = fs->saved_u8_top; __tlr_str_top = fs->saved_str_top; __tlr_roseq_top = fs->saved_roseq_top;`);
  out.push(`    if (fs->saved_rt) { if (fs->saved_rt->active > 0u) fs->saved_rt->active--; if (fs->saved_rt->rt) { __tlr_ts->cur_rt = fs->saved_rt; fs->saved_rt->ctx = fs->saved_ctx; } } __tlr_fs_depth--;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE JSValue tlr_box_num(JSContext *ctx, double d) {`);
  out.push(`    if (d >= -2147483648.0 && d <= 2147483647.0) { int32_t i = (int32_t)d; if ((double)i == d && !(i == 0 && signbit(d))) return JS_NewInt32(ctx, i); }`);
  out.push(`    return JS_NewFloat64(ctx, d);`);
  out.push(`}`);
  out.push(`static inline bool tlr_ic_verify_own_writable(JSValue obj, JSAtom atom, TlrPropIC *ic) {`);
  out.push(`    const uint8_t *p = (const uint8_t *)JS_VALUE_GET_PTR(obj);`);
  out.push(`    if (TLR_UNLIKELY(p[QJS_ABI_OFF_JSObject_flags] & 0x08u)) return false;`);
  out.push(`    const uint8_t *sh = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape);`);
  out.push(`    uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count);`);
  out.push(`    uint32_t mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);`);
  out.push(`    const uint8_t *sp_base = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);`);
  out.push(`    if (TLR_LIKELY(sh == ic->shape && ic->slot < pcnt)) {`);
  out.push(`        const uint8_t *sp = sp_base + ((size_t)ic->slot << 3);`);
  out.push(`        if (TLR_LIKELY(*(const JSAtom *)(sp + 4) == atom && ((*(const uint32_t *)sp >> 26) & 0x32u) == 0x02u)) return true;`);
  out.push(`    }`);
  out.push(`    for (uint32_t k = 0; k < pcnt; k++) {`);
  out.push(`        const uint8_t *sp = sp_base + ((size_t)k << 3);`);
  out.push(`        if (*(const JSAtom *)(sp + 4) == atom) { if (((*(const uint32_t *)sp >> 26) & 0x32u) == 0x02u) { ic->shape = sh; ic->slot = k; return true; } return false; }`);
  out.push(`    }`);
  out.push(`    return false;`);
  out.push(`}`);
  out.push(`static inline bool tlr_ic_try_set_prop(JSContext *ctx, JSValue obj, JSAtom atom, TlrPropIC *ic, JSValue boxed_val) {`);
  out.push(`    if (!tlr_ic_verify_own_writable(obj, atom, ic)) return false;`);
  out.push(`    const uint8_t *p = (const uint8_t *)JS_VALUE_GET_PTR(obj);`);
  out.push(`    JSValue *props = *(JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop);`);
  out.push(`    JSValue oldv = props[ic->slot]; props[ic->slot] = boxed_val;`);
  out.push(`    if (TLR_UNLIKELY(JS_VALUE_HAS_REF_COUNT(oldv))) JS_FreeValue(ctx, oldv);`);
  out.push(`    return true;`);
  out.push(`}`);
  out.push(`static inline bool tlr_frame_commit(JSContext *ctx, TlrFrameState *fs) {`);
  out.push(`    bool ok = true;`);
  out.push(`    for (int i = 0; i < fs->seq_count; i++) {`);
  out.push(`        TlrSeqDesc *s = &fs->seqs[i];`);
  out.push(`        if (s->ta_snap && s->ta_snap_heap) { free(s->ta_snap); s->ta_snap = NULL; }`);
  out.push(`        if (ok && s->dirty_min <= s->dirty_max) {`);
  out.push(`            if (s->kind == TLR_SEQ_FASTARRAY_RW) {`);
  out.push(`                if (s->direct_cap == TLR_DIRECT_CAP_UNPROBED) tlr_probe_direct_cap_lazy(s);`);
  out.push(`                uint8_t *pm = (uint8_t *)s->obj_identity;`);
  out.push(`                bool still_fast = ((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u) && (*(const uint16_t *)(pm + QJS_ABI_OFF_JSObject_class_id) == TLR_CLS_ARRAY);`);
  out.push(`                JSValue *vals_ptr = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values);`);
  out.push(`                uint32_t cur_cnt = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count);`);
  out.push(`                uint32_t cur_cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1);`);
  out.push(`                JSValue *props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop);`);
  out.push(`                bool can_app = still_fast && (s->direct_cap != 0xFFFFFFFFu);`);
  out.push(`                for (uint32_t k = s->dirty_min; k <= s->dirty_max; k++) {`);
  out.push(`                    if (s->state[k] == 2) {`);
  out.push(`                        JSValue bv = tlr_box_num(ctx, s->vals[k]);`);
  out.push(`                        if (TLR_LIKELY(still_fast && k < cur_cnt)) { JSValue oldv = vals_ptr[k]; vals_ptr[k] = bv; if (TLR_UNLIKELY(JS_VALUE_HAS_REF_COUNT(oldv))) JS_FreeValue(ctx, oldv); }`);
  out.push(`                        else if (TLR_LIKELY(can_app && k == cur_cnt && k < cur_cap && k < 0x7FFFFFFFu && JS_VALUE_GET_TAG(props0[0]) == JS_TAG_INT)) {`);
  out.push(`                            vals_ptr[k] = bv; cur_cnt = k + 1u; *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = cur_cnt;`);
  out.push(`                            if ((int32_t)cur_cnt > JS_VALUE_GET_INT(props0[0])) props0[0] = JS_NewInt32(ctx, (int32_t)cur_cnt);`);
  out.push(`                        } else {`);
  out.push(`                            if (TLR_UNLIKELY(JS_SetPropertyUint32(ctx, s->obj, k, bv) < 0)) { ok = false; break; }`);
  out.push(`                            still_fast = ((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u); can_app = still_fast && (s->direct_cap != 0xFFFFFFFFu);`);
  out.push(`                            vals_ptr = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values); cur_cnt = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count);`);
  out.push(`                            cur_cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1); props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop);`);
  out.push(`                        }`);
  out.push(`                    }`);
  out.push(`                }`);
  out.push(`            } else if (s->kind == TLR_SEQ_SLOWARRAY_RW) {`);
  out.push(`                for (uint32_t k = s->dirty_min; k <= s->dirty_max; k++) if (s->state[k] == 2 && TLR_UNLIKELY(JS_SetPropertyUint32(ctx, s->obj, k, tlr_box_num(ctx, s->vals[k])) < 0)) { ok = false; break; }`);
  out.push(`            }`);
  out.push(`        }`);
  out.push(`        if (s->jstage) {`);
  out.push(`            uint32_t nst = (s->cur_len > s->init_len) ? (s->cur_len - s->init_len) : 0u;`);
  out.push(`            if (ok && nst > 0u) {`);
  out.push(`                if (s->direct_cap == TLR_DIRECT_CAP_UNPROBED) tlr_probe_direct_cap_lazy(s);`);
  out.push(`                uint8_t *pm = (uint8_t *)s->obj_identity; bool still_fast = ((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u) && (*(const uint16_t *)(pm + QJS_ABI_OFF_JSObject_class_id) == TLR_CLS_ARRAY);`);
  out.push(`                JSValue *vals_ptr = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values); uint32_t cur_cnt = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count); uint32_t cur_cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1); JSValue *props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop); bool can_app = still_fast && (s->direct_cap != 0xFFFFFFFFu);`);
  out.push(`                for (uint32_t k = 0; k < nst; k++) { uint32_t u = s->init_len + k; JSValue jv = s->jstage[k]; s->jstage[k] = JS_UNDEFINED; if (!ok) { JS_FreeValue(ctx, jv); continue; } if (TLR_LIKELY(can_app && u == cur_cnt && u < cur_cap && u < 0x7FFFFFFFu && JS_VALUE_GET_TAG(props0[0]) == JS_TAG_INT)) { vals_ptr[u] = jv; cur_cnt = u + 1u; *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = cur_cnt; if ((int32_t)cur_cnt > JS_VALUE_GET_INT(props0[0])) props0[0] = JS_NewInt32(ctx, (int32_t)cur_cnt); } else { if (TLR_UNLIKELY(JS_DefinePropertyValueUint32(ctx, s->obj, u, jv, JS_PROP_C_W_E) < 0)) ok = false; else { still_fast = ((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u); can_app = still_fast && (s->direct_cap != 0xFFFFFFFFu); vals_ptr = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values); cur_cnt = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count); cur_cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1); props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop); } } }`);
  out.push(`            } else { for (uint32_t k = 0; k < nst; k++) JS_FreeValue(ctx, s->jstage[k]); }`);
  out.push(`            free(s->jstage); s->jstage = NULL; s->jstage_cap = 0u;`);
  out.push(`        }`);
  out.push(`        if (s->heap_backed) { free(s->vals); free(s->state); s->heap_backed = false; }`);
  out.push(`    }`);
  out.push(`    for (int i = 0; i < fs->prop_write_count; i++) {`);
  out.push(`        TlrPropWrite *pw = &fs->prop_writes[i];`);
  out.push(`        if (!ok) { JS_FreeValue(ctx, pw->bval); JS_FreeValue(ctx, pw->obj); continue; }`);
  out.push(`        if (TLR_LIKELY(tlr_ic_try_set_prop(ctx, pw->obj, pw->atom, pw->ic, pw->bval))) { JS_FreeValue(ctx, pw->obj); continue; }`);
  out.push(`        if (TLR_UNLIKELY(JS_SetProperty(ctx, pw->obj, pw->atom, pw->bval) < 0)) ok = false;`);
  out.push(`        JS_FreeValue(ctx, pw->obj);`);
  out.push(`    }`);
  out.push(`    while (__tlr_undo_top > fs->saved_undo_top) { __tlr_undo_top--; if (__tlr_undo_arena[__tlr_undo_top].owns_rc) JS_FreeValue(ctx, __tlr_undo_arena[__tlr_undo_top].old_val); }`);
  out.push(`    tlr_pop_kept_vals(ctx, fs->saved_kept_top);`);
  out.push(`    __tlr_f64_top = fs->saved_f64_top; __tlr_u8_top = fs->saved_u8_top; __tlr_str_top = fs->saved_str_top; __tlr_roseq_top = fs->saved_roseq_top;`);
  out.push(`    if (fs->saved_rt) { if (fs->saved_rt->active > 0u) fs->saved_rt->active--; if (fs->saved_rt->rt) { __tlr_ts->cur_rt = fs->saved_rt; fs->saved_rt->ctx = fs->saved_ctx; } } __tlr_fs_depth--; return ok;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_read_capture(const void *func_obj_ptr, uint16_t vref_idx, int require_mutable, JSValue *out) {`);
  out.push(`    const uint8_t * const *vrefs = *(const uint8_t * const * const *)((const uint8_t *)func_obj_ptr + QJS_ABI_OFF_JSObject_u_func_var_refs);`);
  out.push(`    if (TLR_UNLIKELY(!vrefs)) return false;`);
  out.push(`    const uint8_t *vr = vrefs[vref_idx];`);
  out.push(`    if (TLR_UNLIKELY(!vr || (require_mutable && vr[QJS_ABI_OFF_JSVarRef_is_const]))) return false;`);
  out.push(`    JSValue v = **(const JSValue * const *)(vr + QJS_ABI_OFF_JSVarRef_pvalue);`);
  out.push(`    if (TLR_UNLIKELY(JS_VALUE_GET_TAG(v) == JS_TAG_UNINITIALIZED)) return false;`);
  out.push(`    *out = v; return true;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE void tlr_write_capture(JSContext *ctx, const void *func_obj_ptr, uint16_t vref_idx, JSValue owned_newv) {`);
  out.push(`    uint8_t * const *vrefs = *(uint8_t * const * const *)((const uint8_t *)func_obj_ptr + QJS_ABI_OFF_JSObject_u_func_var_refs);`);
  out.push(`    JSValue *pval = *(JSValue **)(vrefs[vref_idx] + QJS_ABI_OFF_JSVarRef_pvalue);`);
  out.push(`    JSValue oldv = *pval; *pval = owned_newv;`);
  out.push(`    if (TLR_UNLIKELY(JS_VALUE_HAS_REF_COUNT(oldv))) JS_FreeValue(ctx, oldv);`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_prof_should_unbind(bool has_rw_arr, bool has_prop_commit, bool has_commit_cost, uint32_t *pcalls, uint64_t *pwork, uint64_t *piters, uint32_t iters, uint32_t body_weight, uint32_t entry_weight) {`);
  out.push(`    *pwork += (uint64_t)entry_weight + (uint64_t)iters * (uint64_t)body_weight; *piters += (uint64_t)iters;`);
  out.push(`    uint32_t win = __tlr_jit_mode ? 8u : 12u;`);
  out.push(`    if (++(*pcalls) == win) {`);
  out.push(`        uint64_t min_avg_work = __tlr_jit_mode ? 96ULL : 48ULL;`);
  out.push(`        if (*pwork < (uint64_t)win * min_avg_work) return true;`);
  out.push(`        if (has_prop_commit && *piters < (uint64_t)win * (__tlr_jit_mode ? 20ULL : 12ULL)) return true;`);
  out.push(`        if (__tlr_jit_mode && has_rw_arr && *piters < (uint64_t)win * 64ULL && *pwork < (uint64_t)win * 256ULL) return true;`);
  out.push(`        if (__tlr_jit_mode && has_commit_cost && *piters < (uint64_t)win * 16ULL && *pwork < (uint64_t)win * 384ULL) return true;`);
  out.push(`    }`);
  out.push(`    return false;`);
  out.push(`}`);
  out.push(`static bool tlr_can_defer_set_prop(JSValue obj, JSAtom atom, TlrPropIC *ic) {`);
  out.push(`    if (TLR_LIKELY(tlr_ic_verify_own_writable(obj, atom, ic))) return true;`);
  out.push(`    const uint8_t *p = (const uint8_t *)JS_VALUE_GET_PTR(obj); if ((p[QJS_ABI_OFF_JSObject_flags] & 0x0Au) != 0x02u) return false;`);
  out.push(`    for (int hop = 0; hop < 16 && p; hop++) {`);
  out.push(`        if (p[QJS_ABI_OFF_JSObject_flags] & 0x08u) return false;`);
  out.push(`        const uint8_t *sh = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape);`);
  out.push(`        uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count), mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);`);
  out.push(`        const uint8_t *sp0 = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);`);
  out.push(`        for (uint32_t k = 0; k < pcnt; k++) if (*(const JSAtom *)(sp0 + ((size_t)k << 3) + 4) == atom) return false;`);
  out.push(`        p = *(const uint8_t *const *)(sh + QJS_ABI_OFF_JSShape_proto);`);
  out.push(`    } return p == NULL;`);
  out.push(`}`);
  out.push(`static inline int tlr_frame_defer_set_prop_val(JSContext *ctx, TlrFrameState *fs, JSValue obj, JSAtom atom, TlrPropIC *ic, JSValue owned_bval) {`);
  out.push(`    if (TLR_UNLIKELY(JS_IsException(owned_bval))) return -1;`);
  out.push(`    void *optr = JS_VALUE_GET_PTR(obj);`);
  out.push(`    if (TLR_UNLIKELY(!tlr_can_defer_set_prop(obj, atom, ic))) { JS_FreeValue(ctx, owned_bval); return 0; }`);
  out.push(`    for (int i = 0; i < fs->prop_write_count; i++) {`);
  out.push(`        if (JS_VALUE_GET_PTR(fs->prop_writes[i].obj) == optr && fs->prop_writes[i].atom == atom) {`);
  out.push(`            JSValue disp = fs->prop_writes[i].bval; fs->prop_writes[i].bval = owned_bval;`);
  out.push(`            if (JS_VALUE_HAS_REF_COUNT(disp) && !tlr_frame_keep_val(fs, disp)) JS_FreeValue(ctx, disp);`);
  out.push(`            return 1;`);
  out.push(`        }`);
  out.push(`    }`);
  out.push(`    if (TLR_UNLIKELY(fs->prop_write_count >= 64)) { JS_FreeValue(ctx, owned_bval); return 0; }`);
  out.push(`    fs->prop_write_bloom |= (1ULL << ((uint32_t)atom & 63u));`);
  out.push(`    fs->prop_writes[fs->prop_write_count++] = (TlrPropWrite){ JS_DupValue(ctx, obj), atom, ic, owned_bval }; return 1;`);
  out.push(`}`);
  out.push(`static inline int tlr_frame_get_prop_ic(JSContext *ctx, TlrFrameState *fs, JSValue obj, JSAtom atom, TlrPropIC *ic, JSValue *out) {`);
  out.push(`    void *obj_ptr = JS_VALUE_GET_PTR(obj);`);
  out.push(`    if (TLR_UNLIKELY((fs->prop_write_bloom & (1ULL << ((uint32_t)atom & 63u))) != 0ULL)) for (int i = fs->prop_write_count - 1; i >= 0; i--) if (JS_VALUE_GET_PTR(fs->prop_writes[i].obj) == obj_ptr && fs->prop_writes[i].atom == atom) { *out = fs->prop_writes[i].bval; return 1; }`);
  out.push(`    const uint8_t *p = (const uint8_t *)obj_ptr;`);
  out.push(`    if (TLR_LIKELY(!(p[QJS_ABI_OFF_JSObject_flags] & 0x08u))) {`);
  out.push(`        const uint8_t *sh = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape);`);
  out.push(`        uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count);`);
  out.push(`        uint32_t mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);`);
  out.push(`        const uint8_t *sp_base = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);`);
  out.push(`        if (TLR_LIKELY(sh == ic->shape && ic->slot < pcnt)) {`);
  out.push(`            const uint8_t *sp = sp_base + ((size_t)ic->slot << 3);`);
  out.push(`            if (TLR_LIKELY(*(const JSAtom *)(sp + 4) == atom && ((*(const uint32_t *)sp >> 26) & 0x30u) == 0u)) { *out = (*(const JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop))[ic->slot]; return 1; }`);
  out.push(`        }`);
  out.push(`        for (uint32_t k = 0; k < pcnt; k++) {`);
  out.push(`            const uint8_t *sp = sp_base + ((size_t)k << 3);`);
  out.push(`            if (*(const JSAtom *)(sp + 4) == atom) { if (((*(const uint32_t *)sp >> 26) & 0x30u) == 0u) { ic->shape = sh; ic->slot = k; *out = (*(const JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop))[k]; return 1; } break; }`);
  out.push(`        }`);
  out.push(`    }`);
  out.push(`    JSValue slowv = JS_GetProperty(ctx, obj, atom);`);
  out.push(`    if (TLR_UNLIKELY(JS_IsException(slowv))) return -1;`);
  out.push(`    if (JS_VALUE_HAS_REF_COUNT(slowv) && TLR_UNLIKELY(!tlr_frame_keep_val(fs, slowv))) { JS_FreeValue(ctx, slowv); *out = JS_UNDEFINED; return 0; }`);
  out.push(`    *out = slowv; return 2;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE int32_t tlr_f64_to_i32(double d) {`);
  out.push(`    if (TLR_LIKELY(d >= -2147483648.0 && d <= 2147483647.0)) return (int32_t)d;`);
  out.push(`    if (TLR_LIKELY(d >= -9007199254740992.0 && d <= 9007199254740992.0)) return (int32_t)(uint64_t)(int64_t)d;`);
  out.push(`    if (!isfinite(d) || d == 0.0) return 0;`);
  out.push(`    double m = fmod(trunc(d), 4294967296.0); if (m < 0.0) m += 4294967296.0; return (int32_t)(uint32_t)m;`);
  out.push(`}`);
  out.push(`static inline TLR_UNUSED uint8_t tlr_f64_to_u8c(double d) {`);
  out.push(`    if (!(d > 0.0)) return 0; if (d >= 255.0) return 255;`);
  out.push(`    double f = floor(d), diff = d - f; if (diff < 0.5) return (uint8_t)f; if (diff > 0.5) return (uint8_t)(f + 1.0);`);
  out.push(`    uint8_t u = (uint8_t)f; return (u & 1u) ? (uint8_t)(u + 1u) : u;`);
  out.push(`}`);
  out.push(`static inline TLR_UNUSED double tlr_js_round(double d) {`);
  out.push(`    if (!isfinite(d) || d == 0.0) return d; double f = floor(d);`);
  out.push(`    if (d - f < 0.5) return (f == 0.0 && d < 0.0) ? -0.0 : f; double r = f + 1.0; return (r == 0.0 && d < 0.0) ? -0.0 : r;`);
  out.push(`}`);
  out.push(`static inline TLR_UNUSED double tlr_js_fmod(double x, double y) { if (isnan(x) || isnan(y) || isinf(x) || y == 0.0) return NAN; if (isinf(y)) return x; return fmod(x, y); }`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_try_unbox_i32(JSValueConst v, int32_t *out) {`);
  out.push(`    int tag = JS_VALUE_GET_TAG(v); if (TLR_LIKELY(tag == JS_TAG_INT)) { *out = JS_VALUE_GET_INT(v); return true; }`);
  out.push(`    if (JS_TAG_IS_FLOAT64(tag)) { double d = JS_VALUE_GET_FLOAT64(v); if (d >= -2147483648.0 && d <= 2147483647.0) { int32_t i = (int32_t)d; if ((double)i == d && !(i == 0 && signbit(d))) { *out = i; return true; } } }`);
  out.push(`    return false;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_try_unbox_i32_bit(JSValueConst v, int32_t *out) {`);
  out.push(`    int tag = JS_VALUE_GET_TAG(v); if (TLR_LIKELY(tag == JS_TAG_INT)) { *out = JS_VALUE_GET_INT(v); return true; }`);
  out.push(`    if (JS_TAG_IS_FLOAT64(tag)) { double d = JS_VALUE_GET_FLOAT64(v); if (d >= -2147483648.0 && d <= 4294967295.0) { int64_t i64 = (int64_t)d; if ((double)i64 == d) { *out = (int32_t)(uint32_t)(uint64_t)i64; return true; } } return false; }`);
  out.push(`    if (tag == JS_TAG_BOOL) { *out = JS_VALUE_GET_BOOL(v); return true; } return false;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_try_unbox_i32_or_bool(JSValueConst v, int32_t *out) { if (JS_VALUE_GET_TAG(v) == JS_TAG_BOOL) { *out = JS_VALUE_GET_BOOL(v); return true; } return tlr_try_unbox_i32(v, out); }`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_try_unbox_f64(JSValueConst v, double *out) {`);
  out.push(`    int tag = JS_VALUE_GET_TAG(v); if (tag == JS_TAG_INT) { *out = (double)JS_VALUE_GET_INT(v); return true; }`);
  out.push(`    if (JS_TAG_IS_FLOAT64(tag)) { *out = JS_VALUE_GET_FLOAT64(v); return true; } return false;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_try_unbox_f64_or_bool(JSValueConst v, double *out) { if (JS_VALUE_GET_TAG(v) == JS_TAG_BOOL) { *out = (double)JS_VALUE_GET_BOOL(v); return true; } return tlr_try_unbox_f64(v, out); }`);
  /* atoms live in per-thread TlrRtSlot */
  out.push(`static inline bool tlr_extract_jsstring_raw(JSValueConst flat, const uint8_t **out_raw, uint32_t *out_len, uint8_t *out_wide) {`);
  out.push(`    const uint8_t *sp = (const uint8_t *)JS_VALUE_GET_PTR(flat); uint32_t w0 = *(const uint32_t *)sp;`);
  out.push(`    *out_len = w0 & 0x7fffffffU; *out_wide = (uint8_t)(w0 >> 31); uint32_t kind = (sp[7] >> 4) & 0x3U;`);
  out.push(`    uint32_t hsz = __tlr_str_hdr_sz;`);
  out.push(`    if (kind == 0u) { *out_raw = sp + hsz; return true; }`);
  out.push(`    if (kind == 1u) { const uint8_t *par = *(const uint8_t *const *)(sp + hsz); uint32_t st = *(const uint32_t *)(sp + hsz + sizeof(void *)); *out_raw = par + hsz + st; return true; }`);
  out.push(`    if (kind == 2u) { *out_raw = *(const uint8_t *const *)(sp + hsz); return true; }`);
  out.push(`    return false;`);
  out.push(`}`);
  out.push(`static TlrStrDesc *tlr_bind_str(JSContext *ctx, TlrFrameState *fs, JSValueConst v) {`);
  out.push(`    int tag = JS_VALUE_GET_TAG(v); JSValue flat = v;`);
  out.push(`    if (tag == TLR_TAG_STRING_ROPE) { flat = JS_ToString(ctx, v); if (TLR_UNLIKELY(JS_IsException(flat))) { JS_FreeValue(ctx, JS_GetException(ctx)); return NULL; } if (TLR_UNLIKELY(!tlr_frame_keep_val(fs, flat))) { JS_FreeValue(ctx, flat); return NULL; } tag = JS_VALUE_GET_TAG(flat); }`);
  out.push(`    if (TLR_UNLIKELY(tag != JS_TAG_STRING)) return NULL;`);
  out.push(`    const uint8_t *raw = NULL; uint32_t len = 0u; uint8_t is_wide = 0u;`);
  out.push(`    if (TLR_UNLIKELY(!tlr_extract_jsstring_raw(flat, &raw, &len, &is_wide))) return NULL;`);
  out.push(`    if (len == 1u && !is_wide && raw[0] < 128u) return &__tlr_ascii_chars[raw[0]];`);
  out.push(`    if (TLR_UNLIKELY(__tlr_str_top >= TLR_STR_ARENA_CAP)) return NULL;`);
  out.push(`    TlrStrDesc *d = &__tlr_str_arena[__tlr_str_top++];`);
  out.push(`    d->obj = flat; d->raw = raw; d->lazy_utf8 = NULL; d->len = len; d->lazy_blen = 0u; d->is_wide = is_wide; return d;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE int tlr_str_eq(const TlrStrDesc *a, const TlrStrDesc *b) {`);
  out.push(`    if (a == b) return 1; if (!a || !b || a->len != b->len) return 0;`);
  out.push(`    if (!JS_IsUndefined(a->obj) && JS_VALUE_GET_PTR(a->obj) == JS_VALUE_GET_PTR(b->obj)) return 1;`);
  out.push(`    if (a->len == 0u) return 1;`);
  out.push(`    if (TLR_LIKELY(a->is_wide == b->is_wide)) return memcmp(a->raw, b->raw, a->is_wide ? ((size_t)a->len << 1) : (size_t)a->len) == 0 ? 1 : 0;`);
  out.push(`    const uint8_t *n8 = a->is_wide ? b->raw : a->raw; const uint16_t *w16 = (const uint16_t *)(a->is_wide ? a->raw : b->raw);`);
  out.push(`    for (uint32_t i = 0; i < a->len; i++) if ((uint16_t)n8[i] != w16[i]) return 0;`);
  out.push(`    return 1;`);
  out.push(`}`);
  out.push(`static inline int tlr_str_cmp(const TlrStrDesc *a, const TlrStrDesc *b) {`);
  out.push(`    if (a == b || (!JS_IsUndefined(a->obj) && JS_VALUE_GET_PTR(a->obj) == JS_VALUE_GET_PTR(b->obj))) return 0;`);
  out.push(`    uint32_t min_len = a->len < b->len ? a->len : b->len;`);
  out.push(`    if (!a->is_wide && !b->is_wide) { int c = min_len ? memcmp(a->raw, b->raw, min_len) : 0; if (c != 0) return c; }`);
  out.push(`    else { for (uint32_t i = 0; i < min_len; i++) { uint16_t ca = a->is_wide ? ((const uint16_t *)a->raw)[i] : (uint16_t)a->raw[i]; uint16_t cb = b->is_wide ? ((const uint16_t *)b->raw)[i] : (uint16_t)b->raw[i]; if (ca != cb) return ca < cb ? -1 : 1; } }`);
  out.push(`    return (a->len < b->len) ? -1 : (a->len > b->len ? 1 : 0);`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_str_char_code_at(const TlrStrDesc *s, int32_t idx, int32_t *out) {`);
  out.push(`    if (TLR_UNLIKELY((uint32_t)idx >= s->len)) return false;`);
  out.push(`    *out = s->is_wide ? (int32_t)((const uint16_t *)s->raw)[(uint32_t)idx] : (int32_t)s->raw[(uint32_t)idx]; return true;`);
  out.push(`}`);
  out.push(`static inline bool tlr_str_char_code_at_fidx(const TlrStrDesc *s, double fidx, int32_t *out) {`);
  out.push(`    if (TLR_UNLIKELY(!(fidx >= 0.0 && fidx <= 2147483647.0))) return false; int32_t ix = (int32_t)fidx; if (TLR_UNLIKELY((double)ix != fidx)) return false;`);
  out.push(`    return tlr_str_char_code_at(s, ix, out);`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE int32_t tlr_extract_cmp_id(JSValueConst fn_val) {`);
  out.push(`    if (TLR_UNLIKELY(JS_VALUE_GET_TAG(fn_val) != JS_TAG_OBJECT)) return 0;`);
  out.push(`    const uint8_t *p = (const uint8_t *)JS_VALUE_GET_PTR(fn_val);`);
  out.push(`    if (TLR_UNLIKELY(*(const uint16_t *)(p + QJS_ABI_OFF_JSObject_class_id) != QJS_ABI_CONST_JS_CLASS_BYTECODE_FUNCTION)) return 0;`);
  out.push(`    return JS_TalariaGetComparatorId(*(const void *const *)(p + QJS_ABI_OFF_JSObject_u_func_function_bytecode));`);
  out.push(`}`);
  out.push(`static inline TlrStrDesc *tlr_new_str_view(const uint8_t *raw, uint32_t len, uint8_t is_wide) {`);
  out.push(`    if (len == 0u) return &__tlr_empty_str;`);
  out.push(`    if (len == 1u && !is_wide && raw[0] < 128u) return &__tlr_ascii_chars[raw[0]];`);
  out.push(`    if (TLR_UNLIKELY(__tlr_str_top >= TLR_STR_ARENA_CAP)) return NULL;`);
  out.push(`    TlrStrDesc *d = &__tlr_str_arena[__tlr_str_top++];`);
  out.push(`    d->obj = JS_UNDEFINED; d->raw = raw; d->lazy_utf8 = NULL; d->len = len; d->lazy_blen = 0u; d->is_wide = is_wide; return d;`);
  out.push(`}`);
  out.push(`static inline bool tlr_str_code_point_at(const TlrStrDesc *s, double fidx, int32_t *out) {`);
  out.push(`    double ti = isnan(fidx) ? 0.0 : trunc(fidx); if (TLR_UNLIKELY(ti < 0.0 || ti >= (double)s->len)) return false;`);
  out.push(`    uint32_t u = (uint32_t)ti; if (!s->is_wide) { *out = (int32_t)s->raw[u]; return true; }`);
  out.push(`    const uint16_t *w = (const uint16_t *)s->raw; uint32_t c0 = w[u];`);
  out.push(`    if (c0 >= 0xD800u && c0 <= 0xDBFFu && u + 1u < s->len && w[u + 1u] >= 0xDC00u && w[u + 1u] <= 0xDFFFu) *out = (int32_t)(0x10000u + (((c0 - 0xD800u) << 10) | (w[u + 1u] - 0xDC00u)));`);
  out.push(`    else *out = (int32_t)c0;`);
  out.push(`    return true;`);
  out.push(`}`);
  out.push(`static inline TlrStrDesc *tlr_str_char_at(const TlrStrDesc *s, double fidx) {`);
  out.push(`    double ti = isnan(fidx) ? 0.0 : trunc(fidx); if (ti < 0.0 || ti >= (double)s->len) return &__tlr_empty_str;`);
  out.push(`    uint32_t u = (uint32_t)ti; return tlr_new_str_view(s->raw + (s->is_wide ? ((size_t)u << 1) : (size_t)u), 1u, s->is_wide);`);
  out.push(`}`);
  out.push(`static inline TlrStrDesc *tlr_str_from_char_code(int32_t code) {`);
  out.push(`    uint16_t u = (uint16_t)(uint32_t)code; if (u < 128u) return &__tlr_ascii_chars[u];`);
  out.push(`    if (u < 256u) { if (TLR_UNLIKELY(__tlr_u8_top + 1u > TLR_ARENA_BYTES)) return NULL; uint8_t *p = &__tlr_u8_arena[__tlr_u8_top++]; *p = (uint8_t)u; return tlr_new_str_view(p, 1u, 0u); }`);
  out.push(`    size_t al = (__tlr_u8_top + 1u) & ~(size_t)1u; if (TLR_UNLIKELY(al + 2u > TLR_ARENA_BYTES)) return NULL;`);
  out.push(`    uint16_t *p = (uint16_t *)&__tlr_u8_arena[al]; __tlr_u8_top = al + 2u; *p = u; return tlr_new_str_view((const uint8_t *)p, 1u, 1u);`);
  out.push(`}`);
  out.push(`static inline int32_t tlr_clamp_rel(double d, int32_t len) {`);
  out.push(`    if (isnan(d)) return 0; double t = trunc(d);`);
  out.push(`    if (t < 0.0) { double r = (double)len + t; return r <= 0.0 ? 0 : (int32_t)r; }`);
  out.push(`    return t >= (double)len ? len : (int32_t)t;`);
  out.push(`}`);
  out.push(`static inline TlrStrDesc *tlr_str_elem_at(const TlrStrDesc *s, int32_t idx) { if (TLR_UNLIKELY(!s || (uint32_t)idx >= s->len)) return NULL; uint16_t u = s->is_wide ? ((const uint16_t *)s->raw)[(uint32_t)idx] : (uint16_t)s->raw[(uint32_t)idx]; return tlr_str_from_char_code((int32_t)u); }`);
  out.push(`static inline TlrStrDesc *tlr_str_slice(TlrStrDesc *s, double st, int has_end, double en) {`);
  out.push(`    int32_t len = (int32_t)s->len, k = tlr_clamp_rel(st, len), f = has_end ? tlr_clamp_rel(en, len) : len;`);
  out.push(`    if (f <= k) return &__tlr_empty_str; if (k == 0 && f == len) return s;`);
  out.push(`    return tlr_new_str_view(s->raw + (s->is_wide ? ((size_t)k << 1) : (size_t)k), (uint32_t)(f - k), s->is_wide);`);
  out.push(`}`);
  out.push(`static inline TlrStrDesc *tlr_str_substring(TlrStrDesc *s, double st, int has_end, double en) {`);
  out.push(`    int32_t len = (int32_t)s->len;`);
  out.push(`    int32_t k = (isnan(st) || st <= 0.0) ? 0 : (st >= (double)len ? len : (int32_t)trunc(st));`);
  out.push(`    int32_t f = !has_end ? len : ((isnan(en) || en <= 0.0) ? 0 : (en >= (double)len ? len : (int32_t)trunc(en)));`);
  out.push(`    if (k > f) { int32_t t = k; k = f; f = t; }`);
  out.push(`    if (f <= k) return &__tlr_empty_str; if (k == 0 && f == len) return s;`);
  out.push(`    return tlr_new_str_view(s->raw + (s->is_wide ? ((size_t)k << 1) : (size_t)k), (uint32_t)(f - k), s->is_wide);`);
  out.push(`}`);
  out.push(`static inline bool tlr_codeunits_eq_at(const TlrStrDesc *s, uint32_t off, const TlrStrDesc *sub) {`);
  out.push(`    if (!s->is_wide && !sub->is_wide) return memcmp(s->raw + off, sub->raw, sub->len) == 0;`);
  out.push(`    for (uint32_t i = 0; i < sub->len; i++) {`);
  out.push(`        uint16_t a = s->is_wide ? ((const uint16_t *)s->raw)[off + i] : (uint16_t)s->raw[off + i];`);
  out.push(`        uint16_t b = sub->is_wide ? ((const uint16_t *)sub->raw)[i] : (uint16_t)sub->raw[i];`);
  out.push(`        if (a != b) return false;`);
  out.push(`    } return true;`);
  out.push(`}`);
  out.push(`static inline int32_t tlr_str_find(const TlrStrDesc *s, const TlrStrDesc *sub, int has_pos, double pos, int is_last) {`);
  out.push(`    int32_t len = (int32_t)s->len, slen = (int32_t)sub->len;`);
  out.push(`    if (!is_last) {`);
  out.push(`        int32_t p = (!has_pos || isnan(pos) || pos <= 0.0) ? 0 : (pos >= (double)len ? len : (int32_t)trunc(pos));`);
  out.push(`        if (slen == 0) return p; if (slen > len - p) return -1;`);
  out.push(`        if (!s->is_wide && !sub->is_wide) {`);
  out.push(`            const uint8_t *m = NULL; if (slen == 1) { m = (const uint8_t *)memchr(s->raw + p, sub->raw[0], (size_t)(len - p)); } else { uint32_t lim = len - slen; for (uint32_t k = p; k <= lim; ) { const uint8_t *h = (const uint8_t *)memchr(s->raw + k, sub->raw[0], (size_t)(lim - k + 1u)); if (!h) break; if (memcmp(h + 1, sub->raw + 1, (size_t)(slen - 1u)) == 0) { m = h; break; } k = (uint32_t)(h - s->raw) + 1u; } }`);
  out.push(`            return m ? (int32_t)((const uint8_t *)m - s->raw) : -1;`);
  out.push(`        }`);
  out.push(`        for (int32_t i = p; i <= len - slen; i++) if (tlr_codeunits_eq_at(s, (uint32_t)i, sub)) return i;`);
  out.push(`        return -1;`);
  out.push(`    }`);
  out.push(`    int32_t p = (!has_pos || isnan(pos) || pos >= (double)len) ? len : (pos <= 0.0 ? 0 : (int32_t)trunc(pos));`);
  out.push(`    int32_t start = len - slen; if (p < start) start = p; if (start < 0) return -1; if (slen == 0) return start;`);
  out.push(`    for (int32_t i = start; i >= 0; i--) if (tlr_codeunits_eq_at(s, (uint32_t)i, sub)) return i;`);
  out.push(`    return -1;`);
  out.push(`}`);
  out.push(`static inline int tlr_str_match_sub(const TlrStrDesc *s, const TlrStrDesc *sub, int has_pos, double pos, int mode) {`);
  out.push(`    if (mode == 2) return tlr_str_find(s, sub, has_pos, pos, 0) >= 0 ? 1 : 0;`);
  out.push(`    int32_t len = (int32_t)s->len, slen = (int32_t)sub->len;`);
  out.push(`    if (mode == 0) { int32_t p = (!has_pos || isnan(pos) || pos <= 0.0) ? 0 : (pos >= (double)len ? len : (int32_t)trunc(pos)); return (p + slen <= len && tlr_codeunits_eq_at(s, (uint32_t)p, sub)) ? 1 : 0; }`);
  out.push(`    int32_t ep = !has_pos ? len : ((isnan(pos) || pos <= 0.0) ? 0 : (pos >= (double)len ? len : (int32_t)trunc(pos)));`);
  out.push(`    return (slen <= ep && tlr_codeunits_eq_at(s, (uint32_t)(ep - slen), sub)) ? 1 : 0;`);
  out.push(`}`);
  out.push(`static inline TlrStrDesc *tlr_str_concat(TlrStrDesc *a, TlrStrDesc *b) {`);
  out.push(`    if (TLR_UNLIKELY(!a || !b)) return NULL; if (a->len == 0u) return b; if (b->len == 0u) return a;`);
  out.push(`    uint64_t tot = (uint64_t)a->len + (uint64_t)b->len; if (TLR_UNLIKELY(tot > 0x3FFFFFFFULL)) return NULL;`);
  out.push(`    if (TLR_LIKELY(!a->is_wide && !b->is_wide)) {`);
  out.push(`        if (a->raw + a->len == b->raw && b->raw + b->len == &__tlr_u8_arena[__tlr_u8_top]) return tlr_new_str_view(a->raw, (uint32_t)tot, 0u);
        if (a->raw + a->len == &__tlr_u8_arena[__tlr_u8_top] && __tlr_u8_top + b->len <= TLR_ARENA_BYTES) {`);
  out.push(`            memcpy(&__tlr_u8_arena[__tlr_u8_top], b->raw, b->len); __tlr_u8_top += b->len;`);
  out.push(`            return tlr_new_str_view(a->raw, (uint32_t)tot, 0u);`);
  out.push(`        }`);
  out.push(`        if (TLR_UNLIKELY(__tlr_u8_top + tot > TLR_ARENA_BYTES)) return NULL;`);
  out.push(`        uint8_t *dst = &__tlr_u8_arena[__tlr_u8_top]; memcpy(dst, a->raw, a->len); memcpy(dst + a->len, b->raw, b->len); __tlr_u8_top += (size_t)tot;`);
  out.push(`        return tlr_new_str_view(dst, (uint32_t)tot, 0u);`);
  out.push(`    }`);
  out.push(`    size_t al = (__tlr_u8_top + 1u) & ~(size_t)1u, nb = (size_t)tot << 1; if (TLR_UNLIKELY(al + nb > TLR_ARENA_BYTES)) return NULL;`);
  out.push(`    uint16_t *dst = (uint16_t *)&__tlr_u8_arena[al]; __tlr_u8_top = al + nb;`);
  out.push(`    for (uint32_t i = 0; i < a->len; i++) dst[i] = a->is_wide ? ((const uint16_t *)a->raw)[i] : (uint16_t)a->raw[i];`);
  out.push(`    for (uint32_t i = 0; i < b->len; i++) dst[a->len + i] = b->is_wide ? ((const uint16_t *)b->raw)[i] : (uint16_t)b->raw[i];`);
  out.push(`    return tlr_new_str_view((const uint8_t *)dst, (uint32_t)tot, 1u);`);
  out.push(`}`);
  out.push(`static inline TlrStrDesc *tlr_str_from_i32(int32_t v) {`);
  out.push(`    if (v >= 0 && v <= 9) return &__tlr_ascii_chars[48 + v];`);
  out.push(`    uint8_t tmp[16]; uint32_t pos = 16u; uint32_t u = (v < 0) ? (0u - (uint32_t)v) : (uint32_t)v;`);
  out.push(`    while (u > 0u) { tmp[--pos] = (uint8_t)(48u + (u % 10u)); u /= 10u; }`);
  out.push(`    if (v < 0) tmp[--pos] = (uint8_t)'-';`);
  out.push(`    uint32_t len = 16u - pos; if (TLR_UNLIKELY(__tlr_u8_top + len > TLR_ARENA_BYTES)) return NULL;`);
  out.push(`    uint8_t *dst = &__tlr_u8_arena[__tlr_u8_top]; memcpy(dst, tmp + pos, len); __tlr_u8_top += len; return tlr_new_str_view(dst, len, 0u);`);
  out.push(`}`);
  out.push(`static inline TlrStrDesc *tlr_str_from_f64(JSContext *ctx, TlrFrameState *fs, double d) {`);
  out.push(`    if (d >= -2147483648.0 && d <= 2147483647.0) { int32_t iv = (int32_t)d; if ((double)iv == d) return tlr_str_from_i32(iv); }`);
  out.push(`    JSValue sv = JS_ToString(ctx, JS_NewFloat64(ctx, d)); if (TLR_UNLIKELY(JS_IsException(sv))) { JS_FreeValue(ctx, JS_GetException(ctx)); return NULL; }`);
  out.push(`    if (TLR_UNLIKELY(!tlr_frame_keep_val(fs, sv))) { JS_FreeValue(ctx, sv); return NULL; }`);
  out.push(`    return tlr_bind_str(ctx, fs, sv);`);
  out.push(`}`);
  out.push(`static inline bool tlr_alloc_rw_buf(TlrSeqDesc *s, uint32_t ilen) {`);
  out.push(`    uint32_t cap = ilen + 512u; s->cap = cap; s->dirty_min = UINT32_MAX; s->dirty_max = 0u;`);
  out.push(`    if (__tlr_f64_top + cap <= TLR_ARENA_DOUBLES && __tlr_u8_top + cap <= TLR_ARENA_BYTES) {`);
  out.push(`        s->vals = &__tlr_f64_arena[__tlr_f64_top]; __tlr_f64_top += cap; s->state = &__tlr_u8_arena[__tlr_u8_top]; __tlr_u8_top += cap;`);
  out.push(`        if (ilen > 0u) memset(s->state, 0, ilen); s->heap_backed = false; return true;`);
  out.push(`    }`);
  out.push(`    s->vals = (double *)malloc(cap * sizeof(double)); s->state = (uint8_t *)calloc(cap, 1);`);
  out.push(`    if (!s->vals || !s->state) { free(s->vals); free(s->state); s->vals = NULL; s->state = NULL; return false; }`);
  out.push(`    s->heap_backed = true; return true;`);
  out.push(`}`);
  out.push(`static TLR_NOINLINE bool tlr_grow_rw_buf(TlrSeqDesc *s, uint32_t min_idx) {`);
  out.push(`    if (TLR_UNLIKELY(min_idx >= (16u << 20))) return false; uint32_t ncap = s->cap ? s->cap * 2u : 1024u; while (ncap <= min_idx) ncap *= 2u; uint32_t extra = ncap - s->cap;`);
  out.push(`    if (!s->heap_backed && s->vals + s->cap == &__tlr_f64_arena[__tlr_f64_top] && s->state + s->cap == &__tlr_u8_arena[__tlr_u8_top] && __tlr_f64_top + extra <= TLR_ARENA_DOUBLES && __tlr_u8_top + extra <= TLR_ARENA_BYTES) { __tlr_f64_top += extra; __tlr_u8_top += extra; s->cap = ncap; return true; }`);
  out.push(`    if (s->heap_backed) { double *nv = (double *)realloc(s->vals, (size_t)ncap * sizeof(double)); if (!nv) return false; s->vals = nv; uint8_t *ns = (uint8_t *)realloc(s->state, (size_t)ncap); if (!ns) return false; memset(ns + s->cap, 0, extra); s->state = ns; s->cap = ncap; return true; }`);
  out.push(`    double *nv = (double *)malloc((size_t)ncap * sizeof(double)); uint8_t *ns = (uint8_t *)calloc(ncap, 1); if (!nv || !ns) { free(nv); free(ns); return false; }`);
  out.push(`    if (s->cur_len > 0u) { memcpy(nv, s->vals, (size_t)s->cur_len * sizeof(double)); memcpy(ns, s->state, (size_t)s->cur_len); } s->vals = nv; s->state = ns; s->cap = ncap; s->heap_backed = true; return true;`);
  out.push(`}`);
  out.push(`static inline bool tlr_arr_proto_push_intact(TlrRtSlot *sl) {`);
  out.push(`    if (TLR_UNLIKELY(!sl->arr_proto_ptr || !sl->arr_push_ptr || sl->arr_push_atom == JS_ATOM_NULL)) return false;`);
  out.push(`    const uint8_t *p = (const uint8_t *)sl->arr_proto_ptr, *sh = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape); if (TLR_UNLIKELY(sh != sl->arr_proto_shape)) return false;`);
  out.push(`    uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count), mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask); const uint8_t *sp_base = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2); TlrPropIC *ic = &sl->arr_push_ic;`);
  out.push(`    if (TLR_LIKELY(ic->shape == sh && ic->slot < pcnt)) { const uint8_t *sp = sp_base + ((size_t)ic->slot << 3); if (TLR_LIKELY(*(const JSAtom *)(sp + 4) == sl->arr_push_atom && ((*(const uint32_t *)sp >> 26) & 0x30u) == 0u)) { JSValue pv = (*(const JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop))[ic->slot]; return JS_VALUE_GET_TAG(pv) == JS_TAG_OBJECT && JS_VALUE_GET_PTR(pv) == sl->arr_push_ptr; } }`);
  out.push(`    for (uint32_t k = 0; k < pcnt; k++) { const uint8_t *sp = sp_base + ((size_t)k << 3); if (*(const JSAtom *)(sp + 4) == sl->arr_push_atom) { if (((*(const uint32_t *)sp >> 26) & 0x30u) == 0u) { ic->shape = sh; ic->slot = k; JSValue pv = (*(const JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop))[k]; return JS_VALUE_GET_TAG(pv) == JS_TAG_OBJECT && JS_VALUE_GET_PTR(pv) == sl->arr_push_ptr; } return false; } } return false;`);
  out.push(`}`);
  out.push(`static inline bool tlr_attach_ta_snapshot(TlrSeqDesc *s, uint16_t cid, uint32_t cnt) {`);
  out.push(`    uint32_t esz = (cid == TLR_CLS_FLOAT64_ARRAY) ? 8u : (cid == TLR_CLS_FLOAT32_ARRAY || cid == TLR_CLS_INT32_ARRAY || cid == TLR_CLS_UINT32_ARRAY) ? 4u : (cid == TLR_CLS_INT16_ARRAY || cid == TLR_CLS_UINT16_ARRAY) ? 2u : 1u;`);
  out.push(`    size_t nbytes = (size_t)cnt * (size_t)esz; if (nbytes == 0u || !s->raw_ptr) return true; if (TLR_UNLIKELY(nbytes > (4u << 20))) return false;`);
  out.push(`    s->ta_snap_bytes = (uint32_t)nbytes;`);
  out.push(`    if (__tlr_u8_top + nbytes <= TLR_ARENA_BYTES) { s->ta_snap = &__tlr_u8_arena[__tlr_u8_top]; __tlr_u8_top += nbytes; s->ta_snap_heap = false; }`);
  out.push(`    else { s->ta_snap = (uint8_t *)malloc(nbytes); if (!s->ta_snap) return false; s->ta_snap_heap = true; }`);
  out.push(`    memcpy(s->ta_snap, s->raw_ptr, nbytes); return true;`);
  out.push(`}`);
  out.push(`static inline bool tlr_init_jsval_rw_seq(TlrSeqDesc *s, uint32_t cnt) {`);
  out.push(`    if (cnt <= 256u) { s->saved_bits[0] = s->saved_bits[1] = s->saved_bits[2] = s->saved_bits[3] = 0ULL; s->state = NULL; }`);
  out.push(`    else { if (TLR_UNLIKELY(__tlr_u8_top + cnt > TLR_ARENA_BYTES)) return false; s->state = &__tlr_u8_arena[__tlr_u8_top]; __tlr_u8_top += cnt; memset(s->state, 0, cnt); }`);
  out.push(`    s->direct_cap = TLR_DIRECT_CAP_UNPROBED; s->jstage = NULL; s->jstage_cap = 0u; s->kind = TLR_SEQ_FASTARRAY_JSVAL; return true;`);
  out.push(`}`);
  out.push(`static TlrSeqDesc *tlr_bind_seq(JSContext *ctx, TlrFrameState *fs, JSValueConst v, int is_ro, int req_std_iter, int needs_ta_snap, int is_boxed_elem) {`);
  out.push(`    int vtag = JS_VALUE_GET_TAG(v); if (vtag != JS_TAG_OBJECT) { if (is_ro && !req_std_iter && !is_boxed_elem && (vtag == JS_TAG_STRING || vtag == TLR_TAG_STRING_ROPE)) { TlrStrDesc *sd = tlr_bind_str(ctx, fs, v); if (TLR_UNLIKELY(!sd || __tlr_roseq_top >= TLR_ROSEQ_ARENA_CAP)) return NULL; TlrSeqDesc *rs = &__tlr_roseq_arena[__tlr_roseq_top++]; rs->kind = TLR_SEQ_STRING; rs->raw_ptr = (void *)sd; rs->js_vals = NULL; rs->obj = sd->obj; rs->obj_identity = JS_IsUndefined(sd->obj) ? (void *)sd : JS_VALUE_GET_PTR(sd->obj); rs->init_len = rs->cur_len = rs->cap = sd->len; rs->ta_snap = NULL; rs->jstage = NULL; rs->jstage_cap = 0u; rs->heap_backed = false; return rs; } return NULL; }`);
  out.push(`    void *ident = JS_VALUE_GET_PTR(v); const uint8_t *p = (const uint8_t *)ident;`);
  out.push(`    if (req_std_iter) {`);
  out.push(`        if (TLR_UNLIKELY(__tlr_ts->cur_rt->ctx != ctx && !tlr_ensure_ctx(ctx))) return NULL;`);
  out.push(`        if (TLR_UNLIKELY(!JS_TalariaDefaultArrayIterOk(ctx))) return NULL;`);
  out.push(`        uint16_t cid0 = *(const uint16_t *)(p + QJS_ABI_OFF_JSObject_class_id);`);
  out.push(`        const uint8_t *sh0 = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape);`);
  out.push(`        const void *proto0 = *(const void *const *)(sh0 + QJS_ABI_OFF_JSShape_proto);`);
  out.push(`        int pcnt0 = *(const int *)(sh0 + QJS_ABI_OFF_JSShape_prop_count);`);
  out.push(`        if (cid0 == TLR_CLS_ARRAY) { if (TLR_UNLIKELY(!(p[QJS_ABI_OFF_JSObject_flags] & 0x10u) || pcnt0 != 1 || proto0 != __tlr_arr_proto_ptr || !tlr_arr_proto_push_intact(__tlr_ts->cur_rt) || !JS_TalariaDefaultArrayIterOk(ctx))) return NULL; }`);
  out.push(`        else if (cid0 >= TLR_CLS_UINT8C_ARRAY && cid0 <= TLR_CLS_FLOAT64_ARRAY) { if (TLR_UNLIKELY(!proto0 || pcnt0 != 0)) return NULL; const uint8_t *p_sh = *(const uint8_t *const *)((const uint8_t *)proto0 + QJS_ABI_OFF_JSObject_shape); const void *ta_bp = *(const void *const *)(p_sh + QJS_ABI_OFF_JSShape_proto); if (TLR_UNLIKELY(!ta_bp || *(const void *const *)((const uint8_t *)ta_bp + QJS_ABI_OFF_JSObject_shape) != __tlr_ta_proto_shape)) return NULL; }`);
  out.push(`        else return NULL;`);
  out.push(`    }`);
  out.push(`    for (int i = 0; i < fs->seq_count; i++) {`);
  out.push(`        if (fs->seqs[i].obj_identity == ident) {`);
  out.push(`            TlrSeqDesc *es = &fs->seqs[i];`);
  out.push(`            if (!is_ro && es->kind == TLR_SEQ_FASTARRAY_RO) {`);
  out.push(`                if (is_boxed_elem) { if (TLR_UNLIKELY((p[QJS_ABI_OFF_JSObject_flags] & 0x12u) != 0x12u || !tlr_init_jsval_rw_seq(es, es->init_len))) return NULL; fs->has_rw_jsarray = true; }`);
  out.push(`                else if (es->init_len > 256u) { es->direct_cap = TLR_DIRECT_CAP_UNPROBED; es->init_prop0_len = (int32_t)es->init_len; if (!tlr_alloc_rw_buf(es, es->init_len)) return NULL; fs->has_rw_jsarray = true; es->kind = TLR_SEQ_FASTARRAY_RW; }`);
  out.push(`                else { es->saved_bits[0] = es->saved_bits[1] = es->saved_bits[2] = es->saved_bits[3] = 0ULL; es->direct_cap = TLR_DIRECT_CAP_UNPROBED; es->init_prop0_len = (int32_t)es->init_len; fs->has_rw_jsarray = true; es->kind = TLR_SEQ_FASTARRAY_DIRECT; }`);
  out.push(`            }`);
  out.push(`            if (!is_ro && needs_ta_snap && es->kind < TLR_SEQ_FASTARRAY_RO && !es->ta_snap && !tlr_attach_ta_snapshot(es, (uint16_t)es->kind, es->init_len)) return NULL;`);
  out.push(`            return es;`);
  out.push(`        }`);
  out.push(`    }`);
  out.push(`    uint16_t cid = *(const uint16_t *)(p + QJS_ABI_OFF_JSObject_class_id);`);
  out.push(`    if ((cid >= TLR_CLS_UINT8C_ARRAY && cid <= TLR_CLS_UINT32_ARRAY) || cid == TLR_CLS_FLOAT32_ARRAY || cid == TLR_CLS_FLOAT64_ARRAY) {`);
  out.push(`        const uint8_t *ta = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_u_typed_array); if (ta) { const uint8_t *abo = *(const uint8_t *const *)(ta + QJS_ABI_OFF_JSTypedArray_buffer); if (abo) { const uint8_t *ab = *(const uint8_t *const *)(abo + QJS_ABI_OFF_JSObject_u_array_buffer); if (TLR_UNLIKELY(ab && (ab[QJS_ABI_OFF_JSArrayBuffer_immutable - 1] || (!is_ro && ab[QJS_ABI_OFF_JSArrayBuffer_immutable])))) return NULL; } }`);
  out.push(`        uint32_t cnt = *(const uint32_t *)(p + QJS_ABI_OFF_JSObject_u_array_count); void *raw = *(void *const *)(p + QJS_ABI_OFF_JSObject_u_array_u);`);
  out.push(`        if (is_ro && __tlr_roseq_top < TLR_ROSEQ_ARENA_CAP) {`);
  out.push(`            TlrSeqDesc *rs = &__tlr_roseq_arena[__tlr_roseq_top++]; rs->kind = cid; rs->raw_ptr = raw; rs->js_vals = NULL; rs->obj = v; rs->obj_identity = ident; rs->init_len = rs->cur_len = rs->cap = cnt; rs->ta_snap = NULL; rs->jstage = NULL; rs->jstage_cap = 0u; rs->heap_backed = false; return rs;`);
  out.push(`        }`);
  out.push(`        if (TLR_UNLIKELY(fs->seq_count >= 32)) return NULL;`);
  out.push(`        TlrSeqDesc *s = &fs->seqs[fs->seq_count++]; s->kind = cid; s->raw_ptr = raw; s->js_vals = NULL; s->obj = v; s->obj_identity = ident;`);
  out.push(`        s->init_len = s->cur_len = s->cap = cnt; s->dirty_min = UINT32_MAX; s->dirty_max = 0u; s->vals = NULL; s->state = NULL; s->ta_snap = NULL; s->ta_snap_bytes = 0u; s->jstage = NULL; s->jstage_cap = 0u; s->heap_backed = false; s->ta_snap_heap = false;`);
  out.push(`        if (!is_ro && needs_ta_snap && !tlr_attach_ta_snapshot(s, cid, cnt)) { fs->seq_count--; return NULL; }`);
  out.push(`        return s;`);
  out.push(`    }`);
  out.push(`    if (cid == TLR_CLS_ARRAY && (p[QJS_ABI_OFF_JSObject_flags] & 0x10u)) {`);
  out.push(`        uint32_t cnt = *(const uint32_t *)(p + QJS_ABI_OFF_JSObject_u_array_count); if (TLR_UNLIKELY(cnt > 262144u)) return NULL;`);
  out.push(`        JSValue *jvals = *(JSValue *const *)(p + QJS_ABI_OFF_JSObject_u_array_u_values);`);
  out.push(`        if (is_ro && __tlr_roseq_top < TLR_ROSEQ_ARENA_CAP) {`);
  out.push(`            TlrSeqDesc *rs = &__tlr_roseq_arena[__tlr_roseq_top++]; rs->kind = TLR_SEQ_FASTARRAY_RO; rs->raw_ptr = NULL; rs->js_vals = jvals; rs->obj = v; rs->obj_identity = ident; rs->init_len = rs->cur_len = rs->cap = cnt; rs->ta_snap = NULL; rs->jstage = NULL; rs->jstage_cap = 0u; rs->heap_backed = false; return rs;`);
  out.push(`        }`);
  out.push(`        if (TLR_UNLIKELY(fs->seq_count >= 32)) return NULL;`);
  out.push(`        TlrSeqDesc *s = &fs->seqs[fs->seq_count++]; s->raw_ptr = NULL; s->js_vals = jvals; s->obj = v; s->obj_identity = ident; s->init_len = s->cur_len = s->cap = cnt; s->dirty_min = UINT32_MAX; s->dirty_max = 0u; s->vals = NULL; s->state = NULL; s->ta_snap = NULL; s->ta_snap_bytes = 0u; s->jstage = NULL; s->jstage_cap = 0u; s->heap_backed = false; s->ta_snap_heap = false;`);
  out.push(`        if (is_ro) { s->kind = TLR_SEQ_FASTARRAY_RO; return s; }`);
  out.push(`        if (is_boxed_elem) { if (TLR_UNLIKELY((p[QJS_ABI_OFF_JSObject_flags] & 0x12u) != 0x12u || !tlr_init_jsval_rw_seq(s, cnt))) { fs->seq_count--; return NULL; } fs->has_rw_jsarray = true; return s; }`);
  out.push(`        if (cnt > 256u) { s->direct_cap = TLR_DIRECT_CAP_UNPROBED; s->init_prop0_len = (int32_t)cnt; if (!tlr_alloc_rw_buf(s, cnt)) { fs->seq_count--; return NULL; } fs->has_rw_jsarray = true; s->kind = TLR_SEQ_FASTARRAY_RW; return s; }`);
  out.push(`        s->saved_bits[0] = s->saved_bits[1] = s->saved_bits[2] = s->saved_bits[3] = 0ULL; s->direct_cap = TLR_DIRECT_CAP_UNPROBED; s->init_prop0_len = (int32_t)cnt; fs->has_rw_jsarray = true; s->kind = TLR_SEQ_FASTARRAY_DIRECT; return s;`);
  out.push(`    }`);
  out.push(`    if (TLR_UNLIKELY(is_boxed_elem || fs->seq_count >= 32 || !JS_IsArray(v))) return NULL;`);
  out.push(`    JSValue lv = JS_GetProperty(ctx, v, __tlr_atom_length); if (TLR_UNLIKELY(JS_IsException(lv))) { JS_FreeValue(ctx, JS_GetException(ctx)); return NULL; }`);
  out.push(`    int32_t ilen = 0; bool lok = tlr_try_unbox_i32(lv, &ilen); JS_FreeValue(ctx, lv); if (TLR_UNLIKELY(!lok || ilen < 0 || ilen > 262144)) return NULL;`);
  out.push(`    TlrSeqDesc *s = &fs->seqs[fs->seq_count++]; s->raw_ptr = NULL; s->js_vals = NULL; s->obj = v; s->obj_identity = ident; s->init_len = s->cur_len = (uint32_t)ilen; s->ta_snap = NULL; s->ta_snap_bytes = 0u; s->jstage = NULL; s->jstage_cap = 0u; s->ta_snap_heap = false;`);
  out.push(`    if (!tlr_alloc_rw_buf(s, (uint32_t)ilen)) { fs->seq_count--; return NULL; }`);
  out.push(`    fs->has_rw_jsarray = true; s->kind = TLR_SEQ_SLOWARRAY_RW; return s;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_seq_peek_jsval(const TlrSeqDesc *s, uint32_t u, JSValue *out) {`);
  out.push(`    if (s->kind == TLR_SEQ_FASTARRAY_RO || s->kind == TLR_SEQ_FASTARRAY_DIRECT || s->kind == TLR_SEQ_LOCAL_ARR) { *out = s->js_vals[u]; return true; }`);
  out.push(`    if (s->kind == TLR_SEQ_FASTARRAY_JSVAL) { *out = (u < s->init_len) ? s->js_vals[u] : s->jstage[u - s->init_len]; return true; }`);
  out.push(`    return false;`);
  out.push(`}`);
  out.push(`static TLR_NOINLINE bool tlr_grow_jstage(TlrSeqDesc *s, uint32_t min_ex) {`);
  out.push(`    if (TLR_UNLIKELY(min_ex >= (16u << 20))) return false; uint32_t ncap = s->jstage_cap ? s->jstage_cap * 2u : 64u; while (ncap <= min_ex) ncap *= 2u;`);
  out.push(`    JSValue *nj = (JSValue *)realloc(s->jstage, (size_t)ncap * sizeof(JSValue)); if (!nj) return false;`);
  out.push(`    for (uint32_t i = s->jstage_cap; i < ncap; i++) nj[i] = JS_UNDEFINED; s->jstage = nj; s->jstage_cap = ncap; return true;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_seq_get_obj(const TlrSeqDesc *s, int32_t idx, JSValue *out) {`);
  out.push(`    JSValue jv; if (TLR_UNLIKELY(!s || (uint32_t)idx >= s->cur_len || !tlr_seq_peek_jsval(s, (uint32_t)idx, &jv))) return false;`);
  out.push(`    int tag = JS_VALUE_GET_TAG(jv); if (TLR_UNLIKELY(tag != JS_TAG_OBJECT && tag != JS_TAG_NULL)) return false; *out = jv; return true;`);
  out.push(`}`);
  out.push(`static inline bool tlr_seq_get_str(JSContext *ctx, TlrFrameState *fs, const TlrSeqDesc *s, int32_t idx, TlrStrDesc **out) {`);
  out.push(`    if (TLR_UNLIKELY(!s || (uint32_t)idx >= s->cur_len)) return false; if (s->kind == TLR_SEQ_STRING) { TlrStrDesc *ch = tlr_str_elem_at((const TlrStrDesc *)s->raw_ptr, idx); if (TLR_UNLIKELY(!ch)) return false; *out = ch; return true; }`);
  out.push(`    JSValue jv; if (TLR_UNLIKELY(!tlr_seq_peek_jsval(s, (uint32_t)idx, &jv))) return false; if (JS_VALUE_GET_TAG(jv) == JS_TAG_NULL) { *out = NULL; return true; }`);
  out.push(`    TlrStrDesc *sd = tlr_bind_str(ctx, fs, jv); if (TLR_UNLIKELY(!sd)) return false; *out = sd; return true;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_seq_get_any(JSContext *ctx, const TlrSeqDesc *s, int32_t idx, JSValue *out) {`);
  out.push(`    if (TLR_UNLIKELY(!s || (uint32_t)idx >= s->cur_len)) return false; uint32_t u = (uint32_t)idx;`);
  out.push(`    if (TLR_LIKELY(tlr_seq_peek_jsval(s, u, out))) return true;`);
  out.push(`    if (s->kind == TLR_CLS_FLOAT64_ARRAY) { *out = JS_NewFloat64(ctx, ((const double *)s->raw_ptr)[u]); return true; }`);
  out.push(`    if (s->kind == TLR_CLS_INT32_ARRAY)   { *out = JS_NewInt32(ctx, ((const int32_t *)s->raw_ptr)[u]); return true; }`);
  out.push(`    return false;`);
  out.push(`}`);
  out.push(`static bool tlr_seq_set_any_owned(JSContext *ctx, TlrSeqDesc *s, int32_t idx, JSValue owned_newv) {`);
  out.push(`    if (TLR_UNLIKELY(JS_IsException(owned_newv))) { JS_FreeValue(ctx, JS_GetException(ctx)); return false; }`);
  out.push(`    if (TLR_UNLIKELY(!s || idx < 0)) { JS_FreeValue(ctx, owned_newv); return false; } uint32_t u = (uint32_t)idx;`);
  out.push(`    if (s->kind == TLR_SEQ_LOCAL_ARR) {`);
  out.push(`        if (TLR_UNLIKELY(u > s->cur_len || u >= 0x7FFFFFFFu)) { JS_FreeValue(ctx, owned_newv); return false; }`);
  out.push(`        uint8_t *pm = (uint8_t *)s->obj_identity;`);
  out.push(`        if (u < s->cur_len && TLR_LIKELY((pm[QJS_ABI_OFF_JSObject_flags] & 0x10u) != 0u)) { JSValue oldv = s->js_vals[u]; s->js_vals[u] = owned_newv; JS_FreeValue(ctx, oldv); return true; }`);
  out.push(`        if (u == s->cur_len && TLR_LIKELY((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u)) { uint32_t cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1); if (TLR_LIKELY(u < cap)) { JSValue *props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop); if (TLR_LIKELY(JS_VALUE_GET_TAG(props0[0]) == JS_TAG_INT)) { s->js_vals[u] = owned_newv; s->cur_len = u + 1u; *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = s->cur_len; if ((int32_t)s->cur_len > JS_VALUE_GET_INT(props0[0])) props0[0] = JS_NewInt32(ctx, (int32_t)s->cur_len); return true; } } }`);
  out.push(`        if (TLR_UNLIKELY(JS_DefinePropertyValueUint32(ctx, s->obj, u, owned_newv, JS_PROP_C_W_E) < 0)) { JS_FreeValue(ctx, JS_GetException(ctx)); return false; }`);
  out.push(`        if (TLR_UNLIKELY(!(pm[QJS_ABI_OFF_JSObject_flags] & 0x10u))) return false; s->js_vals = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values); s->cur_len = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count); s->cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1); return true;`);
  out.push(`    }`);
  out.push(`    if (TLR_LIKELY(s->kind == TLR_SEQ_FASTARRAY_JSVAL)) {`);
  out.push(`        if (u < s->init_len) { bool first = false; if (s->init_len <= 256u) { uint64_t m = 1ULL << (u & 63u); if (!(s->saved_bits[u >> 6] & m)) { s->saved_bits[u >> 6] |= m; first = true; } } else if (!s->state[u]) { s->state[u] = 1u; first = true; } if (first) { if (TLR_UNLIKELY(__tlr_undo_top >= TLR_UNDO_CAP)) { JS_FreeValue(ctx, owned_newv); return false; } __tlr_undo_arena[__tlr_undo_top++] = (TlrUndoEntry){ &s->js_vals[u], s->js_vals[u], s->obj_identity, u, 1u }; s->js_vals[u] = owned_newv; } else { JS_FreeValue(ctx, s->js_vals[u]); s->js_vals[u] = owned_newv; } return true; }`);
  out.push(`        if (TLR_LIKELY(u <= s->cur_len && u < (16u << 20))) { uint32_t ex = u - s->init_len; if (TLR_UNLIKELY(ex >= s->jstage_cap && !tlr_grow_jstage(s, ex))) { JS_FreeValue(ctx, owned_newv); return false; } if (u < s->cur_len) JS_FreeValue(ctx, s->jstage[ex]); else s->cur_len = u + 1u; s->jstage[ex] = owned_newv; return true; }`);
  out.push(`        JS_FreeValue(ctx, owned_newv); return false;`);
  out.push(`    }`);
  out.push(`    if (s->kind == TLR_CLS_FLOAT64_ARRAY && u < s->cur_len) { double dv; bool ok = tlr_try_unbox_f64(owned_newv, &dv); JS_FreeValue(ctx, owned_newv); if (TLR_UNLIKELY(!ok)) return false; ((double *)s->raw_ptr)[u] = dv; return true; }`);
  out.push(`    if (s->kind == TLR_CLS_INT32_ARRAY && u < s->cur_len)   { int32_t iv; bool ok = tlr_try_unbox_i32(owned_newv, &iv); JS_FreeValue(ctx, owned_newv); if (TLR_UNLIKELY(!ok)) return false; ((int32_t *)s->raw_ptr)[u] = iv; return true; }`);
  out.push(`    JS_FreeValue(ctx, owned_newv); return false;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_seq_set_any(JSContext *ctx, TlrSeqDesc *s, int32_t idx, JSValue newv) { return tlr_seq_set_any_owned(ctx, s, idx, JS_DupValue(ctx, newv)); }`);
  out.push(`static inline TlrSeqDesc *tlr_seq_get_subseq(JSContext *ctx, TlrFrameState *fs, const TlrSeqDesc *s, int32_t idx, int is_ro, int req_iter, int needs_snap, int is_boxed_elem) {`);
  out.push(`    JSValue jv; if (TLR_UNLIKELY(!s || (uint32_t)idx >= s->cur_len || !tlr_seq_peek_jsval(s, (uint32_t)idx, &jv))) return NULL;`);
  out.push(`    return tlr_bind_seq(ctx, fs, jv, is_ro, req_iter, needs_snap, is_boxed_elem);`);
  out.push(`}`);
  out.push(`static TLR_NOINLINE bool tlr_seq_get_f64_slow(JSContext *ctx, TlrSeqDesc *s, uint32_t kind, const void *raw_ptr, const JSValue *js_vals, uint32_t u, double *out) {`);
  out.push(`    switch (kind) {`);
  out.push(`        case TLR_CLS_FLOAT32_ARRAY: *out = (double)((const float *)raw_ptr)[u]; return true;`);
  out.push(`        case TLR_CLS_UINT8C_ARRAY:  *out = (double)((const uint8_t *)raw_ptr)[u]; return true;`);
  out.push(`        case TLR_CLS_INT8_ARRAY:    *out = (double)((const int8_t *)raw_ptr)[u]; return true;`);
  out.push(`        case TLR_CLS_INT16_ARRAY:   *out = (double)((const int16_t *)raw_ptr)[u]; return true;`);
  out.push(`        case TLR_CLS_UINT16_ARRAY:  *out = (double)((const uint16_t *)raw_ptr)[u]; return true;`);
  out.push(`        case TLR_SEQ_FASTARRAY_RW: { if (TLR_UNLIKELY(u >= s->init_len)) return false; double dv = 0.0; if (TLR_UNLIKELY(!tlr_try_unbox_f64(js_vals[u], &dv))) return false; s->vals[u] = dv; s->state[u] = 1; *out = dv; return true; }`);
  out.push(`        case TLR_SEQ_SLOWARRAY_RW: { if (s->state[u] != 0) { *out = s->vals[u]; return true; } if (TLR_UNLIKELY(u >= s->init_len)) return false; JSValue ev = JS_GetPropertyUint32(ctx, s->obj, u); if (TLR_UNLIKELY(JS_IsException(ev))) { JS_FreeValue(ctx, JS_GetException(ctx)); return false; } double dv = 0.0; bool ok = tlr_try_unbox_f64(ev, &dv); JS_FreeValue(ctx, ev); if (TLR_UNLIKELY(!ok)) return false; s->vals[u] = dv; s->state[u] = 1; *out = dv; return true; }`);
  out.push(`        default: return false;`);
  out.push(`    }`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_seq_get_f64_cached(JSContext *ctx, TlrSeqDesc *s, uint32_t kind, const void *raw_ptr, const JSValue *js_vals, uint32_t cur_len, int32_t idx, double *out) {`);
  out.push(`    uint32_t u = (uint32_t)idx; if (TLR_UNLIKELY(u >= cur_len)) return false;`);
  out.push(`    if (kind == TLR_CLS_FLOAT64_ARRAY) { *out = ((const double *)raw_ptr)[u]; return true; }`);
  out.push(`    if (kind == TLR_CLS_INT32_ARRAY)   { *out = (double)((const int32_t *)raw_ptr)[u]; return true; }`);
  out.push(`    if (kind == TLR_CLS_UINT8_ARRAY)   { *out = (double)((const uint8_t *)raw_ptr)[u]; return true; }`);
  out.push(`    if (kind == TLR_CLS_UINT32_ARRAY)  { *out = (double)((const uint32_t *)raw_ptr)[u]; return true; }`);
  out.push(`    if (kind == TLR_SEQ_FASTARRAY_RO || kind == TLR_SEQ_FASTARRAY_DIRECT || kind == TLR_SEQ_LOCAL_ARR) return tlr_try_unbox_f64(s->js_vals[u], out);`);
  out.push(`    if (kind == TLR_SEQ_FASTARRAY_JSVAL) return tlr_try_unbox_f64((u < s->init_len) ? s->js_vals[u] : s->jstage[u - s->init_len], out);`);
  out.push(`    if (kind == TLR_SEQ_FASTARRAY_RW && TLR_LIKELY(s->state[u] != 0)) { *out = s->vals[u]; return true; }`);
  out.push(`    return tlr_seq_get_f64_slow(ctx, s, kind, raw_ptr, js_vals, u, out);`);
  out.push(`}`);
  out.push(`static TLR_NOINLINE bool tlr_seq_get_i32_bit_slow(JSContext *ctx, TlrSeqDesc *s, uint32_t kind, const void *raw_ptr, const JSValue *js_vals, uint32_t cur_len, int32_t idx, int32_t *out) {`);
  out.push(`    uint32_t u = (uint32_t)idx;`);
  out.push(`    if (kind == TLR_CLS_UINT8C_ARRAY) { *out = (int32_t)((const uint8_t *)raw_ptr)[u]; return true; }`);
  out.push(`    if (kind == TLR_CLS_INT8_ARRAY)   { *out = (int32_t)((const int8_t *)raw_ptr)[u]; return true; }`);
  out.push(`    if (kind == TLR_CLS_INT16_ARRAY)  { *out = (int32_t)((const int16_t *)raw_ptr)[u]; return true; }`);
  out.push(`    if (kind == TLR_CLS_UINT16_ARRAY) { *out = (int32_t)((const uint16_t *)raw_ptr)[u]; return true; }`);
  out.push(`    double dv = 0.0; if (!tlr_seq_get_f64_cached(ctx, s, kind, raw_ptr, js_vals, cur_len, idx, &dv)) return false; *out = tlr_f64_to_i32(dv); return true;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_seq_get_i32_bit_cached(JSContext *ctx, TlrSeqDesc *s, uint32_t kind, const void *raw_ptr, const JSValue *js_vals, uint32_t cur_len, int32_t idx, int32_t *out) {`);
  out.push(`    uint32_t u = (uint32_t)idx; if (TLR_UNLIKELY(u >= cur_len)) return false;`);
  out.push(`    if (kind == TLR_CLS_INT32_ARRAY)  { *out = ((const int32_t *)raw_ptr)[u]; return true; }`);
  out.push(`    if (kind == TLR_CLS_UINT32_ARRAY) { *out = (int32_t)((const uint32_t *)raw_ptr)[u]; return true; }`);
  out.push(`    if (kind == TLR_CLS_UINT8_ARRAY)  { *out = (int32_t)((const uint8_t *)raw_ptr)[u]; return true; }`);
  out.push(`    if (kind == TLR_SEQ_FASTARRAY_RO || kind == TLR_SEQ_FASTARRAY_DIRECT || kind == TLR_SEQ_LOCAL_ARR) {`);
  out.push(`        js_vals = s->js_vals;`);
  out.push(`        JSValue jv = js_vals[u]; int tag = JS_VALUE_GET_TAG(jv); if (TLR_LIKELY(tag == JS_TAG_INT)) { *out = JS_VALUE_GET_INT(jv); return true; }`);
  out.push(`        if (JS_TAG_IS_FLOAT64(tag)) { *out = tlr_f64_to_i32(JS_VALUE_GET_FLOAT64(jv)); return true; } return false;`);
  out.push(`    }`);
  out.push(`    return tlr_seq_get_i32_bit_slow(ctx, s, kind, raw_ptr, js_vals, cur_len, idx, out);`);
  out.push(`}`);
  out.push(`static bool tlr_promote_direct_to_rw(JSContext *ctx, TlrFrameState *fs, TlrSeqDesc *s) {`);
  out.push(`    uint32_t grown_len = s->cur_len; if (!tlr_alloc_rw_buf(s, grown_len)) return false;`);
  out.push(`    if (grown_len > s->init_len) {`);
  out.push(`        for (uint32_t ux = s->init_len; ux < grown_len; ux++) { double dv = 0.0; (void)tlr_try_unbox_f64(s->js_vals[ux], &dv); s->vals[ux] = dv; s->state[ux] = 2; if (ux < s->dirty_min) s->dirty_min = ux; if (ux > s->dirty_max) s->dirty_max = ux; }`);
  out.push(`        uint8_t *p = (uint8_t *)s->obj_identity; *(uint32_t *)(p + QJS_ABI_OFF_JSObject_u_array_count) = s->init_len; (*(JSValue **)(p + QJS_ABI_OFF_JSObject_prop))[0] = JS_NewInt32(ctx, s->init_prop0_len);`);
  out.push(`    }`);
  out.push(`    for (size_t k = fs->saved_undo_top; k < __tlr_undo_top; k++) if (__tlr_undo_arena[k].seq_ident == s->obj_identity) { uint32_t ux = __tlr_undo_arena[k].idx; double dv = 0.0; (void)tlr_try_unbox_f64(*__tlr_undo_arena[k].slot, &dv); s->vals[ux] = dv; s->state[ux] = 2; if (ux < s->dirty_min) s->dirty_min = ux; if (ux > s->dirty_max) s->dirty_max = ux; }`);
  out.push(`    for (size_t k = __tlr_undo_top; k > fs->saved_undo_top; k--) if (__tlr_undo_arena[k - 1].seq_ident == s->obj_identity) *__tlr_undo_arena[k - 1].slot = __tlr_undo_arena[k - 1].old_val;`);
  out.push(`    s->kind = TLR_SEQ_FASTARRAY_RW; return true;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_direct_write_jsval(TlrSeqDesc *s, JSValue *js_vals, uint32_t u, JSValue newv) {`);
  out.push(`    JSValue oldv = js_vals[u]; if (TLR_UNLIKELY(JS_VALUE_HAS_REF_COUNT(oldv))) return false;`);
  out.push(`    if (TLR_LIKELY(u < 256u)) { uint64_t mask = 1ULL << (u & 63u); if (!(s->saved_bits[u >> 6] & mask)) { if (TLR_UNLIKELY(__tlr_undo_top >= TLR_UNDO_CAP)) return false; s->saved_bits[u >> 6] |= mask; __tlr_undo_arena[__tlr_undo_top++] = (TlrUndoEntry){ &js_vals[u], oldv, s->obj_identity, u, 0u }; } }`);
  out.push(`    else { if (TLR_UNLIKELY(__tlr_undo_top >= TLR_UNDO_CAP)) return false; __tlr_undo_arena[__tlr_undo_top++] = (TlrUndoEntry){ &js_vals[u], oldv, s->obj_identity, u, 0u }; }`);
  out.push(`    js_vals[u] = newv; return true;`);
  out.push(`}`);
  out.push(`static TLR_NOINLINE bool tlr_seq_set_f64_slow(JSContext *ctx, TlrFrameState *fs, TlrSeqDesc *s, int32_t idx, double val) {`);
  out.push(`    uint32_t u = (uint32_t)idx;`);
  out.push(`    if (s->kind == TLR_SEQ_LOCAL_ARR || s->kind == TLR_SEQ_FASTARRAY_JSVAL) return tlr_seq_set_any_owned(ctx, s, idx, tlr_box_num(ctx, val));`);
  out.push(`    if (s->kind == TLR_SEQ_FASTARRAY_DIRECT) {`);
  out.push(`        if (TLR_LIKELY(u < s->init_len && !JS_VALUE_HAS_REF_COUNT(s->js_vals[u]))) return tlr_direct_write_jsval(s, s->js_vals, u, tlr_box_num(ctx, val));`);
  out.push(`        if (TLR_LIKELY(u >= s->init_len && u < s->cur_len)) { s->js_vals[u] = tlr_box_num(ctx, val); return true; }`);
  out.push(`        if (s->direct_cap == TLR_DIRECT_CAP_UNPROBED) tlr_probe_direct_cap_lazy(s);`);
  out.push(`        if (TLR_LIKELY(u == s->cur_len && s->direct_cap != 0xFFFFFFFFu && u < s->direct_cap && u < 0x7FFFFFFFu)) { s->js_vals[u] = tlr_box_num(ctx, val); s->cur_len = u + 1u; uint8_t *pm = (uint8_t *)s->obj_identity; *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = s->cur_len; JSValue *props0 = *(JSValue **)(pm + QJS_ABI_OFF_JSObject_prop); if ((int32_t)s->cur_len > JS_VALUE_GET_INT(props0[0])) props0[0] = JS_NewInt32(ctx, (int32_t)s->cur_len); return true; }`);
  out.push(`        if (TLR_UNLIKELY(!tlr_promote_direct_to_rw(ctx, fs, s))) return false;`);
  out.push(`    }`);
  out.push(`    if (s->kind < TLR_SEQ_FASTARRAY_RO) {`);
  out.push(`        if (TLR_UNLIKELY(u >= s->cur_len)) return false;`);
  out.push(`        switch (s->kind) {`);
  out.push(`            case TLR_CLS_FLOAT64_ARRAY: ((double *)s->raw_ptr)[u] = val; return true;`);
  out.push(`            case TLR_CLS_FLOAT32_ARRAY: ((float *)s->raw_ptr)[u] = (float)val; return true;`);
  out.push(`            case TLR_CLS_INT32_ARRAY:   ((int32_t *)s->raw_ptr)[u] = tlr_f64_to_i32(val); return true;`);
  out.push(`            case TLR_CLS_UINT32_ARRAY:  ((uint32_t *)s->raw_ptr)[u] = (uint32_t)tlr_f64_to_i32(val); return true;`);
  out.push(`            case TLR_CLS_UINT8_ARRAY:   ((uint8_t *)s->raw_ptr)[u] = (uint8_t)(uint32_t)tlr_f64_to_i32(val); return true;`);
  out.push(`            case TLR_CLS_UINT8C_ARRAY:  ((uint8_t *)s->raw_ptr)[u] = tlr_f64_to_u8c(val); return true;`);
  out.push(`            case TLR_CLS_INT8_ARRAY:    ((int8_t *)s->raw_ptr)[u] = (int8_t)tlr_f64_to_i32(val); return true;`);
  out.push(`            case TLR_CLS_INT16_ARRAY:   ((int16_t *)s->raw_ptr)[u] = (int16_t)tlr_f64_to_i32(val); return true;`);
  out.push(`            case TLR_CLS_UINT16_ARRAY:  ((uint16_t *)s->raw_ptr)[u] = (uint16_t)(uint32_t)tlr_f64_to_i32(val); return true;`);
  out.push(`            default: return false;`);
  out.push(`        }`);
  out.push(`    }`);
  out.push(`    if (TLR_UNLIKELY(s->kind == TLR_SEQ_FASTARRAY_RO || s->kind == TLR_SEQ_STRING)) return false; if (TLR_UNLIKELY(u >= s->cap && !tlr_grow_rw_buf(s, u))) return false;`);
  out.push(`    if (u >= s->cur_len) { if (u > s->cur_len) memset(&s->state[s->cur_len], 0, u - s->cur_len); s->cur_len = u + 1u; }`);
  out.push(`    s->vals[u] = val; s->state[u] = 2; if (u < s->dirty_min) s->dirty_min = u; if (u > s->dirty_max) s->dirty_max = u; return true;`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_seq_set_f64_cached(JSContext *ctx, TlrFrameState *fs, TlrSeqDesc *s, uint32_t *pkind, void *raw_ptr, JSValue *js_vals, uint32_t *pcur_len, int32_t idx, double val) {`);
  out.push(`    uint32_t u = (uint32_t)idx, kind = *pkind;`);
  out.push(`    if (kind == TLR_CLS_FLOAT64_ARRAY) { if (TLR_UNLIKELY(u >= *pcur_len)) return false; ((double *)raw_ptr)[u] = val; return true; }`);
  out.push(`    if (kind == TLR_CLS_INT32_ARRAY)   { if (TLR_UNLIKELY(u >= *pcur_len)) return false; ((int32_t *)raw_ptr)[u] = tlr_f64_to_i32(val); return true; }`);
  out.push(`    if (kind == TLR_CLS_UINT8_ARRAY)   { if (TLR_UNLIKELY(u >= *pcur_len)) return false; ((uint8_t *)raw_ptr)[u] = (uint8_t)(uint32_t)tlr_f64_to_i32(val); return true; }`);
  out.push(`    if (kind == TLR_CLS_UINT32_ARRAY)  { if (TLR_UNLIKELY(u >= *pcur_len)) return false; ((uint32_t *)raw_ptr)[u] = (uint32_t)tlr_f64_to_i32(val); return true; }`);
  out.push(`    if (kind == TLR_SEQ_FASTARRAY_RW && TLR_LIKELY(u <= *pcur_len && u < s->cap)) { if (u == *pcur_len) { s->cur_len = u + 1u; *pcur_len = s->cur_len; } s->vals[u] = val; s->state[u] = 2; if (u < s->dirty_min) s->dirty_min = u; if (u > s->dirty_max) s->dirty_max = u; return true; }`);
  out.push(`    if (kind == TLR_SEQ_FASTARRAY_DIRECT && TLR_LIKELY(u < s->init_len && !JS_VALUE_HAS_REF_COUNT(js_vals[u]))) return tlr_direct_write_jsval(s, js_vals, u, tlr_box_num(ctx, val));`);
  out.push(`    bool ok = tlr_seq_set_f64_slow(ctx, fs, s, idx, val); *pkind = s->kind; *pcur_len = s->cur_len; return ok;`);
  out.push(`}`);
  out.push(`static TLR_NOINLINE bool tlr_seq_set_i32_slow(JSContext *ctx, TlrFrameState *fs, TlrSeqDesc *s, int32_t idx, int32_t val) {`);
  out.push(`    uint32_t u = (uint32_t)idx;`);
  out.push(`    if (s->kind == TLR_SEQ_LOCAL_ARR || s->kind == TLR_SEQ_FASTARRAY_JSVAL) return tlr_seq_set_any_owned(ctx, s, idx, JS_NewInt32(ctx, val));`);
  out.push(`    if (s->kind == TLR_SEQ_FASTARRAY_DIRECT) {`);
  out.push(`        if (TLR_LIKELY(u < s->init_len && !JS_VALUE_HAS_REF_COUNT(s->js_vals[u]))) return tlr_direct_write_jsval(s, s->js_vals, u, JS_NewInt32(ctx, val));`);
  out.push(`        if (TLR_LIKELY(u >= s->init_len && u < s->cur_len)) { s->js_vals[u] = JS_NewInt32(ctx, val); return true; }`);
  out.push(`        if (s->direct_cap == TLR_DIRECT_CAP_UNPROBED) tlr_probe_direct_cap_lazy(s);`);
  out.push(`        if (TLR_LIKELY(u == s->cur_len && s->direct_cap != 0xFFFFFFFFu && u < s->direct_cap && u < 0x7FFFFFFFu)) { s->js_vals[u] = JS_NewInt32(ctx, val); s->cur_len = u + 1u; uint8_t *pm = (uint8_t *)s->obj_identity; *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = s->cur_len; JSValue *props0 = *(JSValue **)(pm + QJS_ABI_OFF_JSObject_prop); if ((int32_t)s->cur_len > JS_VALUE_GET_INT(props0[0])) props0[0] = JS_NewInt32(ctx, (int32_t)s->cur_len); return true; }`);
  out.push(`        if (TLR_UNLIKELY(!tlr_promote_direct_to_rw(ctx, fs, s))) return false;`);
  out.push(`    }`);
  out.push(`    if (s->kind < TLR_SEQ_FASTARRAY_RO) {`);
  out.push(`        if (TLR_UNLIKELY(u >= s->cur_len)) return false;`);
  out.push(`        switch (s->kind) {`);
  out.push(`            case TLR_CLS_INT32_ARRAY:   ((int32_t *)s->raw_ptr)[u] = val; return true;`);
  out.push(`            case TLR_CLS_UINT32_ARRAY:  ((uint32_t *)s->raw_ptr)[u] = (uint32_t)val; return true;`);
  out.push(`            case TLR_CLS_UINT8_ARRAY:   ((uint8_t *)s->raw_ptr)[u] = (uint8_t)(uint32_t)val; return true;`);
  out.push(`            case TLR_CLS_UINT8C_ARRAY:  ((uint8_t *)s->raw_ptr)[u] = (val <= 0) ? 0u : (val >= 255 ? 255u : (uint8_t)val); return true;`);
  out.push(`            case TLR_CLS_INT8_ARRAY:    ((int8_t *)s->raw_ptr)[u] = (int8_t)val; return true;`);
  out.push(`            case TLR_CLS_INT16_ARRAY:   ((int16_t *)s->raw_ptr)[u] = (int16_t)val; return true;`);
  out.push(`            case TLR_CLS_UINT16_ARRAY:  ((uint16_t *)s->raw_ptr)[u] = (uint16_t)(uint32_t)val; return true;`);
  out.push(`            case TLR_CLS_FLOAT64_ARRAY: ((double *)s->raw_ptr)[u] = (double)val; return true;`);
  out.push(`            case TLR_CLS_FLOAT32_ARRAY: ((float *)s->raw_ptr)[u] = (float)val; return true;`);
  out.push(`            default: return false;`);
  out.push(`        }`);
  out.push(`    }`);
  out.push(`    return tlr_seq_set_f64_slow(ctx, fs, s, idx, (double)val);`);
  out.push(`}`);
  out.push(`static TLR_ALWAYS_INLINE bool tlr_seq_set_i32_cached(JSContext *ctx, TlrFrameState *fs, TlrSeqDesc *s, uint32_t *pkind, void *raw_ptr, JSValue *js_vals, uint32_t *pcur_len, int32_t idx, int32_t val) {`);
  out.push(`    uint32_t u = (uint32_t)idx, kind = *pkind;`);
  out.push(`    if (kind == TLR_CLS_INT32_ARRAY)  { if (TLR_UNLIKELY(u >= *pcur_len)) return false; ((int32_t *)raw_ptr)[u] = val; return true; }`);
  out.push(`    if (kind == TLR_CLS_UINT32_ARRAY) { if (TLR_UNLIKELY(u >= *pcur_len)) return false; ((uint32_t *)raw_ptr)[u] = (uint32_t)val; return true; }`);
  out.push(`    if (kind == TLR_CLS_UINT8_ARRAY)  { if (TLR_UNLIKELY(u >= *pcur_len)) return false; ((uint8_t *)raw_ptr)[u] = (uint8_t)(uint32_t)val; return true; }`);
  out.push(`    if (kind == TLR_CLS_FLOAT64_ARRAY){ if (TLR_UNLIKELY(u >= *pcur_len)) return false; ((double *)raw_ptr)[u] = (double)val; return true; }`);
  out.push(`    if (kind == TLR_SEQ_FASTARRAY_RW && TLR_LIKELY(u <= *pcur_len && u < s->cap)) { if (u == *pcur_len) { s->cur_len = u + 1u; *pcur_len = s->cur_len; } s->vals[u] = (double)val; s->state[u] = 2; if (u < s->dirty_min) s->dirty_min = u; if (u > s->dirty_max) s->dirty_max = u; return true; }`);
  out.push(`    if (kind == TLR_SEQ_FASTARRAY_DIRECT && TLR_LIKELY(u < s->init_len && !JS_VALUE_HAS_REF_COUNT(js_vals[u]))) return tlr_direct_write_jsval(s, js_vals, u, JS_NewInt32(ctx, val));`);
  out.push(`    bool ok = tlr_seq_set_i32_slow(ctx, fs, s, idx, val); *pkind = s->kind; *pcur_len = s->cur_len; return ok;`);
  out.push(`}`);
  out.push(``);

  for (const cd of allCmpDispatches) out.push(cd.proto);
  for (const rw of allRawWorkers) out.push(rw.proto);
  out.push(``);
  for (const cd of allCmpDispatches) { out.push(cd.body); out.push(``); }
  for (const rw of allRawWorkers) {
    out.push(`/* [C2C Worker ${rw.uid}: ${rw.fileLabel}] ${rw.fnName} */`);
    out.push(rw.body);
    out.push(``);
  }
  for (const k of allKernels) {
    out.push(`/* [ZF Shell ${k.kid}: ${k.fileLabel}] ${k.fnName} */`);
    out.push(k.cSrc);
    out.push(``);
  }

  out.push(`typedef int (*TlrZeroFrameKernelFn)(JSContext *ctx, void *b_ptr, void *func_obj_ptr, JSValue this_val, int argc, const JSValue *argv, const uint16_t *cap_map, JSValue *out_ret);`);
  out.push(`typedef struct TlrZeroFrameDesc { TlrZeroFrameKernelFn fn; uint16_t num_captures; const char *const *capture_names; uint16_t *cap_map; } TlrZeroFrameDesc;`);
  out.push(`typedef struct TlrZeroFrameTable { const TlrZeroFrameDesc *descs; uint32_t count; int (*ensure_ctx)(JSContext *ctx); void (*free_rt)(JSRuntime *rt); } TlrZeroFrameTable;`);
  out.push(`JS_EXTERN void JS_TalariaRegisterTableRT(JSRuntime *rt, const TlrZeroFrameTable *table);`);
  out.push(`JS_EXTERN void JS_TalariaSetDefaultTable(const TlrZeroFrameTable *table);`);
  for (const k of allKernels) {
    if (k.captures && k.captures.length > 0) {
      out.push(`static const char *const __tlr_cnames_${k.kid}[] = { ${k.captures.map((c) => JSON.stringify(c)).join(", ")} };`);
      out.push(`static uint16_t __tlr_cmap_${k.kid}[${k.captures.length}] = { ${k.captures.map(() => '65535u').join(', ')} };`);
    }
  }
  out.push(`static const TlrZeroFrameDesc __tlr_zf_descs[] = {`);
  for (const k of allKernels) {
    const ncap = k.captures ? k.captures.length : 0;
    out.push(ncap > 0 ? `    { __tlr_k${k.kid}, ${ncap}u, __tlr_cnames_${k.kid}, __tlr_cmap_${k.kid} },` : `    { __tlr_k${k.kid}, 0u, NULL, NULL },`);
  }
  out.push(`    { NULL, 0u, NULL, NULL }`);
  out.push(`};`);
  out.push(`static const char *const __tlr_atom_names[TLR_ATOM_CNT] = { ${atomList.map((a) => JSON.stringify(a)).join(", ")} };`);
  out.push(`#if INTPTR_MAX == INT64_MAX\nstatic TlrThreadState __tlr_main_ts;\nstatic int __tlr_main_claimed = 0;\n#endif`);
  out.push(`#ifdef _WIN32\nstatic DWORD __tlr_fls_idx = FLS_OUT_OF_INDEXES;\nstatic INIT_ONCE __tlr_win_once = INIT_ONCE_STATIC_INIT;\nstatic VOID NTAPI tlr_fls_free(PVOID p) { free(p); }\nstatic BOOL CALLBACK tlr_win_once_cb(PINIT_ONCE o, PVOID p, PVOID *c) { (void)o; (void)p; (void)c; __tlr_fls_idx = FlsAlloc(tlr_fls_free); return TRUE; }\n#elif defined(TLR_SINGLE_THREAD_TLS)\nstatic void tlr_single_ts_free(void) { if (__tlr_ts) { free(__tlr_ts->kept_ext); free(__tlr_ts); __tlr_ts = NULL; } }\n#else\nstatic pthread_key_t __tlr_pkey;\nstatic pthread_once_t __tlr_ponce = PTHREAD_ONCE_INIT;\nstatic void tlr_pkey_init(void) { pthread_key_create(&__tlr_pkey, free); }\n#endif`);
  out.push(`static TlrThreadState *tlr_get_ts(void) {`);
  out.push(`    if (TLR_LIKELY(__tlr_ts != NULL)) return __tlr_ts;`);
  out.push(`#if INTPTR_MAX == INT64_MAX\n    if (TLR_CAS32(&__tlr_main_claimed, 0, 1)) { __tlr_ts = &__tlr_main_ts; } else\n#endif`);
  out.push(`    { __tlr_ts = (TlrThreadState *)calloc(1, sizeof(TlrThreadState));\n#ifdef _WIN32\n        InitOnceExecuteOnce(&__tlr_win_once, tlr_win_once_cb, NULL, NULL); if (__tlr_ts && __tlr_fls_idx != FLS_OUT_OF_INDEXES) FlsSetValue(__tlr_fls_idx, __tlr_ts);\n#elif defined(TLR_SINGLE_THREAD_TLS)\n        if (__tlr_ts) atexit(tlr_single_ts_free);\n#else\n        pthread_once(&__tlr_ponce, tlr_pkey_init); if (__tlr_ts) pthread_setspecific(__tlr_pkey, __tlr_ts);\n#endif\n    }`);
  out.push(`    if (__tlr_ts) { const char *_je = getenv("QJS_BASELINE_JIT"); __tlr_ts->jit_mode = (!_je || strcmp(_je, "0") != 0) ? 1 : 0; }`);
  out.push(`    return __tlr_ts;`);
  out.push(`}`);
  out.push(`static void tlr_free_rt_slot(TlrThreadState *ts, JSRuntime *rt) {`);
  out.push(`    if (!ts || !rt) return;`);
  out.push(`    for (int s = 0; s < 8; s++) if (ts->rts[s].rt == rt) {`);
  out.push(`        if (ts->rts[s].arr_push_atom != JS_ATOM_NULL) { JS_FreeAtomRT(rt, ts->rts[s].arr_push_atom); ts->rts[s].arr_push_atom = JS_ATOM_NULL; }`);
  out.push(`        for (int i = 0; i < TLR_ATOM_CNT; i++) if (ts->rts[s].atoms[i] != JS_ATOM_NULL) { JS_FreeAtomRT(rt, ts->rts[s].atoms[i]); ts->rts[s].atoms[i] = JS_ATOM_NULL; }`);
  out.push(`        for (int i = 0; i < TLR_SHAPE_IC_CNT; i++) if (!JS_IsUndefined(ts->rts[s].shape_tmpls[i])) { JS_FreeValueRT(rt, ts->rts[s].shape_tmpls[i]); ts->rts[s].shape_tmpls[i] = JS_UNDEFINED; }`);
  out.push(`        if (ts->cur_rt == &ts->rts[s]) ts->cur_rt = NULL;`);
  out.push(`        memset(&ts->rts[s], 0, sizeof(TlrRtSlot));`);
  out.push(`    }`);
  out.push(`}`);
  out.push(`static void tlr_on_rt_free(JSRuntime *rt) { if (__tlr_ts) tlr_free_rt_slot(__tlr_ts, rt); }`);
  out.push(`static bool tlr_ensure_ctx(JSContext *ctx) {`);
  out.push(`    if (sizeof(void *) != 8 && sizeof(void *) != 4) return false;`);
  out.push(`    uint32_t _hsz = JS_TalariaGetStringHeaderSize(); if (TLR_UNLIKELY(__tlr_str_hdr_sz != _hsz)) __tlr_str_hdr_sz = _hsz;`);
  out.push(`    TlrThreadState *ts = tlr_get_ts(); if (TLR_UNLIKELY(!ts || !ctx)) return false;`);
  out.push(`    if (TLR_LIKELY(ts->cur_rt && ts->cur_rt->ctx == ctx)) return true;`);
  out.push(`    JSRuntime *rt = JS_GetRuntime(ctx); TlrRtSlot *sl = NULL; int free_ix = -1;`);
  out.push(`    for (int s = 0; s < 8; s++) { if (ts->rts[s].rt == rt) { sl = &ts->rts[s]; break; } if (free_ix < 0 && ts->rts[s].rt == NULL) free_ix = s; }`);
  out.push(`    if (!sl) {`);
  out.push(`        if (free_ix < 0) { for (uint32_t _k = 0; _k < 8u; _k++) { int _c = (int)((ts->evict_rr + _k) & 7u); if (ts->rts[_c].active == 0u) { free_ix = _c; ts->evict_rr = (uint32_t)(_c + 1); break; } } if (free_ix < 0) return false; tlr_free_rt_slot(ts, ts->rts[free_ix].rt); }`);
  out.push(`        sl = &ts->rts[free_ix]; memset(sl, 0, sizeof(*sl)); sl->rt = rt;`);
  out.push(`        for (int i = 0; i < TLR_SHAPE_IC_CNT; i++) sl->shape_tmpls[i] = JS_UNDEFINED;`);
  out.push(`        for (int i = 0; i < TLR_ATOM_CNT; i++) {`);
  out.push(`            sl->atoms[i] = JS_NewAtom(ctx, __tlr_atom_names[i]);`);
  out.push(`            if (TLR_UNLIKELY(sl->atoms[i] == JS_ATOM_NULL)) { JS_FreeValue(ctx, JS_GetException(ctx)); tlr_free_rt_slot(ts, rt); return false; }`);
  out.push(`        }`);
  out.push(`    }`);
  out.push(`    sl->ctx = ctx; sl->arr_proto_ptr = NULL; sl->arr_proto_shape = NULL; sl->arr_push_ptr = NULL; sl->arr_push_ic.shape = NULL; sl->arr_push_ic.slot = 0u; if (sl->arr_push_atom == JS_ATOM_NULL) sl->arr_push_atom = JS_NewAtom(ctx, "push"); sl->ta_proto_shape = NULL;`);
  out.push(`    JSValue g = JS_GetGlobalObject(ctx);`);
  out.push(`    JSValue ac = JS_GetPropertyStr(ctx, g, "Array");`);
  out.push(`    if (TLR_UNLIKELY(JS_IsException(ac))) { JS_FreeValue(ctx, JS_GetException(ctx)); JS_FreeValue(ctx, g); sl->ctx = NULL; return false; }`);
  out.push(`    if (JS_IsObject(ac)) { JSValue ap = JS_GetPropertyStr(ctx, ac, "prototype"); if (TLR_UNLIKELY(JS_IsException(ap))) { JS_FreeValue(ctx, JS_GetException(ctx)); JS_FreeValue(ctx, ac); JS_FreeValue(ctx, g); sl->ctx = NULL; return false; } if (JS_IsObject(ap)) { sl->arr_proto_ptr = JS_VALUE_GET_PTR(ap); sl->arr_proto_shape = *(const void *const *)((const uint8_t *)sl->arr_proto_ptr + QJS_ABI_OFF_JSObject_shape); JSValue pfn = JS_GetPropertyStr(ctx, ap, "push"); if (!JS_IsException(pfn)) { if (JS_IsObject(pfn)) sl->arr_push_ptr = JS_VALUE_GET_PTR(pfn); JS_FreeValue(ctx, pfn); } else JS_FreeValue(ctx, JS_GetException(ctx)); } JS_FreeValue(ctx, ap); }`);
  out.push(`    JS_FreeValue(ctx, ac);`);
  out.push(`    JSValue uc = JS_GetPropertyStr(ctx, g, "Uint8Array");`);
  out.push(`    if (TLR_UNLIKELY(JS_IsException(uc))) { JS_FreeValue(ctx, JS_GetException(ctx)); JS_FreeValue(ctx, g); sl->ctx = NULL; return false; }`);
  out.push(`    if (JS_IsObject(uc)) { JSValue up = JS_GetPropertyStr(ctx, uc, "prototype"); if (TLR_UNLIKELY(JS_IsException(up))) { JS_FreeValue(ctx, JS_GetException(ctx)); JS_FreeValue(ctx, uc); JS_FreeValue(ctx, g); sl->ctx = NULL; return false; } if (JS_IsObject(up)) { const uint8_t *ush = *(const uint8_t *const *)((const uint8_t *)JS_VALUE_GET_PTR(up) + QJS_ABI_OFF_JSObject_shape); const void *tap = *(const void *const *)(ush + QJS_ABI_OFF_JSShape_proto); if (tap) sl->ta_proto_shape = *(const void *const *)((const uint8_t *)tap + QJS_ABI_OFF_JSObject_shape); } JS_FreeValue(ctx, up); }`);
  out.push(`    JS_FreeValue(ctx, uc); JS_FreeValue(ctx, g);`);
  out.push(`    const char *_je = getenv("QJS_BASELINE_JIT"); ts->jit_mode = (!_je || strcmp(_je, "0") != 0) ? 1 : 0;`);
  out.push(`    ts->cur_rt = sl; return true;`);
  out.push(`}`);
  out.push(`static int tlr_ensure_ctx_cb(JSContext *ctx) { return tlr_ensure_ctx(ctx) ? 1 : 0; }`);
  out.push(`static const TlrZeroFrameTable __tlr_zf_table = { __tlr_zf_descs, ${allKernels.length}u, tlr_ensure_ctx_cb, tlr_on_rt_free };`);
  out.push(`void ${initFnName}(JSContext *ctx) {`);
  out.push(`    if (!ctx || getenv("TALARIA_DISABLE_AOT")) return;`);
  out.push(`    JS_TalariaRegisterTableRT(JS_GetRuntime(ctx), &__tlr_zf_table);`);
  out.push(`    (void)tlr_ensure_ctx(ctx);`);
  out.push(`}`);
  out.push(`static void __tlr_atexit_stats(void) {`);
  out.push(`    const char *_sp = getenv("TALARIA_PRINT_STATS");`);
  out.push(`    if (_sp && (_sp[0] == '1' || (!${registerDefault ? 1 : 0} && _sp[0] == '2'))) fprintf(stderr, "[Talaria v7 Stats (%s)] aot_hits=%llu deopt_hits=%llu\\n", ${JSON.stringify(initFnName)}, (unsigned long long)__tlr_aot_hits, (unsigned long long)__tlr_deopt_hits); const char *_rq = getenv("TALARIA_REQUIRE_HITS"); if (_rq && _rq[0] == '1' && __tlr_aot_hits == 0) { fprintf(stderr, "TALARIA_REQUIRE_HITS_FAILED (%s): aot_hits=0\\n", ${JSON.stringify(initFnName)}); abort(); }`);
  out.push(`}`);
  out.push(`#if defined(_MSC_VER)`);
  out.push(`static int __cdecl __tlr_msvc_init(void) { atexit(__tlr_atexit_stats);${registerDefault ? ' if (!getenv("TALARIA_DISABLE_AOT")) JS_TalariaSetDefaultTable(&__tlr_zf_table);' : ''} return 0; }`);
  out.push(`#pragma section(".CRT$XCU", read)\n__declspec(allocate(".CRT$XCU")) static int (__cdecl *__tlr_msvc_init_p)(void) = __tlr_msvc_init;`);
  out.push(`#elif defined(__GNUC__) || defined(__clang__)`);
  if (registerDefault) out.push(`__attribute__((constructor)) static void __tlr_register_default_ctor(void) { if (!getenv("TALARIA_DISABLE_AOT")) JS_TalariaSetDefaultTable(&__tlr_zf_table); }`);
  out.push(`__attribute__((destructor)) static void __tlr_dtor_wrap(void) { __tlr_atexit_stats(); }`);
  out.push(`#endif`);
  return out.join("\n") + "\n";
}

export function createTalariaSession(opts = {}) {
  const sessionTbcTarget = Boolean(opts?.tbcTarget || (typeof globalThis !== 'undefined' && globalThis.__TALARIA_TBC_TARGET === true));
  const nextKidRef = { val: 0 };
  const nextUidRef = { val: 0 };
  const nextCidRef = { val: 1 };
  const nextBundleIdxRef = { val: 0 };
  const shapeIcCounterRef = { val: 0 };
  const atomSet = new Set();
  const globalStrPool = new Map();
  const allKernels = [];
  const allRawWorkers = [];
  const allCmpDispatches = [];
  const allCmpEntries = [];

  return {
    transformFile(sourceText, fileLabel = "<input>", forceModule = false) {
      const _prevTbc = globalThis.__TALARIA_TBC_TARGET;
      const _prevMod = globalThis.__TALARIA_FORCE_MODULE;
      if (sessionTbcTarget) globalThis.__TALARIA_TBC_TARGET = true;
      globalThis.__TALARIA_FORCE_MODULE = Boolean(forceModule);
      let res;
      try {
        res = compileJsFileSelectiveAot(
        sourceText,
        fileLabel,
        nextKidRef,
        atomSet,
        globalStrPool,
        nextUidRef,
        nextCidRef,
        nextBundleIdxRef,
        shapeIcCounterRef
      );
      } finally {
        globalThis.__TALARIA_TBC_TARGET = _prevTbc;
        globalThis.__TALARIA_FORCE_MODULE = _prevMod;
      }
      if (res.compiledCount > 0) {
        if (res.cmpDispatchC) allCmpDispatches.push(res.cmpDispatchC);
        if (res.cmpEntries?.length) allCmpEntries.push(...res.cmpEntries);
        allKernels.push(...res.kernels);
        allRawWorkers.push(...res.rawWorkers);
        return res.transformedJs;
      }
      return null;
    },
    getKernelCount() {
      return allKernels.length;
    },
    emitRegistryC(initFnName = "qjsc_talaria_init", registerDefault = true) {
      return generateAotRegistryC(allKernels, atomSet, allRawWorkers, globalStrPool, allCmpDispatches, {
        initFnName,
        registerDefault,
        shapeIcCount: shapeIcCounterRef.val,
      });
    },
    emitTbcBinary() {
      return generateTbcBinary(allKernels, atomSet, allRawWorkers, globalStrPool, allCmpEntries, {
        selectSroaProperties,
        computeLoopBodyWeight,
        computeStraightLineWork,
        hasAnyLoopHeader,
      });
    },
  };
}

if (typeof globalThis !== "undefined") {
  globalThis.TalariaCreateSession = createTalariaSession;
}
