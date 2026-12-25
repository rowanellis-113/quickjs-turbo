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
  const keys = getAstKeys(node);
  for (let i = 0; i < keys.length; i++) {
    const ch = node[keys[i]];
    if (!ch) continue;
    if (Array.isArray(ch)) {
      for (let j = 0; j < ch.length; j++) {
        const it = ch[j];
        if (it && typeof it.type === "string") walkAst(it, cb, node);
      }
    } else if (typeof ch.type === "string") {
      walkAst(ch, cb, node);
    }
  }
}

function walkBodyNoNestedFn(node, cb, parent = null) {
  if (!node || typeof node !== "object") return;
  cb(node, parent);
  const keys = getAstKeys(node);
  for (let i = 0; i < keys.length; i++) {
    const ch = node[keys[i]];
    if (!ch) continue;
    if (Array.isArray(ch)) {
      for (let j = 0; j < ch.length; j++) {
        const it = ch[j];
        if (it && typeof it.type === "string" && !isFnNode(it)) walkBodyNoNestedFn(it, cb, node);
      }
    } else if (typeof ch.type === "string" && !isFnNode(ch)) {
      walkBodyNoNestedFn(ch, cb, node);
    }
  }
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
function isSimpleDestructId(id, allowTbcComputed = false) {
  if (id.type === "ObjectPattern") {
    return id.properties.length > 0 && id.properties.every((p) =>
      p.type === "Property" && p.kind === "init" && p.value.type === "Identifier" &&
      ((allowTbcComputed && p.computed) ||
       (!p.computed && (p.key.type === "Identifier" || typeof p.key.value === "string") &&
        /^[A-Za-z_$][A-Za-z0-9_$]*$/.test(p.key.type === "Identifier" ? p.key.name : p.key.value))));
  }
  if (id.type === "ArrayPattern") {
    return id.elements.length > 0 && id.elements.length <= 16 && id.elements.every((e) => !e || e.type === "Identifier");
  }
  return false;
}
const INLINE_HOF_NAMES = new Set(["forEach", "reduce", "every", "some", "map", "filter", "find", "findIndex", "sort"]);

function isRecognizedInlineHofCall(callNode, bundleOopInfo = null) {
  if (
    !callNode ||
    callNode.type !== "CallExpression" ||
    callNode.callee.type !== "MemberExpression" ||
    callNode.callee.computed ||
    callNode.callee.property.type !== "Identifier" ||
    callNode.callee.object.type === "ThisExpression"
  ) {
    return false;
  }
  const m = callNode.callee.property.name;
  if (!INLINE_HOF_NAMES.has(m)) return false;
  if ((m === "map" || m === "filter") && bundleOopInfo?.arraySubclasses?.size > 0) return false;
  if (m === "sort" && (bundleOopInfo?.methodsByName?.has("sort") || bundleOopInfo?.kernelMethodRetTy?.has("sort"))) return false;
  if (m === "reduce") {
    if (callNode.arguments.length !== 2) return false;
    if (callNode.arguments[1].type === "SpreadElement") return false;
  } else {
    if (callNode.arguments.length !== 1) return false;
  }
  const cb = callNode.arguments[0];
  if (cb.type !== "ArrowFunctionExpression" && cb.type !== "FunctionExpression") return false;
  if (cb.async || cb.generator) return false;
  if (m === "sort") {
    if (cb.params.length !== 2) return false;
  } else {
    const minP = m === "reduce" ? 1 : 0;
    if (cb.params.length < minP || cb.params.length > 3) return false;
  }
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
    this.isTbcTarget = true;
    this.usedScriptGlobals = new Set();
    this._globalObjId = null;
    this._globalLexObjId = null;
    this._inlineDepth = 0;
    this._entryCapScopeMap = new Map();
    this.enclosingClasses = fnNode._enclosingClasses || [];
    this.cmpCalleeVars = new Set();
    this.optUndefOnlyParams = new Set();
    this.nullableOptParams = new Set();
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
    this.paramDestructs = [];
    this.localInlineHelpers = new Map();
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
      } else if (this.isTbcTarget && isSimpleDestructId(p, true)) {
        const synName = `__dp_${pi}`;
        params.push(synName);
        this.paramDefaults.push(null);
        this.localDecls.add(synName);
        const bIds = p.type === "ObjectPattern" ? p.properties.map((pr) => pr.value) : p.elements.filter(Boolean);
        for (const bi of bIds) {
          bi._isPatternBind = true;
          this.localDecls.add(bi.name);
        }
        this.paramDestructs.push({ synName, pattern: p });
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
    } else if (fnNode.body && fnNode.body.end - fnNode.body.start > 40000) {
      this.abortedReason = "oversized fn";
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
    // Allow inline HOF callbacks & non-escaping local helper functions inside rootBody without aborting!
    const allowedInlineCbs = new Set();
    let activeLabelStack = [];
    const isLoopAst = (nd) => nd && (nd.type === "WhileStatement" || nd.type === "DoWhileStatement" || nd.type === "ForStatement" || nd.type === "ForOfStatement");
    if (this.isTbcTarget && rootBody && rootBody.type === "BlockStatement") {
      const topDeclCounts = new Map();
      for (const pn of this.origParamNames) topDeclCounts.set(pn, (topDeclCounts.get(pn) || 0) + 1);
      walkAst(rootBody, (nd) => {
        if (nd.type === "VariableDeclarator" && nd.id.type === "Identifier") {
          topDeclCounts.set(nd.id.name, (topDeclCounts.get(nd.id.name) || 0) + 1);
        } else if ((nd.type === "FunctionDeclaration" || nd.type === "ClassDeclaration") && nd.id?.name) {
          topDeclCounts.set(nd.id.name, (topDeclCounts.get(nd.id.name) || 0) + 1);
        }
      });
      const localHelperCands = [];
      const collectHelperBlocks = (blk) => {
        if (!blk || typeof blk !== "object") return;
        if (blk.type === "BlockStatement") {
          for (const st of blk.body) {
            if (st.type === "FunctionDeclaration" && st.id?.name) {
              localHelperCands.push({ hName: st.id.name, fnAst: st, idNode: st.id, isVarDecl: false, declBlock: blk });
            } else if (st.type === "VariableDeclaration") {
              for (const d of st.declarations) {
                if (d.id.type === "Identifier" && isFnNode(d.init) && !d.init.id) {
                  localHelperCands.push({ hName: d.id.name, fnAst: d.init, idNode: d.id, isVarDecl: true, declBlock: blk });
                }
              }
            }
          }
        }
        forEachAstChild(blk, (ch) => {
          if (ch && typeof ch === "object" && !isFnNode(ch) && ch.type !== "ClassDeclaration" && ch.type !== "ClassExpression") {
            collectHelperBlocks(ch);
          }
        });
      };
      collectHelperBlocks(rootBody);
      for (const cand of localHelperCands) {
        const { hName, fnAst, idNode, isVarDecl, declBlock } = cand;
        if ((topDeclCounts.get(hName) || 0) !== 1) continue;
        if (fnAst.async || fnAst.generator || fnAst.params.length > 6 || !fnAst.params.every((p) => p.type === "Identifier")) continue;
        const innerLocals = new Set(fnAst.params.map((p) => p.name));
        if (innerLocals.size !== fnAst.params.length) continue;
        let bodyOk = true, stmtCnt = 0;
        if (fnAst.body.type === "BlockStatement") {
          if (fnAst.body.body.length === 0 || fnAst.body.body.length > 16 || fnAst.body.end - fnAst.body.start > 1600) continue;
        } else if (fnAst.body.end - fnAst.body.start > 1200) {
          continue;
        }
        const directBodyStmts = fnAst.body.type === "BlockStatement" ? new Set(fnAst.body.body) : null;
        walkAst(fnAst.body, (cn) => {
          if (!bodyOk) return;
          if (isLoopAst(cn) || cn.type === "ForInStatement" || cn.type === "SwitchStatement" ||
              cn.type === "TryStatement" || cn.type === "WithStatement" || cn.type === "Super" ||
              cn.type === "YieldExpression" || cn.type === "AwaitExpression" || cn.type === "SpreadElement" ||
              (cn !== fnAst.body && (isFnNode(cn) || cn.type === "ClassDeclaration" || cn.type === "ClassExpression"))) {
            bodyOk = false;
            return;
          }
          if (cn.type === "ThisExpression" && fnAst.type !== "ArrowFunctionExpression") { bodyOk = false; return; }
          if (cn.type === "Identifier" && (cn.name === "arguments" || cn.name === "eval" || cn.name === hName)) { bodyOk = false; return; }
          if (cn.type === "VariableDeclaration") {
            if (cn.kind === "var" && (!directBodyStmts || !directBodyStmts.has(cn))) { bodyOk = false; return; }
            for (const dd of cn.declarations) {
              if (dd.id.type !== "Identifier") { bodyOk = false; return; }
              innerLocals.add(dd.id.name);
            }
          }
          if (cn.type === "ExpressionStatement" || cn.type === "ReturnStatement" || cn.type === "IfStatement" || cn.type === "VariableDeclaration") {
            if (++stmtCnt > 20) bodyOk = false;
          }
        });
        if (!bodyOk) continue;
        let nameCollision = false, badRef = false, callCount = 0;
        const checkOuter = (nd, par, inFnAst) => {
          if (!nd || typeof nd !== "object" || nameCollision || badRef) return;
          const nowIn = inFnAst || nd === fnAst;
          if (!nowIn && nd.type === "Identifier") {
            const isPropKey = (par?.type === "MemberExpression" && par.property === nd && !par.computed) ||
                              (par?.type === "Property" && par.key === nd && !par.computed);
            if (!isPropKey && nd !== idNode) {
              if (innerLocals.has(nd.name) && (topDeclCounts.get(nd.name) || 0) === 0) {
                nameCollision = true;
                return;
              }
              if (nd.name === hName) {
                if (par?.type === "CallExpression" && par.callee === nd &&
                    par.arguments.length === fnAst.params.length &&
                    !par.arguments.some((a) => a.type === "SpreadElement") &&
                    nd.start >= declBlock.start && nd.end <= declBlock.end &&
                    (!isVarDecl || nd.start > fnAst.end)) {
                  callCount++;
                } else {
                  badRef = true;
                  return;
                }
              }
            }
          }
          forEachAstChild(nd, (ch) => checkOuter(ch, nd, nowIn));
        };
        for (const defEx of this.paramDefaults) if (defEx) checkOuter(defEx, this.fnNode, false);
        checkOuter(rootBody, this.fnNode, false);
        const bodyChars = fnAst.body.end - fnAst.body.start;
        const maxCalls = bodyChars <= 240 ? 64 : bodyChars <= 600 ? 24 : 12;
        if (nameCollision || badRef || callCount < 1 || callCount > maxCalls) continue;
        this.localInlineHelpers.set(hName, fnAst);
        allowedInlineCbs.add(fnAst);
        this.localDecls.add(hName);
        this.localConsts.add(hName);
        for (const nm of innerLocals) this.localDecls.add(nm);
      }
    }
    const scanPass1 = (n, parent) => {
      if (this.abortedReason || !n || typeof n !== "object") return;
      if (n.type === "CallExpression" && this.isTbcTarget &&
          n.callee.type === "MemberExpression" && !n.callee.computed &&
          n.callee.property.type === "Identifier" && n.callee.property.name === "slice" &&
          n.arguments.length === 0) {
        this.loopCount++;
      }
      if (n.type === "CallExpression" && isRecognizedInlineHofCall(n, this.bundleOopInfo)) {
        const cb = n.arguments[0];
        allowedInlineCbs.add(cb);
        this.loopCount += n.callee.property.name === "sort" ? 3 : 1;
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
      if (n.type === "ExpressionStatement" && n.expression?.type === "CallExpression") {
        n.expression._canCallJsVoid = true;
      } else if (n.type === "ReturnStatement" && !this.insideInlineCb && n.argument?.type === "CallExpression") {
        n.argument._canCallJsTail = true;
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
        const isOrLhs = Boolean(this.isTbcTarget && parent?.type === "LogicalExpression" && parent.operator === "||" && parent.left === n);
        const isVoidStmt = Boolean(parent?.type === "ExpressionStatement");
        if (!isBoolCtx && !isNullishLhs && !isOrLhs && !isVoidStmt && !this.isTbcTarget) {
          this.abortedReason = "unsupported value ChainExpression";
          return;
        }
        n._chainMode = isNullishLhs ? "nullish" : isOrLhs ? "or_lhs" : isBoolCtx ? "bool" : isVoidStmt ? "void" : "value";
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
          if (n.left.declarations.length !== 1) {
            this.abortedReason = "destructuring for-of"; return;
          }
          const d0Id = n.left.declarations[0].id;
          if (d0Id.type !== "Identifier" && !(this.isTbcTarget && isSimpleDestructId(d0Id, true))) {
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
            if (this.localInlineHelpers.get(d.id.name) === d.init) continue;
            this.localDecls.add(d.id.name);
            if (n.kind === "const") this.localConsts.add(d.id.name);
            if (n.kind === "var" && !this.insideInlineCb) this.hoistedVars.add(d.id.name);
          } else if ((d.init || parent?.type === "ForOfStatement") && isSimpleDestructId(d.id, this.isTbcTarget)) {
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
          if (!this.localDecls.has(n.name) && parent?.type === "MemberExpression" && !parent.computed && parent.object === n &&
              parent.property.type === "Identifier" && this.outerConsts?._enumProps?.get(n.name)?.has(parent.property.name)) {
            return;
          }
          if (!this.localDecls.has(n.name) && parent?.type === "NewExpression" && parent.callee === n) {
            if (this.taAliases.has(n.name) && (parent.arguments.length === 1 || (this.isTbcTarget && parent.arguments.length === 0))) {
              // TypedArray constructor
            } else if (n.name === "Array" && (parent.arguments.length === 0 || (this.isTbcTarget && parent.arguments.length === 1))) {
              // new Array() or new Array(len)
            } else if (this.isTbcTarget && this.bundleOopInfo?.arraySubclasses.has(n.name) && parent.arguments.length === 0) {
              this.hasSubArrayNew = true;
              if (this.isAnyScriptGlobal(n.name)) {
                this.usedScriptGlobals.add(n.name);
              } else {
                this.capturedSet.add(n.name);
                if (this.capturedSet.size > 24) { this.abortedReason = "too many free captures"; return; }
              }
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
              const canJs = Boolean(this.isTbcTarget && (parent._canCallJsVoid || parent._canCallJsTail) &&
                                    parent.arguments.length <= 16 && !parent.arguments.some((a) => a.type === "SpreadElement"));
              this.directHelperCalls.push({ name: n.name, argc: parent.arguments.length, canCallJsVoid: Boolean(parent._canCallJsVoid), canCallJs: canJs });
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
    this.ownSyntacticCaps = new Set(this.capturedSet);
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
              if (mcands) {
                for (const mc of mcands) {
                  if ((mc.inlineExpr || mc.inlineBlock) && !this.bundleOopInfo.subclassedClasses.has(mc.className) && !visitedInl.has(mc)) {
                    visitedInl.add(mc);
                    inlQueue.push({ item: mc, clsList: [mc.className] });
                  }
                }
              }
            }
          }
        });
      };
      this.protoGetterMap = new Map();
      this.activeProtoGetters = new Set();
      if (this.isTbcTarget && this.enclosingClasses.length > 0) {
        const visitGetterSites = (nd, par) => {
          if (!nd || typeof nd !== "object" || isFnNode(nd)) return;
          if (nd.type === "MemberExpression" && !nd.computed && nd.object.type === "ThisExpression" &&
              nd.property.type === "Identifier" &&
              !(par?.type === "AssignmentExpression" && par.left === nd) &&
              !(par?.type === "UpdateExpression" && par.argument === nd) &&
              !(par?.type === "CallExpression" && par.callee === nd)) {
            const pg = this.resolveSelfProtoGetter(nd.property.name);
            if (pg) this.protoGetterMap.set(pg.prop, pg);
          } else if (nd.type === "VariableDeclarator" && nd.id.type === "ObjectPattern" && nd.init?.type === "ThisExpression") {
            for (const pr of nd.id.properties || []) {
              if (pr.type === "Property" && !pr.computed && pr.key?.type === "Identifier") {
                const pg = this.resolveSelfProtoGetter(pr.key.name);
                if (pg) this.protoGetterMap.set(pg.prop, pg);
              }
            }
          }
          forEachAstChild(nd, (ch) => visitGetterSites(ch, nd));
        };
        visitGetterSites(rootBody, this.fnNode);
      }
      enqueueAstForInl(rootBody, this.enclosingClasses);
      while (inlQueue.length > 0) {
        const { item, clsList } = inlQueue.pop();
        let refsVisible = true;
        for (const fRef of (item.freeRefs || [])) {
          if (BUILTIN_GLOBALS.has(fRef) || this.outerConsts.has(fRef) || this.outerConsts?._enumProps?.has(fRef)) continue;
          if (this.localDecls.has(fRef)) { refsVisible = false; break; }
          if (!this.isAnyScriptGlobal(fRef) && !this.fnNode._visibleLexBindings?.has(fRef)) { refsVisible = false; break; }
        }
        if (!refsVisible) continue;
        for (const fRef of (item.freeRefs || [])) {
          if (this.localDecls.has(fRef) || BUILTIN_GLOBALS.has(fRef) || this.outerConsts.has(fRef) || this.outerConsts?._enumProps?.has(fRef)) continue;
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
        if (nd.type === "LogicalExpression" && nd.operator === "&&" &&
            nd.left.type === "Identifier" && nd.left.name === pn &&
            (((par?.type === "IfStatement" || par?.type === "ConditionalExpression" || par?.type === "WhileStatement") && par.test === nd) ||
             (par?.type === "UnaryExpression" && par.operator === "!" && par.argument === nd))) {
          sawNullishRef = true;
          return;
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
          op: this.isTbcTarget ? "!=" : "!==", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED,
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
          op: this.isTbcTarget ? "!=" : "!==", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED,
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
        const isMutC = this.mutatedCaptureSet.has(capName);
        const isCtorC = Boolean(!isCmpC && !isMutC && this.bundleOopInfo?.allClassNames.has(capName));
        const pid = this.fn.emit(entry, "Param", [], {
          index: pSlot++, isCapture: true, isMutCapture: isMutC, isCtorCap: isCtorC, capName, isCmpFnParam: isCmpC,
          ...(isCmpC ? { initType: CMP_FN_TYPE, initOwn: OwnKind.UNBOXED }
            : isCtorC ? { initType: TypeKind.PLAIN_OBJ, initOwn: OwnKind.BORROWED } : {}),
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
      for (const pd of this.paramDestructs) {
        const pVid = this.readVariable(this.resolveVar(pd.synName), this.curBlock);
        this.bindDestructPattern(pd.pattern, pVid, false, (nm) => this.declareVar(nm, true));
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
  createLoopBlocks(preB, pfx) {
    const hdrB = this.fn.createBlock(`${pfx}_hdr`);
    const bodyB = this.fn.createBlock(`${pfx}_body`);
    const stepB = this.fn.createBlock(`${pfx}_step`);
    const exitB = this.fn.createBlock(`${pfx}_exit`);
    const d = preB.loopDepth + 1;
    hdrB.loopDepth = d; hdrB.isLoopHeader = true;
    bodyB.loopDepth = d; stepB.loopDepth = d;
    exitB.loopDepth = preB.loopDepth;
    return { hdrB, bodyB, stepB, exitB };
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
      case "FunctionDeclaration":
        if (stmt.id?.name && this.localInlineHelpers.get(stmt.id.name) === stmt) return;
        throw new Error("nested FunctionDeclaration");
      case "BlockStatement":
        this.pushScope();
        for (const s of stmt.body) if (s.type === "VariableDeclaration" && s.kind !== "var") for (const d of s.declarations) {
          if (d.id.type === "Identifier" && this.localInlineHelpers.get(d.id.name) === d.init) continue;
          for (const bi of (d.id.type === "Identifier" ? [d.id] : d.id.type === "ObjectPattern" ? d.id.properties.map((p) => p.value) : d.id.elements.filter(Boolean))) this.scopeStack[this.scopeStack.length - 1].set(bi.name, "__TDZ__");
        }
        for (const s of stmt.body) {
          this.lowerStmt(s);
          if (!this.curBlock || this.isTerminated(this.curBlock)) break;
        }
        this.popScope();
        return;
      case "VariableDeclaration":
        for (const d of stmt.declarations) {
          if (d.id.type === "Identifier" && this.localInlineHelpers.get(d.id.name) === d.init) continue;
          const atRoot = stmt.kind === "var" && !this.inlineReturnTarget;
          if (!atRoot) for (const bi of (d.id.type === "Identifier" ? [d.id] : d.id.type === "ObjectPattern" ? d.id.properties.map((p) => p.value) : d.id.elements.filter(Boolean))) if (!this.scopeStack[this.scopeStack.length - 1].has(bi.name)) this.scopeStack[this.scopeStack.length - 1].set(bi.name, "__TDZ__");
          const declKey = (nm) => (atRoot ? this.resolveVar(nm) || this.declareVar(nm, true) : this.declareVar(nm, false));
          if (d.id.type === "ObjectPattern" || d.id.type === "ArrayPattern") {
            const isSelfInit = d.init?.type === "ThisExpression";
            const rhs = this.lowerExpr(d.init);
            this.bindDestructPattern(d.id, rhs, isSelfInit, declKey);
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
        stmt.expression._stmtVoid = true;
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
          const emitTailRet = (rex) => {
            if (!this.curBlock || this.isTerminated(this.curBlock)) return;
            if (this.isTbcTarget && !this.hasSelfCalls && rex.type === "ConditionalExpression") {
              const cond = this.lowerTestBool(rex.test);
              const preB = this.curBlock;
              const tB = this.fn.createBlock("ret_t"), fB = this.fn.createBlock("ret_f");
              tB.loopDepth = preB.loopDepth; fB.loopDepth = preB.loopDepth;
              this.fn.addEdge(preB, tB); this.fn.addEdge(preB, fB);
              this.fn.emit(preB, "Branch", [cond], { ifTrue: tB.id, ifFalse: fB.id });
              this.sealBlock(tB); this.sealBlock(fB);
              this.curBlock = tB; emitTailRet(rex.consequent);
              this.curBlock = fB; emitTailRet(rex.alternate);
              this.curBlock = null;
              return;
            }
            if (this.isTbcTarget && !this.hasSelfCalls && rex.type === "CallExpression") {
              rex._tailRetBoxed = true;
            }
            const v = this.lowerExpr(rex);
            if (!this.curBlock || this.isTerminated(this.curBlock)) return;
            this.sawValueReturn = true;
            const rArgs = [v];
            for (const mc of this.mutatedCaptureList) rArgs.push(this.readVariable(this.resolveVar(mc), this.curBlock));
            this.fn.emit(this.curBlock, "Return", rArgs);
          };
          emitTailRet(stmt.argument);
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
        const { hdrB, bodyB, stepB, exitB } = this.createLoopBlocks(preB, "for");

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
        const isDecl = stmt.left.type === "VariableDeclaration";
        const lhsId = isDecl ? stmt.left.declarations[0].id : stmt.left;
        const atRoot = isDecl && stmt.left.kind === "var" && !this.inlineReturnTarget;
        const declKey = (nm) => (atRoot ? this.resolveVar(nm) || this.declareVar(nm, true) : this.declareVar(nm, false));
        if (stmt._unrollLitForOf) {
          this.fn.emit(this.curBlock, "AssertStdIter", [], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED });
          const vals = stmt.right.elements.map((el) => this.lowerExpr(el));
          this.pushScope();
          let iterKey = null;
          const patKeys = new Map();
          if (lhsId.type === "Identifier") {
            iterKey = isDecl ? declKey(lhsId.name) : this.resolveVar(lhsId.name);
          } else {
            const bIds = lhsId.type === "ObjectPattern" ? lhsId.properties.map((p) => p.value) : lhsId.elements.filter(Boolean);
            for (const bi of bIds) patKeys.set(bi.name, declKey(bi.name));
          }
          const exitB = this.fn.createBlock("forof_lit_exit");
          exitB.loopDepth = this.curBlock.loopDepth;
          for (let ui = 0; ui < vals.length; ui++) {
            if (!this.curBlock || this.isTerminated(this.curBlock)) break;
            const stepB = ui + 1 < vals.length ? this.fn.createBlock(`forof_lit_${ui + 1}`) : exitB;
            stepB.loopDepth = this.curBlock.loopDepth;
            if (iterKey) this.writeVariable(iterKey, this.curBlock, vals[ui]);
            else this.bindDestructPattern(lhsId, vals[ui], false, (nm) => patKeys.get(nm));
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

        let iterVarKey = null;
        const patKeys = new Map();
        if (lhsId.type === "Identifier") {
          iterVarKey = isDecl ? declKey(lhsId.name) : this.resolveVar(lhsId.name);
          if (!iterVarKey) throw new Error("unresolved for-of target");
        } else {
          const bIds = lhsId.type === "ObjectPattern" ? lhsId.properties.map((p) => p.value) : lhsId.elements.filter(Boolean);
          for (const bi of bIds) patKeys.set(bi.name, declKey(bi.name));
        }

        const preB = this.curBlock;
        const { hdrB, bodyB, stepB, exitB } = this.createLoopBlocks(preB, "forof");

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
        if (iterVarKey) this.writeVariable(iterVarKey, bodyB, elemVal);
        else this.bindDestructPattern(lhsId, elemVal, false, (nm) => patKeys.get(nm));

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

  bindDestructPattern(pat, rhs, isSelfInit, getKey) {
    if (pat.type === "ObjectPattern") {
      for (const prop of pat.properties) {
        if (prop.computed) {
          const keyVid = this.lowerExpr(prop.key);
          const pv = this.fn.emit(this.curBlock, "GetDynProp", [rhs, keyVid], {}).id;
          this.writeVariable(getKey(prop.value.name), this.curBlock, pv);
        } else {
          const pName = prop.key.type === "Identifier" ? prop.key.name : String(prop.key.value);
          const pv = pName === "length"
            ? this.fn.emit(this.curBlock, "GetLen", [rhs], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED }).id
            : this.emitSelfProtoGetterOrProp(rhs, isSelfInit, pName);
          this.writeVariable(getKey(prop.value.name), this.curBlock, pv);
        }
      }
    } else if (pat.type === "ArrayPattern") {
      this.fn.emit(this.curBlock, "AssertStdIter", [rhs], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED });
      for (let ix = 0; ix < pat.elements.length; ix++) {
        const el = pat.elements[ix];
        if (!el) continue;
        const ev = this.fn.emit(this.curBlock, "GetElem", [rhs, this.emitConstNum(this.curBlock, ix)]).id;
        this.writeVariable(getKey(el.name), this.curBlock, ev);
      }
    }
  }

  lowerLocalInlineHelperCall(fnAst, argVids) {
    if (this._inlineDepth >= 5) throw new Error("local helper inline depth");
    this._inlineDepth++;
    this.pushScope();
    try {
      for (let i = 0; i < fnAst.params.length; i++) {
        const pKey = this.declareVar(fnAst.params[i].name, false);
        this.writeVariable(pKey, this.curBlock, argVids[i]);
      }
      if (fnAst.body.type !== "BlockStatement") {
        return this.lowerExpr(fnAst.body);
      }
      const inlExitB = this.fn.createBlock("linl_exit");
      inlExitB.loopDepth = this.curBlock.loopDepth;
      const retKey = this.declareVar("__linl_ret", false);
      const prevRetTgt = this.inlineReturnTarget;
      const prevCtrl = this.ctrlStack;
      const prevPending = this.pendingLabels;
      const tgt = { exitBlock: inlExitB, retVarKey: retKey, sawBareReturn: false, sawValReturn: false };
      this.inlineReturnTarget = tgt;
      this.ctrlStack = [];
      this.pendingLabels = null;
      try {
        for (const s of fnAst.body.body) {
          this.lowerStmt(s);
          if (!this.curBlock || this.isTerminated(this.curBlock)) break;
        }
        if (this.curBlock && !this.isTerminated(this.curBlock)) {
          if (tgt.sawValReturn) throw new Error("mixed value & fallthrough return in local helper");
          this.writeVariable(retKey, this.curBlock, this.emitConstNum(this.curBlock, 0));
          this.fn.addEdge(this.curBlock, inlExitB);
          this.fn.emit(this.curBlock, "Jump", [], { target: inlExitB.id });
        }
        if (tgt.sawBareReturn && tgt.sawValReturn) throw new Error("mixed bare & value return in local helper");
      } finally {
        this.ctrlStack = prevCtrl;
        this.pendingLabels = prevPending;
        this.inlineReturnTarget = prevRetTgt;
      }
      this.sealBlock(inlExitB);
      if (inlExitB.preds.length === 0) throw new Error("unreachable local helper exit");
      this.curBlock = inlExitB;
      return this.readVariable(retKey, inlExitB);
    } finally {
      this.popScope();
      this._inlineDepth--;
    }
  }

  lowerInlineSortCall(ex) {
    if (!this.isTbcTarget) throw new Error("sort requires TBC target");
    const seqId = this.lowerExpr(ex.callee.object);
    const cb = ex.arguments[0];
    this.fn.emit(this.curBlock, "AssertStdIter", [seqId], {
      initType: TypeKind.INT32,
      initOwn: OwnKind.UNBOXED,
    });
    const isArr = this.fn.emit(this.curBlock, "ArrayIsArray", [seqId], {
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    const arrokB = this.fn.createBlock("sort_arrok");
    const deoptB = this.fn.createBlock("sort_deopt");
    const baseD = this.curBlock.loopDepth;
    arrokB.loopDepth = baseD;
    deoptB.loopDepth = baseD;
    this.fn.addEdge(this.curBlock, arrokB);
    this.fn.addEdge(this.curBlock, deoptB);
    this.fn.emit(this.curBlock, "Branch", [isArr], { ifTrue: arrokB.id, ifFalse: deoptB.id });
    this.sealBlock(deoptB);
    this.sealBlock(arrokB);
    this.hasThrowDeopt = true;
    this.fn.emit(deoptB, "Deopt", [], { reason: "non_array_sort" });
    this.curBlock = arrokB;

    const n = this.fn.emit(arrokB, "GetLen", [seqId], {
      initType: TypeKind.INT32,
      initOwn: OwnKind.UNBOXED,
    }).id;
    const needSort = this.fn.emit(arrokB, "CmpOp", [n, this.emitConstNum(arrokB, 2)], {
      op: ">=",
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    const allocB = this.fn.createBlock("sort_alloc");
    const doneB = this.fn.createBlock("sort_done");
    allocB.loopDepth = baseD;
    doneB.loopDepth = baseD;
    this.fn.addEdge(arrokB, allocB);
    this.fn.addEdge(arrokB, doneB);
    this.fn.emit(arrokB, "Branch", [needSort], { ifTrue: allocB.id, ifFalse: doneB.id });
    this.sealBlock(allocB);

    this.curBlock = allocB;
    this.pushScope();
    const tmpSeq = this.fn.emit(allocB, "ArrAlloc", [n], {
      preSized: true,
      initType: SEQ_TYPE,
      initOwn: OwnKind.OWNED,
    }).id;
    const wKey = this.declareVar("__srt_w", false);
    this.writeVariable(wKey, allocB, this.emitConstNum(allocB, 1));

    const wHdrB = this.fn.createBlock("sort_whdr");
    const wBodyB = this.fn.createBlock("sort_wbody");
    const wStepB = this.fn.createBlock("sort_wstep");
    wHdrB.loopDepth = baseD + 1;
    wHdrB.isLoopHeader = true;
    wBodyB.loopDepth = baseD + 1;
    wStepB.loopDepth = baseD + 1;
    this.fn.addEdge(allocB, wHdrB);
    this.fn.emit(allocB, "Jump", [], { target: wHdrB.id });

    this.curBlock = wHdrB;
    const curW = this.readVariable(wKey, wHdrB);
    const wCond = this.fn.emit(wHdrB, "CmpOp", [curW, n], {
      op: "<",
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    this.fn.addEdge(wHdrB, wBodyB);
    this.fn.addEdge(wHdrB, doneB);
    this.fn.emit(wHdrB, "Branch", [wCond], { ifTrue: wBodyB.id, ifFalse: doneB.id });
    this.sealBlock(wBodyB);
    this.sealBlock(doneB);

    this.curBlock = wBodyB;
    const stepW = this.fn.emit(wBodyB, "BitOp", [curW, this.emitConstNum(wBodyB, 1)], {
      op: "<<",
      initType: TypeKind.INT32,
      initOwn: OwnKind.UNBOXED,
    }).id;
    const lKey = this.declareVar("__srt_l", false);
    this.writeVariable(lKey, wBodyB, this.emitConstNum(wBodyB, 0));

    const lHdrB = this.fn.createBlock("sort_lhdr");
    const lBodyB = this.fn.createBlock("sort_lbody");
    const lStepB = this.fn.createBlock("sort_lstep");
    lHdrB.loopDepth = baseD + 2;
    lHdrB.isLoopHeader = true;
    lBodyB.loopDepth = baseD + 2;
    lStepB.loopDepth = baseD + 2;
    this.fn.addEdge(wBodyB, lHdrB);
    this.fn.emit(wBodyB, "Jump", [], { target: lHdrB.id });

    this.curBlock = lHdrB;
    const curL = this.readVariable(lKey, lHdrB);
    const mid = this.fn.emit(lHdrB, "BinOp", [curL, curW], { op: "+" }).id;
    const lCond = this.fn.emit(lHdrB, "CmpOp", [mid, n], {
      op: "<",
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    this.fn.addEdge(lHdrB, lBodyB);
    this.fn.addEdge(lHdrB, wStepB);
    this.fn.emit(lHdrB, "Branch", [lCond], { ifTrue: lBodyB.id, ifFalse: wStepB.id });
    this.sealBlock(lBodyB);
    this.sealBlock(wStepB);

    this.curBlock = lBodyB;
    const rCand = this.fn.emit(lBodyB, "BinOp", [curL, stepW], { op: "+" }).id;
    const rLt = this.fn.emit(lBodyB, "CmpOp", [rCand, n], {
      op: "<",
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    const rKey = this.declareVar("__srt_r", false);
    const rThenB = this.fn.createBlock("sort_rthen");
    const rElseB = this.fn.createBlock("sort_relse");
    const rJoinB = this.fn.createBlock("sort_rjoin");
    rThenB.loopDepth = baseD + 2;
    rElseB.loopDepth = baseD + 2;
    rJoinB.loopDepth = baseD + 2;
    this.fn.addEdge(lBodyB, rThenB);
    this.fn.addEdge(lBodyB, rElseB);
    this.fn.emit(lBodyB, "Branch", [rLt], { ifTrue: rThenB.id, ifFalse: rElseB.id });
    this.sealBlock(rThenB);
    this.writeVariable(rKey, rThenB, rCand);
    this.fn.addEdge(rThenB, rJoinB);
    this.fn.emit(rThenB, "Jump", [], { target: rJoinB.id });
    this.sealBlock(rElseB);
    this.writeVariable(rKey, rElseB, n);
    this.fn.addEdge(rElseB, rJoinB);
    this.fn.emit(rElseB, "Jump", [], { target: rJoinB.id });
    this.sealBlock(rJoinB);

    this.curBlock = rJoinB;
    const right = this.readVariable(rKey, rJoinB);
    const cKey = this.declareVar("__srt_c", false);
    this.writeVariable(cKey, rJoinB, curL);
    const cHdrB = this.fn.createBlock("sort_chdr");
    const cBodyB = this.fn.createBlock("sort_cbody");
    const mInitB = this.fn.createBlock("sort_minit");
    cHdrB.loopDepth = baseD + 3;
    cHdrB.isLoopHeader = true;
    cBodyB.loopDepth = baseD + 3;
    mInitB.loopDepth = baseD + 2;
    this.fn.addEdge(rJoinB, cHdrB);
    this.fn.emit(rJoinB, "Jump", [], { target: cHdrB.id });

    this.curBlock = cHdrB;
    const curC = this.readVariable(cKey, cHdrB);
    const cCond = this.fn.emit(cHdrB, "CmpOp", [curC, right], {
      op: "<",
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    this.fn.addEdge(cHdrB, cBodyB);
    this.fn.addEdge(cHdrB, mInitB);
    this.fn.emit(cHdrB, "Branch", [cCond], { ifTrue: cBodyB.id, ifFalse: mInitB.id });
    this.sealBlock(cBodyB);
    this.sealBlock(mInitB);

    this.curBlock = cBodyB;
    const cEl = this.fn.emit(cBodyB, "GetElem", [seqId, curC], { _matchSeqElem: true }).id;
    this.fn.emit(cBodyB, "SetElem", [tmpSeq, curC, cEl]);
    const nxtC = this.fn.emit(cBodyB, "BinOp", [curC, this.emitConstNum(cBodyB, 1)], { op: "+" }).id;
    this.writeVariable(cKey, cBodyB, nxtC);
    this.fn.addEdge(cBodyB, cHdrB);
    this.fn.emit(cBodyB, "Jump", [], { target: cHdrB.id });
    this.sealBlock(cHdrB);

    this.curBlock = mInitB;
    const iKey = this.declareVar("__srt_i", false);
    const jKey = this.declareVar("__srt_j", false);
    const kKey = this.declareVar("__srt_k", false);
    this.writeVariable(iKey, mInitB, curL);
    this.writeVariable(jKey, mInitB, mid);
    this.writeVariable(kKey, mInitB, curL);
    const mHdrB = this.fn.createBlock("sort_mhdr");
    const mChkJB = this.fn.createBlock("sort_mchkj");
    const mBodyB = this.fn.createBlock("sort_mbody");
    const tHdrB = this.fn.createBlock("sort_thdr");
    mHdrB.loopDepth = baseD + 3;
    mHdrB.isLoopHeader = true;
    mChkJB.loopDepth = baseD + 3;
    mBodyB.loopDepth = baseD + 3;
    tHdrB.loopDepth = baseD + 3;
    tHdrB.isLoopHeader = true;
    this.fn.addEdge(mInitB, mHdrB);
    this.fn.emit(mInitB, "Jump", [], { target: mHdrB.id });

    this.curBlock = mHdrB;
    const curI = this.readVariable(iKey, mHdrB);
    const iCond = this.fn.emit(mHdrB, "CmpOp", [curI, mid], {
      op: "<",
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    this.fn.addEdge(mHdrB, mChkJB);
    this.fn.addEdge(mHdrB, tHdrB);
    this.fn.emit(mHdrB, "Branch", [iCond], { ifTrue: mChkJB.id, ifFalse: tHdrB.id });
    this.sealBlock(mChkJB);

    this.curBlock = mChkJB;
    const curJ = this.readVariable(jKey, mChkJB);
    const jCond = this.fn.emit(mChkJB, "CmpOp", [curJ, right], {
      op: "<",
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    this.fn.addEdge(mChkJB, mBodyB);
    this.fn.addEdge(mChkJB, tHdrB);
    this.fn.emit(mChkJB, "Branch", [jCond], { ifTrue: mBodyB.id, ifFalse: tHdrB.id });
    this.sealBlock(mBodyB);

    this.curBlock = mBodyB;
    const elA = this.fn.emit(mBodyB, "GetElem", [tmpSeq, curI]).id;
    const elB = this.fn.emit(mBodyB, "GetElem", [tmpSeq, curJ]).id;
    const uNull = this.fn.emit(mBodyB, "ConstNull", [], {
      initType: NULL_TYPE,
      initOwn: OwnKind.BORROWED,
      isUndef: true,
    }).id;
    const isUA = this.fn.emit(mBodyB, "CmpOp", [elA, uNull], {
      op: "===",
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    const udAB = this.fn.createBlock("sort_uda");
    const okAB = this.fn.createBlock("sort_oka");
    udAB.loopDepth = baseD + 3;
    okAB.loopDepth = baseD + 3;
    this.fn.addEdge(mBodyB, udAB);
    this.fn.addEdge(mBodyB, okAB);
    this.fn.emit(mBodyB, "Branch", [isUA], { ifTrue: udAB.id, ifFalse: okAB.id });
    this.sealBlock(udAB);
    this.fn.emit(udAB, "Deopt", [], { reason: "sort_undef_a" });
    this.sealBlock(okAB);

    this.curBlock = okAB;
    const isUB = this.fn.emit(okAB, "CmpOp", [elB, uNull], {
      op: "===",
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    const udBB = this.fn.createBlock("sort_udb");
    const okBB = this.fn.createBlock("sort_okb");
    udBB.loopDepth = baseD + 3;
    okBB.loopDepth = baseD + 3;
    this.fn.addEdge(okAB, udBB);
    this.fn.addEdge(okAB, okBB);
    this.fn.emit(okAB, "Branch", [isUB], { ifTrue: udBB.id, ifFalse: okBB.id });
    this.sealBlock(udBB);
    this.fn.emit(udBB, "Deopt", [], { reason: "sort_undef_b" });
    this.sealBlock(okBB);

    this.curBlock = okBB;
    const cbExitB = this.fn.createBlock("sort_cbexit");
    cbExitB.loopDepth = baseD + 3;
    this.pushScope();
    const pA = this.declareVar(cb.params[0].name, false);
    const pB = this.declareVar(cb.params[1].name, false);
    this.writeVariable(pA, okBB, elA);
    this.writeVariable(pB, okBB, elB);
    const cbRetKey = this.declareVar("__srt_cbret", false);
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
        throw new Error("sort comparator missing return");
      }
      if (tgt.sawBareReturn) throw new Error("sort comparator bare return");
    }
    this.popScope();
    this.sealBlock(cbExitB);
    if (cbExitB.preds.length === 0) throw new Error("unreachable sort comparator exit");

    this.curBlock = cbExitB;
    const cmpVal = this.readVariable(cbRetKey, cbExitB);
    const curK = this.readVariable(kKey, cbExitB);
    const takeRight = this.fn.emit(cbExitB, "CmpOp", [cmpVal, this.emitConstNum(cbExitB, 0)], {
      op: ">",
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    const takeRB = this.fn.createBlock("sort_taker");
    const takeLB = this.fn.createBlock("sort_takel");
    const mNextB = this.fn.createBlock("sort_mnext");
    takeRB.loopDepth = baseD + 3;
    takeLB.loopDepth = baseD + 3;
    mNextB.loopDepth = baseD + 3;
    this.fn.addEdge(cbExitB, takeRB);
    this.fn.addEdge(cbExitB, takeLB);
    this.fn.emit(cbExitB, "Branch", [takeRight], { ifTrue: takeRB.id, ifFalse: takeLB.id });
    this.sealBlock(takeRB);
    this.fn.emit(takeRB, "SetElem", [seqId, curK, elB]);
    this.writeVariable(
      jKey,
      takeRB,
      this.fn.emit(takeRB, "BinOp", [curJ, this.emitConstNum(takeRB, 1)], { op: "+" }).id
    );
    this.fn.addEdge(takeRB, mNextB);
    this.fn.emit(takeRB, "Jump", [], { target: mNextB.id });

    this.sealBlock(takeLB);
    this.fn.emit(takeLB, "SetElem", [seqId, curK, elA]);
    this.writeVariable(
      iKey,
      takeLB,
      this.fn.emit(takeLB, "BinOp", [curI, this.emitConstNum(takeLB, 1)], { op: "+" }).id
    );
    this.fn.addEdge(takeLB, mNextB);
    this.fn.emit(takeLB, "Jump", [], { target: mNextB.id });

    this.sealBlock(mNextB);
    this.writeVariable(
      kKey,
      mNextB,
      this.fn.emit(mNextB, "BinOp", [curK, this.emitConstNum(mNextB, 1)], { op: "+" }).id
    );
    this.fn.addEdge(mNextB, mHdrB);
    this.fn.emit(mNextB, "Jump", [], { target: mHdrB.id });
    this.sealBlock(mHdrB);

    this.curBlock = tHdrB;
    const remI = this.readVariable(iKey, tHdrB);
    const tCond = this.fn.emit(tHdrB, "CmpOp", [remI, mid], {
      op: "<",
      initType: TypeKind.BOOL,
      initOwn: OwnKind.UNBOXED,
    }).id;
    const tBodyB = this.fn.createBlock("sort_tbody");
    tBodyB.loopDepth = baseD + 3;
    this.fn.addEdge(tHdrB, tBodyB);
    this.fn.addEdge(tHdrB, lStepB);
    this.fn.emit(tHdrB, "Branch", [tCond], { ifTrue: tBodyB.id, ifFalse: lStepB.id });
    this.sealBlock(tBodyB);
    this.sealBlock(lStepB);

    this.curBlock = tBodyB;
    const remK = this.readVariable(kKey, tBodyB);
    const tEl = this.fn.emit(tBodyB, "GetElem", [tmpSeq, remI], { _matchSeqElem: true }).id;
    this.fn.emit(tBodyB, "SetElem", [seqId, remK, tEl]);
    this.writeVariable(
      iKey,
      tBodyB,
      this.fn.emit(tBodyB, "BinOp", [remI, this.emitConstNum(tBodyB, 1)], { op: "+" }).id
    );
    this.writeVariable(
      kKey,
      tBodyB,
      this.fn.emit(tBodyB, "BinOp", [remK, this.emitConstNum(tBodyB, 1)], { op: "+" }).id
    );
    this.fn.addEdge(tBodyB, tHdrB);
    this.fn.emit(tBodyB, "Jump", [], { target: tHdrB.id });
    this.sealBlock(tHdrB);

    this.curBlock = lStepB;
    this.writeVariable(
      lKey,
      lStepB,
      this.fn.emit(lStepB, "BinOp", [curL, stepW], { op: "+" }).id
    );
    this.fn.addEdge(lStepB, lHdrB);
    this.fn.emit(lStepB, "Jump", [], { target: lHdrB.id });
    this.sealBlock(lHdrB);

    this.curBlock = wStepB;
    this.writeVariable(wKey, wStepB, stepW);
    this.fn.addEdge(wStepB, wHdrB);
    this.fn.emit(wStepB, "Jump", [], { target: wHdrB.id });
    this.sealBlock(wHdrB);

    this.popScope();
    this.curBlock = doneB;
    return seqId;
  }

  lowerInlineHofCall(ex) {
    if (ex.callee.object.type === "ThisExpression") {
      throw new Error("this.hof custom collection receiver");
    }
    const method = ex.callee.property.name;
    if (method === "sort") return this.lowerInlineSortCall(ex);
    if ((method === "map" || method === "filter") && (!this.isTbcTarget || this.bundleOopInfo?.arraySubclasses?.size > 0)) {
      throw new Error("unsupported map/filter target");
    }
    const seqId = this.lowerExpr(ex.callee.object);
    this.fn.emit(this.curBlock, "AssertStdIter", [seqId], {
      initType: TypeKind.INT32,
      initOwn: OwnKind.UNBOXED,
    });
    if (method === "map" || method === "filter") {
      const isArr = this.fn.emit(this.curBlock, "ArrayIsArray", [seqId], { initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
      const okB = this.fn.createBlock(`hof_${method}_arrok`), deoptB = this.fn.createBlock(`hof_${method}_deopt`);
      okB.loopDepth = this.curBlock.loopDepth; deoptB.loopDepth = this.curBlock.loopDepth;
      this.fn.addEdge(this.curBlock, okB); this.fn.addEdge(this.curBlock, deoptB);
      this.fn.emit(this.curBlock, "Branch", [isArr], { ifTrue: okB.id, ifFalse: deoptB.id });
      this.sealBlock(deoptB); this.sealBlock(okB);
      this.hasThrowDeopt = true;
      this.fn.emit(deoptB, "Deopt", [], { reason: "non_array_hof" });
      this.curBlock = okB;
    }
    const cb = ex.arguments[0];
    const initVal = method === "reduce" ? this.lowerExpr(ex.arguments[1]) : null;

    this.pushScope();
    const idxKey = this.declareVar("__hof_i", false);
    this.writeVariable(idxKey, this.curBlock, this.emitConstNum(this.curBlock, 0));

    // Snapshot length once before loop per ECMA-262 Array.prototype.{forEach,reduce,every,some,map,filter,find,findIndex}
    const snapLen = this.fn.emit(this.curBlock, "GetLen", [seqId], {
      initType: TypeKind.INT32,
      initOwn: OwnKind.UNBOXED,
    }).id;

    const resKey = this.declareVar("__hof_res", false);
    let outSeq = null;
    let outLenKey = null;
    if (method === "reduce") {
      this.writeVariable(resKey, this.curBlock, initVal);
    } else if (method === "map") {
      this.hasThrowDeopt = true;
      outSeq = this.fn.emit(this.curBlock, "ArrAlloc", [snapLen], { preSized: true, initType: SEQ_TYPE, initOwn: OwnKind.OWNED }).id;
      this.writeVariable(resKey, this.curBlock, outSeq);
    } else if (method === "filter") {
      this.hasThrowDeopt = true;
      outSeq = this.fn.emit(this.curBlock, "ArrAlloc", [], { initType: SEQ_TYPE, initOwn: OwnKind.OWNED }).id;
      outLenKey = this.declareVar("__hof_olen", false);
      this.writeVariable(outLenKey, this.curBlock, this.emitConstNum(this.curBlock, 0));
      this.writeVariable(resKey, this.curBlock, outSeq);
    } else if (method === "findIndex") {
      this.writeVariable(resKey, this.curBlock, this.emitConstNum(this.curBlock, -1));
    } else if (method === "find") {
      const u = this.fn.emit(this.curBlock, "ConstUndef", [], { initType: TypeKind.ANY_JS }).id;
      this.undefIds.add(u);
      this.writeVariable(resKey, this.curBlock, u);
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
      if (cb.params.length >= 1) {
        const pEl = this.declareVar(cb.params[0].name, false);
        this.writeVariable(pEl, bodyB, elemVal);
      }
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
        if (method === "reduce" || method === "map") throw new Error("hof callback missing return");
        this.writeVariable(cbRetKey, this.curBlock, this.emitConstNum(this.curBlock, 0));
        this.fn.addEdge(this.curBlock, cbExitB);
        this.fn.emit(this.curBlock, "Jump", [], { target: cbExitB.id });
      }
      if ((method === "reduce" || method === "map") && tgt.sawBareReturn) {
        throw new Error("hof callback bare return");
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
    } else if (method === "map") {
      this.fn.emit(cbExitB, "SetElem", [outSeq, curIdx, cbVal]);
      this.fn.addEdge(cbExitB, stepB);
      this.fn.emit(cbExitB, "Jump", [], { target: stepB.id });
    } else if (method === "filter") {
      const keepB = this.fn.createBlock("hof_filter_keep");
      keepB.loopDepth = d;
      this.fn.addEdge(cbExitB, keepB);
      this.fn.addEdge(cbExitB, stepB);
      this.fn.emit(cbExitB, "Branch", [cbVal], { ifTrue: keepB.id, ifFalse: stepB.id });
      this.sealBlock(keepB);
      const curOlen = this.readVariable(outLenKey, keepB);
      this.fn.emit(keepB, "SetElem", [outSeq, curOlen, elemVal]);
      const nxtOlen = this.fn.emit(keepB, "BinOp", [curOlen, this.emitConstNum(keepB, 1)], { op: "+" }).id;
      this.writeVariable(outLenKey, keepB, nxtOlen);
      this.fn.addEdge(keepB, stepB);
      this.fn.emit(keepB, "Jump", [], { target: stepB.id });
    } else if (method === "findIndex" || method === "find") {
      const foundB = this.fn.createBlock(`hof_${method}_found`);
      foundB.loopDepth = d;
      this.fn.addEdge(cbExitB, foundB);
      this.fn.addEdge(cbExitB, stepB);
      this.fn.emit(cbExitB, "Branch", [cbVal], { ifTrue: foundB.id, ifFalse: stepB.id });
      this.sealBlock(foundB);
      this.writeVariable(resKey, foundB, method === "findIndex" ? curIdx : elemVal);
      this.fn.addEdge(foundB, exitB);
      this.fn.emit(foundB, "Jump", [], { target: exitB.id });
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
          return this.getCachedScriptGlobalVid(ex.name);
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
            const isSymKey = Boolean(this.isTbcTarget && ex.left.property.type === "Identifier" &&
              !this.localDecls.has(ex.left.property.name) && this.outerConsts?._symbols?.has(ex.left.property.name));
            const cur =
              ex.operator !== "="
                ? this.fn.emit(this.curBlock, isSymKey ? "GetDynProp" : "GetElem", [obj, idx]).id
                : null;
            let rhs = this.lowerExpr(ex.right);
            if (ex.operator !== "=") {
              rhs = this.lowerBinaryOp(ex.operator.slice(0, -1), cur, rhs);
            }
            this.fn.emit(this.curBlock, isSymKey ? "SetDynProp" : "SetElem", [obj, idx, rhs]);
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
          let notNull;
          const npInfo = (ex.left.type === "Identifier" && this.nullishParamInfo.has(ex.left.name))
            ? this.nullishParamInfo.get(ex.left.name) : null;
          if (npInfo && this.resolveVar(ex.left.name) === npInfo.key && lVal === npInfo.pid) {
            notNull = npInfo.npId;
          } else {
            const nullId = this.fn.emit(lBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED }).id;
            notNull = this.fn.emit(lBlock, "CmpOp", [lVal, nullId], {
              op: this.isTbcTarget ? "!=" : "!==", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED,
            }).id;
          }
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
        const baseDepthL = this.curBlock.loopDepth;
        const rhsB = this.fn.createBlock("logic_rhs");
        const joinB = this.fn.createBlock("logic_join");
        rhsB.loopDepth = baseDepthL;
        joinB.loopDepth = baseDepthL;
        const l = (ex.operator === "||" && ex.left.type === "ChainExpression" && ex.left._chainMode === "or_lhs")
          ? this.lowerChainStepsToTarget(ex.left, rhsB)
          : this.lowerExpr(ex.left);
        const preB = this.curBlock;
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
        if (ex._chainMode !== "bool" && ex._chainMode !== "value") throw new Error("non-bool ChainExpression");
        const isValChain = ex._chainMode === "value";
        const baseDepth = this.curBlock.loopDepth;
        const shortB = this.fn.createBlock(isValChain ? "chain_undef" : "chain_false");
        const joinB = this.fn.createBlock("chain_join");
        shortB.loopDepth = baseDepth;
        joinB.loopDepth = baseDepth;
        const cVal = this.lowerChainStepsToTarget(ex, shortB);
        const okEnd = this.curBlock;
        let okVal = cVal;
        if (!isValChain) {
          const neg1 = this.fn.emit(okEnd, "UnaryOp", [cVal], { op: "!", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
          okVal = this.fn.emit(okEnd, "UnaryOp", [neg1], { op: "!", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
        }
        this.fn.addEdge(okEnd, joinB);
        this.fn.emit(okEnd, "Jump", [], { target: joinB.id });
        this.sealBlock(shortB);
        if (shortB.preds.length === 0) {
          this.sealBlock(joinB);
          this.curBlock = joinB;
          return okVal;
        }
        let fVal;
        if (isValChain) {
          fVal = this.fn.emit(shortB, "ConstUndef", [], { initType: TypeKind.ANY_JS }).id;
          this.undefIds.add(fVal);
        } else {
          fVal = this.fn.emit(shortB, "ConstBool", [], { value: false, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
        }
        this.fn.addEdge(shortB, joinB);
        this.fn.emit(shortB, "Jump", [], { target: joinB.id });
        this.sealBlock(joinB);
        this.curBlock = joinB;
        const phi = this.fn.emitPhi(joinB, isValChain ? "chain_v" : "chain_b");
        phi.extra.incomings.set(okEnd.id, okVal);
        phi.extra.incomings.set(shortB.id, fVal);
        phi.args = [okVal, fVal];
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
        if (ex.callee.type !== "Identifier") {
          throw new Error("unsupported NewExpression");
        }
        const cName = ex.callee.name;
        const hasVar = Boolean(this.resolveVar(cName));
        if (!hasVar && this.taAliases.has(cName) && (ex.arguments.length === 1 || (this.isTbcTarget && ex.arguments.length === 0))) {
          const taKind = this.taAliases.get(cName);
          const argId = ex.arguments.length === 1 ? this.lowerExpr(ex.arguments[0]) : this.emitConstNum(this.curBlock, 0);
          this.hasThrowDeopt = true;
          return this.fn.emit(this.curBlock, "NewTypedArray", [argId], {
            taKind,
            initType: SEQ_TYPE,
            initOwn: OwnKind.OWNED,
          }).id;
        }
        if (!hasVar && cName === "Array" && (ex.arguments.length === 0 || (this.isTbcTarget && ex.arguments.length === 1))) {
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
        if (this.isTbcTarget && this.bundleOopInfo?.arraySubclasses.has(cName) && this.canRefCtorInCaller(cName) && ex.arguments.length === 0) {
          const ctorVid = this.getCtorRefVid(cName);
          if (ctorVid !== null) {
            this.hasThrowDeopt = true;
            return this.fn.emit(this.curBlock, "ArrAlloc", [ctorVid], {
              isSubArray: true,
              initType: SEQ_TYPE,
              initOwn: OwnKind.OWNED,
            }).id;
          }
        }
        const ctInfo = this.bundleOopInfo?.ctors.get(cName);
        if (ctInfo && this.canRefCtorInCaller(cName) && ex.arguments.length <= ctInfo.params.length) {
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
          if (!this.resolveVar(ex.object.name) && this.outerConsts?._enumProps?.get(ex.object.name)?.has(ex.property.name)) {
            const ev = this.outerConsts._enumProps.get(ex.object.name).get(ex.property.name);
            if (typeof ev === "string") return this.emitConstStr(this.curBlock, ev);
            if (typeof ev === "boolean") return this.fn.emit(this.curBlock, "ConstBool", [], { value: ev, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
            return this.emitConstNum(this.curBlock, ev);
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
          if (ex.object.type === "ThisExpression") {
            return this.emitSelfProtoGetterOrProp(obj, true, pName);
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
          const isSymKey = Boolean(this.isTbcTarget && ex.property.type === "Identifier" &&
            !this.localDecls.has(ex.property.name) && this.outerConsts?._symbols?.has(ex.property.name));
          return this.fn.emit(this.curBlock, isSymKey ? "GetDynProp" : "GetElem", [obj, idx]).id;
        }
        throw new Error("unsupported member");
      }
      case "CallExpression": {
        // 1. Inline HOF Loop Fusion (.reduce / .forEach / .every / .some)
        if (isRecognizedInlineHofCall(ex, this.bundleOopInfo)) return this.lowerInlineHofCall(ex);
        const evalArgs = () => ex.arguments.map((a) => { if (a.type === "SpreadElement") throw new Error("spread arg"); return this.lowerExpr(a); });
        if (ex.callee.type === "Identifier" && this.localInlineHelpers.has(ex.callee.name)) {
          return this.lowerLocalInlineHelperCall(this.localInlineHelpers.get(ex.callee.name), evalArgs());
        }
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
            if (ex.callee.object.type === "Identifier" && this.canRefCtorInCaller(ex.callee.object.name)) {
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
        // 8b. P1-2 & Wave 4 (TBC): Builtin Number.prototype.toString(radix), Map.prototype.get/has/set & Set.prototype.has/add
        if (this.isTbcTarget && ex.callee.type === "MemberExpression" && !ex.callee.computed &&
            ex.callee.property.type === "Identifier" && ex.callee.object.type !== "Super" &&
            !(ex.callee.object.type === "Identifier" && (BUILTIN_GLOBALS.has(ex.callee.object.name) || ex.callee.object.name === "Reflect") && !this.resolveVar(ex.callee.object.name)) &&
            !ex.arguments.some((a) => a.type === "SpreadElement")) {
          const m = ex.callee.property.name;
          if (m === "pop" && ex.arguments.length === 0 &&
              !this.bundleOopInfo?.methodsByName.has("pop") && !this.bundleOopInfo?.kernelMethodRetTy.has("pop")) {
            const sObj = this.lowerExpr(ex.callee.object);
            this.fn.emit(this.curBlock, "AssertStdIter", [sObj], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED });
            const isArr = this.fn.emit(this.curBlock, "ArrayIsArray", [sObj], { initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
            const okB = this.fn.createBlock("pop_arrok"), deoptB = this.fn.createBlock("pop_deopt");
            const ld = this.curBlock.loopDepth;
            okB.loopDepth = ld; deoptB.loopDepth = ld;
            this.fn.addEdge(this.curBlock, okB); this.fn.addEdge(this.curBlock, deoptB);
            this.fn.emit(this.curBlock, "Branch", [isArr], { ifTrue: okB.id, ifFalse: deoptB.id });
            this.sealBlock(deoptB); this.sealBlock(okB);
            this.hasThrowDeopt = true;
            this.fn.emit(deoptB, "Deopt", [], { reason: "non_array_pop" });
            this.curBlock = okB;
            const curLen = this.fn.emit(okB, "GetLen", [sObj], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED }).id;
            const hasEl = this.fn.emit(okB, "CmpOp", [curLen, this.emitConstNum(okB, 0)], {
              op: ">", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED,
            }).id;
            if (ex._stmtVoid) {
              const doB = this.fn.createBlock("pop_do"), joinB = this.fn.createBlock("pop_vjoin");
              doB.loopDepth = ld; joinB.loopDepth = ld;
              this.fn.addEdge(okB, doB); this.fn.addEdge(okB, joinB);
              this.fn.emit(okB, "Branch", [hasEl], { ifTrue: doB.id, ifFalse: joinB.id });
              this.sealBlock(doB);
              const lastIdx = this.fn.emit(doB, "BinOp", [curLen, this.emitConstNum(doB, 1)], { op: "-" }).id;
              this.fn.emit(doB, "SetElem", [sObj, lastIdx, lastIdx], { isPop: true });
              this.fn.addEdge(doB, joinB);
              this.fn.emit(doB, "Jump", [], { target: joinB.id });
              this.sealBlock(joinB);
              this.curBlock = joinB;
              return this.emitConstNum(joinB, 0);
            }
            const neB = this.fn.createBlock("pop_ne"), empB = this.fn.createBlock("pop_emp"), joinB = this.fn.createBlock("pop_join");
            neB.loopDepth = ld; empB.loopDepth = ld; joinB.loopDepth = ld;
            this.fn.addEdge(okB, neB); this.fn.addEdge(okB, empB);
            this.fn.emit(okB, "Branch", [hasEl], { ifTrue: neB.id, ifFalse: empB.id });
            this.sealBlock(neB);
            const lastIdx = this.fn.emit(neB, "BinOp", [curLen, this.emitConstNum(neB, 1)], { op: "-" }).id;
            const elVal = this.fn.emit(neB, "GetElem", [sObj, lastIdx]).id;
            this.fn.emit(neB, "SetElem", [sObj, lastIdx, lastIdx], { isPop: true });
            this.fn.addEdge(neB, joinB);
            this.fn.emit(neB, "Jump", [], { target: joinB.id });
            this.sealBlock(empB);
            const uVal = this.fn.emit(empB, "ConstUndef", [], {
              initType: TypeKind.ANY_JS,
              _fromEmptyPop: true,
              _popNeBlockId: neB.id,
              _popEmpBlockId: empB.id,
              _popJoinBlockId: joinB.id,
              _popElVid: elVal,
            }).id;
            this.undefIds.add(uVal);
            this.fn.addEdge(empB, joinB);
            this.fn.emit(empB, "Jump", [], { target: joinB.id });
            this.sealBlock(joinB);
            this.curBlock = joinB;
            const phi = this.fn.emitPhi(joinB, "pop_val");
            phi.extra.incomings.set(neB.id, elVal);
            phi.extra.incomings.set(empB.id, uVal);
            phi.args = [elVal, uVal];
            return phi.id;
          }
          if (m === "slice" && !ex._stmtVoid && ex.arguments.length === 0 &&
              !this.bundleOopInfo?.methodsByName.has("slice") && !this.bundleOopInfo?.kernelMethodRetTy.has("slice") &&
              !(this.bundleOopInfo?.arraySubclasses?.size > 0)) {
            const sObj = this.lowerExpr(ex.callee.object);
            this.fn.emit(this.curBlock, "AssertStdIter", [sObj], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED });
            const isArr = this.fn.emit(this.curBlock, "ArrayIsArray", [sObj], { initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
            const okB = this.fn.createBlock("slc_arrok"), deoptB = this.fn.createBlock("slc_deopt");
            const ld = this.curBlock.loopDepth;
            okB.loopDepth = ld; deoptB.loopDepth = ld;
            this.fn.addEdge(this.curBlock, okB); this.fn.addEdge(this.curBlock, deoptB);
            this.fn.emit(this.curBlock, "Branch", [isArr], { ifTrue: okB.id, ifFalse: deoptB.id });
            this.sealBlock(deoptB); this.sealBlock(okB);
            this.hasThrowDeopt = true;
            this.fn.emit(deoptB, "Deopt", [], { reason: "non_array_slice" });
            this.curBlock = okB;
            const snapLen = this.fn.emit(okB, "GetLen", [sObj], { initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED }).id;
            const outSeq = this.fn.emit(okB, "ArrAlloc", [snapLen], { preSized: true, initType: SEQ_TYPE, initOwn: OwnKind.OWNED }).id;
            this.pushScope();
            const idxKey = this.declareVar("__slc_i", false);
            this.writeVariable(idxKey, okB, this.emitConstNum(okB, 0));
            const hdrB = this.fn.createBlock("slc_hdr"), bodyB = this.fn.createBlock("slc_body"), exitB = this.fn.createBlock("slc_exit");
            hdrB.loopDepth = ld + 1; hdrB.isLoopHeader = true;
            bodyB.loopDepth = ld + 1; exitB.loopDepth = ld;
            this.fn.addEdge(okB, hdrB);
            this.fn.emit(okB, "Jump", [], { target: hdrB.id });
            this.curBlock = hdrB;
            const curIdx = this.readVariable(idxKey, hdrB);
            const cond = this.fn.emit(hdrB, "CmpOp", [curIdx, snapLen], { op: "<", initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
            this.fn.addEdge(hdrB, bodyB); this.fn.addEdge(hdrB, exitB);
            this.fn.emit(hdrB, "Branch", [cond], { ifTrue: bodyB.id, ifFalse: exitB.id });
            this.sealBlock(bodyB); this.sealBlock(exitB);
            this.curBlock = bodyB;
            const el = this.fn.emit(bodyB, "GetElem", [sObj, curIdx], { _matchSeqElem: true }).id;
            this.fn.emit(bodyB, "SetElem", [outSeq, curIdx, el]);
            this.writeVariable(idxKey, bodyB, this.fn.emit(bodyB, "BinOp", [curIdx, this.emitConstNum(bodyB, 1)], { op: "+" }).id);
            this.fn.addEdge(bodyB, hdrB);
            this.fn.emit(bodyB, "Jump", [], { target: hdrB.id });
            this.sealBlock(hdrB);
            this.popScope();
            this.curBlock = exitB;
            return outSeq;
          }
          if (m === "join" && !ex._stmtVoid && ex.arguments.length <= 1 && !this.bundleOopInfo?.methodsByName.has("join")) {
            const aObj = this.lowerExpr(ex.callee.object);
            const sepVid = ex.arguments.length === 1 ? this.lowerExpr(ex.arguments[0]) : this.emitConstStr(this.curBlock, ",");
            this.hasThrowDeopt = true;
            return this.fn.emit(this.curBlock, "StrJoin", [aObj, sepVid], { initType: STR_TYPE, initOwn: OwnKind.BORROWED }).id;
          }
          if (ex.arguments.length === 1) {
            if (m === "toString" && !ex._stmtVoid && !this.bundleOopInfo?.methodsByName.has("toString")) {
              const nObj = this.lowerExpr(ex.callee.object);
              const rArg = this.lowerExpr(ex.arguments[0]);
              this.hasThrowDeopt = true;
              return this.fn.emit(this.curBlock, "StrRadix", [nObj, rArg], { initType: STR_TYPE, initOwn: OwnKind.BORROWED }).id;
            }
            if (m === "get" && !ex._stmtVoid && !this.bundleOopInfo?.methodsByName.has("get")) {
              const cObj = this.lowerExpr(ex.callee.object);
              const kArg = this.lowerExpr(ex.arguments[0]);
              this.hasThrowDeopt = true;
              return this.fn.emit(this.curBlock, "CollectionGet", [cObj, kArg], {}).id;
            }
            if (m === "has" && !ex._stmtVoid && !this.bundleOopInfo?.methodsByName.has("has")) {
              const cObj = this.lowerExpr(ex.callee.object);
              const kArg = this.lowerExpr(ex.arguments[0]);
              this.hasThrowDeopt = true;
              return this.fn.emit(this.curBlock, "CollectionHas", [cObj, kArg], { mode: 2, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
            }
            if (m === "add" && !this.bundleOopInfo?.methodsByName.has("add")) {
              const cObj = this.lowerExpr(ex.callee.object);
              const kArg = this.lowerExpr(ex.arguments[0]);
              this.hasThrowDeopt = true;
              return this.fn.emit(this.curBlock, "CollectionAdd", [cObj, kArg], {
                isVoid: Boolean(ex._stmtVoid),
                initType: ex._stmtVoid ? VOID_UNDEF : TypeKind.PLAIN_OBJ,
                initOwn: ex._stmtVoid ? OwnKind.UNBOXED : OwnKind.BORROWED,
              }).id;
            }
          } else if (ex.arguments.length === 2 && m === "set" && !this.bundleOopInfo?.methodsByName.has("set")) {
            const cObj = this.lowerExpr(ex.callee.object);
            const kArg = this.lowerExpr(ex.arguments[0]);
            const vArg = this.lowerExpr(ex.arguments[1]);
            this.hasThrowDeopt = true;
            return this.fn.emit(this.curBlock, "CollectionSet", [cObj, kArg, vArg], {
              isVoid: Boolean(ex._stmtVoid),
              initType: ex._stmtVoid ? VOID_UNDEF : TypeKind.PLAIN_OBJ,
              initOwn: ex._stmtVoid ? OwnKind.UNBOXED : OwnKind.BORROWED,
            }).id;
          }
        }
        // 9. Guarded cold callback branch (e.g. valueof !== void 0 or compareDefined(compare)) -> Transactional Deopt
        if (this.undefGuardDepth > 0) {
          this.hasThrowDeopt = true;
          this.fn.emit(this.curBlock, "Deopt", [], { reason: "guarded_opt_cb" });
          return this.emitConstNum(this.curBlock, 0);
        }
        // 10. P1-1 (TBC): State-Synchronizing External JS Call-Out (void statement or zero-deopt BOXED_ELEM tail return)
        if (this.isTbcTarget && Boolean(ex._stmtVoid || ex._tailRetBoxed) && !ex.arguments.some((a) => a.type === "SpreadElement") && ex.arguments.length <= 16) {
          const isVoidC = Boolean(ex._stmtVoid);
          const extraTy = isVoidC ? { initType: VOID_UNDEF } : { tailRetBoxed: true, initType: BOXED_ELEM, initOwn: OwnKind.BORROWED };
          if (ex.callee.type === "MemberExpression" && !ex.callee.computed &&
              ex.callee.property.type === "Identifier" && ex.callee.object.type !== "Super") {
            const recvVid = this.lowerExpr(ex.callee.object);
            const aVids = evalArgs();
            this.hasThrowDeopt = true;
            return this.fn.emit(this.curBlock, "CallJS", [recvVid, ...aVids], {
              prop: ex.callee.property.name,
              isPropCall: true,
              isVoid: isVoidC,
              ...extraTy,
            }).id;
          }
          if (ex.callee.type === "Identifier") {
            const fnVid = this.lowerExpr(ex.callee);
            const gVid = this.getGlobalObjVid();
            const aVids = evalArgs();
            this.hasThrowDeopt = true;
            return this.fn.emit(this.curBlock, "CallJS", [gVid, ...aVids, fnVid], {
              isPropCall: false,
              isVoid: isVoidC,
              ...extraTy,
            }).id;
          }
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

  resolveSelfProtoGetter(pName) {
    if (!this.isTbcTarget || !this.bundleOopInfo || this.enclosingClasses.length === 0) return null;
    const selfCls = this.enclosingClasses[this.enclosingClasses.length - 1];
    const gInfo = this.bundleOopInfo.resolvableGetters.get(selfCls)?.get(pName);
    if (!gInfo || gInfo.fnNode === this.fnNode) return null;
    if (this.localDecls.has(gInfo.ownerClass)) return null;
    if (!this.isAnyScriptGlobal(gInfo.ownerClass) && !this.fnNode._visibleLexBindings?.has(gInfo.ownerClass)) return null;
    return { helperName: `__get$${gInfo.ownerClass}$${gInfo.prop}`, ...gInfo };
  }

  emitSelfProtoGetterOrProp(recvVid, isSelfThis, pName) {
    if (isSelfThis && this.activeProtoGetters?.has(pName)) {
      const pg = this.protoGetterMap?.get(pName);
      if (pg && this.helperCaptureMap.has(pg.helperName) && this.canRefCtorInCaller(pg.ownerClass)) {
        const ctorVid = this.getCtorRefVid(pg.ownerClass);
        if (ctorVid !== null) {
          this.hasThrowDeopt = true;
          this.fn.emit(this.curBlock, "GuardProto", [recvVid, ctorVid], {
            ctorName: pg.ownerClass,
            method: pg.prop,
            isProtoGetter: true,
          });
          const gArgs = [recvVid];
          for (const capName of this.helperCaptureMap.get(pg.helperName)) {
            const cKey = this.resolveVar(capName);
            if (!cKey) throw new Error(`missing helper cap ${capName}`);
            gArgs.push(this.readVariable(cKey, this.curBlock));
          }
          return this.fn.emit(this.curBlock, "CallDirect", gArgs, { callee: pg.helperName }).id;
        }
      }
    }
    return this.emitGetPropWithHints(recvVid, pName);
  }

  emitGetPropWithHints(objVid, prop, extra = {}) {
    const hObj = Boolean(this.bundleOopInfo?.strictObjFields.has(prop));
    const hBool = !hObj && Boolean(this.bundleOopInfo?.strictBoolFields.has(prop));
    const hStr = !hObj && !hBool && Boolean(this.bundleOopInfo?.strictStrFields.has(prop));
    return this.fn.emit(this.curBlock, "GetProp", [objVid], {
      prop,
      ...(hObj ? { hintObj: true } : {}),
      ...(hBool ? { hintBool: true } : {}),
      ...(hStr ? { hintStr: true } : {}),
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

  getCachedScriptGlobalVid(name) {
    this.usedScriptGlobals.add(name);
    const isInvariant =
      this.isAnyScriptGlobal(name) &&
      !this.scriptGlobals?._mutated?.has(name) &&
      (this.bundleOopInfo?.allClassNames.has(name) ||
       this.outerConsts?._symbols?.has(name) ||
       this.scriptGlobals?._constLex?.has(name));
    if (isInvariant && this.fn?.blocks?.length > 0) {
      if (!this._entryGlobalVidCache) this._entryGlobalVidCache = new Map();
      if (this._entryGlobalVidCache.has(name)) return this._entryGlobalVidCache.get(name);
      const entry = this.fn.blocks[0];
      const baseOp = this.scriptGlobals?._lex?.has(name) ? "ConstGlobalLexObj" : "ConstGlobalObj";
      const emitIntoEntry = (op, args, extra) => {
        const prevLen = entry.instrs.length;
        const prevLast = prevLen > 0 ? entry.instrs[prevLen - 1] : null;
        const hasTerm = prevLast && (prevLast.op === "Branch" || prevLast.op === "Jump" || prevLast.op === "Return" || prevLast.op === "ReturnAgg" || prevLast.op === "Deopt");
        const ins = this.fn.emit(entry, op, args, extra);
        if (hasTerm) {
          entry.instrs.pop();
          entry.instrs.splice(prevLen - 1, 0, ins);
        }
        ins.blockId = entry.id;
        return ins.id;
      };
      const baseVid = emitIntoEntry(baseOp, [], {
        initType: TypeKind.PLAIN_OBJ,
        initOwn: OwnKind.BORROWED,
      });
      const hObj = Boolean(this.bundleOopInfo?.strictObjFields.has(name) || this.bundleOopInfo?.allClassNames.has(name));
      const hBool = !hObj && Boolean(this.bundleOopInfo?.strictBoolFields.has(name));
      const valVid = emitIntoEntry("GetProp", [baseVid], {
        prop: name,
        mustExist: true,
        ...(hObj ? { hintObj: true } : {}),
        ...(hBool ? { hintBool: true } : {}),
      });
      this._entryGlobalVidCache.set(name, valVid);
      return valVid;
    }
    return this.emitGetPropWithHints(this.getScriptGlobalBaseVid(name), name, { mustExist: true });
  }

  getCtorRefVid(ctorName) {
    const vKey = this.resolveVar(ctorName);
    if (vKey) return this.readVariable(vKey, this.curBlock);
    if (this.isAnyScriptGlobal(ctorName)) {
      return this.getCachedScriptGlobalVid(ctorName);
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
      case "LogicalExpression": {
        const l = this.evalInlineSubstExpr(nd.left, substMap, thisVid);
        const preB = this.curBlock;
        const rhsB = this.fn.createBlock("inl_lrhs"), joinB = this.fn.createBlock("inl_lj");
        rhsB.loopDepth = preB.loopDepth; joinB.loopDepth = preB.loopDepth;
        if (nd.operator === "&&") {
          this.fn.addEdge(preB, rhsB); this.fn.addEdge(preB, joinB);
          this.fn.emit(preB, "Branch", [l], { ifTrue: rhsB.id, ifFalse: joinB.id });
        } else {
          this.fn.addEdge(preB, joinB); this.fn.addEdge(preB, rhsB);
          this.fn.emit(preB, "Branch", [l], { ifTrue: joinB.id, ifFalse: rhsB.id });
        }
        this.sealBlock(rhsB);
        this.curBlock = rhsB;
        const r = this.evalInlineSubstExpr(nd.right, substMap, thisVid);
        const rhsEnd = this.curBlock;
        this.fn.addEdge(rhsEnd, joinB); this.fn.emit(rhsEnd, "Jump", [], { target: joinB.id });
        this.sealBlock(joinB);
        this.curBlock = joinB;
        const phi = this.fn.emitPhi(joinB, "inl_logic");
        phi.extra.incomings.set(preB.id, l); phi.extra.incomings.set(rhsEnd.id, r);
        phi.args = [l, r];
        return phi.id;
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
        if (!nd.computed && nd.object.type === "Identifier" && nd.property.type === "Identifier" &&
            !substMap.has(nd.object.name) && this.outerConsts?._enumProps?.get(nd.object.name)?.has(nd.property.name)) {
          const ev = this.outerConsts._enumProps.get(nd.object.name).get(nd.property.name);
          if (typeof ev === "string") return this.emitConstStr(this.curBlock, ev);
          if (typeof ev === "boolean") return this.fn.emit(this.curBlock, "ConstBool", [], { value: ev, initType: TypeKind.BOOL, initOwn: OwnKind.UNBOXED }).id;
          return this.emitConstNum(this.curBlock, ev);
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
        if (this.isTbcTarget && nd.callee.type === "Identifier" && this.bundleOopInfo?.arraySubclasses.has(nd.callee.name) &&
            nd.arguments.length === 0 && this.canRefCtorInCaller(nd.callee.name)) {
          const ctorVid = this.getCtorRefVid(nd.callee.name);
          if (ctorVid !== null) {
            this.hasThrowDeopt = true;
            return this.fn.emit(this.curBlock, "ArrAlloc", [ctorVid], { isSubArray: true, initType: SEQ_TYPE, initOwn: OwnKind.OWNED }).id;
          }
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

  bindInlineSubstParams(params, defaults, argVids, recvVid) {
    const subst = new Map();
    for (let i = 0; i < params.length; i++) {
      if (i < argVids.length) subst.set(params[i], argVids[i]);
      else if (defaults[i]) subst.set(params[i], this.evalInlineSubstExpr(defaults[i], subst, recvVid));
      else subst.set(params[i], this.fn.emit(this.curBlock, "ConstNull", [], { initType: NULL_TYPE, initOwn: OwnKind.BORROWED, isUndef: true }).id);
    }
    return subst;
  }

  lowerInlineConstructorFromVids(ctorName, ctInfo, argVids) {
    const ctorVid = this.getCtorRefVid(ctorName);
    if (ctorVid === null) throw new Error(`missing ctor ref ${ctorName}`);
    const prevCls = this.enclosingClasses;
    this.enclosingClasses = [...prevCls, ctorName];
    this._inlineDepth++;
    const fVals = [];
    try {
      const subst = this.bindInlineSubstParams(ctInfo.params, ctInfo.defaults, argVids, null);
      for (const f of ctInfo.fields) fVals.push(this.evalInlineSubstExpr(f.expr, subst, null));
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

  peekVarClassHint(varKey, block, seen, seenBlocks = new Set()) {
    if (!block) return null;
    const defs = this.currentDef.get(varKey);
    if (defs && defs.has(block.id)) {
      return this.inferReceiverClassHint(defs.get(block.id), seen, seenBlocks);
    }
    const bk = `${varKey}@${block.id}`;
    if (seenBlocks.has(bk)) return undefined;
    seenBlocks.add(bk);
    if (block.preds.length === 0) return null;
    let meet = undefined;
    for (const predId of block.preds) {
      const sc = this.peekVarClassHint(varKey, this.fn.blockById(predId), seen, seenBlocks);
      if (sc === null) return null;
      if (sc === undefined) continue;
      if (meet === undefined) meet = sc;
      else if (meet !== sc) return null;
    }
    return meet;
  }

  inferReceiverClassHint(vid, seen = new Set(), seenBlocks = new Set()) {
    if (seen.has(vid)) return undefined;
    seen.add(vid);
    const ins = this.fn.instrById.get(vid);
    if (!ins) return null;
    if (ins.op === "ObjAlloc") return ins.extra?.ctorName || null;
    if (ins.op === "Param" && ins.extra?.isThis && this.enclosingClasses.length > 0) {
      const cls = this.enclosingClasses[this.enclosingClasses.length - 1];
      if (cls && !this.bundleOopInfo?.subclassedClasses.has(cls)) return cls;
    }
    if (ins.op === "Phi") {
      let meet = undefined;
      if (ins.extra.incomings.size > 0) {
        for (const srcId of ins.extra.incomings.values()) {
          const sc = this.inferReceiverClassHint(srcId, seen, seenBlocks);
          if (sc === null) return null;
          if (sc === undefined) continue;
          if (meet === undefined) meet = sc;
          else if (meet !== sc) return null;
        }
        return meet || null;
      }
      const b = this.fn.blockById(ins.blockId);
      const varKey = ins.extra.varName;
      if (b && !b.sealed && varKey && b.preds.length > 0) {
        for (const predId of b.preds) {
          const sc = this.peekVarClassHint(varKey, this.fn.blockById(predId), seen, seenBlocks);
          if (sc === null) return null;
          if (sc === undefined) continue;
          if (meet === undefined) meet = sc;
          else if (meet !== sc) return null;
        }
        return meet || null;
      }
    }
    return null;
  }

  selectMonomorphicMethodCandidate(recvVid, mName, argc, hintNextProp) {
    const cands = this.bundleOopInfo?.methodsByName.get(mName);
    if (!cands || cands.length === 0) return null;
    const knownClass = this.inferReceiverClassHint(recvVid);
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
        return this.evalInlineSubstExpr(cand.inlineExpr, this.bindInlineSubstParams(cand.params, cand.defaults, argVids, recvVid), recvVid);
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

  const boxedProducers = new Set();
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "Deopt" || ins.op === "CallComparator" || ins.op === "CallSelf" || ins.op === "ObjAlloc" || ins.op === "ArrAlloc" || ins.op === "NewTypedArray" || ins.op === "ToStr" || ins.op === "StrRadix" || ins.op === "GuardProto" || ins.op === "CallMethodKernel" || ins.op === "CallJS" || ins.op === "CollectionGet" || ins.op === "CollectionHas" || ins.op === "CollectionAdd" || ins.op === "CollectionSet" || ins.op === "GetDynProp" || ins.op === "SetDynProp" || (ins.op === "GetProp" && ins.extra.mustExist)) hasDeopt = true;
      if (ins.op === "ConstStr" || ins.op === "StrFromCharCode" || ins.op === "StrRadix" || ins.op === "StrCharAt" || ins.op === "StrElemAt" || ins.op === "StrSlice" || ins.op === "StrSubstring" || ins.op === "ToStr") {
        strProducers.add(ins.id);
        strictStrProducers.add(ins.id);
      }
      if (ins.op === "ArrAlloc" || ins.op === "NewTypedArray") {
        elemSeqProducers.add(ins.id);
        if (ins.op === "ArrAlloc" && ins.extra.isSubArray && ins.args.length === 1) {
          objProducers.add(ins.args[0]);
        }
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
      } else if (ins.op === "CollectionGet" || ins.op === "CollectionHas" || ins.op === "CollectionAdd" || ins.op === "CollectionSet") {
        objProducers.add(ins.args[0]);
        if ((ins.op === "CollectionAdd" || ins.op === "CollectionSet") && !ins.extra.isVoid) {
          objProducers.add(ins.id);
        }
      } else if (ins.op === "GetDynProp") {
        objProducers.add(ins.args[0]);
        boxedProducers.add(ins.args[1]);
      } else if (ins.op === "SetDynProp") {
        objProducers.add(ins.args[0]);
        boxedProducers.add(ins.args[1]);
      } else if (ins.op === "CallJS") {
        objProducers.add(ins.args[0]);
        if (!ins.extra.isPropCall && ins.args.length >= 2) objProducers.add(ins.args[ins.args.length - 1]);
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
      } else if (ins.op === "StrJoin") {
        elemSeqProducers.add(ins.args[0]);
        strProducers.add(ins.args[1]);
        strProducers.add(ins.id);
        strictStrProducers.add(ins.id);
        for (const jb of fn.blocks) {
          for (const ji of jb.instrs) {
            if (!ji.dead && ji.op === "SetElem" && ji.args[0] === ins.args[0]) {
              boxedProducers.add(ji.args[2]);
            }
          }
        }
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
            else if (pt === TypeKind.PLAIN_OBJ) {
              if (fn.instrById.get(aid)?.op !== "ConstNull") objProducers.add(aid);
            } else if (pt === BOXED_ELEM) {
              boxedProducers.add(aid);
            }
          });
          if (cs.retType === TypeKind.PLAIN_OBJ) objProducers.add(ins.id);
          else if (cs.retType === STR_TYPE) strProducers.add(ins.id);
          else if (cs.retType === SEQ_TYPE) elemSeqProducers.add(ins.id);
          else if (cs.retType === BOXED_ELEM) boxedProducers.add(ins.id);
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
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead || ins.op !== "GetProp" || !ins.extra.hintStr) continue;
      if (objProducers.has(ins.id) || elemSeqProducers.has(ins.id)) continue;
      let scalarUse = false;
      for (const b2 of fn.blocks) {
        for (const u of b2.instrs) {
          if (u.dead || !u.args.includes(ins.id)) continue;
          if (["BinOpI32Wrap", "BitOp", "MathIntrinsic", "NumPred"].includes(u.op) ||
              (u.op === "BinOp" && u.extra.op !== "+") ||
              (u.op === "UnaryOp" && u.extra.op !== "!")) {
            scalarUse = true;
            break;
          }
        }
        if (scalarUse) break;
      }
      if (!scalarUse) strProducers.add(ins.id);
    }
  }

  // Bidirectional Phi category closure (propagates PLAIN_OBJ / STR_TYPE / SEQ_TYPE across loop Phis & ConstNull,
  // while sparing genuinely polymorphic TBC Phis whose incoming branches produce disjoint concrete categories!)
  const _tbcPolyPhiOk = Boolean(typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true);
  const isStrictScalarDef = (id) => {
    const di = fn.instrById.get(id);
    if (!di) return false;
    return ["ConstI32", "ConstF64", "ConstBool", "BinOpI32Wrap", "BitOp", "MathIntrinsic", "NumPred", "GetLen", "CharCodeAt", "StrCodePointAt", "StrIndexOf", "StrLastIndexOf", "StrStartsEnds", "ArrayIsArray", "CollectionHas", "CmpOp"].includes(di.op) ||
           (di.op === "UnaryOp" && di.extra.op === "!");
  };
  const isDisjointFromCat = (id, catSet) => {
    if (isStrictScalarDef(id)) return true;
    if (catSet === objProducers) return strProducers.has(id) || elemSeqProducers.has(id);
    if (catSet === strProducers || catSet === strictStrProducers) return objProducers.has(id) || elemSeqProducers.has(id);
    if (catSet === elemSeqProducers) return objProducers.has(id) || strProducers.has(id);
    return false;
  };
  let catChanged = true;
  let catIter = 0;
  while (catChanged && catIter++ < 16) {
    catChanged = false;
    for (const b of fn.blocks) {
      for (const phi of b.phis) {
        if (phi.dead) continue;
        const ids = [phi.id, ...phi.extra.incomings.values()];
        const nonNullIds = ids.filter((id) => {
          const op = fn.instrById.get(id)?.op;
          return op !== "ConstNull" && op !== "ConstUndef";
        });
        for (const catSet of [objProducers, strProducers, strictStrProducers, elemSeqProducers]) {
          if (ids.some((id) => catSet.has(id))) {
            if (_tbcPolyPhiOk && !catSet.has(phi.id) && nonNullIds.some((id) => id !== phi.id && isDisjointFromCat(id, catSet))) {
              continue;
            }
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
        if (ins.op === "BinOp" && ins.extra.op === "+") {
          const [ba, bc] = ins.args;
          if (strProducers.has(ba) || strProducers.has(bc)) {
            if (!strProducers.has(ins.id)) { strProducers.add(ins.id); catChanged = true; }
            for (const oid of [ba, bc]) {
              const oIns = fn.instrById.get(oid);
              if (oIns && oIns.op === "CollectionGet" && !strProducers.has(oid) && !objProducers.has(oid) && !elemSeqProducers.has(oid)) {
                strProducers.add(oid);
                oIns.extra._coercePrimStr = true;
                catChanged = true;
              }
            }
          }
          continue;
        }
        if (ins.op === "ToStr") {
          const oIns = fn.instrById.get(ins.args[0]);
          if (oIns && oIns.op === "CollectionGet" && !strProducers.has(oIns.id) && !objProducers.has(oIns.id) && !elemSeqProducers.has(oIns.id)) {
            strProducers.add(oIns.id);
            oIns.extra._coercePrimStr = true;
            catChanged = true;
          }
          continue;
        }
        if (ins.op !== "CmpOp") continue;
        const [a, c] = ins.args;
        const ia = fn.instrById.get(a);
        const ic = fn.instrById.get(c);
        if (strProducers.has(a) && ic?.op !== "ConstNull" && ic?.op !== "ConstUndef" && !strProducers.has(c)) { strProducers.add(c); catChanged = true; }
        if (strProducers.has(c) && ia?.op !== "ConstNull" && ia?.op !== "ConstUndef" && !strProducers.has(a)) { strProducers.add(a); catChanged = true; }
        if (objProducers.has(a) && ic?.op !== "ConstNull" && ic?.op !== "ConstUndef" && !objProducers.has(c)) { objProducers.add(c); catChanged = true; }
        if (objProducers.has(c) && ia?.op !== "ConstNull" && ia?.op !== "ConstUndef" && !objProducers.has(a)) { objProducers.add(a); catChanged = true; }
      }
    }
    // Intra-procedural SetProp(objId, valId, prop) -> GetProp(objId, prop) category propagation (e.g. `state.pending += slice`)
    const propSets = new Map(), propGets = new Map();
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (ins.dead || !ins.extra?.prop) continue;
        if (ins.op === "SetProp") {
          const k = `${ins.args[0]}:${ins.extra.prop}`;
          let arr = propSets.get(k);
          if (!arr) { arr = []; propSets.set(k, arr); }
          arr.push(ins.args[1]);
        } else if (ins.op === "GetProp" && !ins.extra.isBrandGuard) {
          const k = `${ins.args[0]}:${ins.extra.prop}`;
          let arr = propGets.get(k);
          if (!arr) { arr = []; propGets.set(k, arr); }
          arr.push(ins.id);
        }
      }
    }
    for (const [k, gIds] of propGets.entries()) {
      const sVals = propSets.get(k);
      if (!sVals || sVals.length === 0) continue;
      for (const catSet of [strProducers, objProducers, elemSeqProducers]) {
        if (!sVals.some((vid) => catSet.has(vid))) continue;
        if (sVals.some((vid) => { const op = fn.instrById.get(vid)?.op; return op !== "ConstNull" && op !== "ConstUndef" && isDisjointFromCat(vid, catSet); })) continue;
        if (gIds.some((gid) => isDisjointFromCat(gid, catSet))) continue;
        for (const gid of gIds) {
          if (!catSet.has(gid)) { catSet.add(gid); catChanged = true; }
        }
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
        } else if (cmpElemIds.has(ins.id) || (boxedProducers.has(ins.id) && !strProducers.has(ins.id) && !seqProducers.has(ins.id) && !objProducers.has(ins.id))) {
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
        } else if (objProducers.has(ins.id) || ins.extra.isThis || ins.extra.isCtorCap) {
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
          if (!hasAnyUse && !ins.extra.isMutCapture &&
              (ins.extra.isCapture ||
               (_tbcPolyPhiOk && !ins.extra.isThis && !ins.extra.isArgPresentFlag && !ins.extra.isCmpFnParam &&
                !ins.extra.hasConstDefault && !ins.extra.hasDynDefault))) {
            ins.type = BOXED_ELEM;
            ins.own = OwnKind.BORROWED;
          } else if (hasAnyUse && truthyUsesOnly && !ins.extra.hasConstDefault && !ins.extra.hasDynDefault) {
            ins.type = TypeKind.BOOL;
            ins.extra._truthyParam = true;
            ins.own = OwnKind.UNBOXED;
          } else {
            const inferAsI32 = !usedFloat && (usedInt || (hasIndexOrStep && usedIndexOrCmpOnly));
            ins.type = inferAsI32 ? TypeKind.INT32 : TypeKind.FLOAT64;
            ins.own = OwnKind.UNBOXED;
          }
        }
      } else if (ins.op === "GetProp" || ins.op === "GetDynProp" || ins.op === "CollectionGet") {
        if (ins.extra.isBrandGuard || (boxedProducers.has(ins.id) && !strProducers.has(ins.id) && !seqProducers.has(ins.id) && !objProducers.has(ins.id))) { ins.type = BOXED_ELEM; ins.own = OwnKind.BORROWED; }
        else if (strProducers.has(ins.id)) { ins.type = STR_TYPE; ins.own = OwnKind.BORROWED; }
        else if (seqProducers.has(ins.id)) { ins.type = SEQ_TYPE; ins.own = OwnKind.BORROWED; }
        else if (objProducers.has(ins.id)) { ins.type = TypeKind.PLAIN_OBJ; ins.own = OwnKind.BORROWED; }
        else if (ins.extra.hintBool && !_tbcPolyPhiOk) { ins.type = TypeKind.BOOL; ins.own = OwnKind.UNBOXED; }
        else { ins.type = TypeKind.FLOAT64; ins.own = OwnKind.UNBOXED; }
      } else if (ins.op === "CallJS") {
        if (ins.extra.isVoid) { ins.type = VOID_UNDEF; ins.own = OwnKind.UNBOXED; }
        else if (ins.extra.tailRetBoxed) { ins.type = BOXED_ELEM; ins.own = OwnKind.BORROWED; }
        else if (strProducers.has(ins.id)) { ins.type = STR_TYPE; ins.own = OwnKind.BORROWED; }
        else if (seqProducers.has(ins.id)) { ins.type = SEQ_TYPE; ins.own = OwnKind.BORROWED; }
        else if (objProducers.has(ins.id)) { ins.type = TypeKind.PLAIN_OBJ; ins.own = OwnKind.BORROWED; }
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
          case "StrRadix":
          case "ToStr": nextTy = STR_TYPE; break;
          case "ArrAlloc":
          case "NewTypedArray": nextTy = SEQ_TYPE; break;
          case "ConstGlobalObj":
          case "ConstGlobalLexObj":
          case "ObjAlloc": nextTy = TypeKind.PLAIN_OBJ; break;
          case "CollectionAdd":
          case "CollectionSet": nextTy = ins.extra.isVoid ? VOID_UNDEF : TypeKind.PLAIN_OBJ; break;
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
          case "CollectionHas":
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
  const _isTbcInferEarly = true;
  const nonNumSetSeqs = new Set();
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "SetElem" && !ins.extra.isPop) {
        const vt = fn.instrById.get(ins.args[2])?.type;
        if (vt && vt !== TypeKind.INT32 && vt !== TypeKind.FLOAT64) {
          nonNumSetSeqs.add(ins.args[0]);
        }
      } else if (ins.op === "GetElem" && fn.writtenSeqs.has(ins.args[0])) {
        const et = ins.type;
        if (et && et !== TypeKind.INT32 && et !== TypeKind.FLOAT64) {
          nonNumSetSeqs.add(ins.args[0]);
        }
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
          if (ins.dead || (ins.op !== "GetProp" && ins.op !== "GetDynProp" && ins.op !== "GetElem" && !isBoxParam) || ins.type !== TypeKind.FLOAT64) continue;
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
                        (u.op === "Return" && (!u.extra.implicitUndef || u.args.slice(1).includes(ins.id))) ||
                        (u.op === "ArrAlloc" && !u.extra.preSized && !u.extra.isSubArray) ||
                        (u.op === "ObjAlloc" && (!u.extra.hasCtorArg || u.args.slice(0, -1).includes(ins.id))) ||
                        ((u.op === "CollectionGet" || u.op === "CollectionHas" || u.op === "CollectionAdd") && u.args[1] === ins.id && u.args[0] !== ins.id) ||
                        (u.op === "CollectionSet" && (u.args[1] === ins.id || u.args[2] === ins.id) && u.args[0] !== ins.id) ||
                        (u.op === "SetDynProp" && u.args[2] === ins.id && u.args[0] !== ins.id) ||
                        (u.op === "CallJS" && u.args[0] !== ins.id && (u.extra.isPropCall || u.args[u.args.length - 1] !== ins.id));
              if (!okT && u.op === "CmpOp" && (u.extra.op === "===" || u.extra.op === "!==")) {
                const peerId = u.args[0] === ins.id ? u.args[1] : u.args[0];
                const peerIns = fn.instrById.get(peerId);
                if (peerIns && (peerIns.type === BOXED_ELEM || peerIns.type === NULL_TYPE ||
                    ((peerIns.op === "GetElem" || peerIns.op === "GetProp" || peerIns.op === "GetDynProp") && peerIns.type === TypeKind.FLOAT64))) {
                  okT = true;
                }
              }
              if (!okT && u.op === "SetProp" && u.args[1] === ins.id && u.args[0] !== ins.id) {
                okT = ins.op === "GetProp" || ins.op === "GetDynProp" || nonNumSetSeqs.has(ins.args[0]) || boxedElemSeqs.has(ins.args[0]);
              }
              if (!okT && u.op === "SetElem" && !u.extra.isPop && u.args[2] === ins.id && u.args[0] !== ins.id && u.args[1] !== ins.id) {
                const dSeq = u.args[0], dDef = fn.instrById.get(dSeq);
                const srcNonNum = ins.op === "GetElem" && (nonNumSetSeqs.has(ins.args[0]) || boxedElemSeqs.has(ins.args[0]));
                let canBox = nonNumSetSeqs.has(dSeq) || boxedElemSeqs.has(dSeq) || srcNonNum || (!ins.extra._matchSeqElem && dDef?.op === "ArrAlloc");
                if (!canBox && isBoxParam && dDef?.op !== "NewTypedArray" && !fn.stdIterSeqs.has(dSeq)) {
                  canBox = true;
                  for (const b3 of fn.blocks) {
                    for (const u3 of b3.instrs) {
                      if (u3.dead || u3.args[0] !== dSeq) continue;
                      if (u3.op === "GetElem" && (u3.type === TypeKind.INT32 || u3.type === TypeKind.FLOAT64)) canBox = false;
                      else if (u3.op === "SetElem" && !u3.extra.isPop && u3.args[2] !== ins.id) {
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

  if (_isTbcInferEarly) {
    for (const b of fn.blocks) {
      for (const u of b.instrs) {
        if (u.dead || u.op !== "CmpOp" || (u.extra.op !== "===" && u.extra.op !== "!==")) continue;
        const i0 = fn.instrById.get(u.args[0]), i1 = fn.instrById.get(u.args[1]);
        if (!i0 || !i1) continue;
        if ((i0.type === BOXED_ELEM && i1.type !== BOXED_ELEM && i1.type !== NULL_TYPE) ||
            (i1.type === BOXED_ELEM && i0.type !== BOXED_ELEM && i0.type !== NULL_TYPE)) {
          // Revert unmatched peer back to FLOAT64 if the other side couldn't upgrade to BOXED_ELEM
          if (i0.type === BOXED_ELEM && (i0.op === "GetElem" || i0.op === "GetProp" || i0.op === "GetDynProp")) {
            i0.type = TypeKind.FLOAT64; i0.own = OwnKind.UNBOXED;
          }
          if (i1.type === BOXED_ELEM && (i1.op === "GetElem" || i1.op === "GetProp" || i1.op === "GetDynProp")) {
            i1.type = TypeKind.FLOAT64; i1.own = OwnKind.UNBOXED;
          }
        } else if (i0.type === BOXED_ELEM && i1.type === BOXED_ELEM) {
          for (const bi of [i0, i1]) {
            if (bi.op === "GetElem" && !nonNumSetSeqs.has(bi.args[0])) {
              boxedElemSeqs.add(bi.args[0]);
            }
          }
        }
      }
    }
  }

  // Wave 3 (TBC): Promote polymorphic ANY_JS SSA Phi webs (e.g. number|string, string|object, bool|string) to BOXED_ELEM!
  if (_isTbcInferEarly) {
    const isValidPolySrcTy = (t) =>
      t === TypeKind.INT32 || t === TypeKind.FLOAT64 || t === TypeKind.BOOL ||
      t === TypeKind.PLAIN_OBJ || t === NULL_TYPE || t === SEQ_TYPE || t === STR_TYPE || t === BOXED_ELEM;
    const anyPhis = [];
    for (const b of fn.blocks) {
      for (const phi of b.phis) {
        if (!phi.dead && phi.type === TypeKind.ANY_JS) anyPhis.push(phi);
      }
    }
    if (anyPhis.length > 0) {
      const anyPhiById = new Map(anyPhis.map((p) => [p.id, p]));
      const visitedPhis = new Set();
      let promotedSeq = false;
      for (const rootPhi of anyPhis) {
        if (visitedPhis.has(rootPhi.id)) continue;
        const web = new Set([rootPhi.id]);
        let wc = true;
        while (wc) {
          wc = false;
          for (const p of anyPhis) {
            if (web.has(p.id)) {
              for (const vid of p.extra.incomings.values()) {
                if (anyPhiById.has(vid) && !web.has(vid)) { web.add(vid); wc = true; }
              }
            } else {
              for (const vid of p.extra.incomings.values()) {
                if (web.has(vid)) { web.add(p.id); wc = true; break; }
              }
            }
          }
        }
        for (const wid of web) visitedPhis.add(wid);
        let inputsOk = true;
        for (const wid of web) {
          const p = anyPhiById.get(wid);
          for (const vid of p.extra.incomings.values()) {
            if (web.has(vid)) continue;
            const vin = fn.instrById.get(vid);
            if (!vin || (vin.op !== "ConstUndef" && !isValidPolySrcTy(vin.type))) {
              inputsOk = false;
              break;
            }
          }
          if (!inputsOk) break;
        }
        if (!inputsOk) continue;
        let consumersOk = true;
        const extraBoxSeqs = [];
        for (const b of fn.blocks) {
          for (const p of b.phis) {
            if (!p.dead && !web.has(p.id) && p.args.some((a) => web.has(a)) && p.type !== BOXED_ELEM) {
              consumersOk = false;
              break;
            }
          }
          if (!consumersOk) break;
          for (const u of b.instrs) {
            if (u.dead || !u.args.some((a) => web.has(a))) continue;
            let okU = false;
            if (u.op === "Return" || u.op === "ReturnAgg" || u.op === "Branch" || u.op === "ArrayIsArray" ||
                (u.op === "UnaryOp" && u.extra.op === "!")) {
              okU = true;
            } else if (u.op === "CmpOp" && ["==", "!=", "===", "!=="].includes(u.extra.op)) {
              const lIn = web.has(u.args[0]), rIn = web.has(u.args[1]);
              if (lIn !== rIn) {
                const other = fn.instrById.get(lIn ? u.args[1] : u.args[0]);
                if (other && (other.type === NULL_TYPE || other.op === "ConstUndef")) okU = true;
              }
            } else if (u.op === "SetProp" && web.has(u.args[1]) && !web.has(u.args[0])) {
              okU = true;
            } else if (u.op === "SetDynProp" && web.has(u.args[2]) && !web.has(u.args[0])) {
              okU = true;
            } else if (u.op === "SetElem" && web.has(u.args[2]) && !web.has(u.args[0]) && !web.has(u.args[1])) {
              const dSeq = u.args[0], dDef = fn.instrById.get(dSeq);
              if (nonNumSetSeqs.has(dSeq) || boxedElemSeqs.has(dSeq) || dDef?.op === "ArrAlloc") {
                okU = true;
                extraBoxSeqs.push(dSeq);
              }
            } else if (u.op === "ObjAlloc" && (!u.extra.hasCtorArg || !web.has(u.args[u.args.length - 1]))) {
              okU = true;
            } else if (u.op === "ArrAlloc" && !u.extra.preSized && !u.extra.isSubArray) {
              okU = true;
            } else if ((u.op === "CollectionGet" || u.op === "CollectionHas" || u.op === "CollectionAdd") &&
                       web.has(u.args[1]) && !web.has(u.args[0])) {
              okU = true;
            } else if (u.op === "CollectionSet" && !web.has(u.args[0])) {
              okU = true;
            } else if (u.op === "CallJS" && !web.has(u.args[0]) && (u.extra.isPropCall || !web.has(u.args[u.args.length - 1]))) {
              okU = true;
            } else if (u.op === "CallDirect") {
              const cs = c2cSigs.get(u.extra.callee);
              if (cs && u.args.every((aid, ai) => !web.has(aid) || cs.paramTypes[ai] === BOXED_ELEM)) okU = true;
            }
            if (!okU) {
              consumersOk = false;
              break;
            }
          }
          if (!consumersOk) break;
        }
        if (!consumersOk) continue;
        for (const wid of web) {
          const p = anyPhiById.get(wid);
          p.type = BOXED_ELEM;
          p.own = OwnKind.BORROWED;
          for (const vid of p.extra.incomings.values()) {
            const vin = fn.instrById.get(vid);
            if (vin && vin.op === "ConstUndef") {
              vin.op = "ConstNull";
              vin.extra.isUndef = true;
              vin.type = NULL_TYPE;
            }
          }
        }
        for (const dSeq of extraBoxSeqs) {
          if (!nonNumSetSeqs.has(dSeq)) { nonNumSetSeqs.add(dSeq); promotedSeq = true; }
        }
      }
      if (promotedSeq) propagateNonNumSeqs();
    }
  }

  // P8a: In TBC mode, upgrade hoisted ConstUndef that flows strictly into PLAIN_OBJ Phis / CmpOp / Return into ConstNull({ isUndef: true })
  {
    let upgradedUndef = false;
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (ins.dead || ins.op !== "ConstUndef") continue;
        let hasObjPeer = false, hasStrPeer = false, badObjConsumer = false, badStrConsumer = false;
        const undefWeb = new Set([ins.id]);
        let uwChanged = true;
        while (uwChanged) {
          uwChanged = false;
          for (const ub of fn.blocks) {
            for (const up of ub.phis) {
              if (!up.dead && !undefWeb.has(up.id) && up.args.some((a) => undefWeb.has(a))) {
                undefWeb.add(up.id);
                uwChanged = true;
              }
            }
          }
        }
        for (const ub of fn.blocks) {
          for (const up of ub.phis) {
            if (up.dead || !undefWeb.has(up.id)) continue;
            for (const aid of up.args) {
              if (undefWeb.has(aid)) continue;
              const aty = fn.instrById.get(aid)?.type;
              if (aty === TypeKind.PLAIN_OBJ || aty === BOXED_ELEM || aty === NULL_TYPE) { hasObjPeer = true; badStrConsumer = true; }
              else if (aty === STR_TYPE || strProducers.has(aid)) { hasStrPeer = true; badObjConsumer = true; }
              else if (aty && aty !== TypeKind.ANY_JS && aty !== TypeKind.BOTTOM) { badObjConsumer = true; badStrConsumer = true; }
            }
          }
          for (const ui of ub.instrs) {
            if (ui.dead) continue;
            if (!ui.args.some((a) => undefWeb.has(a))) continue;
            if (ui.op === "CmpOp") {
              const lIn = undefWeb.has(ui.args[0]), rIn = undefWeb.has(ui.args[1]);
              if (lIn && rIn) {
                if (!["===", "!==", "==", "!="].includes(ui.extra.op)) { badObjConsumer = true; badStrConsumer = true; }
              } else {
                const other = lIn ? ui.args[1] : ui.args[0];
                const oty = fn.instrById.get(other)?.type;
                if (["===", "!==", "==", "!="].includes(ui.extra.op)) {
                  if (oty === TypeKind.PLAIN_OBJ || oty === BOXED_ELEM) { hasObjPeer = true; badStrConsumer = true; }
                  else if (oty === STR_TYPE || strProducers.has(other)) { hasStrPeer = true; badObjConsumer = true; }
                  else if (oty === NULL_TYPE) { /* neutral */ }
                  else { badObjConsumer = true; badStrConsumer = true; }
                } else {
                  badObjConsumer = true; badStrConsumer = true;
                }
              }
            } else if (ui.op === "Branch" || ui.op === "Return" || ui.op === "ReturnAgg" || ui.op === "TypeOf" ||
                       (ui.op === "UnaryOp" && ui.extra.op === "!") || ui.op === "ArrayIsArray" ||
                       (ui.op === "SetProp" && !undefWeb.has(ui.args[0])) ||
                       (ui.op === "SetDynProp" && !undefWeb.has(ui.args[0]) && !undefWeb.has(ui.args[1])) ||
                       (ui.op === "SetElem" && !undefWeb.has(ui.args[0]) && !undefWeb.has(ui.args[1]) &&
                        (nonNumSetSeqs.has(ui.args[0]) || boxedElemSeqs.has(ui.args[0]) || fn.instrById.get(ui.args[0])?.op === "ArrAlloc")) ||
                       ((ui.op === "CollectionAdd" || ui.op === "CollectionHas" || ui.op === "CollectionGet") && !undefWeb.has(ui.args[0])) ||
                       (ui.op === "CollectionSet" && !undefWeb.has(ui.args[0])) ||
                       (ui.op === "ObjAlloc" && (!ui.extra.hasCtorArg || !undefWeb.has(ui.args[ui.args.length - 1]))) ||
                       (ui.op === "ArrAlloc" && !ui.extra.preSized && !ui.extra.isSubArray) ||
                       (ui.op === "CallJS" && !undefWeb.has(ui.args[0]) && (ui.extra.isPropCall || !undefWeb.has(ui.args[ui.args.length - 1])))) {
              // compatible with both PLAIN_OBJ and STR_TYPE ConstNull(isUndef)
            } else if ((ui.op === "GetProp" || ui.op === "GetDynProp" || ui.op === "GuardProto" || ui.op === "CallMethodKernel") &&
                       undefWeb.has(ui.args[0])) {
              // PLAIN_OBJ rv[] holds JS_UNDEFINED; dereferencing checks JS_TAG_OBJECT and safely deopts if reached
              badStrConsumer = true;
            } else if (ui.op === "CallDirect") {
              const cs = c2cSigs.get(ui.extra.callee);
              if (cs && cs.paramTypes.length === ui.args.length) {
                for (let ai = 0; ai < ui.args.length; ai++) {
                  if (!undefWeb.has(ui.args[ai])) continue;
                  const pt = cs.paramTypes[ai];
                  if (pt === TypeKind.PLAIN_OBJ) { hasObjPeer = true; badStrConsumer = true; }
                  else if (pt === STR_TYPE) { hasStrPeer = true; badObjConsumer = true; }
                  else if (pt !== BOXED_ELEM) { badObjConsumer = true; badStrConsumer = true; }
                }
              } else {
                badObjConsumer = true;
                badStrConsumer = true;
              }
            } else if (ui.op === "ToStr" || (ui.op === "BinOp" && ui.extra.op === "+")) {
              badObjConsumer = true;
            } else {
              badObjConsumer = true;
              badStrConsumer = true;
            }
          }
        }
        if ((hasObjPeer && !badObjConsumer) || (hasStrPeer && !badStrConsumer)) {
          ins.op = "ConstNull";
          ins.extra.isUndef = true;
          ins.type = NULL_TYPE;
          upgradedUndef = true;
        } else if (ins.extra._fromEmptyPop) {
          const empB = fn.blocks.find((x) => x.id === ins.extra._popEmpBlockId);
          const joinB = fn.blocks.find((x) => x.id === ins.extra._popJoinBlockId);
          const popPhi = joinB?.phis.find((p) => !p.dead && p.args.length === 2 && p.args.includes(ins.id));
          if (empB && joinB && popPhi) {
            const elVid = ins.extra._popElVid;
            ins.dead = true;
            empB.instrs = empB.instrs.filter((i) => !i.dead && i.op !== "Jump");
            empB.succs = [];
            joinB.preds = joinB.preds.filter((pid) => pid !== empB.id);
            fn.emit(empB, "Deopt", [], { reason: "empty_num_pop" });
            fn.hasDeopt = true;
            popPhi.dead = true;
            for (const rb of fn.blocks) {
              for (const rp of rb.phis) {
                if (rp.dead) continue;
                for (const [k, v] of rp.extra.incomings.entries()) {
                  if (v === popPhi.id) rp.extra.incomings.set(k, elVid);
                }
                rp.args = [...new Set(rp.extra.incomings.values())];
              }
              for (const ri of rb.instrs) {
                if (ri.dead) continue;
                for (let ai = 0; ai < ri.args.length; ai++) {
                  if (ri.args[ai] === popPhi.id) ri.args[ai] = elVid;
                }
              }
            }
            upgradedUndef = true;
          }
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
  const _isTbcInfer = true;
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
  if (_isTbcInfer) {
    let addedStrSeq = false;
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (ins.dead || (ins.op !== "GetElem" && ins.op !== "GetProp" && ins.op !== "GetDynProp")) continue;
        if (ins.op === "GetProp" && ins.extra.isBrandGuard) continue;
        if (ins.type !== STR_TYPE && ins.type !== TypeKind.FLOAT64 && ins.type !== TypeKind.INT32) continue;
        let onlyConcat = true, sawConcat = false;
        for (const b2 of fn.blocks) {
          for (const phi of b2.phis) {
            if (!phi.dead && phi.args.includes(ins.id)) { onlyConcat = false; break; }
          }
          if (!onlyConcat) break;
          for (const u of b2.instrs) {
            if (u.dead || !u.args.includes(ins.id)) continue;
            if (u.op === "ToStr" || (u.op === "BinOp" && u.extra.op === "+" && u.type === STR_TYPE)) {
              sawConcat = true;
            } else {
              onlyConcat = false;
              break;
            }
          }
          if (!onlyConcat) break;
        }
        if (onlyConcat && sawConcat) {
          ins.type = STR_TYPE;
          ins.own = OwnKind.BORROWED;
          ins.extra._coercePrimStr = true;
          if (ins.op === "GetElem" && fn.writtenSeqs.has(ins.args[0]) && !nonNumSetSeqs.has(ins.args[0])) {
            nonNumSetSeqs.add(ins.args[0]);
            addedStrSeq = true;
          }
        }
      }
    }
    if (addedStrSeq) propagateNonNumSeqs();
  }
  // (P8b moved above alongside P3 so SetElem / pre-sized ArrAlloc sync boxedElemSeqs cleanly)
  // P4: Enable _nullableOptParam on PLAIN_OBJ / STR_TYPE / SEQ_TYPE optional parameters whose uses treat undefined identically to null
  for (const pIns of entryParamsByIdx) {
    if (pIns && pIns.extra._nullableOptCand && (pIns.type === TypeKind.PLAIN_OBJ || pIns.type === STR_TYPE || pIns.type === SEQ_TYPE)) {
      pIns.extra._nullableOptParam = true;
    }
  }

  // P4b (TBC): Upgrade INT32-indexed CharCodeAt webs whose consumers strictly test equality against [0..65535] (or >= 0) to OOB -> -1 (zero lookahead deopt!)
  if (_isTbcInfer) {
    const visitedCc = new Set();
    const getConstCodeUnit = (vid) => {
      const ci = fn.instrById.get(vid);
      if (!ci) return null;
      if (ci.op === "ConstI32") return ci.extra.value;
      if (ci.op === "ConstF64" && Number.isInteger(ci.extra.value)) return ci.extra.value;
      return null;
    };
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (ins.dead || ins.op !== "CharCodeAt" || visitedCc.has(ins.id)) continue;
        if (fn.instrById.get(ins.args[1])?.type !== TypeKind.INT32) continue;
        const web = new Set([ins.id]);
        const ccNodes = [ins];
        let webOk = true, wChg = true;
        while (wChg && webOk) {
          wChg = false;
          for (const b2 of fn.blocks) {
            for (const p of b2.phis) {
              if (p.dead) continue;
              const touches = web.has(p.id) || p.args.some((a) => web.has(a));
              if (!touches) continue;
              if (!web.has(p.id)) { web.add(p.id); wChg = true; }
              for (const vid of p.extra.incomings.values()) {
                if (web.has(vid)) continue;
                const vin = fn.instrById.get(vid);
                if (vin && !vin.dead && vin.op === "CharCodeAt" && fn.instrById.get(vin.args[1])?.type === TypeKind.INT32) {
                  web.add(vid);
                  ccNodes.push(vin);
                  wChg = true;
                } else {
                  const kv = getConstCodeUnit(vid);
                  if (kv === null || kv < -1 || kv > 65535) { webOk = false; break; }
                }
              }
              if (!webOk) break;
            }
            if (!webOk) break;
          }
        }
        for (const cNode of ccNodes) visitedCc.add(cNode.id);
        if (!webOk) continue;
        let sawCmp = false;
        for (const b2 of fn.blocks) {
          for (const u of b2.instrs) {
            if (u.dead || !u.args.some((a) => web.has(a))) continue;
            if (u.op !== "CmpOp" || (web.has(u.args[0]) && web.has(u.args[1]))) { webOk = false; break; }
            const isL = web.has(u.args[0]);
            const kv = getConstCodeUnit(isL ? u.args[1] : u.args[0]);
            if (kv === null) { webOk = false; break; }
            const op = u.extra.op;
            if ((op === "===" || op === "!==" || op === "==" || op === "!=") && kv >= 0 && kv <= 65535) {
              sawCmp = true;
            } else if (((isL && (op === ">=" || op === ">")) || (!isL && (op === "<=" || op === "<"))) && kv >= 0) {
              sawCmp = true;
            } else {
              webOk = false;
              break;
            }
          }
          if (!webOk) break;
        }
        if (webOk && sawCmp) {
          for (const cNode of ccNodes) cNode.extra._oobNeg1 = true;
        }
      }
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

const WORK_COUNTED_OPS = new Set([
  "BinOp","BinOpI32Wrap","BitOp","MathIntrinsic","NumPred","GetElem","SetElem",
  "GetProp","SetProp","GetDynProp","SetDynProp","CollectionGet","CollectionHas","CollectionAdd","CollectionSet",
  "CharCodeAt","StrCodePointAt","StrCharAt","StrElemAt","StrSlice","StrSubstring",
  "StrIndexOf","StrLastIndexOf","StrStartsEnds","StrFromCharCode","StrRadix","StrJoin","ToStr",
  "ObjAlloc","ArrAlloc","NewTypedArray","CallDirect","CallSelf","CallComparator","CallMethodKernel","CallJS"
]);

function computeLoopBodyWeight(fn) {
  let w = 0;
  let total = 0;
  for (const b of fn.blocks) {
    const cnt = b.instrs.filter((i) => !i.dead).length;
    total += cnt;
    if (b.loopDepth > 0) w += cnt;
  }
  if (fn.hasCallSelf) {
    w = Math.max(w, Math.min(64, total));
  }
  return Math.max(1, Math.min(256, w));
}

function computeStraightLineWork(fn) {
  let ops = 0;
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (!ins.dead && WORK_COUNTED_OPS.has(ins.op)) ops++;
    }
  }
  return ops;
}

function computeNonLoopWork(fn) {
  let ops = 0;
  for (const b of fn.blocks) {
    if (b.loopDepth > 0) continue;
    for (const ins of b.instrs) {
      if (!ins.dead && WORK_COUNTED_OPS.has(ins.op)) ops++;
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
        if (!cs || cs.paramTypes.some((t, ai) => t === TypeKind.PLAIN_OBJ && !fn.instrById.get(ins.args[ai])?.extra?.isCtorCap)) return new Map();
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
  const _isTbcSig = Boolean(typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true);
  if (sawExplicit && retType === TypeKind.ANY_JS && _isTbcSig && !fn.hasCallSelf) {
    let allValidExplicit = true;
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (!ins.dead && ins.op === "Return" && !ins.extra.implicitUndef) {
          const rt = fn.instrById.get(ins.args[0])?.type;
          if (!rt || rt === TypeKind.BOTTOM || rt === TypeKind.ANY_JS || rt === CMP_FN_TYPE) {
            allValidExplicit = false;
            break;
          }
        }
      }
      if (!allValidExplicit) break;
    }
    if (allValidExplicit) retType = BOXED_ELEM;
  }
  if (sawExplicit && sawImplicit) {
    if (_isTbcSig && !aggMeta && !fn.hasCallSelf && retType !== TypeKind.BOTTOM && retType !== TypeKind.ANY_JS && retType !== CMP_FN_TYPE) {
      retType = BOXED_ELEM;
    } else {
      return null;
    }
  }
  if (sawExplicit && retType !== AGG_RET && (retType === TypeKind.BOTTOM || retType === TypeKind.ANY_JS)) return null;
  return { paramTypes, retType, aggMeta, bitOnlyParams, allowBoolParams };
}

const isStressAdmission = () => (typeof globalThis !== 'undefined' && (globalThis.__TALARIA_STRESS_ADMISSION === true || (typeof process !== 'undefined' && process && process.env && process.env.TALARIA_STRESS_ADMISSION === '1')));
const getMinSlWork = () => isStressAdmission() ? 1 : 96;
function hasLoopFreeSubArrayAlloc(fn) {
  if (hasAnyLoopHeader(fn) || fn.hasCallSelf) return false;
  let sawSubArr = false;
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "ArrAlloc" && ins.extra?.isSubArray) sawSubArr = true;
      else if (ins.op === "CallJS" || ins.op === "SetProp" || ins.op === "SetDynProp" ||
               ins.op === "CollectionAdd" || ins.op === "CollectionSet" || ins.op === "ReturnAgg") {
        return false;
      }
    }
  }
  return sawSubArr;
}
function evaluateCallJsLoopProfitability(fn) {
  let sawCallJs = false, sawExplicitDeopt = false, inLoopCallJs = 0;
  const blocked = new Set();
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "CallJS") {
        sawCallJs = true;
        blocked.add(b.id);
        if (b.loopDepth > 0) inLoopCallJs++;
      } else if (ins.op === "Deopt") {
        sawExplicitDeopt = true;
        blocked.add(b.id);
      }
    }
  }
  if (!sawCallJs) return null;
  if (sawExplicitDeopt || !hasAnyLoopHeader(fn)) return "VALID: CallJS without hot loop compute";
  let maxCycleWork = 0;
  for (const hdr of fn.blocks) {
    if (!hdr.isLoopHeader || blocked.has(hdr.id)) continue;
    const reach = new Set([hdr.id]);
    const q = [hdr];
    while (q.length > 0) {
      const cur = q.pop();
      for (const sid of cur.succs) {
        if (reach.has(sid) || blocked.has(sid)) continue;
        const sb = fn.blockById(sid);
        if (sb && sb.loopDepth >= hdr.loopDepth) {
          reach.add(sid);
          q.push(sb);
        }
      }
    }
    const hasBackEdge = hdr.preds.some((pid) => {
      if (!reach.has(pid)) return false;
      const pb = fn.blockById(pid);
      return Boolean(pb && pb.loopDepth >= hdr.loopDepth);
    });
    if (!hasBackEdge) continue;
    let w = 0;
    for (const bid of reach) {
      const rb = fn.blockById(bid);
      if (!rb || rb.id === hdr.id) continue;
      for (const ins of rb.instrs) {
        if (!ins.dead && ["BinOp","BinOpI32Wrap","BitOp","MathIntrinsic","CharCodeAt","GetElem","StrSubstring","StrSlice","StrIndexOf"].includes(ins.op)) {
          w++;
        }
      }
    }
    if (w > maxCycleWork) maxCycleWork = w;
  }
  if (maxCycleWork < 4) return "VALID: CallJS without hot loop compute";
  if (inLoopCallJs >= 3 && maxCycleWork < inLoopCallJs * 4) return "VALID: CallJS-dominated state dispatch loop";
  return null;
}
function isProfitableLoopFreeCandidate(fn) {
  if (hasLoopFreeSubArrayAlloc(fn)) return true;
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
      if (ins.op === "SetProp" || ins.op === "SetDynProp" || ins.op === "CollectionAdd" || ins.op === "CollectionSet" ||
          ins.op === "ObjAlloc" || ins.op === "ArrAlloc" ||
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
      } else if (ins.op === "GetElem" || ins.op === "GetDynProp" || ins.op === "CollectionGet" || ins.op === "CollectionHas" || ins.op === "CharCodeAt" || ins.op === "StrCharAt" || ins.op === "StrCodePointAt" || ins.op === "StrElemAt") elemReads++;
      else if (ins.op === "SetElem" || ins.op === "CollectionAdd" || ins.op === "CollectionSet") elemWrites++;
      else if (ins.op === "SetProp" || ins.op === "SetDynProp") propWrites++;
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
        const allowStrUndef = Boolean(typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true);
        const uWeb = new Set([ins.id]);
        if (allowStrUndef) {
          let uwc = true;
          while (uwc) {
            uwc = false;
            for (const cb of fn.blocks) {
              for (const cp of cb.phis) {
                if (!cp.dead && !uWeb.has(cp.id) && cp.args.some((a) => uWeb.has(a))) { uWeb.add(cp.id); uwc = true; }
              }
            }
          }
        }
        for (const cb of fn.blocks) {
          for (const cp of cb.phis) {
            if (!cp.dead && cp.args.includes(ins.id) && (cp.type === SEQ_TYPE || (!allowStrUndef && cp.type === STR_TYPE))) return false;
          }
          for (const ci of cb.instrs) {
            if (ci.dead) continue;
            if (allowStrUndef && ci.op === "GetLen" && uWeb.has(ci.args[0])) return false;
            if (!ci.args.includes(ins.id)) continue;
            if (!allowStrUndef && ((ci.op === "BinOp" && ci.type === STR_TYPE) || ci.op === "ToStr" || ci.op.startsWith("Str") || ci.op === "CharCodeAt")) return false;
            if (allowStrUndef && (ci.op.startsWith("Str") || ci.op === "CharCodeAt")) return false;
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
        if (ins.extra.isSubArray) {
          if (ins.args.length !== 1 || fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ) return false;
          continue;
        }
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
      if (ins.op === "StrRadix") {
        const nt = fn.instrById.get(ins.args[0])?.type, rt = fn.instrById.get(ins.args[1])?.type;
        if (ins.type !== STR_TYPE || ins.args.length !== 2 || (nt !== TypeKind.INT32 && nt !== TypeKind.FLOAT64) || (rt !== TypeKind.INT32 && rt !== TypeKind.FLOAT64)) return false;
        continue;
      }
      if (ins.op === "StrJoin") {
        if (ins.type !== STR_TYPE || ins.args.length !== 2 || fn.instrById.get(ins.args[0])?.type !== SEQ_TYPE || fn.instrById.get(ins.args[1])?.type !== STR_TYPE) return false;
        continue;
      }
      if (ins.op === "CollectionHas") {
        if (ins.type !== TypeKind.BOOL || ins.args.length !== 2 || fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ || !okType(fn.instrById.get(ins.args[1])?.type)) return false;
        continue;
      }
      if (ins.op === "CollectionGet") {
        if (!okType(ins.type) || ins.args.length !== 2 || fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ || !okType(fn.instrById.get(ins.args[1])?.type)) return false;
        continue;
      }
      if (ins.op === "CollectionAdd") {
        if (fn.hasCallComparator || ins.args.length !== 2 || fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ || !okType(fn.instrById.get(ins.args[1])?.type)) return false;
        if (ins.extra.isVoid ? ins.type !== VOID_UNDEF : ins.type !== TypeKind.PLAIN_OBJ) return false;
        continue;
      }
      if (ins.op === "CollectionSet") {
        if (fn.hasCallComparator || ins.args.length !== 3 || fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ || !okType(fn.instrById.get(ins.args[1])?.type) || !okType(fn.instrById.get(ins.args[2])?.type)) return false;
        if (ins.extra.isVoid ? ins.type !== VOID_UNDEF : ins.type !== TypeKind.PLAIN_OBJ) return false;
        continue;
      }
      if (ins.op === "GetDynProp") {
        const kt = fn.instrById.get(ins.args[1])?.type;
        if (!okType(ins.type) || ins.args.length !== 2 || fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ || (kt !== BOXED_ELEM && kt !== STR_TYPE && kt !== TypeKind.PLAIN_OBJ)) return false;
        continue;
      }
      if (ins.op === "SetDynProp") {
        const kt = fn.instrById.get(ins.args[1])?.type, vt = fn.instrById.get(ins.args[2])?.type;
        if (ins.args.length !== 3 || fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ || kt !== BOXED_ELEM || !okType(vt)) return false;
        continue;
      }
      if (ins.op === "CallJS") {
        const isProp = Boolean(ins.extra.isPropCall);
        const minL = isProp ? 1 : 2, maxL = isProp ? 17 : 18;
        if (ins.args.length < minL || ins.args.length > maxL || fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ) return false;
        if (!isProp && fn.instrById.get(ins.args[ins.args.length - 1])?.type !== TypeKind.PLAIN_OBJ) return false;
        const uArgs = isProp ? ins.args.slice(1) : ins.args.slice(1, -1);
        if (uArgs.some((a) => !okType(fn.instrById.get(a)?.type))) return false;
        if (ins.type !== VOID_UNDEF && !okType(ins.type)) return false;
        if (fn.writtenSeqs?.size > 0 || fn.hasCallComparator) return false;
        if (b.isLoopHeader) return false;
        continue;
      }
      if (ins.op === "CallDirect" || ins.op === "CallSelf") {
        const pList = ins.op === "CallSelf" ? selfParams : c2cSigs.get(ins.extra.callee)?.paramTypes;
        if (!pList || pList.length !== ins.args.length) return false;
        for (let i = 0; i < ins.args.length; i++) {
          const at = fn.instrById.get(ins.args[i])?.type, pt = pList[i];
          const _tbcBoxArg = Boolean(typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true) &&
                             pt === BOXED_ELEM && okType(at) && at !== CMP_FN_TYPE;
          if (at !== pt &&
              !_tbcBoxArg &&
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
      if (ins.type === TypeKind.ANY_JS || ins.type === TypeKind.BOTTOM || ins.type === VOID_UNDEF) {
        if (!["Jump", "Branch", "Return", "ReturnAgg", "Deopt", "SetElem", "SetProp", "SetDynProp", "CollectionAdd", "CollectionSet", "AssertStdIter", "GuardProto", "CallMethodKernel", "CallJS", "CallSelf"].includes(ins.op)) return false;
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
        if ((((lTy === BOXED_ELEM && rTy === NULL_TYPE) || (rTy === BOXED_ELEM && lTy === NULL_TYPE)) && eqOnly ||
             (lTy === BOXED_ELEM && rTy === BOXED_ELEM && (ins.extra.op === "===" || ins.extra.op === "!=="))) &&
            Boolean(typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true)) continue;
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
        if (!ins.dead && ["BinOp","BinOpI32Wrap","BitOp","MathIntrinsic","SetElem","CharCodeAt","StrCodePointAt","StrCharAt","StrElemAt","StrSlice","StrSubstring","StrIndexOf","StrLastIndexOf","StrStartsEnds","StrFromCharCode","StrJoin","ToStr","ObjAlloc","ArrAlloc","NewTypedArray","CallDirect","CallSelf"].includes(ins.op)) {
          hasCompute = true; break;
        }
      }
      if (hasCompute) break;
    }
    if (!hasCompute) return false;
  }
  if (evaluateCallJsLoopProfitability(fn) !== null) return false;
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
          if (["BinOp","BinOpI32Wrap","BitOp","MathIntrinsic","NumPred","StrFromCharCode","StrRadix","ToStr","NewTypedArray","CallDirect","CallSelf"].includes(u.op) ||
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

function explainValidationFailure(fn, c2cSigs = new Map(), requireHotWork = true, checkParamAnchors = requireHotWork) {
  if (fn.fallbackOnly) return fn.fallbackReason ? `TYPE: ${fn.fallbackReason}` : "VALID: fallbackOnly";
  if (requireHotWork) {
    if (!hasAnyLoopHeader(fn)) {
      if (!fn.hasCallSelf) {
        if (!isProfitableLoopFreeCandidate(fn)) return "VALID: unprofitable loop-free payload";
      } else if (!isStressAdmission()) {
        if (!hasProfitableHotPayload(fn)) return "VALID: unprofitable recursive payload";
        let sawObjAlloc = false, sawArrAlloc = false;
        for (const b of fn.blocks) {
          for (const ins of b.instrs) {
            if (ins.dead) continue;
            if (ins.op === "SetProp") return "VALID: recursive fn with SetProp";
            if (ins.op === "ObjAlloc") sawObjAlloc = true;
            if (ins.op === "ArrAlloc") sawArrAlloc = true;
          }
        }
        if (sawObjAlloc && sawArrAlloc) return "VALID: recursive mixed ObjAlloc+ArrAlloc";
      }
    } else if (!isStressAdmission() && !fn.hasCallSelf) {
      if (!hasProfitableHotPayload(fn)) return "VALID: unprofitable loop payload (low compute/call ratio)";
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
    for (const phi of b.phis) if (!phi.dead && !okType(phi.type)) return `VALID: unresolved Phi (${phi.type})`;
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "ConstUndef") return "VALID: residual ConstUndef";
      if (ins.op === "ConstNull" && ins.extra.isUndef) {
        const allowStrUndef = Boolean(typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true);
        const uWeb = new Set([ins.id]);
        if (allowStrUndef) {
          let uwc = true;
          while (uwc) {
            uwc = false;
            for (const cb of fn.blocks) {
              for (const cp of cb.phis) {
                if (!cp.dead && !uWeb.has(cp.id) && cp.args.some((a) => uWeb.has(a))) { uWeb.add(cp.id); uwc = true; }
              }
            }
          }
        }
        for (const cb of fn.blocks) {
          for (const cp of cb.phis) {
            if (!cp.dead && cp.args.includes(ins.id) && (cp.type === SEQ_TYPE || (!allowStrUndef && cp.type === STR_TYPE))) {
              return "VALID: undefined flows into SEQ/STR Phi";
            }
          }
          for (const ci of cb.instrs) {
            if (ci.dead) continue;
            if (allowStrUndef && ci.op === "GetLen" && uWeb.has(ci.args[0])) return "VALID: GetLen on maybe-undefined";
            if (!ci.args.includes(ins.id)) continue;
            if (!allowStrUndef && ((ci.op === "BinOp" && ci.type === STR_TYPE) || ci.op === "ToStr" || ci.op.startsWith("Str") || ci.op === "CharCodeAt")) return "VALID: undefined in string op";
            if (allowStrUndef && (ci.op.startsWith("Str") || ci.op === "CharCodeAt")) return "VALID: undefined in Str method";
            if ((ci.op === "GetLen" || ci.op === "GetElem" || ci.op === "SetElem") && ci.args[0] === ins.id) return "VALID: undefined as SEQ receiver";
          }
        }
      }
      if (ins.op === "StrJoin") {
        if (ins.type !== STR_TYPE || ins.args.length !== 2 || fn.instrById.get(ins.args[0])?.type !== SEQ_TYPE || fn.instrById.get(ins.args[1])?.type !== STR_TYPE) {
          return "VALID: StrJoin non-SEQ/STR operand";
        }
        continue;
      }
      if (ins.op === "ObjAlloc") {
        const fCnt = ins.extra.hasCtorArg ? ins.args.length - 1 : ins.args.length;
        if (ins.extra.isTuple || ins.type !== TypeKind.PLAIN_OBJ || fCnt < 0 || fCnt > 16 || fCnt !== ins.extra.keys?.length) return "VALID: ObjAlloc >16 fields or tuple";
        if (ins.extra.hasCtorArg && fn.instrById.get(ins.args[fCnt])?.type !== TypeKind.PLAIN_OBJ) return "VALID: ObjAlloc non-obj ctor";
        if (ins.args.some((a) => !okType(fn.instrById.get(a)?.type))) return "VALID: ObjAlloc untyped field";
        continue;
      }
      if (ins.op === "CallJS") {
        if (fn.writtenSeqs?.size > 0 || fn.hasCallComparator) return "VALID: CallJS with mutated SEQ/comparator";
        if (b.isLoopHeader) return "VALID: CallJS in loop header";
        const isProp = Boolean(ins.extra.isPropCall);
        const minL = isProp ? 1 : 2, maxL = isProp ? 17 : 18;
        if (ins.args.length < minL || ins.args.length > maxL || fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ) return "VALID: CallJS non-PLAIN_OBJ callee/recv";
        const uArgs = isProp ? ins.args.slice(1) : ins.args.slice(1, -1);
        if (uArgs.some((a) => !okType(fn.instrById.get(a)?.type))) return "VALID: CallJS untyped arg";
        if (ins.type !== VOID_UNDEF && !okType(ins.type)) return "VALID: CallJS untyped return";
        continue;
      }
      if (ins.op === "CallDirect" || ins.op === "CallSelf") {
        const pList = ins.op === "CallSelf" ? selfParams : c2cSigs.get(ins.extra.callee)?.paramTypes;
        if (!pList || pList.length !== ins.args.length) return "VALID: CallDirect target not C2C-compiled";
        for (let i = 0; i < ins.args.length; i++) {
          const at = fn.instrById.get(ins.args[i])?.type, pt = pList[i];
          const _tbcBoxArg = Boolean(typeof globalThis !== "undefined" && globalThis.__TALARIA_TBC_TARGET === true) &&
                             pt === BOXED_ELEM && okType(at) && at !== CMP_FN_TYPE;
          if (at !== pt && !_tbcBoxArg &&
              !(pt === TypeKind.FLOAT64 && at === TypeKind.INT32) &&
              !(pt === TypeKind.PLAIN_OBJ && at === NULL_TYPE) &&
              !(pt === STR_TYPE && at === NULL_TYPE) &&
              !(pt === SEQ_TYPE && at === NULL_TYPE)) return `VALID: CallDirect arg type mismatch (${at}->${pt})`;
        }
        continue;
      }
      if (ins.type === TypeKind.ANY_JS || ins.type === TypeKind.BOTTOM || ins.type === VOID_UNDEF) {
        if (!["Jump", "Branch", "Return", "ReturnAgg", "Deopt", "SetElem", "SetProp", "SetDynProp", "CollectionAdd", "CollectionSet", "AssertStdIter", "GuardProto", "CallMethodKernel", "CallJS", "CallSelf"].includes(ins.op)) {
          return `VALID: untyped op ${ins.op} (${ins.type})`;
        }
      }
      const isNumTy = (t) => t === TypeKind.INT32 || t === TypeKind.FLOAT64;
      const isNumOrBool = (t) => isNumTy(t) || t === TypeKind.BOOL;
      if (ins.op === "CmpOp") {
        const lTy = fn.instrById.get(ins.args[0])?.type, rTy = fn.instrById.get(ins.args[1])?.type;
        const eqOnly = ins.extra.op === "===" || ins.extra.op === "!==" || ins.extra.op === "==" || ins.extra.op === "!=";
        const okCmp =
          (isNumTy(lTy) && isNumTy(rTy)) ||
          (lTy === TypeKind.BOOL && rTy === TypeKind.BOOL && eqOnly) ||
          (lTy === CMP_FN_TYPE && rTy === CMP_FN_TYPE && eqOnly) ||
          (((isNumOrBool(lTy) && rTy === NULL_TYPE) || (lTy === NULL_TYPE && isNumOrBool(rTy))) && eqOnly) ||
          ((lTy === STR_TYPE || lTy === NULL_TYPE) && (rTy === STR_TYPE || rTy === NULL_TYPE) && (lTy === STR_TYPE || rTy === STR_TYPE || eqOnly)) ||
          ((lTy === TypeKind.PLAIN_OBJ || lTy === NULL_TYPE) && (rTy === TypeKind.PLAIN_OBJ || rTy === NULL_TYPE) && eqOnly) ||
          ((lTy === SEQ_TYPE || lTy === NULL_TYPE) && (rTy === SEQ_TYPE || rTy === NULL_TYPE) && eqOnly) ||
          (((lTy === BOXED_ELEM && rTy === NULL_TYPE) || (rTy === BOXED_ELEM && lTy === NULL_TYPE)) && eqOnly) ||
          (lTy === BOXED_ELEM && rTy === BOXED_ELEM && (ins.extra.op === "===" || ins.extra.op === "!=="));
        if (!okCmp) return `VALID: CmpOp (${ins.extra.op}) mixed types (${lTy} vs ${rTy})`;
      }
      if ((ins.op === "GetElem" || ins.op === "SetElem") && fn.instrById.get(ins.args[0])?.type !== SEQ_TYPE) {
        return `VALID: ${ins.op} non-SEQ receiver (${fn.instrById.get(ins.args[0])?.type})`;
      }
      if ((ins.op === "GetProp" || ins.op === "SetProp") && fn.instrById.get(ins.args[0])?.type !== TypeKind.PLAIN_OBJ) {
        return `VALID: ${ins.op} non-PLAIN_OBJ receiver (${fn.instrById.get(ins.args[0])?.type})`;
      }
      if (ins.op === "GetLen") {
        const sTy = fn.instrById.get(ins.args[0])?.type;
        if (sTy !== SEQ_TYPE && sTy !== STR_TYPE) return `VALID: GetLen on ${sTy}`;
      }
      if (ins.op === "BinOp") {
        const lt = fn.instrById.get(ins.args[0])?.type, rt = fn.instrById.get(ins.args[1])?.type;
        const isStrC = (t) => t === STR_TYPE || isNumOrBool(t) || t === NULL_TYPE;
        if (!(ins.extra.op === "+" && (lt === STR_TYPE || rt === STR_TYPE) && isStrC(lt) && isStrC(rt)) && (!isNumOrBool(lt) || !isNumOrBool(rt))) {
          return `VALID: BinOp (${ins.extra.op}) non-numeric/str (${lt}, ${rt})`;
        }
      }
    }
  }
  { const cjsErr = evaluateCallJsLoopProfitability(fn); if (cjsErr !== null) return cjsErr; }
  if (checkParamAnchors) {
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
          if (["BinOp","BinOpI32Wrap","BitOp","MathIntrinsic","NumPred","StrFromCharCode","StrRadix","ToStr","NewTypedArray","CallDirect","CallSelf"].includes(u.op) ||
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
      if (hasAnyRef && !anchored) return "VALID: unanchored polymorphic FLOAT64 param";
    }
  }
  if (computeFunctionC2CSig(fn) === null) return "VALID: mixed/polymorphic return signature";
  return "VALID: general IR validation check";
}

function buildSourceLineIndex(src) {
  const offs = [0];
  for (let i = 0; i < src.length; i++) {
    if (src.charCodeAt(i) === 10) offs.push(i + 1);
  }
  return (pos) => {
    let lo = 0, hi = offs.length - 1;
    while (lo <= hi) {
      const mid = (lo + hi) >>> 1;
      if (offs[mid] <= pos) lo = mid + 1;
      else hi = mid - 1;
    }
    return hi + 1;
  };
}

function measureFnAstWeight(fnNode) {
  const bytes = Math.max(1, (fnNode.end || 0) - (fnNode.start || 0));
  let loops = 0;
  let maxDepth = 0;
  const visit = (nd, depth, parent) => {
    if (!nd || typeof nd !== "object") return;
    if (nd !== fnNode && isFnNode(nd)) {
      if (parent && parent.type === "CallExpression" && isRecognizedInlineHofCall(parent) && parent.arguments[0] === nd) {
        const d2 = depth + 1;
        loops++;
        if (d2 > maxDepth) maxDepth = d2;
        forEachAstChild(nd.body, (ch) => visit(ch, d2, nd.body));
      }
      return;
    }
    if (nd.type === "ClassDeclaration" || nd.type === "ClassExpression") return;
    let nextD = depth;
    if (
      nd.type === "ForStatement" ||
      nd.type === "WhileStatement" ||
      nd.type === "DoWhileStatement" ||
      nd.type === "ForOfStatement" ||
      nd.type === "ForInStatement"
    ) {
      loops++;
      nextD = depth + 1;
      if (nextD > maxDepth) maxDepth = nextD;
    }
    forEachAstChild(nd, (ch) => visit(ch, nextD, nd));
  };
  if (fnNode.body) visit(fnNode.body, 0, fnNode);
  const weight = bytes * (maxDepth === 0 ? 1 : Math.min(16, 4 * maxDepth));
  return { bytes, loops, maxDepth, weight };
}

function normalizeBailoutBucket(stage, raw) {
  const s = String(raw || "unknown");
  if (stage === "FILTER") return `FILTER: ${s}`;
  if (s.startsWith("VALID:") || s.startsWith("TYPE:")) return s;
  if (stage === "AST") {
    if (s.startsWith("mutates outer const/global ")) return "AST: mutates outer const/global";
    if (s.startsWith("updates outer const/global ")) return "AST: updates outer const/global";
    if (s.startsWith("uninlineable helper ")) return "AST: uninlineable helper call";
    if (s.startsWith("shadowed helper capture ")) return "AST: shadowed helper capture";
    if (s.startsWith("uses unsupported outer const ")) return "AST: unsupported outer const";
    if (s.startsWith("unsupported new ")) return "AST: unsupported NewExpression";
    if (s.startsWith("arity mismatch new ")) return "AST: ctor arity mismatch";
    if (s.startsWith("unresolved private ") || s.startsWith("unknown private method ") || s.startsWith("first-class private method ")) {
      return "AST: unsupported private member";
    }
    if (s.startsWith("unresolved break label") || s.startsWith("unresolved continue label")) {
      return "AST: unresolved break/continue label";
    }
    return `AST: ${s}`;
  }
  if (stage === "SSA") {
    if (s.startsWith("unresolved id ")) return "SSA: unresolved free identifier";
    if (s.startsWith("missing helper cap ")) return "SSA: missing helper capture";
    if (s.startsWith("unresolved cmp ")) return "SSA: unresolved comparator";
    if (s.startsWith("unknown private field ")) return "SSA: unknown private field";
    if (s.startsWith("unmapped inline id ")) return "SSA: unmapped inline identifier";
    if (s.startsWith("missing ctor ref ")) return "SSA: missing constructor ref";
    return `SSA: ${s}`;
  }
  return `${stage}: ${s}`;
}

function createAotDiagCollector() {
  return { files: 0, entries: [] };
}

function summarizeAotDiag(diag) {
  const cats = {
    compiled_kernel: { fns: 0, loopFns: 0, bytes: 0, weight: 0 },
    compiled_helper: { fns: 0, loopFns: 0, bytes: 0, weight: 0 },
    filtered_cold: { fns: 0, loopFns: 0, bytes: 0, weight: 0 },
    bailout: { fns: 0, loopFns: 0, bytes: 0, weight: 0 },
  };
  const buckets = new Map();
  const hotBailouts = [];
  for (const e of diag.entries) {
    const c = cats[e.category] || cats.bailout;
    c.fns++;
    if (e.loops > 0) c.loopFns++;
    c.bytes += e.bytes;
    c.weight += e.weight;
    if (e.category === "bailout") {
      let b = buckets.get(e.bucket);
      if (!b) {
        b = { bucket: e.bucket, fns: 0, loopFns: 0, bytes: 0, weight: 0 };
        buckets.set(e.bucket, b);
      }
      b.fns++;
      if (e.loops > 0) b.loopFns++;
      b.bytes += e.bytes;
      b.weight += e.weight;
      hotBailouts.push(e);
    }
  }
  const rankedBuckets = [...buckets.values()].sort((a, b) => b.weight - a.weight || b.bytes - a.bytes);
  hotBailouts.sort((a, b) => b.weight - a.weight || b.bytes - a.bytes);
  const compiledWeight = cats.compiled_kernel.weight + cats.compiled_helper.weight;
  const hotEligibleWeight = compiledWeight + cats.bailout.weight;
  const hotWeightedCoveragePct = hotEligibleWeight > 0 ? Number(((compiledWeight * 100) / hotEligibleWeight).toFixed(2)) : 100;
  return {
    files: diag.files,
    totalFunctions: diag.entries.length,
    categories: cats,
    hotWeightedCoveragePct,
    topBailoutBuckets: rankedBuckets,
    topRejectedFunctions: hotBailouts.slice(0, 20),
  };
}

function formatAotDiagReport(diag) {
  const s = summarizeAotDiag(diag);
  const c = s.categories;
  const totBytes = c.compiled_kernel.bytes + c.compiled_helper.bytes + c.filtered_cold.bytes + c.bailout.bytes;
  const totWeight = c.compiled_kernel.weight + c.compiled_helper.weight + c.filtered_cold.weight + c.bailout.weight;
  const totLoops = c.compiled_kernel.loopFns + c.compiled_helper.loopFns + c.filtered_cold.loopFns + c.bailout.loopFns;
  const padR = (v, n) => String(v).padEnd(n);
  const padL = (v, n) => String(v).padStart(n);
  const lines = [];
  lines.push(`[Talaria AOT Coverage & Bailout Report] files=${s.files} total_fns=${s.totalFunctions} hot_weighted_coverage=${s.hotWeightedCoveragePct.toFixed(1)}%`);
  lines.push(`  Funnel Category                   |    Fns | LoopFns |   SrcBytes |   Weighted |  W-Share`);
  for (const [label, row] of [
    ["Compiled TBC Kernels", c.compiled_kernel],
    ["Compiled C2C / Inlined / Cmp", c.compiled_helper],
    ["Filtered Cold / Trivial Leaves", c.filtered_cold],
    ["Capability Bailouts (Real Gaps)", c.bailout],
  ]) {
    const sh = totWeight > 0 ? ((row.weight * 100) / totWeight).toFixed(1) + "%" : "0.0%";
    lines.push(`  ${padR(label, 33)} | ${padL(row.fns, 6)} | ${padL(row.loopFns, 7)} | ${padL(row.bytes, 10)} | ${padL(row.weight, 10)} | ${padL(sh, 8)}`);
  }
  lines.push(`  ${padR("TOTAL", 33)} | ${padL(s.totalFunctions, 6)} | ${padL(totLoops, 7)} | ${padL(totBytes, 10)} | ${padL(totWeight, 10)} |   100.0%`);

  if (s.topBailoutBuckets.length > 0) {
    const bailW = Math.max(1, c.bailout.weight);
    lines.push(`  Top Capability Bailout Reasons (by Loop-Weighted Volume = bytes * max(1, min(16, 4*maxLoopDepth))):`);
    lines.push(`  #  | ${padR("Bailout Bucket", 46)} |   Fns | LoopFns |  SrcBytes |  Weighted | GapShare`);
    s.topBailoutBuckets.slice(0, 15).forEach((b, idx) => {
      const sh = ((b.weight * 100) / bailW).toFixed(1) + "%";
      lines.push(`  ${padL(idx + 1, 2)} | ${padR(b.bucket.slice(0, 46), 46)} | ${padL(b.fns, 5)} | ${padL(b.loopFns, 7)} | ${padL(b.bytes, 9)} | ${padL(b.weight, 9)} | ${padL(sh, 8)}`);
    });
  }

  if (s.topRejectedFunctions.length > 0) {
    lines.push(`  Top Heaviest Uncompiled Hot Functions:`);
    s.topRejectedFunctions.slice(0, 15).forEach((f, idx) => {
      const loc = `${f.file}:${f.line}`;
      lines.push(`  ${padL(idx + 1, 2)}. ${padR(f.name.slice(0, 28), 28)} (${padR(loc.slice(-34), 34)}) bytes=${padL(f.bytes, 6)} loops=${f.loops}(d=${f.maxDepth}) weight=${padL(f.weight, 8)} -> ${f.rawReason}`);
    });
  }
  return lines.join("\n") + "\n";
}

function collectTbcWorkerMeta(builder, atomSet, c2cTargetMap) {
  const fn = builder.fn;
  const sroaMap = selectSroaProperties(fn, c2cTargetMap.sigs);
  for (const sr of sroaMap.values()) atomSet.add(sr.prop);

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
  const usedCmpBundles = new Set();
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (!ins.dead && ins.op === "CallComparator") {
        usedCmpBundles.add(ins.extra.bundleIdx);
      }
    }
  }
  return { mutCapTypes, usedCmpBundles };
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
    if (map?._enumProps?.get(node.object.name)?.has(node.property.name)) return map._enumProps.get(node.object.name).get(node.property.name);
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

function normalizeModuleSpecPath(baseFile, relSpec = null) {
  let raw = String(baseFile || "").replace(/\\/g, "/");
  if (relSpec !== null) {
    const spec = String(relSpec || "").replace(/\\/g, "/");
    if (!spec.startsWith("./") && !spec.startsWith("../") && !spec.startsWith("/")) return null;
    if (spec.startsWith("/")) {
      raw = spec;
    } else {
      const slash = raw.lastIndexOf("/");
      const dir = slash >= 0 ? raw.slice(0, slash) : ".";
      raw = `${dir}/${spec}`;
    }
  }
  const isAbs = raw.startsWith("/");
  const parts = raw.split("/");
  const stack = [];
  for (const seg of parts) {
    if (!seg || seg === ".") continue;
    if (seg === "..") {
      if (stack.length > 0 && stack[stack.length - 1] !== "..") stack.pop();
      else if (!isAbs) stack.push("..");
    } else {
      stack.push(seg);
    }
  }
  return (isAbs ? "/" : "") + stack.join("/");
}

function unwrapObjectFreezeArg(initNd) {
  if (initNd && initNd.type === "CallExpression" && initNd.arguments.length === 1 &&
      initNd.arguments[0].type === "ObjectExpression" &&
      initNd.callee.type === "MemberExpression" && !initNd.callee.computed &&
      initNd.callee.object.type === "Identifier" && initNd.callee.object.name === "Object" &&
      initNd.callee.property.type === "Identifier" && initNd.callee.property.name === "freeze") {
    return initNd.arguments[0];
  }
  return null;
}

export function compileJsFileSelectiveAot(sourceText, fileLabel, nextKidRef, globalAtomSet, globalStrPool = new Map(), nextUidRef = { val: 0 }, nextCidRef = { val: 1 }, nextBundleIdxRef = { val: 0 }, shapeIcCounterRef = { val: 0 }, sessionExports = null, diagCollector = null) {
  const lineOfPos = diagCollector ? buildSourceLineIndex(sourceText) : null;
  if (diagCollector) diagCollector.files++;
  const diagFnMap = diagCollector ? new Map() : null;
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

  const forEachBindingId = (pat, cb) => {
    if (!pat || typeof pat !== "object") return;
    if (pat.type === "Identifier") { cb(pat.name); return; }
    if (pat.type === "AssignmentPattern") { forEachBindingId(pat.left, cb); return; }
    if (pat.type === "RestElement") { forEachBindingId(pat.argument, cb); return; }
    if (pat.type === "ArrayPattern") { for (const el of pat.elements || []) forEachBindingId(el, cb); return; }
    if (pat.type === "ObjectPattern") {
      for (const pr of pat.properties || []) {
        forEachBindingId(pr.type === "RestElement" ? pr.argument : pr.value, cb);
      }
    }
  };
  const markMutatedLhsBindings = (lhs) => forEachBindingId(lhs, (nm) => globalMutated.add(nm));

  walkAst(ast, (n) => {
    if (n.type === "CallExpression" && n.callee?.type === "Identifier" && n.callee.name === "eval") fileHasDirectEval = true;
    if (n.type === "WithStatement") fileHasDirectEval = true;
    if (n.type === "AssignmentExpression") {
      markMutatedLhsBindings(n.left);
    }
    if (n.type === "UpdateExpression" && n.argument.type === "Identifier") globalMutated.add(n.argument.name);
    if (n.type === "ForInStatement" || n.type === "ForOfStatement") {
      markMutatedLhsBindings(n.left);
    }
    if (n.type === "VariableDeclaration") {
      for (const d of n.declarations) {
        if (d.id.type === "Identifier") {
          declCounts.set(d.id.name, (declCounts.get(d.id.name) || 0) + 1);
          if (!d.init) globalMutated.add(d.id.name);
          if (n.kind !== "const") nonConstBindings.add(d.id.name);
          if (d.init) rawBigIntDecls.push(d);
        } else {
          forEachBindingId(d.id, (nm) => {
            declCounts.set(nm, (declCounts.get(nm) || 0) + 1);
            if (n.kind !== "const") nonConstBindings.add(nm);
          });
        }
      }
    }
    if ((n.type === "FunctionDeclaration" || n.type === "ClassDeclaration") && n.id?.name) {
      declCounts.set(n.id.name, (declCounts.get(n.id.name) || 0) + 1);
    }
    if (n.type === "ImportDeclaration") {
      for (const sp of n.specifiers || []) {
        if (sp.local?.name) declCounts.set(sp.local.name, (declCounts.get(sp.local.name) || 0) + 1);
      }
    }
    if (isFnNode(n)) {
      for (const p of n.params) {
        forEachBindingId(p, (nm) => {
          declCounts.set(nm, (declCounts.get(nm) || 0) + 1);
          nonConstBindings.add(nm);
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
  const constEnumPropsMap = new Map();
  const symbolBindings = new Set();
  constsMap._enumProps = constEnumPropsMap;
  constsMap._symbols = symbolBindings;
  const taAliases = new Map(TA_ENUM_BY_NAME);
  const frozenEnumNames = new Set();
  const importedArraySubclasses = new Set();
  if (!fileHasDirectEval && sessionExports && sessionExports.size > 0) {
    for (const stmt of ast.body || []) {
      if (stmt.type !== "ImportDeclaration" || typeof stmt.source?.value !== "string") continue;
      const targetKey = normalizeModuleSpecPath(fileLabel, stmt.source.value);
      const srcSummary = targetKey ? sessionExports.get(targetKey) : null;
      if (!srcSummary) continue;
      for (const sp of stmt.specifiers || []) {
        const localNm = sp.local?.name;
        if (!localNm || globalMutated.has(localNm) || declCounts.get(localNm) !== 1) continue;
        if (sp.type === "ImportSpecifier") {
          const impNm = sp.imported?.type === "Identifier" ? sp.imported.name : String(sp.imported?.value || "");
          if (!impNm) continue;
          if (srcSummary.consts.has(impNm)) constsMap.set(localNm, srcSummary.consts.get(impNm));
          if (srcSummary.symbols.has(impNm)) symbolBindings.add(localNm);
          if (srcSummary.enumProps.has(impNm)) {
            constEnumPropsMap.set(localNm, srcSummary.enumProps.get(impNm));
            frozenEnumNames.add(localNm);
          }
          if (srcSummary.arraySubclasses.has(impNm)) importedArraySubclasses.add(localNm);
        } else if (sp.type === "ImportDefaultSpecifier") {
          if (srcSummary.consts.has("default")) constsMap.set(localNm, srcSummary.consts.get("default"));
          if (srcSummary.symbols.has("default")) symbolBindings.add(localNm);
          if (srcSummary.enumProps.has("default")) {
            constEnumPropsMap.set(localNm, srcSummary.enumProps.get("default"));
            frozenEnumNames.add(localNm);
          }
          if (srcSummary.arraySubclasses.has("default")) importedArraySubclasses.add(localNm);
        } else if (sp.type === "ImportNamespaceSpecifier" && srcSummary.consts.size > 0) {
          constEnumPropsMap.set(localNm, new Map(srcSummary.consts));
        }
      }
    }
  }
  if (!fileHasDirectEval && sourceText.length <= 4000000) {
    const enumCands = new Map();
    walkAst(ast, (n) => {
      if (n.type === "VariableDeclaration") {
        for (const d of n.declarations) {
          if (d.id.type === "Identifier" && d.init && !globalMutated.has(d.id.name) && declCounts.get(d.id.name) === 1) {
            const frozenObj = (n.kind === "const" && !nonConstBindings.has("Object")) ? unwrapObjectFreezeArg(d.init) : null;
            if (d.init.type === "Identifier" && taAliases.has(d.init.name)) {
              taAliases.set(d.id.name, taAliases.get(d.init.name));
            } else if (!nonConstBindings.has("Symbol") && d.init.type === "CallExpression" &&
                       ((d.init.callee.type === "Identifier" && d.init.callee.name === "Symbol") ||
                        (d.init.callee.type === "MemberExpression" && !d.init.callee.computed &&
                         d.init.callee.object.type === "Identifier" && d.init.callee.object.name === "Symbol"))) {
              symbolBindings.add(d.id.name);
            } else if (frozenObj && frozenObj.properties.length > 0 && frozenObj.properties.length <= 64) {
              enumCands.set(d.id.name, { declId: d.id, objExpr: frozenObj, isFrozen: true });
            } else if (n.kind === "const" && d.init.type === "ObjectExpression" && d.init.properties.length > 0 && d.init.properties.length <= 64) {
              enumCands.set(d.id.name, { declId: d.id, objExpr: d.init, isFrozen: false });
            } else {
              const val = evalConst(d.init, constsMap);
              if (val !== undefined) constsMap.set(d.id.name, val);
            }
          }
        }
      }
    });
    if (enumCands.size > 0) {
      const escapedEnums = new Set();
      walkAst(ast, (n, par) => {
        if (n.type === "Identifier" && enumCands.has(n.name)) {
          if (enumCands.get(n.name).isFrozen) return;
          if (n === enumCands.get(n.name).declId) return;
          if (par?.type === "Property" && par.key === n && !par.computed) return;
          if (par?.type === "MemberExpression" && par.property === n && !par.computed) return;
          if (par?.type === "MemberExpression" && !par.computed && par.object === n && par.property.type === "Identifier") return;
          escapedEnums.add(n.name);
        } else if ((n.type === "AssignmentExpression" && n.left.type === "MemberExpression" && n.left.object.type === "Identifier" && enumCands.has(n.left.object.name)) ||
                   (n.type === "UpdateExpression" && n.argument.type === "MemberExpression" && n.argument.object.type === "Identifier" && enumCands.has(n.argument.object.name)) ||
                   (n.type === "UnaryExpression" && n.operator === "delete" && n.argument.type === "MemberExpression" && n.argument.object.type === "Identifier" && enumCands.has(n.argument.object.name))) {
          const en = n.type === "AssignmentExpression" ? n.left.object.name : n.argument.object.name;
          escapedEnums.add(en);
        }
      });
      for (const [eName, { objExpr, isFrozen }] of enumCands.entries()) {
        if (escapedEnums.has(eName)) continue;
        const pMap = new Map();
        let allConst = true;
        for (const pr of objExpr.properties) {
          if (pr.type !== "Property" || pr.computed || pr.kind !== "init") { allConst = false; break; }
          const kNm = pr.key.type === "Identifier" ? pr.key.name : (typeof pr.key.value === "string" ? pr.key.value : null);
          const cv = kNm ? evalConst(pr.value, constsMap) : undefined;
          if (!kNm || cv === undefined) { allConst = false; break; }
          pMap.set(kNm, cv);
        }
        if (allConst && pMap.size > 0) {
          constEnumPropsMap.set(eName, pMap);
          if (isFrozen) frozenEnumNames.add(eName);
        }
      }
    }
  }

  const isTbcTarget = true;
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
    scriptGlobals._mutated = globalMutated;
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

  // Annotate every AST function node with its lexical enclosing class chain & visible outer lexical bindings
  const collectScopeDecls = (stmts, baseSet) => {
    let out = null;
    const add = (nm) => { if (!nm) return; if (!out) out = new Set(baseSet); out.add(nm); };
    for (const st of stmts || []) {
      const d = (st.type === "ExportNamedDeclaration" || st.type === "ExportDefaultDeclaration") ? st.declaration : st;
      if (!d) continue;
      if ((d.type === "FunctionDeclaration" || d.type === "ClassDeclaration") && d.id?.name) add(d.id.name);
      else if (d.type === "VariableDeclaration") {
        for (const vd of d.declarations) forEachBindingId(vd.id, add);
      } else if (st.type === "ImportDeclaration") {
        for (const sp of st.specifiers || []) if (sp.local?.name) add(sp.local.name);
      }
    }
    return out || baseSet;
  };
  const annotateClassScopes = (node, clsStack, lexVisible, parent = null) => {
    if (!node || typeof node !== "object") return;
    let nextStack = clsStack;
    let nextLex = lexVisible;
    if (node.type === "Program" || node.type === "BlockStatement") {
      nextLex = collectScopeDecls(node.body, lexVisible);
    }
    const resolveCanonicalClassName = (clsNd, parNd) => {
      if (clsNd.type === "ClassExpression" && parNd?.type === "VariableDeclarator" &&
          parNd.id.type === "Identifier" && !globalMutated.has(parNd.id.name)) {
        return parNd.id.name;
      }
      return clsNd.id?.name || (parNd?.type === "VariableDeclarator" && parNd.id.type === "Identifier" ? parNd.id.name : null);
    };
    if (node.type === "ClassDeclaration" || node.type === "ClassExpression") {
      const cn = resolveCanonicalClassName(node, parent);
      if (cn) {
        nextStack = [...clsStack, cn];
        if (!nextLex.has(cn)) { nextLex = new Set(nextLex); nextLex.add(cn); }
        if (node.id?.name && !nextLex.has(node.id.name)) { nextLex = new Set(nextLex); nextLex.add(node.id.name); }
      }
    }
    if (isFnNode(node)) {
      if (nextStack.length > 0) node._enclosingClasses = nextStack;
      node._visibleLexBindings = nextLex;
      let innerLex = nextLex;
      if (node.id?.name && !innerLex.has(node.id.name)) { innerLex = new Set(innerLex); innerLex.add(node.id.name); }
      for (const p of node.params || []) {
        forEachBindingId(p, (nm) => {
          if (!innerLex.has(nm)) { innerLex = new Set(innerLex); innerLex.add(nm); }
        });
      }
      walkBodyNoNestedFn(node.body, (bn) => {
        if (bn.type === "VariableDeclaration" && bn.kind === "var") {
          for (const vd of bn.declarations) forEachBindingId(vd.id, (nm) => {
            if (!innerLex.has(nm)) { innerLex = new Set(innerLex); innerLex.add(nm); }
          });
        }
      });
      nextLex = innerLex;
    }
    forEachAstChild(node, (ch) => annotateClassScopes(ch, nextStack, nextLex, node));
  };
  annotateClassScopes(ast, [], new Set());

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
    classProtoGetters: new Map(), // className -> Map(pubName -> fnNode)
    classDeclaredMembers: new Map(), // className -> Set(memberName)
    resolvableGetters: new Map(), // className -> Map(pubName -> { ownerClass, prop, fnNode })
    brandedClasses: new Set(),    // classes declaring instance private methods
    subclassedClasses: new Set(), // base classes extended via `extends Base`
    superClassOf: new Map(),      // derivedClass -> baseClass
    allClassNames: new Set(),
    arraySubclasses: new Set(),
    stringAliases: new Set(["String"]),
    strictObjFields: new Set(),
    strictBoolFields: new Set(),
    strictStrFields: new Set(),
    callableKernelNodes: new Set(),
    fnNodeToKernelKey: new Map(),
    rawMethodNodes: [],           // [{ className, methodName, kernelKey, isPrivate, fnNode }]
    kernelMethodRetTy: new Map(), // methodName or `${className}.#${name}` -> retType
    kernelMethodParamObj: new Map(), // kernelKey -> Set<userArgIdx> expecting PLAIN_OBJ
    preLiveCallJsProps: new Map(),
    preLiveFreeCallJsArities: new Set(),
  } : null;

  if (bundleOopInfo) {
    for (const impArrCls of importedArraySubclasses) {
      bundleOopInfo.allClassNames.add(impArrCls);
      bundleOopInfo.arraySubclasses.add(impArrCls);
    }
    // Pass 0: Collect all class names, inheritance links, private fields/methods, trivial private getters & mutated static props
    walkAst(ast, (stmt, parent) => {
      if (stmt.type === "AssignmentExpression" && stmt.left.type === "MemberExpression" && !stmt.left.computed &&
          stmt.left.object.type === "Identifier" && stmt.left.property.type === "Identifier") {
        bundleOopInfo.mutatedStaticProps.add(`${stmt.left.object.name}.${stmt.left.property.name}`);
      }
      if (stmt.type === "VariableDeclarator" && stmt.id?.type === "Identifier" &&
          stmt.init?.type === "Identifier" && stmt.init.name === "String" && !globalMutated.has(stmt.id.name)) {
        bundleOopInfo.stringAliases.add(stmt.id.name);
      }
      if (stmt.type === "ClassDeclaration" || stmt.type === "ClassExpression") {
        const cName = (stmt.type === "ClassExpression" && parent?.type === "VariableDeclarator" &&
                       parent.id.type === "Identifier" && !globalMutated.has(parent.id.name))
          ? parent.id.name
          : (stmt.id?.name || (parent?.type === "VariableDeclarator" && parent.id.type === "Identifier" ? parent.id.name : null));
        if (!cName) return;
        bundleOopInfo.allClassNames.add(cName);
        if (stmt.superClass?.type === "Identifier") {
          bundleOopInfo.subclassedClasses.add(stmt.superClass.name);
          bundleOopInfo.superClassOf.set(cName, stmt.superClass.name);
          if (stmt.superClass.name === "Array" && !globalMutated.has(cName)) {
            const els = stmt.body?.body || [];
            const canFastSubArr = els.every((el) =>
              !(el.type === "PropertyDefinition" && !el.static) &&
              !(el.type === "MethodDefinition" && !el.static &&
                (el.kind === "constructor" || (el.key?.type === "Identifier" && el.key.name === "push"))));
            if (canFastSubArr) bundleOopInfo.arraySubclasses.add(cName);
          }
        }
        const pFields = new Set();
        const pMethods = new Set();
        const gMap = new Map();
        const pgMap = new Map();
        const declMembers = new Set();
        for (const el of stmt.body?.body || []) {
          if (!el.static && !el.computed && el.key?.type === "Identifier") {
            declMembers.add(el.key.name);
          }
          if (el.type === "PropertyDefinition" && el.key?.type === "PrivateIdentifier") {
            pFields.add("#" + el.key.name);
          } else if (el.type === "MethodDefinition" && el.key?.type === "PrivateIdentifier") {
            if (el.kind === "method") {
              pMethods.add("#" + el.key.name);
              if (!el.static) bundleOopInfo.brandedClasses.add(cName);
            }
          } else if (el.type === "MethodDefinition" && !el.static && !el.computed && el.kind === "get" && el.key?.type === "Identifier") {
            if (el.value && !el.value.async && !el.value.generator && el.value.params?.length === 0 &&
                (el.value.end - el.value.start) <= 600) {
              pgMap.set(el.key.name, el.value);
            }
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
        bundleOopInfo.classProtoGetters.set(cName, pgMap);
        bundleOopInfo.classDeclaredMembers.set(cName, declMembers);
      }
    });
    // Propagate inherited trivial private getters & resolve non-overridden hierarchy getters
    for (const cName of bundleOopInfo.allClassNames) {
      const gMap = bundleOopInfo.classGetters.get(cName);
      let sup = bundleOopInfo.superClassOf.get(cName);
      while (sup && gMap) {
        const sg = bundleOopInfo.classGetters.get(sup);
        if (sg) for (const [gk, gv] of sg.entries()) if (!gMap.has(gk)) gMap.set(gk, gv);
        sup = bundleOopInfo.superClassOf.get(sup);
      }
    }
    {
      const subClassesOf = new Map();
      for (const [sub, sup] of bundleOopInfo.superClassOf.entries()) {
        if (!subClassesOf.has(sup)) subClassesOf.set(sup, []);
        subClassesOf.get(sup).push(sub);
      }
      const anyDescendantDeclares = (rootCls, propNm) => {
        const q = [...(subClassesOf.get(rootCls) || [])];
        const seen = new Set();
        while (q.length > 0) {
          const d = q.pop();
          if (seen.has(d)) continue;
          seen.add(d);
          if (bundleOopInfo.classDeclaredMembers.get(d)?.has(propNm)) return true;
          for (const ch of (subClassesOf.get(d) || [])) q.push(ch);
        }
        return false;
      };
      for (const cName of bundleOopInfo.allClassNames) {
        const rMap = new Map();
        const shadowedInAncestors = new Set();
        let cur = cName;
        const seenC = new Set();
        while (cur && !seenC.has(cur)) {
          seenC.add(cur);
          const pg = bundleOopInfo.classProtoGetters.get(cur);
          const dm = bundleOopInfo.classDeclaredMembers.get(cur);
          if (pg) {
            for (const [gNm, gFn] of pg.entries()) {
              if (rMap.has(gNm) || shadowedInAncestors.has(gNm)) continue;
              if (!anyDescendantDeclares(cName, gNm)) {
                rMap.set(gNm, { ownerClass: cur, prop: gNm, fnNode: gFn });
              }
            }
          }
          if (dm) {
            for (const mNm of dm) shadowedInAncestors.add(mNm);
          }
          cur = bundleOopInfo.superClassOf.get(cur);
        }
        if (rMap.size > 0) bundleOopInfo.resolvableGetters.set(cName, rMap);
      }
    }

    const collectFreeRefs = (rootNd, localNames) => {
      const refs = new Set();
      if (!rootNd) return refs;
      walkAst(rootNd, (n, par) => {
        if (n.type !== "Identifier" || localNames.has(n.name) || BUILTIN_GLOBALS.has(n.name) || n.name === "undefined" || constEnumPropsMap.has(n.name)) return;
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
        case "LogicalExpression":
          return (nd.operator === "&&" || nd.operator === "||") &&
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
          if (nd.object.type === "Identifier" && !allowedIds.has(nd.object.name) && constEnumPropsMap.get(nd.object.name)?.has(nd.property.name)) return true;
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
      if (!blockNd || blockNd.type !== "BlockStatement" || blockNd.body.length === 0 || blockNd.body.length > 20) return false;
      if (blockNd.end - blockNd.start > 1600) return false;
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
          if (stmtCnt > 24) { bad = true; return; }
        }
        if (n.type === "CallExpression") {
          if (n.arguments.some((a) => a.type === "SpreadElement")) { bad = true; return; }
          if (n.callee.type === "MemberExpression" && !n.callee.computed) {
            const pNm = n.callee.property.type === "PrivateIdentifier" ? ("#" + n.callee.property.name) : n.callee.property.name;
            if (pNm === selfMethodName) { bad = true; return; }
          } else if (n.callee.type === "Identifier" && n.callee.name !== selfMethodName && n.callee.name !== "eval") {
            // allow non-recursive free call inside inlined sibling block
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
      if (!inlineExpr && sourceText.length <= 4000000 && fnNd.body?.type === "BlockStatement") {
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
        const cName = (stmt.type === "ClassExpression" && parent?.type === "VariableDeclarator" &&
                       parent.id.type === "Identifier" && !globalMutated.has(parent.id.name))
          ? parent.id.name
          : (stmt.id?.name || (parent?.type === "VariableDeclarator" && parent.id.type === "Identifier" ? parent.id.name : null));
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
          if (cn !== "Array" && !bundleOopInfo.ctors.has(cn) && !bundleOopInfo.arraySubclasses.has(cn)) badNew = true;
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
          const cn = (node.type === "ClassExpression" && parent?.type === "VariableDeclarator" &&
                      parent.id.type === "Identifier" && !globalMutated.has(parent.id.name))
            ? parent.id.name
            : (node.id?.name || (parent?.type === "VariableDeclarator" && parent.id.type === "Identifier" ? parent.id.name : null));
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
      const knownStr = new Set();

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
      const mergeStrTags = (tags) => {
        if (tags.length === 0) return "OTHER";
        if (tags.some((t) => t !== "STR" && t !== "SELF")) return "OTHER";
        return tags.some((t) => t === "STR") ? "STR" : "SELF";
      };
      const mergeModeTags = (mode, tags) =>
        mode === "OBJ" ? mergeObjTags(tags) : mode === "STR" ? mergeStrTags(tags) : mergeBoolTags(tags);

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
          if (typeof ex.value === "string") return "STR";
          return "OTHER";
        }
        if (ex.type === "TemplateLiteral") return "STR";
        if (ex.type === "CallExpression" && ex.callee.type === "Identifier" && bundleOopInfo.stringAliases.has(ex.callee.name)) return "STR";
        if (ex.type === "CallExpression" && ex.callee.type === "MemberExpression" && !ex.callee.computed &&
            ex.callee.property.type === "Identifier" &&
            ["toLowerCase", "toUpperCase", "trim", "trimStart", "trimEnd", "substring", "substr"].includes(ex.callee.property.name)) return "STR";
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
          return mergeModeTags(mode, [t1, t2]);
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
              return mergeModeTags(mode, tags);
            });
          }
          const lMap = fnLocalAssigns.get(fnNode);
          if (lMap?.has(ex.name)) {
            const vKey = `${mode}:L:${getFnUid(fnNode)}:${ex.name}`;
            const rhsList = lMap.get(ex.name);
            if (!rhsList || rhsList.length === 0 || rhsList.length > 64) return "OTHER";
            return evalKeyMemo(vKey, visiting, () => {
              const tags = rhsList.map((re) => classifyExpr(re, fnNode, cName, mode, visiting, depth + 1));
              return mergeModeTags(mode, tags);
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
          if (mode === "STR" && knownStr.has(fk)) return "STR";
          const vKey = `${mode}:F:${fk}`;
          if (visiting.has(vKey)) return "SELF";
          if (fieldAssigns.has(fk) && depth <= 6) {
            const list = fieldAssigns.get(fk);
            if (list.length > 0 && list.length <= 64) {
              return evalKeyMemo(vKey, visiting, () => {
                const tags = list.map((it) => classifyExpr(it.expr, it.fnNode, it.className, mode, visiting, depth + 1));
                return mergeModeTags(mode, tags);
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
                return mergeModeTags(mode, tags);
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
                return mergeModeTags(mode, tags);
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

          const vStr = new Set([`STR:F:${pk}`]);
          const sTags = list.map((it) => classifyExpr(it.expr, it.fnNode, it.className, "STR", vStr, 0));
          if (mergeStrTags(sTags) === "STR") knownStr.add(pk);
          else knownStr.delete(pk);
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
      bundleOopInfo.strictStrFields = knownStr;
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
    const expectedConcreteCnt = new Map(); // kernelKey -> total concrete non-subclassed method count
    for (const rm of bundleOopInfo.rawMethodNodes) {
      if (bundleOopInfo.subclassedClasses.has(rm.className)) continue;
      expectedConcreteCnt.set(rm.kernelKey, (expectedConcreteCnt.get(rm.kernelKey) || 0) + 1);
    }
    const rmDepMeta = new Map(); // rm -> { refs: Set<string>, hasSelfCall: boolean }
    const rmVoteCache = new Map(); // rm -> { ok: boolean, rt, pStart, uCnt, paramTypes }
    let prevChangedKeys = null;
    for (let round = 0; round < maxVoteRounds; round++) {
      const compiledConcreteCnt = new Map(); // kernelKey -> compiled concrete count
      const methodRetVotes = new Map(); // kernelKey -> Set of retTypes
      const methodParamVotes = new Map(); // kernelKey -> Map<uIdx, Array<TypeKind>>
      const recordMethodVote = (rm, rt, pStart, uCnt, paramTypes) => {
        if (!bundleOopInfo.subclassedClasses.has(rm.className)) {
          compiledConcreteCnt.set(rm.kernelKey, (compiledConcreteCnt.get(rm.kernelKey) || 0) + 1);
        }
        if (!methodRetVotes.has(rm.kernelKey)) methodRetVotes.set(rm.kernelKey, new Set());
        methodRetVotes.get(rm.kernelKey).add(rt);
        if (!methodParamVotes.has(rm.kernelKey)) methodParamVotes.set(rm.kernelKey, new Map());
        const pmv = methodParamVotes.get(rm.kernelKey);
        for (let ui = 0; ui < uCnt && (pStart + ui) < paramTypes.length; ui++) {
          if (!pmv.has(ui)) pmv.set(ui, []);
          pmv.get(ui).push(paramTypes[pStart + ui]);
        }
      };
      for (const rm of bundleOopInfo.rawMethodNodes) {
        if (rm.fnNode.end - rm.fnNode.start > 8000) continue;
        let dep = rmDepMeta.get(rm);
        if (!dep) {
          const refs = new Set([rm.kernelKey]);
          let hasSelfCall = false;
          if (rm.fnNode.body) {
            walkBodyNoNestedFn(rm.fnNode.body, (n) => {
              if (n.type === "CallExpression" && n.callee.type === "MemberExpression" && !n.callee.computed) {
                if (n.callee.property.type === "PrivateIdentifier") {
                  const pnm = "#" + n.callee.property.name;
                  if (pnm === rm.methodName) hasSelfCall = true;
                  if (rm.className) refs.add(`${rm.className}.${pnm}`);
                } else if (n.callee.property.type === "Identifier") {
                  const mnm = n.callee.property.name;
                  if (mnm === rm.methodName) hasSelfCall = true;
                  refs.add(mnm);
                }
              }
            });
          }
          dep = { refs, hasSelfCall };
          rmDepMeta.set(rm, dep);
        }
        if (prevChangedKeys && rmVoteCache.has(rm)) {
          let affected = false;
          for (const ck of prevChangedKeys) {
            if (dep.refs.has(ck)) { affected = true; break; }
          }
          if (!affected) {
            const cached = rmVoteCache.get(rm);
            if (cached.ok) recordMethodVote(rm, cached.rt, cached.pStart, cached.uCnt, cached.paramTypes);
            continue;
          }
        }
        const hadPrev = bundleOopInfo.kernelMethodRetTy.has(rm.kernelKey);
        if (!hadPrev && dep.hasSelfCall) {
          bundleOopInfo.kernelMethodRetTy.set(rm.kernelKey, guessSelfMethodRet(rm.fnNode, rm.className));
        }
        const mb = new UniversalSSABuilder(rm.fnNode, rm.methodName, constsMap, new Set(), globalStrPool, new Set(), null, TA_ENUM_BY_NAME, null, bundleOopInfo, scriptGlobals);
        if (mb.abortedReason) {
          if (!hadPrev) bundleOopInfo.kernelMethodRetTy.delete(rm.kernelKey);
          rmVoteCache.set(rm, { ok: false });
          continue;
        }
        mb.finalizeSignature();
        const mfn = mb.build();
        if (!hadPrev) bundleOopInfo.kernelMethodRetTy.delete(rm.kernelKey);
        if (mfn.fallbackOnly || isPureDeoptStub(mfn)) { rmVoteCache.set(rm, { ok: false }); continue; }
        scalarizeNonEscapingObjects(mfn);
        inferUniversalTypes(mfn);
        optimizeCFG(mfn);
        const isCallableTarget = bundleOopInfo.callableKernelNodes.has(rm.fnNode);
        if (!isCallableTarget && !hasAnyLoopHeader(mfn) && !mfn.hasCallSelf && computeStraightLineWork(mfn) < getMinSlWork()) { rmVoteCache.set(rm, { ok: false }); continue; }
        if (!validateCompiledFunction(mfn, new Map(), !isCallableTarget, true)) { rmVoteCache.set(rm, { ok: false }); continue; }
        const hasRealBodyOp = mfn.blocks.some((b) => b.instrs.some((i) => !i.dead && i.op !== "Param" && i.op !== "Return" && !(i.op === "ConstF64" && i.extra?.value === 0) && !(i.op === "ConstI32" && i.extra?.value === 0)));
        if (!hasRealBodyOp) { rmVoteCache.set(rm, { ok: false }); continue; }
        const msig = computeFunctionC2CSig(mfn);
        if (!msig) { rmVoteCache.set(rm, { ok: false }); continue; }
        for (const mbk of mfn.blocks) {
          for (const mins of mbk.instrs) {
            if (mins.dead || mins.op !== "CallJS") continue;
            if (mins.extra.isPropCall && mins.extra.prop) {
              const mac = mins.args.length - 1;
              let ms = bundleOopInfo.preLiveCallJsProps.get(mins.extra.prop);
              if (!ms) { ms = new Set(); bundleOopInfo.preLiveCallJsProps.set(mins.extra.prop, ms); }
              ms.add(mac);
            } else {
              bundleOopInfo.preLiveFreeCallJsArities.add(mins.args.length - 2);
            }
          }
        }
        const rt = msig.retType === AGG_RET ? (msig.aggMeta?.isTuple ? null : TypeKind.PLAIN_OBJ) : msig.retType;
        if (!rt) { rmVoteCache.set(rm, { ok: false }); continue; }
        const pStart = mb.usesThis ? 1 : 0;
        const uCnt = mb.origParamNames.length;
        rmVoteCache.set(rm, { ok: true, rt, pStart, uCnt, paramTypes: msig.paramTypes });
        recordMethodVote(rm, rt, pStart, uCnt, msig.paramTypes);
      }
      const nextChangedKeys = new Set();
      for (const [kKey, rSet] of methodRetVotes.entries()) {
        if (protoDynSlots.has(kKey)) continue;
        const expCnt = expectedConcreteCnt.get(kKey) || 0;
        const gotCnt = compiledConcreteCnt.get(kKey) || 0;
        if (expCnt > 0 && gotCnt < expCnt) {
          if (bundleOopInfo.kernelMethodRetTy.has(kKey)) {
            bundleOopInfo.kernelMethodRetTy.delete(kKey);
            bundleOopInfo.kernelMethodParamObj.delete(kKey);
            nextChangedKeys.add(kKey);
          }
          continue;
        }
        let nextRt = null;
        if (rSet.size === 1) nextRt = [...rSet][0];
        else if (rSet.size === 2 && rSet.has(TypeKind.INT32) && rSet.has(TypeKind.FLOAT64)) nextRt = TypeKind.FLOAT64;
        if (nextRt && bundleOopInfo.kernelMethodRetTy.get(kKey) !== nextRt) {
          bundleOopInfo.kernelMethodRetTy.set(kKey, nextRt);
          nextChangedKeys.add(kKey);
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
          nextChangedKeys.add(kKey);
        }
      }
      if (nextChangedKeys.size === 0) break;
      prevChangedKeys = nextChangedKeys;
    }
  }

  if (!fileHasDirectEval && sessionExports) {
    const modKey = normalizeModuleSpecPath(fileLabel);
    if (modKey) {
      const modSummary = {
        consts: new Map(),
        enumProps: new Map(),
        symbols: new Set(),
        arraySubclasses: new Set(),
      };
      const recordLocalExport = (localNm, expNm) => {
        if (!localNm || !expNm || globalMutated.has(localNm) || declCounts.get(localNm) !== 1) return;
        if (!nonConstBindings.has(localNm)) {
          if (constsMap.has(localNm)) modSummary.consts.set(expNm, constsMap.get(localNm));
          if (symbolBindings.has(localNm)) modSummary.symbols.add(expNm);
          if (frozenEnumNames.has(localNm) && constEnumPropsMap.has(localNm)) {
            modSummary.enumProps.set(expNm, constEnumPropsMap.get(localNm));
          }
        }
        if (bundleOopInfo?.arraySubclasses.has(localNm)) modSummary.arraySubclasses.add(expNm);
      };
      for (const stmt of ast.body || []) {
        if (stmt.type === "ExportNamedDeclaration") {
          if (stmt.declaration) {
            const d = stmt.declaration;
            if (d.type === "VariableDeclaration" && d.kind === "const") {
              for (const vd of d.declarations) {
                if (vd.id.type === "Identifier") recordLocalExport(vd.id.name, vd.id.name);
              }
            } else if (d.type === "ClassDeclaration" && d.id?.name) {
              recordLocalExport(d.id.name, d.id.name);
            }
          } else if (stmt.source && typeof stmt.source.value === "string") {
            const reKey = normalizeModuleSpecPath(fileLabel, stmt.source.value);
            const reSum = reKey ? sessionExports.get(reKey) : null;
            if (reSum) {
              for (const sp of stmt.specifiers || []) {
                const sNm = sp.local?.type === "Identifier" ? sp.local.name : String(sp.local?.value || "");
                const eNm = sp.exported?.type === "Identifier" ? sp.exported.name : String(sp.exported?.value || "");
                if (!sNm || !eNm) continue;
                if (reSum.consts.has(sNm)) modSummary.consts.set(eNm, reSum.consts.get(sNm));
                if (reSum.symbols.has(sNm)) modSummary.symbols.add(eNm);
                if (reSum.enumProps.has(sNm)) modSummary.enumProps.set(eNm, reSum.enumProps.get(sNm));
                if (reSum.arraySubclasses.has(sNm)) modSummary.arraySubclasses.add(eNm);
              }
            }
          } else {
            for (const sp of stmt.specifiers || []) {
              const lNm = sp.local?.type === "Identifier" ? sp.local.name : null;
              const eNm = sp.exported?.type === "Identifier" ? sp.exported.name : String(sp.exported?.value || "");
              if (lNm && eNm) recordLocalExport(lNm, eNm);
            }
          }
        } else if (stmt.type === "ExportDefaultDeclaration") {
          const d = stmt.declaration;
          if (d?.type === "Identifier") {
            recordLocalExport(d.name, "default");
          } else if (d?.type === "ClassDeclaration" && d.id?.name) {
            recordLocalExport(d.id.name, "default");
          } else {
            const frz = !nonConstBindings.has("Object") ? unwrapObjectFreezeArg(d) : null;
            if (frz && frz.properties.length > 0 && frz.properties.length <= 64) {
              const pMap = new Map();
              let allC = true;
              for (const pr of frz.properties) {
                if (pr.type !== "Property" || pr.computed || pr.kind !== "init") { allC = false; break; }
                const kNm = pr.key.type === "Identifier" ? pr.key.name : (typeof pr.key.value === "string" ? pr.key.value : null);
                const cv = kNm ? evalConst(pr.value, constsMap) : undefined;
                if (!kNm || cv === undefined) { allC = false; break; }
                pMap.set(kNm, cv);
              }
              if (allC && pMap.size > 0) modSummary.enumProps.set("default", pMap);
            } else {
              const cv = evalConst(d, constsMap);
              if (cv !== undefined) modSummary.consts.set("default", cv);
            }
          }
        } else if (stmt.type === "ExportAllDeclaration" && typeof stmt.source?.value === "string" && !stmt.exported) {
          const reKey = normalizeModuleSpecPath(fileLabel, stmt.source.value);
          const reSum = reKey ? sessionExports.get(reKey) : null;
          if (reSum) {
            for (const [k, v] of reSum.consts.entries()) if (k !== "default" && !modSummary.consts.has(k)) modSummary.consts.set(k, v);
            for (const k of reSum.symbols) if (k !== "default") modSummary.symbols.add(k);
            for (const [k, v] of reSum.enumProps.entries()) if (k !== "default" && !modSummary.enumProps.has(k)) modSummary.enumProps.set(k, v);
            for (const k of reSum.arraySubclasses) if (k !== "default") modSummary.arraySubclasses.add(k);
          }
        }
      }
      if (modSummary.consts.size > 0 || modSummary.enumProps.size > 0 || modSummary.symbols.size > 0 || modSummary.arraySubclasses.size > 0) {
        sessionExports.set(modKey, modSummary);
      }
    }
  }

  const fileLiveCallJsProps = new Map(); // propName -> Set<argc>
  const fileLiveFreeCallJsArities = new Set(bundleOopInfo?.preLiveFreeCallJsArities || []); // Set<argc>
  if (bundleOopInfo?.preLiveCallJsProps) {
    for (const [pk, ps] of bundleOopInfo.preLiveCallJsProps.entries()) fileLiveCallJsProps.set(pk, new Set(ps));
  }
  const recordLiveCallJsFromFn = (fn) => {
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (ins.dead || ins.op !== "CallJS") continue;
        if (ins.extra.isPropCall && ins.extra.prop) {
          const ac = ins.args.length - 1;
          let s = fileLiveCallJsProps.get(ins.extra.prop);
          if (!s) { s = new Set(); fileLiveCallJsProps.set(ins.extra.prop, s); }
          s.add(ac);
        } else {
          fileLiveFreeCallJsArities.add(ins.args.length - 2);
        }
      }
    }
  };
  const potentialCbProps = new Set();
  let hasPotentialFreeCall = false;
  if (isTbcTarget && !fileHasDirectEval) {
    walkAst(ast, (n) => {
      if (n.type !== "CallExpression" || isRecognizedInlineHofCall(n, bundleOopInfo)) return;
      if (n.callee.type === "MemberExpression" && !n.callee.computed && n.callee.property.type === "Identifier") {
        potentialCbProps.add(n.callee.property.name);
      } else if (n.callee.type === "Identifier") {
        hasPotentialFreeCall = true;
      }
    });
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
    const scopeDirectCounts = new Map();
    const scopeDirectConsts = new Set();
    if (fnOwner) {
      for (const p of fnOwner.params) {
        forEachBindingId(p, (nm) => {
          localDeclsInScope.add(nm);
          localNonConstVars.add(nm);
          scopeDirectCounts.set(nm, (scopeDirectCounts.get(nm) || 0) + 1);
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
            scopeDirectCounts.set(d.id.name, (scopeDirectCounts.get(d.id.name) || 0) + 1);
            if (n.kind !== "const") localNonConstVars.add(d.id.name);
            else {
              localNonConstVars.delete(d.id.name);
              if (d.init) scopeDirectConsts.add(d.id.name);
            }
          } else {
            forEachBindingId(d.id, (nm) => {
              localDeclsInScope.add(nm);
              scopeDirectCounts.set(nm, (scopeDirectCounts.get(nm) || 0) + 1);
              if (n.kind !== "const") localNonConstVars.add(nm);
              else localNonConstVars.delete(nm);
            });
          }
        }
      }
      if ((n.type === "FunctionDeclaration" || n.type === "ClassDeclaration") && n.id?.name) {
        localDeclsInScope.add(n.id.name);
        scopeDirectCounts.set(n.id.name, (scopeDirectCounts.get(n.id.name) || 0) + 1);
      }
    });
    const isImmutableScopeHelperName = (nm) =>
      Boolean(nm && (!globalMutated.has(nm) ||
                     (scopeDirectConsts.has(nm) && scopeDirectCounts.get(nm) === 1)));

    const candidateFnNodes = [];
    const directNamedHelpers = new Map();
    function collectChildFunctions(node, parent) {
      if (!node || typeof node !== "object") return;
      if (node !== scopeNode && isFnNode(node)) {
        if (parent && parent.type === "CallExpression" && isRecognizedInlineHofCall(parent, bundleOopInfo) && parent.arguments[0] === node) return;
        let assignedName = node.id?.name || null;
        if (!assignedName && parent && parent.type === "VariableDeclarator" && parent.id.type === "Identifier" && isImmutableScopeHelperName(parent.id.name)) {
          assignedName = parent.id.name;
        }
        candidateFnNodes.push({ fnNode: node, parent, assignedName });
        if (assignedName && isImmutableScopeHelperName(assignedName)) directNamedHelpers.set(assignedName, node);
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

    if (scopeHasDirectEval && diagFnMap && candidateFnNodes.length > 0) {
      for (let idx = 0; idx < candidateFnNodes.length; idx++) {
        const { fnNode, assignedName } = candidateFnNodes[idx];
        const m = measureFnAstWeight(fnNode);
        diagFnMap.set(fnNode, {
          file: fileLabel,
          line: lineOfPos(fnNode.start || 0),
          name: assignedName || `__anon_${idx}`,
          bytes: m.bytes,
          loops: m.loops,
          maxDepth: m.maxDepth,
          weight: m.weight,
          category: "bailout",
          bucket: "AST: enclosing direct eval / with scope",
          rawReason: "enclosing direct eval / with scope",
        });
      }
    }
    if (!scopeHasDirectEval && candidateFnNodes.length > 0) {
      const visibleHelperNames = new Set([...visibleHelpers.keys(), ...directNamedHelpers.keys()]);
      const builders = new Map();
      const declBuilders = new Map(visibleHelpers);
      // Top-level ESM let/var bindings live in the module's JSVarRef closure table (whereas classic-script globals use scriptGlobals)
      const lexicalVarRefEligible = (fnOwner || !isClassicScript) ? localNonConstVars : new Set();

      for (let idx = 0; idx < candidateFnNodes.length; idx++) {
        const { fnNode, parent, assignedName } = candidateFnNodes[idx];
        const name = assignedName || `__anon_${idx}`;
        const safeSelfName = (assignedName && isImmutableScopeHelperName(assignedName) &&
                              (declCounts.get(assignedName) === 1 || scopeDirectConsts.has(assignedName)))
          ? assignedName : null;
        const bld = new UniversalSSABuilder(fnNode, name, constsMap, visibleHelperNames, globalStrPool, lexicalVarRefEligible, bundleCmpInfo, taAliases, safeSelfName, bundleOopInfo, scriptGlobals);
        builders.set(fnNode, { bld, parent, name });
        if (assignedName && directNamedHelpers.get(assignedName) === fnNode && !bld.abortedReason && !bld.usesThis && bld.mutatedCaptureSet.size === 0) {
          declBuilders.set(assignedName, bld);
        }
      }
      for (const { bld } of builders.values()) {
        if (bld.abortedReason || !bld.protoGetterMap || bld.protoGetterMap.size === 0) continue;
        for (const [propNm, pg] of bld.protoGetterMap.entries()) {
          const gb = builders.get(pg.fnNode)?.bld;
          if (!gb || gb.abortedReason || !gb.usesThis || gb.mutatedCaptureSet.size > 0 || gb.origParamNames.length !== 0) continue;
          if (bld.localDecls.has(pg.ownerClass)) continue;
          let shadowed = false;
          for (const hc of gb.capturedSet) if (bld.localDecls.has(hc)) { shadowed = true; break; }
          if (shadowed) continue;
          if (bld.isAnyScriptGlobal(pg.ownerClass)) bld.usedScriptGlobals.add(pg.ownerClass);
          else bld.capturedSet.add(pg.ownerClass);
          if (bld.capturedSet.size > 24) {
            bld.capturedSet.delete(pg.ownerClass);
            continue;
          }
          declBuilders.set(pg.helperName, gb);
          bld.activeProtoGetters.add(propNm);
          bld.directHelperCalls.push({ name: pg.helperName, argc: 0, isProtoGetter: true });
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
              const allSitesCanCallJs = !call.isProtoGetter &&
                bld.directHelperCalls.every((c) => c.name !== call.name || (c.canCallJs && (c.canCallJsVoid || !bld.hasSelfCalls)));
              if (allSitesCanCallJs) {
                if (bld.isAnyScriptGlobal(call.name)) {
                  bld.usedScriptGlobals.add(call.name);
                  continue;
                }
                if (bld.capturedSet.has(call.name) || bld.capturedSet.size < 24) {
                  if (!bld.capturedSet.has(call.name)) { bld.capturedSet.add(call.name); capChanged = true; }
                  continue;
                }
              }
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
      const getPassiveCbKey = (fnNode, parent) => {
        if (!isTbcTarget || fnNode.async || fnNode.generator || (fnNode.end - fnNode.start) > 480) return null;
        if (parent && parent.type === "Property" && parent.kind === "init" && !parent.computed && parent.key?.type === "Identifier") {
          return potentialCbProps.has(parent.key.name) ? parent.key.name : null;
        }
        if (parent && parent.type === "AssignmentExpression" && parent.right === fnNode &&
            parent.left.type === "MemberExpression" && !parent.left.computed && parent.left.property.type === "Identifier") {
          return potentialCbProps.has(parent.left.property.name) ? parent.left.property.name : null;
        }
        if (parent && parent.type === "MethodDefinition" && !parent.static && parent.kind === "method" && !parent.computed && parent.key?.type === "Identifier") {
          return potentialCbProps.has(parent.key.name) ? parent.key.name : null;
        }
        if (hasPotentialFreeCall && parent &&
            (parent.type === "CallExpression" || parent.type === "NewExpression" ||
             parent.type === "VariableDeclarator" || fnNode.type === "FunctionDeclaration")) {
          return "*";
        }
        return null;
      };
      const stressAdm = isStressAdmission();
      for (const [fnNode, { bld, parent, name }] of builders.entries()) {
        if (bld.abortedReason) { bld.fn.fallbackOnly = true; continue; }
        const cbKey = getPassiveCbKey(fnNode, parent);
        if (!stressAdm && bld.loopCount === 0 && !bld.hasSelfCalls && !bld.hasSubArrayNew && bld.directHelperCalls.length === 0 &&
            !calledHelpers.has(name) && !bundleOopInfo?.callableKernelNodes.has(fnNode) && !cbKey &&
            (fnNode.end - fnNode.start) < 240) {
          bld.fn.fallbackOnly = true;
          bld.fn._coldLeafFiltered = true;
          continue;
        }
        bld.build();
      }
      const isPureDeoptFn = (f) =>
        f.blocks.length > 0 &&
        f.blocks[0].instrs.some((i) => !i.dead && i.op === "Deopt") &&
        !f.blocks.some((b) => b.instrs.some((i) => !i.dead && (i.op === "Return" || i.op === "ReturnAgg")));
      const c2cTargetMap = { sigs: new Map(), uids: new Map(), workersByName: new Map(), typeofStrIds };
      const c2cLeafFailed = new Set();
      let prevC2cAdded = null;
      for (let _c2cPass = 0; _c2cPass < 3; _c2cPass++) {
        const curC2cAdded = new Set();
        for (const hName of calledHelpers) {
          if (hName.startsWith("__get$")) continue;
          if (c2cTargetMap.sigs.has(hName) || c2cLeafFailed.has(hName)) continue;
          const hBld = declBuilders.get(hName);
          if (!hBld || hBld.abortedReason || hBld.mutatedCaptureList.length > 0 || hBld.fn.fallbackOnly || isPureDeoptFn(hBld.fn)) {
            c2cLeafFailed.add(hName);
            continue;
          }
          if (_c2cPass > 0) {
            let anyCalleeResolved = false;
            for (const sub of hBld.helperCaptureMap.keys()) if (prevC2cAdded.has(sub)) { anyCalleeResolved = true; break; }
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
              curC2cAdded.add(hName);
              continue;
            }
          }
          if (hBld.helperCaptureMap.size === 0) c2cLeafFailed.add(hName);
        }
        if (curC2cAdded.size === 0) break;
        prevC2cAdded = curC2cAdded;
      }

      const preparedEntries = [];
      const helperInlineFnCache = new Map();
      const getInlineableHelperFn = (hName) => {
        if (helperInlineFnCache.has(hName)) return helperInlineFnCache.get(hName);
        const hBld = declBuilders.get(hName);
        if (!hBld || hBld.abortedReason) {
          helperInlineFnCache.set(hName, null);
          return null;
        }
        const cloneBld = new UniversalSSABuilder(hBld.fnNode, hName, constsMap, hBld.visibleHelperNames, globalStrPool, new Set(), bundleCmpInfo, taAliases, hBld.selfName || null, bundleOopInfo, scriptGlobals);
        cloneBld.capturedSet = new Set(hBld.capturedSet);
        cloneBld.finalizeSignature();
        cloneBld.activeProtoGetters = new Set(hBld.activeProtoGetters || []);
        cloneBld.helperCaptureMap = new Map(hBld.helperCaptureMap);
        cloneBld.helperDefaultConsts = new Map(hBld.helperDefaultConsts);
        const hFn = cloneBld.build();
        if (hFn.fallbackOnly || hFn.hasCallSelf) {
          helperInlineFnCache.set(hName, null);
          return null;
        }
        let cnt = 0;
        for (const cb of hFn.blocks) cnt += cb.instrs.length + cb.phis.length;
        const res = cnt <= 160 ? hFn : null;
        helperInlineFnCache.set(hName, res);
        return res;
      };
      for (const [fnNode, info] of builders.entries()) {
        const { bld, parent, name } = info;
        const fn = bld.fn;
        if (fn.fallbackOnly) continue;
        if (fnNode.generator || fnNode.async) continue;
        if (parent && parent.type === "CallExpression" && parent.callee === fnNode) continue;
        if (parent && parent.type === "MethodDefinition" && parent.kind !== "method" && !(isTbcTarget && !parent.static && parent.kind === "get" && !parent.computed && fnNode.params.length === 0)) continue;
        if (parent && parent.type === "Property" && (parent.kind === "get" || parent.kind === "set")) continue;
        const isPreInlineDeoptEntry = fn.blocks.length > 0 && fn.blocks[0].instrs.some((i) => !i.dead && i.op === "Deopt") &&
                                      !fn.blocks.some((b) => b.instrs.some((i) => !i.dead && (i.op === "Return" || i.op === "ReturnAgg")));
        if (isPreInlineDeoptEntry) continue;
        if (bld.helperCaptureMap.size > 0) {
          const neededHelpers = new Map();
          const _nhQ = [...bld.helperCaptureMap.keys()];
          while (_nhQ.length > 0) {
            const curH = _nhQ.pop();
            if (curH === fn.name || neededHelpers.has(curH)) continue;
            const hFn = getInlineableHelperFn(curH);
            if (!hFn) continue;
            neededHelpers.set(curH, hFn);
            const hBld = declBuilders.get(curH);
            for (const subH of hBld.helperCaptureMap.keys()) {
              if (subH !== fn.name && !neededHelpers.has(subH)) _nhQ.push(subH);
            }
          }
          if (neededHelpers.size > 0) {
            const miniMod = { functions: new Map(neededHelpers) };
            miniMod.functions.set(fn.name, fn);
            inlineModuleCallsV5(miniMod, fn.name, 160);
          }
        }
        const isPureDeoptEntry = fn.blocks.length > 0 && fn.blocks[0].instrs.some((i) => !i.dead && i.op === "Deopt") &&
                                 !fn.blocks.some((b) => b.instrs.some((i) => !i.dead && i.op === "Return"));
        if (isPureDeoptEntry) continue;
        const candOop = Boolean(bundleOopInfo?.callableKernelNodes.has(fnNode));
        const cbKey = getPassiveCbKey(fnNode, parent);
        const meetsSlWork = hasAnyLoopHeader(fn) || fn.hasCallSelf || hasLoopFreeSubArrayAlloc(fn) || computeStraightLineWork(fn) >= getMinSlWork();
        if (!meetsSlWork && !candOop && !cbKey) continue;
        scalarizeNonEscapingObjects(fn);
        const postSroaSl = computeStraightLineWork(fn);
        const meetsPostSroaWork = hasAnyLoopHeader(fn) || fn.hasCallSelf || hasLoopFreeSubArrayAlloc(fn) || postSroaSl >= getMinSlWork();
        const candPassiveCb = Boolean(cbKey && !hasAnyLoopHeader(fn) && !fn.hasCallSelf && postSroaSl >= 1 && postSroaSl <= 32);
        if (!meetsPostSroaWork && !candOop && !candPassiveCb) continue;
        inferUniversalTypes(fn, c2cTargetMap.sigs);
        optimizeCFG(fn);
        const hotValid = meetsPostSroaWork && validateCompiledFunction(fn, c2cTargetMap.sigs, true, true);
        const oopValid = !hotValid && candOop && validateCompiledFunction(fn, c2cTargetMap.sigs, false, true);
        const passiveCbValid = !hotValid && !oopValid && candPassiveCb && !bld.usesThis && validateCompiledFunction(fn, c2cTargetMap.sigs, false, false);
        if (!hotValid && !oopValid && !passiveCbValid) continue;
        const sig = computeFunctionC2CSig(fn);
        if (!sig || (passiveCbValid && sig.retType === AGG_RET)) continue;
        preparedEntries.push({
          fnNode, bld, parent, name, sig, fn, hotValid, oopValid, passiveCbValid, cbKey,
          kKey: bundleOopInfo?.fnNodeToKernelKey.get(fnNode) || null,
        });
      }

      // Transitively retain short polymorphic OOP overrides & passive C2C callbacks ONLY when targeted by a live caller!
      const liveCmkArities = new Map(); // kKey -> Set<argc>
      const matchesLiveCmk = (pe) => {
        if (!pe.oopValid || !pe.kKey) return false;
        const arSet = liveCmkArities.get(pe.kKey);
        if (!arSet) return false;
        for (const ac of arSet) {
          if (ac >= pe.bld.minArgs) return true;
        }
        return false;
      };
      const matchesLivePassiveCb = (pe) => {
        if (!pe.passiveCbValid || !pe.cbKey) return false;
        if (pe.cbKey === "*") {
          for (const ac of fileLiveFreeCallJsArities) {
            if (ac >= pe.bld.minArgs) return true;
          }
          return false;
        }
        const arSet = fileLiveCallJsProps.get(pe.cbKey);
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
          const prevPropCnt = fileLiveCallJsProps.size;
          const prevFreeCnt = fileLiveFreeCallJsArities.size;
          recordLiveCallJsFromFn(pe.fn);
          if (fileLiveCallJsProps.size !== prevPropCnt || fileLiveFreeCallJsArities.size !== prevFreeCnt) {
            cmkChanged = true;
          }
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
        const isLiveOop = !pe.hotValid && matchesLiveCmk(pe);
        const isPassiveC2C = !pe.hotValid && !isLiveOop && !bundleCmpInfo.list.some((rc) => rc.fnNode === pe.fnNode) && matchesLivePassiveCb(pe);
        if (!pe.hotValid && !isLiveOop && !isPassiveC2C) continue;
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
        readyEntries.push({ fnNode, bld, parent, name, sig, isPassiveC2C });
      }

      if (diagFnMap) {
        const readySet = new Set(readyEntries.map((r) => r.fnNode));
        const prepMap = new Map(preparedEntries.map((pe) => [pe.fnNode, pe]));
        const cmpSet = new Set(bundleCmpInfo.list.map((rc) => rc.fnNode));
        const inlinedOopNodes = new Set();
        if (bundleOopInfo) {
          for (const arr of bundleOopInfo.methodsByName.values()) {
            for (const cand of arr) if (cand.inlineExpr || cand.inlineBlock) inlinedOopNodes.add(cand.fnNode);
          }
          for (const cand of bundleOopInfo.staticMethods.values()) {
            if (cand.inlineExpr || cand.inlineBlock) inlinedOopNodes.add(cand.fnNode);
          }
          for (const cand of bundleOopInfo.privMethodMap.values()) {
            if (cand.inlineExpr || cand.inlineBlock) inlinedOopNodes.add(cand.fnNode);
          }
        }
        for (const [fnNode, { bld, parent, name }] of builders.entries()) {
          const fn = bld.fn;
          const m = measureFnAstWeight(fnNode);
          const line = lineOfPos(fnNode.start || 0);
          const dispName =
            parent && (parent.type === "MethodDefinition" || parent.type === "Property") && !parent.computed && parent.key?.name
              ? (parent.key.type === "PrivateIdentifier" ? `#${parent.key.name}` : parent.key.name)
              : name;
          let category = "bailout";
          let bucket = "VALID: unknown";
          let rawReason = "unknown";
          if (readySet.has(fnNode)) {
            category = "compiled_kernel";
            bucket = "COMPILED: kernel";
            rawReason = "compiled TBC kernel";
          } else if (
            cmpSet.has(fnNode) ||
            (c2cTargetMap.workersByName.get(name)?.uid !== null && c2cTargetMap.workersByName.get(name)?.uid !== undefined) ||
            inlinedOopNodes.has(fnNode)
          ) {
            category = "compiled_helper";
            bucket = "COMPILED: helper/cmp/inlined";
            rawReason = "compiled C2C/inlined/comparator";
          } else if (fn._coldLeafFiltered) {
            category = "filtered_cold";
            bucket = normalizeBailoutBucket("FILTER", "cold leaf (<240B, 0 loops)");
            rawReason = "cold leaf (<240B, 0 loops)";
          } else if (
            (parent && parent.type === "CallExpression" && parent.callee === fnNode) ||
            (parent && parent.type === "MethodDefinition" && parent.kind !== "method" && !(!parent.static && parent.kind === "get" && !parent.computed && fnNode.params.length === 0)) ||
            (parent && parent.type === "Property" && (parent.kind === "get" || parent.kind === "set"))
          ) {
            category = "filtered_cold";
            const kindLbl = parent.type === "CallExpression" ? "IIFE wrapper" : `class/obj ${parent.kind}`;
            bucket = normalizeBailoutBucket("FILTER", "IIFE / class ctor / setter");
            rawReason = kindLbl;
          } else if (bld.abortedReason) {
            category = "bailout";
            rawReason = bld.abortedReason;
            bucket = normalizeBailoutBucket("AST", rawReason);
          } else if (fn.fallbackOnly) {
            category = "bailout";
            rawReason = fn.fallbackReason || "SSA lowering fallback";
            const stg = rawReason.startsWith("mixed ") || rawReason.startsWith("boxed ") ? "TYPE" : "SSA";
            bucket = normalizeBailoutBucket(stg, rawReason);
          } else if (prepMap.has(fnNode)) {
            category = "filtered_cold";
            rawReason = "dead OOP/callback (no live AOT caller)";
            bucket = normalizeBailoutBucket("FILTER", rawReason);
          } else {
            const isPureDeopt = fn.blocks.length > 0 && fn.blocks[0].instrs.some((i) => !i.dead && i.op === "Deopt") &&
                                !fn.blocks.some((b) => b.instrs.some((i) => !i.dead && i.op === "Return"));
            const candOop = Boolean(bundleOopInfo?.callableKernelNodes.has(fnNode));
            const cbKey = getPassiveCbKey(fnNode, parent);
            const hasLoopOrRec = hasAnyLoopHeader(fn) || fn.hasCallSelf;
            const slWork = computeStraightLineWork(fn);
            if (isPureDeopt) {
              category = "bailout";
              rawReason = "unconditional entry deopt";
              bucket = "SSA: unconditional entry deopt";
            } else if (!hasLoopOrRec && slWork < getMinSlWork() && !candOop && !(cbKey && slWork >= 1 && slWork <= 32)) {
              category = "filtered_cold";
              rawReason = `below straight-line work (${slWork} < ${getMinSlWork()})`;
              bucket = normalizeBailoutBucket("FILTER", "below straight-line work threshold");
            } else {
              category = "bailout";
              rawReason = explainValidationFailure(fn, c2cTargetMap.sigs, !candOop && !cbKey, true);
              bucket = normalizeBailoutBucket("VALID", rawReason);
            }
          }
          diagFnMap.set(fnNode, {
            file: fileLabel,
            line,
            name: dispName,
            bytes: m.bytes,
            loops: m.loops,
            maxDepth: m.maxDepth,
            weight: m.weight,
            category,
            bucket,
            rawReason,
          });
        }
      }

      // Register C2C helper workers used by CallDirect for TBC emission
      for (const [hName, wrec] of c2cTargetMap.workersByName.entries()) {
        if (wrec.uid !== null) {
          const wOut = collectTbcWorkerMeta(wrec.bld, globalAtomSet, c2cTargetMap);
          emittedRawWorkers.push({ uid: wrec.uid, usedCmpBundles: wOut.usedCmpBundles, fileLabel, fnName: hName, bld: wrec.bld, sig: wrec.sig, mutCapTypes: wOut.mutCapTypes, c2cTargetMap });
        }
      }

      // Register TBC kernels + their raw workers
      for (const ent of readyEntries) {
        const { fnNode, bld, parent, name, sig, isPassiveC2C } = ent;
        const existingW = c2cTargetMap.workersByName.get(name);
        let uid;
        let mutCapTypes;
        if (existingW && existingW.uid !== null) {
          uid = existingW.uid;
          mutCapTypes = [];
        } else {
          uid = nextUidRef.val++;
          const wOut = collectTbcWorkerMeta(bld, globalAtomSet, c2cTargetMap);
          mutCapTypes = wOut.mutCapTypes;
          emittedRawWorkers.push({ uid, usedCmpBundles: wOut.usedCmpBundles, fileLabel, fnName: name, bld, sig, mutCapTypes, c2cTargetMap });
        }
        const kid = nextKidRef.val++;
        const methodLabel =
          parent && (parent.type === "MethodDefinition" || parent.type === "Property") && !parent.computed && parent.key?.name
            ? (parent.key.type === "PrivateIdentifier" ? ("#" + parent.key.name) : parent.key.name)
            : name;
        emittedKernels.push({ kid, uid, fileLabel, fnName: methodLabel, captures: [...bld.capturedList], bld, sig, mutCapTypes, isPassiveC2C: Boolean(isPassiveC2C) });

        const keepStmts = [];
        for (const c of bld.capturedList) {
          if (c.startsWith("#")) {
            if (fnNode._enclosingClasses?.length > 0) keepStmts.push(`this.${c};`);
          } else if (!bld.ownSyntacticCaps?.has(c)) {
            keepStmts.push(`${c};`);
          }
        }
        const keepAliveJs = keepStmts.length > 0 ? ` if (0) { ${keepStmts.join(" ")} }` : "";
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
          const edObj = { start: arw >= 0 ? arw + 2 : fnNode.body.start, end: fnNode.end, replacement: ` { "use tlr:${kid + 1}";${keepAliveJs} return (${origExprSrc}); }` };
          fnNode._tlrArrowEdit = edObj;
          edits.push(edObj);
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
  if (emittedKernels.length === 0) return { transformedJs: null, kernels: [], rawWorkers: [], cmpEntries: [], compiledCount: 0 };

  const cmpEntries = [];
  const actuallyUsedCmp = emittedRawWorkers.some((rw) => rw.usedCmpBundles?.has(bundleCmpInfo.bundleIdx));
  if (actuallyUsedCmp && bundleCmpInfo.list.length > 0) {
    const emptyC2C = { sigs: new Map(), uids: new Map(), workersByName: new Map(), typeofStrIds };
    for (const rc of bundleCmpInfo.list) {
      const cuid = nextUidRef.val++;
      const wOut = collectTbcWorkerMeta(rc.bld, globalAtomSet, emptyC2C);
      emittedRawWorkers.unshift({ uid: cuid, usedCmpBundles: wOut.usedCmpBundles, fileLabel, fnName: `cmp_${rc.nm || rc.cid}`, bld: rc.bld, sig: rc.sig, mutCapTypes: wOut.mutCapTypes, c2cTargetMap: emptyC2C });
      cmpEntries.push({ cid: rc.cid, uid: cuid, sig: rc.sig });
      if (rc.fnNode.body.type === "BlockStatement") {
        let dp = rc.fnNode.body.start + 1;
        for (const st of rc.fnNode.body.body) {
          if (st.type === "ExpressionStatement" && st.expression.type === "Literal" && typeof st.expression.value === "string") dp = st.end;
          else break;
        }
        edits.push({ start: dp, end: dp, replacement: ` "use tlr_c:${rc.cid}";` });
      } else if (rc.fnNode._tlrArrowEdit) {
        rc.fnNode._tlrArrowEdit.replacement = rc.fnNode._tlrArrowEdit.replacement.replace(/^ \{ /, ` { "use tlr_c:${rc.cid}"; `);
      } else {
        const origEx = sourceText.slice(rc.fnNode.body.start, rc.fnNode.body.end);
        const sFrom = rc.fnNode.params.length ? rc.fnNode.params[rc.fnNode.params.length - 1].end : rc.fnNode.start;
        const arw = sourceText.indexOf("=>", sFrom);
        edits.push({ start: arw >= 0 ? arw + 2 : rc.fnNode.body.start, end: rc.fnNode.end, replacement: ` { "use tlr_c:${rc.cid}"; return (${origEx}); }` });
      }
    }
  }

  edits.sort((a, b) => b.start - a.start);
  let outJs = sourceText;
  for (const ed of edits) outJs = outJs.slice(0, ed.start) + ed.replacement + outJs.slice(ed.end);

  if (diagCollector && diagFnMap) {
    for (const entry of diagFnMap.values()) diagCollector.entries.push(entry);
  }
  return { transformedJs: outJs, kernels: emittedKernels, rawWorkers: emittedRawWorkers, cmpEntries, compiledCount: emittedKernels.length };
}

export function createTalariaSession(opts = {}) {
  const nextKidRef = { val: 0 };
  const nextUidRef = { val: 0 };
  const nextCidRef = { val: 1 };
  const nextBundleIdxRef = { val: 0 };
  const shapeIcCounterRef = { val: 0 };
  const atomSet = new Set();
  const globalStrPool = new Map();
  const allKernels = [];
  const allRawWorkers = [];
  const allCmpEntries = [];
  const sessionExports = new Map();
  const statsEnabled = Boolean(
    opts?.aotStats ||
    (typeof globalThis !== "undefined" && globalThis.__TALARIA_AOT_STATS === true) ||
    (typeof process !== "undefined" && process?.env?.TALARIA_AOT_STATS === "1")
  );
  const diagCollector = statsEnabled ? createAotDiagCollector() : null;

  return {
    transformFile(sourceText, fileLabel = "<input>", forceModule = false) {
      const _prevTbc = globalThis.__TALARIA_TBC_TARGET;
      const _prevMod = globalThis.__TALARIA_FORCE_MODULE;
      globalThis.__TALARIA_TBC_TARGET = true;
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
          shapeIcCounterRef,
          sessionExports,
          diagCollector
        );
      } finally {
        globalThis.__TALARIA_TBC_TARGET = _prevTbc;
        globalThis.__TALARIA_FORCE_MODULE = _prevMod;
      }
      if (res.compiledCount > 0) {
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
    getStats() {
      return diagCollector ? summarizeAotDiag(diagCollector) : null;
    },
    getStatsJson() {
      return diagCollector ? JSON.stringify(summarizeAotDiag(diagCollector), null, 2) : "";
    },
    formatStatsReport() {
      return diagCollector ? formatAotDiagReport(diagCollector) : "";
    },
    emitTbcBinary() {
      return generateTbcBinary(allKernels, atomSet, allRawWorkers, globalStrPool, allCmpEntries, {
        selectSroaProperties,
        computeLoopBodyWeight,
        computeStraightLineWork,
        computeNonLoopWork,
        hasAnyLoopHeader,
      });
    },
  };
}

if (typeof globalThis !== "undefined") {
  globalThis.TalariaCreateSession = createTalariaSession;
}
