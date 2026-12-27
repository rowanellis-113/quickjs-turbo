/* Regression suite for P0-P2 interpreter optimizations across all backends. */

let checkCount = 0;
let sectionsCompleted = 0;
function eq(a, b, msg) {
  checkCount++;
  if (!Object.is(a, b)) {
    throw new Error(
      "check #" +
        checkCount +
        (msg ? " (" + msg + ")" : "") +
        ": " +
        String(a) +
        " !== " +
        String(b),
    );
  }
}

/* 1. 5-16-way polymorphic IC + Megamorphic Stub Cache (MSC > 16 shapes) + invalidation */
(function testPropertyICAndMSC() {
  function getVal(o) {
    return o.val;
  }
  function putVal(o, v) {
    o.val = v;
  }
  function callMethod(o) {
    return o.fn();
  }
  function getMissing(o) {
    return o.nope;
  }

  /* 12-way polymorphic (5-16 way native PIC probing) */
  const poly = [];
  for (let i = 0; i < 12; i++) {
    const o = {};
    for (let j = 0; j < i; j++) o["p" + j] = j;
    o.val = i * 10;
    o.fn = function () {
      return this.val + 1;
    };
    poly.push(o);
  }
  for (let r = 0; r < 80; r++) {
    for (let i = 0; i < 12; i++) {
      const o = poly[i];
      eq(getVal(o), i * 10 + r, "poly get");
      eq(callMethod(o), i * 10 + r + 1, "poly call");
      eq(getMissing(o), undefined, "poly absent");
      putVal(o, i * 10 + r + 1);
    }
  }

  /* 24-way megamorphic (>16 shapes -> runtime MSC) */
  const mega = [];
  const protoBase = {
    inherited: 777,
    fn() {
      return this.val * 2;
    },
  };
  for (let i = 0; i < 24; i++) {
    const o = Object.create(protoBase);
    for (let j = 0; j < i; j++) o["m" + j] = j;
    o.val = i;
    mega.push(o);
  }
  function getInherited(o) {
    return o.inherited;
  }
  for (let r = 0; r < 60; r++) {
    for (let i = 0; i < 24; i++) {
      const o = mega[i];
      eq(getVal(o), i + r, "mega own get");
      eq(getInherited(o), 777, "mega proto get");
      eq(callMethod(o), (i + r) * 2, "mega proto call");
      eq(getMissing(o), undefined, "mega absent");
      putVal(o, i + r + 1);
    }
  }

  /* Invalidate prototype & shape via mutation, getter transition, and delete */
  protoBase.inherited = 888;
  for (let i = 0; i < 24; i++) eq(getInherited(mega[i]), 888, "mega proto updated");
  protoBase.nope = 42;
  for (let i = 0; i < 24; i++) eq(getMissing(mega[i]), 42, "mega absent->proto");
  delete protoBase.nope;
  for (let i = 0; i < 24; i++) eq(getMissing(mega[i]), undefined, "mega proto->absent");

  Object.defineProperty(mega[17], "val", {
    get() {
      return 9999;
    },
    configurable: true,
  });
  eq(getVal(mega[17]), 9999, "mega own->getter");
  delete mega[19].val;
  eq(getVal(mega[19]), undefined, "mega delete own");

  /* Own-property transition resize (kind == 6 ASM path) */
  function growObj(o, k) {
    o.a = k;
    o.b = k + 1;
    o.c = k + 2;
    o.d = k + 3;
    o.e = k + 4;
    o.f = k + 5;
    return o.a + o.b + o.c + o.d + o.e + o.f;
  }
  for (let i = 0; i < 200; i++) {
    eq(growObj({}, i), 6 * i + 15, "grow literal");
    eq(growObj(new Object(), i), 6 * i + 15, "grow new Object");
    eq(growObj({ __proto__: null }, i), 6 * i + 15, "grow null proto");
  }
  sectionsCompleted++;
})();

/* 2. Wide-frame (var_count > 255, arg_count > 255, combined frame) & large IC (>1024 sites) */
(function testWideFrameAndLargeIC() {
  let decls = [];
  let sumExpr = [];
  for (let i = 0; i < 280; i++) {
    decls.push("let v" + i + " = (o.x + " + i + ");");
    sumExpr.push("v" + i);
  }
  const wideFn = new Function("o", decls.join("\n") + "\nreturn " + sumExpr.join(" + ") + ";");
  const expectedBase = (279 * 280) / 2;
  for (let i = 0; i < 20; i++) {
    eq(wideFn({ x: i }), expectedBase + 280 * i, "wide var_count > 255");
  }

  /* arg_count == 255 boundary and arg_count == 270 (> 255) */
  for (const argc of [255, 270]) {
    const params = [];
    const terms = [];
    const callArgs = [];
    for (let i = 0; i < argc; i++) {
      params.push("a" + i);
      terms.push("a" + i);
      callArgs.push(i + 1);
    }
    const wideArgFn = new Function(params.join(","), "return " + terms.join("+") + ";");
    const want = (argc * (argc + 1)) / 2;
    for (let r = 0; r < 10; r++) {
      eq(wideArgFn.apply(null, callArgs), want, "wide arg_count=" + argc);
    }
    /* Missing trailing arguments exercise owned/wide missing-arity path */
    const wideArgDef = new Function(
      params.join(","),
      "return (a0 || 0) + (a" + (argc - 1) + " === undefined ? 1000 : a" + (argc - 1) + ");",
    );
    for (let r = 0; r < 10; r++) {
      eq(wideArgDef(7), 1007, "wide missing arg_count=" + argc);
    }
  }

  /* Combined wide frame: 200 args + 100 locals */
  {
    const params = [];
    const locDecls = [];
    const terms = [];
    const callArgs = [];
    for (let i = 0; i < 200; i++) {
      params.push("p" + i);
      terms.push("p" + i);
      callArgs.push(1);
    }
    for (let i = 0; i < 100; i++) {
      locDecls.push("let l" + i + " = 2;");
      terms.push("l" + i);
    }
    const comboFn = new Function(
      params.join(","),
      locDecls.join("\n") + "\nreturn " + terms.join("+") + ";",
    );
    for (let r = 0; r < 10; r++) {
      eq(comboFn.apply(null, callArgs), 400, "combined 200 args + 100 vars");
    }
  }

  /* Large-stack frame fallback (stack_size >= 4201, > 65,535 B estimated frame size):
   * native backends reject stack_size > 1024 at admission before the defensive ASM
   * 65,535-byte size guard; verifies clean fallback and exact return values. */
  {
    const callArgs = [];
    for (let i = 0; i < 4200; i++) callArgs.push(i & 7);
    const receiver = function () {
      let sum = 0;
      for (let i = 0; i < arguments.length; i++) sum += arguments[i];
      return sum + arguments.length;
    };
    const hugeStackFn = new Function("f", "x", "return x + f(" + callArgs.join(",") + ");");
    const want = 4200 + (4200 / 8) * 28;
    for (let r = 0; r < 5; r++) {
      eq(hugeStackFn(receiver, r), want + r, "frame > 65535 bytes");
    }
  }

  let body = ["let acc = 0;", "for (let r = 0; r < 10; r++) {"];
  for (let i = 0; i < 1100; i++) {
    body.push("acc += o.p" + (i & 7) + ";");
  }
  body.push("}", "return acc;");
  const largeICFn = new Function("o", body.join("\n"));
  const obj = { p0: 1, p1: 2, p2: 3, p3: 4, p4: 5, p5: 6, p6: 7, p7: 8 };
  let single = 0;
  for (let i = 0; i < 1100; i++) single += (i & 7) + 1;
  eq(largeICFn(obj), single * 10, "large IC > 1024 sites");
  sectionsCompleted++;
})();

/* 3. Slow-opcode fast paths: for..in, for..of, destructuring, delete, global write, numeric-ASCII */
(function testSlowOps() {
  /* for..in on dense array, sparse array, mutated array, plain object, null-proto */
  const arr = [10, 20, 30, 40, 50];
  let keys = [];
  for (let k in arr) keys.push(k);
  eq(keys.join(","), "0,1,2,3,4", "dense array for..in");

  const sparse = [1, , 3, , 5];
  keys = [];
  for (let k in sparse) keys.push(k);
  eq(keys.join(","), "0,2,4", "sparse array for..in");

  const mut = [1, 2, 3, 4];
  keys = [];
  for (let k in mut) {
    keys.push(k);
    if (k === "1") delete mut[2];
  }
  eq(keys.join(","), "0,1,3", "mutated array for..in");

  Array.prototype.__p0_p2_test_prop = 99;
  try {
    keys = [];
    for (let k in [7, 8]) keys.push(k);
    eq(keys.join(","), "0,1,__p0_p2_test_prop", "array for..in with proto prop");
  } finally {
    delete Array.prototype.__p0_p2_test_prop;
  }

  /* for..of dense, empty, early break/return, custom iterator close, destructuring */
  let total = 0;
  for (let i = 0; i < 50; i++) {
    for (const x of arr) total += x;
    for (const x of []) total += x;
  }
  eq(total, 150 * 50, "dense for..of");

  let closed = 0;
  const customIter = {
    [Symbol.iterator]() {
      let n = 0;
      return {
        next() {
          return n < 5 ? { value: ++n, done: false } : { value: undefined, done: true };
        },
        return() {
          closed++;
          return { value: undefined, done: true };
        },
      };
    },
  };
  let seen = [];
  for (const v of customIter) {
    seen.push(v);
    if (v === 2) break;
  }
  eq(seen.join(","), "1,2", "custom for..of break values");
  eq(closed, 1, "custom iterator close called");

  for (let i = 0; i < 100; i++) {
    const [a, b, ...rest] = [i, i + 1, i + 2, i + 3, i + 4];
    eq(a, i, "destruct a");
    eq(b, i + 1, "destruct b");
    eq(rest.length, 3, "destruct rest len");
    eq(rest[2], i + 4, "destruct rest[2]");
  }

  /* delete: configurable, non-configurable (sloppy & strict), integer index, inherited */
  for (let i = 0; i < 100; i++) {
    const o = { a: 1, b: 2, 0: 10, 1: 20 };
    eq(delete o.a, true, "delete own");
    eq("a" in o, false, "deleted own absent");
    eq(delete o[0], true, "delete int own");
    eq(0 in o, false, "deleted int absent");
    eq(delete o.missing, true, "delete missing");
  }
  const locked = {};
  Object.defineProperty(locked, "k", { value: 7, configurable: false });
  Object.defineProperty(locked, 0, { value: 9, configurable: false });
  const sloppyDelStr = new Function("o", "return delete o.k;");
  const sloppyDelInt = new Function("o", "return delete o[0];");
  eq(sloppyDelStr(locked), false, "sloppy delete non-configurable str");
  eq(sloppyDelInt(locked), false, "sloppy delete non-configurable int");
  eq(locked.k, 7, "non-configurable str preserved");
  eq(locked[0], 9, "non-configurable int preserved");
  let threwStr = false;
  try {
    (function () {
      "use strict";
      delete locked.k;
    })();
  } catch (e) {
    threwStr = e instanceof TypeError;
  }
  eq(threwStr, true, "strict delete non-configurable str TypeError");
  let threwInt = false;
  try {
    (function () {
      "use strict";
      delete locked[0];
    })();
  } catch (e) {
    threwInt = e instanceof TypeError;
  }
  eq(threwInt, true, "strict delete non-configurable int TypeError");

  /* Global cell read/write with rc==1 string & object drop */
  globalThis.__p0_p2_g = 0;
  for (let i = 0; i < 200; i++) {
    globalThis.__p0_p2_g = i;
    __p0_p2_g = "tmp_" + i + "_" + i * 3;
    eq(__p0_p2_g, "tmp_" + i + "_" + i * 3, "global str write");
    __p0_p2_g = { k: i };
    eq(__p0_p2_g.k, i, "global obj write");
  }
  delete globalThis.__p0_p2_g;

  /* Numeric-ASCII string key lookup & object integer put */
  const numArr = [100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112];
  numArr["01"] = "leading-zero";
  numArr["-1"] = "neg";
  numArr[""] = "empty";
  for (let i = 0; i < 50; i++) {
    eq(numArr["0"], 100, "str key 0");
    eq(numArr["12"], 112, "str key 12");
    eq(numArr["01"], "leading-zero", "str key 01 not index 1");
    eq(numArr["-1"], "neg", "str key -1");
    eq(numArr[""], "empty", "str key empty");
    eq(numArr["9999999999"], undefined, "str key overflow");
  }
  const intObj = {};
  for (let i = 0; i < 40; i++) intObj[i] = i * 3;
  for (let i = 0; i < 40; i++) eq(intObj[i], i * 3, "obj int put");

  /* String concatenation growth (local flat & rope, Latin1 & UTF-16) */
  let s1 = "";
  for (let i = 0; i < 500; i++) s1 += "a";
  eq(s1.length, 500, "latin1 concat len");
  let s2 = "";
  for (let i = 0; i < 200; i++) s2 += "\u4e2d";
  eq(s2.length, 200, "utf16 concat len");
  let s3 = "x";
  for (let i = 0; i < 100; i++) s3 = s3 + ("_" + i);
  eq(s3.startsWith("x_0_1_2"), true, "rope concat prefix");
  eq(s3.endsWith("_98_99"), true, "rope concat suffix");
  sectionsCompleted++;
})();

/* 4. Constructor fast_ctor_cache ABA safety */
(function testCtorABASafety() {
  let totalHits = 0;
  for (let i = 0; i < 64; i++) {
    let localHits = 0;
    const Ctor = eval("(function C(a, b) { localHits++; this.a = a; this.b = b; })");
    const inst1 = new Ctor(i, i + 1);
    const inst2 = new Ctor(i + 2, i + 3);
    eq(inst1.a, i, "ctor inst1.a");
    eq(inst2.b, i + 3, "ctor inst2.b");
    eq(localHits, 2, "ctor body ran both times (no ABA skip)");
    totalHits += localHits;
  }
  eq(totalHits, 128, "all 64 ctors executed");
  sectionsCompleted++;
})();

/* 5. CVM Fast Segments (float64, all 9 TypedArrays, dynamic flat/UTF16 string eq, 12-way PIC) */
function* cvmFastGen(objs, ta) {
  let sum = 0.5;
  for (let i = 0; i < 24; i++) {
    const idx = i & 3;
    const a = ta.f64[idx];
    const b = ta.i32[idx] + 0.25;
    const c = ta.u8[idx] + ta.u8c[idx] + ta.i8[idx] + ta.i16[idx] + ta.u16[idx];
    const d = ta.u32[idx] + ta.f32[idx];
    const prod = (a * b - c + d * 0.0001) / 2.0;
    if (prod > -1e12 && prod <= 1e12 && !(NaN < prod) && !(NaN === NaN)) {
      sum += prod;
    }
    const o = objs[i % objs.length];
    /* Non-interned same-content, same-length tail-diff, head-diff, and UTF-16 strings */
    const sLeft = "pre_" + o.key + "_" + (i & 3);
    const sRight = "pr" + "e_" + o.key + "_" + (i & 3);
    const sTailDiff = "pre_" + o.key + "_" + ((i & 3) ^ 1);
    const sHeadDiff = "Xre_" + o.key + "_" + (i & 3);
    const sWideA = "\u4e2d\u6587_" + (i & 3);
    const sWideB = "\u4e2d" + "\u6587_" + (i & 3);
    const sWideDiff = "\u4e2d\u6587_" + ((i & 3) ^ 1);
    if (
      sLeft === sRight &&
      !(sLeft !== sRight) &&
      sLeft == sRight &&
      !(sLeft != sRight) &&
      sLeft !== sTailDiff &&
      !(sLeft === sTailDiff) &&
      sLeft !== sHeadDiff &&
      sWideA === sWideB &&
      sWideA !== sWideDiff
    ) {
      sum += o.v;
    }
    eq(ta.f64[99], undefined, "cvm f64 OOB");
    eq(ta.f32[99], undefined, "cvm f32 OOB");
    eq(ta.i16[99], undefined, "cvm i16 OOB");
    eq(ta.u16[99], undefined, "cvm u16 OOB");
    eq(ta.u32[99], undefined, "cvm u32 OOB");
    yield sum;
  }
  return sum;
}

(function testCVMGenerator() {
  const objs = [];
  for (let i = 0; i < 12; i++) {
    const o = {};
    for (let j = 0; j < i; j++) o["k" + j] = j;
    o.key = "tok" + (i % 5);
    o.v = i + 1;
    objs.push(o);
  }
  const ta = {
    f64: new Float64Array([1.5, 2.5, 3.5, 4.5]),
    f32: new Float32Array([0.5, -1.25, 2.75, 4.0]),
    i32: new Int32Array([10, -20, 30, 40]),
    u32: new Uint32Array([5, 100, 0x80000005, 0xffffffff]),
    i16: new Int16Array([-1000, 2000, -3000, 4000]),
    u16: new Uint16Array([10, 40000, 65535, 0]),
    i8: new Int8Array([-128, 127, -1, 42]),
    u8: new Uint8Array([1, 2, 3, 255]),
    u8c: new Uint8ClampedArray([0, 128, 255, 64]),
  };
  const g = cvmFastGen(objs, ta);
  let last = 0;
  let steps = 0;
  for (const v of g) {
    last = v;
    steps++;
  }
  eq(steps, 24, "cvm generator steps");
  /* Compute reference outside generator */
  let ref = 0.5;
  for (let i = 0; i < 24; i++) {
    const idx = i & 3;
    const c = ta.u8[idx] + ta.u8c[idx] + ta.i8[idx] + ta.i16[idx] + ta.u16[idx];
    const d = ta.u32[idx] + ta.f32[idx];
    ref += (ta.f64[idx] * (ta.i32[idx] + 0.25) - c + d * 0.0001) / 2.0 + objs[i % 12].v;
  }
  eq(last, ref, "cvm generator float64/all-9-TA/PIC/dynamic-str-eq result");
  sectionsCompleted++;
})();

var p0p2GlobalVar = "";
let p0p2GlobalLet = "";

function* cvmExtendedParityGen() {
  for (let i = 0; i < 6; i++) {
    const f = 1.5 + i * 0.25;
    eq(typeof f === "undefined", false, "cvm typeof float64 !== undefined");
    eq(typeof f === "function", false, "cvm typeof float64 !== function");
    eq(typeof undefined === "undefined", true, "cvm typeof undefined === undefined");
    eq(typeof cvmExtendedParityGen === "function", true, "cvm typeof fn === function");
    yield f;
  }
  const lens = [3, 7, 8, 9, 15, 16, 17, 24, 31, 32];
  for (let i = 0; i < lens.length; i++) {
    const n = lens[i];
    const base = "abcdefgh0123456789ABCDEFGHijklmn".slice(0, n);
    const a = base.slice(0, n - 1) + base[n - 1];
    const b = base.slice(0, n - 1) + base[n - 1];
    const diffLast = base.slice(0, n - 1) + "Z";
    const diffFirst = "Z" + base.slice(1);
    const diffMid = base.slice(0, n >> 1) + "Z" + base.slice((n >> 1) + 1);
    eq(a === b, true, "cvm 8B str eq len=" + n);
    eq(a !== b, false, "cvm 8B str neq-false len=" + n);
    eq(a === diffLast, false, "cvm 8B str diff last len=" + n);
    eq(a === diffFirst, false, "cvm 8B str diff first len=" + n);
    eq(a === diffMid, false, "cvm 8B str diff mid len=" + n);
    eq(a !== diffLast, true, "cvm 8B str neq last len=" + n);
    yield n;
  }
}

(function testCrossBackendParityPaths() {
  /* 1. put_var rc==1 string & rope DRC drop + dirty-frame binding cell init */
  function writeGlobals(n) {
    const pad = "x".repeat(300);
    for (let i = 0; i < n; i++) {
      p0p2GlobalVar = "var_" + i + "_tail";
      p0p2GlobalLet = "let_" + i + "_tail";
      if ((i & 7) === 0) {
        p0p2GlobalVar = pad + "_" + i + "_" + pad;
        p0p2GlobalLet = pad + "_L" + i + "_" + pad;
      }
    }
    return p0p2GlobalVar.length + p0p2GlobalLet.length;
  }
  function nestedWriteGlobals() {
    return writeGlobals(80);
  }
  const gLen = nestedWriteGlobals();
  eq(p0p2GlobalVar, "var_79_tail", "put_var global var final value");
  eq(p0p2GlobalLet, "let_79_tail", "put_var global let final value");
  eq(gLen, 22, "put_var final lengths");

  /* 2. Null-proto inline-property arena + transition growth beyond initial 2 slots */
  let nullSum = 0;
  for (let i = 0; i < 200; i++) {
    const o = { __proto__: null };
    o.a = i;
    o.b = i + 1;
    o.c = i + 2;
    o.d = i + 3;
    o.e = i + 4;
    o.f = i + 5;
    if ((i & 31) === 0) {
      eq(Object.getPrototypeOf(o), null, "null-proto has null prototype");
    }
    nullSum += o.a + o.b + o.c + o.d + o.e + o.f;
  }
  eq(nullSum, 200 * 15 + 6 * ((199 * 200) / 2), "null-proto inline arena + growth");

  /* 3. Plain-object int-key insert, refcounted overwrite, rc==1 receiver, and declines */
  const mapObj = {};
  for (let i = 0; i < 32; i++) {
    mapObj[i] = "v_" + i;
  }
  for (let i = 0; i < 32; i++) {
    mapObj[i] = { idx: i, tag: "o_" + i };
  }
  for (let i = 0; i < 32; i++) {
    mapObj[i] = i * 3;
  }
  let mapSum = 0;
  for (let i = 0; i < 32; i++) mapSum += mapObj[i];
  eq(mapSum, 3 * ((31 * 32) / 2), "plain-object int-key insert + refcounted overwrite");
  eq(({}[0] = "tmp_rc1"), "tmp_rc1", "plain-object int-key rc==1 receiver");

  let setterHit = 0;
  const protoWithSetter = {};
  Object.defineProperty(protoWithSetter, "7", {
    set(v) {
      setterHit += v;
    },
  });
  const childObj = Object.create(protoWithSetter);
  childObj[7] = 42;
  eq(setterHit, 42, "plain-object int-key proto setter decline");
  const frozenObj = Object.freeze({ 0: 10 });
  try {
    frozenObj[0] = 99;
    frozenObj[1] = 88;
  } catch (e) {}
  eq(frozenObj[0], 10, "plain-object int-key frozen overwrite decline");
  eq(frozenObj[1], undefined, "plain-object int-key frozen insert decline");

  /* 4. Array rest destructuring, single spread, and already-exhausted for_of_next */
  for (let i = 0; i < 30; i++) {
    const src = [i, i + 1, i + 2, i + 3, i + 4, i + 5];
    const [h0, h1, ...tail] = src;
    eq(h0, i, "rest destr head 0");
    eq(h1, i + 1, "rest destr head 1");
    eq(tail.length, 4, "rest destr tail len");
    eq(tail[3], i + 5, "rest destr tail last");
    const spread = [...src];
    eq(spread.length, 6, "single spread len");
    eq(spread[5], i + 5, "single spread last");
    const [e0, e1, e2, e3, e4] = [i, i + 10];
    eq(e0, i, "exhausted for_of_next elem 0");
    eq(e1, i + 10, "exhausted for_of_next elem 1");
    eq(e2, undefined, "exhausted for_of_next already_done 2");
    eq(e3, undefined, "exhausted for_of_next already_done 3");
    eq(e4, undefined, "exhausted for_of_next already_done 4");
  }

  /* 5. OP_get_array_el numeric-ASCII string key rc==1 DRC drop (indices >= 100) */
  const bigArr = [];
  for (let i = 0; i < 150; i++) bigArr.push(i);
  let forInSum = 0;
  for (let k in bigArr) {
    forInSum += bigArr[k];
  }
  eq(forInSum, (149 * 150) / 2, "for..in array rc==1 string-key get_array_el");
  const strSelfArr = new Array(130).fill("x");
  strSelfArr[120] = "120";
  eq(strSelfArr["1" + "20"], "120", "get_array_el string key matching element");
  eq(bigArr["0" + "1"], undefined, "get_array_el leading-zero key fallback");
  eq(bigArr["1" + "50"], undefined, "get_array_el OOB string key fallback");
  eq(bigArr["f" + "oo"], undefined, "get_array_el non-numeric string key fallback");

  /* 6. CVM typeof float64 + 8-byte string eq lengths 3..32 */
  let cvmSteps = 0;
  for (const _v of cvmExtendedParityGen()) cvmSteps++;
  eq(cvmSteps, 16, "cvm extended parity generator steps");

  sectionsCompleted++;
})();

/* 7. Standalone hot-path coverage: primitive method IC, builtins, P3 ops, CVM TA writes, JSON */
function* cvmTypedArrayWriteGen(ta, selfObj) {
  for (let i = 0; i < 8; i++) {
    const idx = i & 3;
    ta.i8[idx] = i - 4;
    ta.u8[idx] = i * 30;
    ta.u8c[idx] = i === 0 ? -10 : i === 1 ? 300 : i * 40;
    ta.i16[idx] = (i - 4) * 1000;
    ta.u16[idx] = i * 8000;
    ta.i32[idx] = (i - 2) * 100000;
    ta.u32[idx] = i * 100000;
    ta.f32[idx] = i & 1 ? i + 0.5 : i * 2;
    ta.f64[idx] = i & 1 ? i * 1.25 : i - 3;
    const s = selfObj.self;
    eq(s === selfObj, true, "cvm self-alias get_field");
    yield ta.i8[idx] +
      ta.u8[idx] +
      ta.u8c[idx] +
      ta.i16[idx] +
      ta.u16[idx] +
      ta.i32[idx] +
      ta.u32[idx] +
      ta.f32[idx] +
      ta.f64[idx];
  }
}

(function testExtendedInterpreterFastPaths() {
  /* Number.prototype methods + live mutation & getter invalidation */
  function numToStr(n, r) {
    return r === undefined ? n.toString() : n.toString(r);
  }
  for (let i = 0; i < 60; i++) {
    eq(numToStr(i), String(i), "num toString base10");
    eq(numToStr(-i - 1), String(-i - 1), "num toString neg");
    eq(numToStr(255, 16), "ff", "num toString hex");
    eq(numToStr(35, 36), "z", "num toString base36");
    eq(numToStr(9, 2), "1001", "num toString bin");
    eq((1.2345).toFixed(2), "1.23", "num toFixed");
    eq((123.45).toExponential(2), "1.23e+2", "num toExponential");
    eq((123.45).toPrecision(4), "123.5", "num toPrecision");
    eq((42).valueOf(), 42, "num valueOf");
    eq((0).toLocaleString(), "0", "num toLocaleString");
  }
  eq((-0).toString(), "0", "neg zero toString");
  eq((9007199254740991).toString(), "9007199254740991", "exact integer digits");
  eq((0.00000125).toString(), "0.00000125", "decimal leading zeros");
  eq((1.25e-7).toString(), "1.25e-7", "small exponent digits");
  eq(Number.MIN_VALUE.toString(), "5e-324", "subnormal digits");
  eq((-12.0625).toFixed(7), "-12.0625000", "fraction padding");
  eq((9.999).toFixed(2), "10.00", "fraction carry");
  eq((1.25).toFixed(1), "1.3", "halfway rounding");
  eq((0.125).toPrecision(17), "0.12500000000000000", "significant zeros");
  eq((999.75).toPrecision(3), "1.00e+3", "precision carry into exponent");
  eq((-0.03125).toExponential(4), "-3.1250e-2", "signed exponent digits");
  eq((0.125).toFixed(20), "0.12500000000000000000", "long fraction fallback");
  eq(NaN.toString(), "NaN", "NaN toString");
  eq(Infinity.toString(), "Infinity", "Inf toString");
  let badRadix = false;
  try {
    (10).toString(1);
  } catch (e) {
    badRadix = e instanceof RangeError;
  }
  eq(badRadix, true, "num toString bad radix RangeError");

  const origNumToStr = Number.prototype.toString;
  try {
    Number.prototype.toString = function () {
      return "PATCHED:" + Number.prototype.valueOf.call(this);
    };
    eq(numToStr(7), "PATCHED:7", "Number.prototype.toString live mutation");
    Object.defineProperty(Number.prototype, "toString", {
      get() {
        return function () {
          return "GETTER:" + Number.prototype.valueOf.call(this);
        };
      },
      configurable: true,
    });
    eq(numToStr(9), "GETTER:9", "Number.prototype.toString getter redefinition");
  } finally {
    Object.defineProperty(Number.prototype, "toString", {
      value: origNumToStr,
      writable: true,
      enumerable: false,
      configurable: true,
    });
  }
  eq(numToStr(42), "42", "Number.prototype.toString restored");

  /* String.prototype methods + live mutation & getter invalidation */
  function strSlice(s, a, b) {
    return s.slice(a, b);
  }
  for (let i = 0; i < 60; i++) {
    const s = "abcdefghij";
    eq(strSlice(s, 2, 6), "cdef", "str slice");
    eq(s.substring(2, 6), "cdef", "str substring");
    eq(s.substr(2, 4), "cdef", "str substr");
    eq(s.indexOf("def"), 3, "str indexOf hit");
    eq(s.indexOf("xyz"), -1, "str indexOf miss");
    eq(s.concat("_", "1"), "abcdefghij_1", "str concat");
    eq(s.charAt(3), "d", "str charAt");
    eq(s.charCodeAt(), 97, "str charCodeAt 0-arg");
    eq(s.charCodeAt(undefined), 97, "str charCodeAt undefined");
    eq(s.charCodeAt(3), 100, "str charCodeAt idx");
    eq(Number.isNaN(s.charCodeAt(99)), true, "str charCodeAt OOB");
    eq("\uD83D\uDE00".codePointAt(0), 0x1f600, "str codePointAt surrogate");
    eq(String.fromCharCode(65 + (i % 26)), "ABCDEFGHIJKLMNOPQRSTUVWXYZ"[i % 26], "fromCharCode");
  }
  const origStrSlice = String.prototype.slice;
  try {
    String.prototype.slice = function () {
      return "SLICE_PATCHED";
    };
    eq(strSlice("hello", 1, 3), "SLICE_PATCHED", "String.prototype.slice live mutation");
    Object.defineProperty(String.prototype, "slice", {
      get() {
        return function () {
          return "SLICE_GETTER";
        };
      },
      configurable: true,
    });
    eq(strSlice("hello", 1, 3), "SLICE_GETTER", "String.prototype.slice getter redefinition");
  } finally {
    Object.defineProperty(String.prototype, "slice", {
      value: origStrSlice,
      writable: true,
      enumerable: false,
      configurable: true,
    });
  }
  eq(strSlice("hello", 1, 4), "ell", "String.prototype.slice restored");

  /* Math.min / max / imul, Map / Set, Date.now, Object.create(null), RegExp.exec, "" + num */
  const aliasMath = { mn: Math.min, mx: Math.max, im: Math.imul };
  const m = new Map();
  const st = new Set();
  const re = /([a-z]+)(\d+)/;
  for (let i = 0; i < 60; i++) {
    eq(Math.min(i, 30), i < 30 ? i : 30, "Math.min int");
    eq(Math.max(i, 30), i > 30 ? i : 30, "Math.max int");
    eq(Math.imul(i + 1, 0x10001), ((i + 1) * 0x10001) | 0, "Math.imul int");
    eq(aliasMath.mn(5, 2), 2, "Math.min aliased");
    eq(aliasMath.mx(5, 2), 5, "Math.max aliased");
    eq(aliasMath.im(-3, 7), -21, "Math.imul aliased");
    m.set(i, i * 2);
    eq(m.has(i), true, "Map.has");
    eq(m.get(i), i * 2, "Map.get");
    st.add(i);
    eq(st.has(i), true, "Set.has");
    if (i > 0) {
      eq(m.delete(i - 1), true, "Map.delete");
      eq(st.delete(i - 1), true, "Set.delete");
    }
    const np = Object.create(null);
    np.v = i;
    eq(np.v, i, "Object.create(null)");
    const mr = re.exec("abc" + i);
    eq(mr[1], "abc", "RegExp.exec group 1");
    eq(mr[2], String(i), "RegExp.exec group 2");
    eq("" + i, String(i), "empty + int");
    eq(i + "", String(i), "int + empty");
    eq("" + (i + 0.5), String(i + 0.5), "empty + float");
    eq(i + 0.5 + "", String(i + 0.5), "float + empty");
  }
  eq(Math.min(-2147483648, 2147483647), -2147483648, "Math.min INT32 bounds");
  eq(Math.max(-2147483648, 2147483647), 2147483647, "Math.max INT32 bounds");
  eq(Object.is(Math.min(0, -0), -0), true, "Math.min -0");
  eq("" + -0, "0", "empty + -0");
  eq("" + NaN, "NaN", "empty + NaN");
  eq(typeof Date.now(), "number", "Date.now type");
  eq(Date.now() > 0, true, "Date.now positive");
  m.set(-0, "zero");
  eq(m.get(0), "zero", "Map -0 key normalization");

  /* Local & arg rc==1 string slot replacement + get_length on Array/String/TA/arguments */
  function slotReplaceAndLengths(argStr, arr, ta) {
    let loc = "init";
    for (let i = 0; i < 40; i++) {
      loc = "loc_" + i + "_" + i * 7;
      argStr = "arg_" + i + "_" + i * 5;
    }
    return loc.length + argStr.length + arr.length + ta.length + arguments.length;
  }
  eq(
    slotReplaceAndLengths("a", [1, 2, 3], new Float64Array(5)),
    10 + 10 + 3 + 5 + 3,
    "slot_last DRC & multi-type get_length",
  );

  /* P3 opcodes: OP_plus, OP_close_loc, OP_pow, OP_in, OP_fclosure8, stack shuffles */
  for (let i = 0; i < 40; i++) {
    let x = i;
    eq(+x, i, "OP_plus int");
    eq(+(i + 0.25), i + 0.25, "OP_plus float");
    eq(+"42", 42, "OP_plus str");
    eq(x ** 0, 1, "OP_pow exp0 int");
    eq((i + 0.5) ** 0, 1, "OP_pow exp0 float");
    eq(x ** 1, i, "OP_pow exp1 int");
    eq(x ** 2, i * i, "OP_pow exp2 int");
    eq((i + 0.5) ** 2, (i + 0.5) * (i + 0.5), "OP_pow exp2 float");
    if (i <= 30) eq(2 ** i, 1 << i, "OP_pow 2**i");
  }
  eq(NaN ** 0, 1, "NaN ** 0");
  eq(Object.is((-0) ** 2, 0), true, "(-0) ** 2 === +0");
  eq(Object.is((-0) ** 1, -0), true, "(-0) ** 1 === -0");
  eq(46341 ** 2, 2147488281, "int overflow ** 2");
  eq(2 ** 31, 2147483648, "2 ** 31 float");
  eq(2 ** -1, 0.5, "2 ** -1");

  const closures = [];
  let nonEscSum = 0;
  for (let i = 0; i < 20; i++) {
    let blockLet = i * 3;
    nonEscSum += blockLet;
    if (i < 5) {
      closures.push(() => blockLet);
    }
  }
  eq(nonEscSum, 3 * ((19 * 20) / 2), "close_loc non-escaping loop");
  eq(closures.map((f) => f()).join(","), "0,3,6,9,12", "fclosure8 + close_loc escaping loop");

  const inProto = { pKey: 1 };
  const inObj = Object.create(inProto);
  inObj.ownKey = 2;
  inObj[5] = 55;
  const inArr = [10, 20, 30];
  for (let i = 0; i < 40; i++) {
    eq("ownKey" in inObj, true, "OP_in own str");
    eq("pKey" in inObj, true, "OP_in proto str");
    eq("missingKey" in inObj, false, "OP_in missing str");
    eq(5 in inObj, true, "OP_in own int");
    eq(6 in inObj, false, "OP_in missing int");
    eq(1 in inArr, true, "OP_in dense array hit");
    eq(5 in inArr, false, "OP_in dense array miss");
  }
  let inTypeErr = false;
  try {
    "a" in 123;
  } catch (e) {
    inTypeErr = e instanceof TypeError;
  }
  eq(inTypeErr, true, "OP_in non-object TypeError");

  /* Compound property updates exercising stack shuffles (insert/perm/dup/rot) */
  const shuf = { a: 1, b: 2 };
  const arrShuf = [10, 20, 30];
  for (let i = 0; i < 20; i++) {
    const k = i & 1 ? "a" : "b";
    shuf[k] += 3;
    arrShuf[i % 3] += shuf[k];
  }
  eq(shuf.a, 31, "stack shuffle compound obj a");
  eq(shuf.b, 32, "stack shuffle compound obj b");
  eq(arrShuf[0] + arrShuf[1] + arrShuf[2] > 60, true, "stack shuffle compound arr");

  /* CVM all 9 TypedArray writes + self-alias get_field */
  const wta = {
    i8: new Int8Array(4),
    u8: new Uint8Array(4),
    u8c: new Uint8ClampedArray(4),
    i16: new Int16Array(4),
    u16: new Uint16Array(4),
    i32: new Int32Array(4),
    u32: new Uint32Array(4),
    f32: new Float32Array(4),
    f64: new Float64Array(4),
  };
  const selfObj = {};
  selfObj.self = selfObj;
  const wVals = [...cvmTypedArrayWriteGen(wta, selfObj)];
  eq(wVals.length, 8, "cvm TA write steps");
  eq(wta.u8c[0], 160, "cvm u8c clamped & overwritten");
  eq(wta.u8c[1], 200, "cvm u8c step 5");
  eq(wta.f32[3], 7.5, "cvm f32 write");
  eq(wta.f64[3], 8.75, "cvm f64 write");
  eq(wta.i16[2], 2000, "cvm i16 write");
  eq(wta.u16[2], 48000, "cvm u16 write");
  /* Verify clamping specifically at i=0 (-10 -> 0) and i=1 (300 -> 255) */
  const clampTa = {
    i8: new Int8Array(4),
    u8: new Uint8Array(4),
    u8c: new Uint8ClampedArray(4),
    i16: new Int16Array(4),
    u16: new Uint16Array(4),
    i32: new Int32Array(4),
    u32: new Uint32Array(4),
    f32: new Float32Array(4),
    f64: new Float64Array(4),
  };
  const gClamp = cvmTypedArrayWriteGen(clampTa, selfObj);
  gClamp.next();
  eq(clampTa.u8c[0], 0, "cvm u8c clamp negative to 0");
  gClamp.next();
  eq(clampTa.u8c[1], 255, "cvm u8c clamp >255 to 255");

  /* Numeric-string array indexing aliasing stress: self, same-key string, independent object */
  {
    const k12 = "" + (10 + 2);
    const selfArr = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, null];
    selfArr[12] = selfArr;
    const sameKeyArr = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, k12];
    const indepObj = { tag: 77 };
    const indepArr = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, indepObj];
    for (let i = 0; i < 64; i++) {
      eq(selfArr[k12], selfArr, "str-key array read self alias");
      eq(sameKeyArr[k12], k12, "str-key array read same-key alias");
      eq(indepArr[k12], indepObj, "str-key array read independent obj");
      eq(indepArr["" + (10 + (i & 1) + (2 - (i & 1)))], indepObj, "str-key rc1 independent obj");
    }
    selfArr[12] = null;
  }

  /* TypedArray .length / .byteLength hot read + own getter / setPrototypeOf invalidation */
  {
    const ta = new Uint8Array(8);
    let sum = 0;
    for (let i = 0; i < 64; i++) sum += ta.length;
    eq(sum, 64 * 8, "ta hot length before getter");
    eq(Reflect.get(ta, "length"), 8, "ta Reflect.get length before getter");
    Object.defineProperty(ta, "length", {
      get() {
        return 91;
      },
      configurable: true,
    });
    for (let i = 0; i < 32; i++) {
      eq(ta.length, 91, "ta.length after own getter");
      eq(Reflect.get(ta, "length"), 91, "ta Reflect.get length after own getter");
    }

    const ta2 = new Int32Array(8);
    for (let i = 0; i < 64; i++) eq(ta2.length, 8, "ta2 hot length before setPrototypeOf");
    Object.setPrototypeOf(ta2, {
      get length() {
        return 77;
      },
    });
    for (let i = 0; i < 16; i++) {
      eq(ta2.length, 77, "ta2.length after setPrototypeOf");
      eq(Reflect.get(ta2, "length"), 77, "ta2 Reflect.get length after setPrototypeOf");
    }

    const ta3 = new Uint16Array(8);
    for (let i = 0; i < 64; i++) eq(ta3.byteLength, 16, "ta3 hot byteLength before getter");
    Object.defineProperty(ta3, "byteLength", {
      get() {
        return 123;
      },
      configurable: true,
    });
    for (let i = 0; i < 16; i++) {
      eq(ta3.byteLength, 123, "ta3.byteLength after own getter");
      eq(Reflect.get(ta3, "byteLength"), 123, "ta3 Reflect.get byteLength after own getter");
    }
  }

  /* Cover all 18 short handlers: get/put/set_loc0..3, get_arg0..3, push_0, push_1 */
  function exerciseAllShortHandlers(a0, a1, a2, a3) {
    let l0 = 0;
    let l1 = 1;
    let l2 = a0;
    let l3 = a1;
    let acc = 0;
    for (let i = 0; i < 16; i++) {
      l0 = 0;
      l1 = 1;
      l2 = a2;
      l3 = a3;
      acc +=
        (l0 = a0 + i) +
        (l1 = a1 + i) +
        (l2 = a2 + i) +
        (l3 = a3 + i) +
        l0 +
        l1 +
        l2 +
        l3 +
        a0 +
        a1 +
        a2 +
        a3;
    }
    return acc;
  }
  eq(exerciseAllShortHandlers(1, 2, 3, 4), 16 * (10 * 3) + 120 * 8, "all 18 short handlers");

  /* Hit standalone entry points for get_arg0..3, get_loc0..3, put_loc0..3, set_loc0..3, push_0/1
     without preceding superinstruction fusion swallowing the dispatch entry. */
  function readArg0(a0, a1, a2, a3) {
    return a0;
  }
  function readArg1(a0, a1, a2, a3) {
    return a1;
  }
  function readArg2(a0, a1, a2, a3) {
    return a2;
  }
  function readArg3(a0, a1, a2, a3) {
    return a3;
  }
  function touchStandaloneLocs(box, mode) {
    let l0 = box.v0;
    let l1 = box.v1;
    let l2 = box.v2;
    let l3 = box.v3;
    if (mode === 0) return l0;
    if (mode === 1) return l1;
    if (mode === 2) return l2;
    if (mode === 3) return l3;
    if (mode === 4) return (l0 = box.v1) + l0;
    if (mode === 5) return (l1 = box.v2) + l1;
    if (mode === 6) return (l2 = box.v3) + l2;
    if (mode === 7) return (l3 = box.v0) + l3;
    if (mode === 8) return 0;
    return 1;
  }
  {
    const box = { v0: 11, v1: 22, v2: 33, v3: 44 };
    for (let i = 0; i < 8; i++) {
      eq(readArg0(1, 2, 3, 4), 1, "standalone get_arg0");
      eq(readArg1(1, 2, 3, 4), 2, "standalone get_arg1");
      eq(readArg2(1, 2, 3, 4), 3, "standalone get_arg2");
      eq(readArg3(1, 2, 3, 4), 4, "standalone get_arg3");
      eq(touchStandaloneLocs(box, 0), 11, "standalone get_loc0");
      eq(touchStandaloneLocs(box, 1), 22, "standalone get_loc1");
      eq(touchStandaloneLocs(box, 2), 33, "standalone get_loc2");
      eq(touchStandaloneLocs(box, 3), 44, "standalone get_loc3");
      eq(touchStandaloneLocs(box, 4), 44, "standalone set_loc0");
      eq(touchStandaloneLocs(box, 5), 66, "standalone set_loc1");
      eq(touchStandaloneLocs(box, 6), 88, "standalone set_loc2");
      eq(touchStandaloneLocs(box, 7), 22, "standalone set_loc3");
      eq(touchStandaloneLocs(box, 8), 0, "standalone push_0");
      eq(touchStandaloneLocs(box, 9), 1, "standalone push_1");
    }
  }

  /* Cover all compiler-emittable P3 stack shuffles (dup3, insert4, perm4, perm5, swap2, rot3l, rot4l, rot5l) */
  {
    let finallyHits = 0;
    function tryFinallyNip(x) {
      try {
        return x + 5;
      } finally {
        finallyHits++;
      }
    }
    for (let i = 0; i < 16; i++) eq(tryFinallyNip(i), i + 5, "try/finally");
    eq(finallyHits, 16, "finally count");

    class ShuffleBase {
      constructor() {
        this.k = 10;
      }
    }
    ShuffleBase.prototype.p = 10;
    class ShuffleSub extends ShuffleBase {
      run(o, key) {
        let total = 0;
        const vk = "v";
        for (let i = 0; i < 16; i++) {
          super[key] += 2; /* dup3 */
          const rInsert4 = (super[key] = 15); /* insert4 */
          const rPerm4 = o[key]++; /* perm4 */
          const rPerm5 = super[key]++; /* perm5 */
          [o[key]] = [42]; /* array destructuring */
          [super[key]] = [53]; /* super array destructuring */
          ({ v: o[key] } = { v: 61 }); /* rot3l */
          ({ v: super[key] } = { v: 71 }); /* rot4l */
          ({ [vk]: o[key] } = { v: 64 }); /* swap2 */
          ({ [vk]: super[key] } = { v: 75 }); /* rot5l */
          total += rInsert4 + rPerm4 + rPerm5 + o[key] + this[key];
        }
        return total;
      }
    }
    const shObj = { p: 10 };
    const shSub = new ShuffleSub();
    const shRes = shSub.run(shObj, "p");
    eq(shObj.p, 64, "P3 shuffles o[key] final");
    eq(shSub.p, 75, "P3 shuffles super[key] final");
    eq(shRes > 0, true, "P3 shuffles total positive");
  }

  /* JSON vectorized scanning across lengths 0..64 (narrow, escapes, wide) */
  for (let len = 0; len <= 64; len++) {
    const plain = "a".repeat(len);
    eq(JSON.parse(JSON.stringify(plain)), plain, "json plain len=" + len);
    const esc = "b".repeat(len) + '"\\\n\t';
    eq(JSON.parse(JSON.stringify(esc)), esc, "json esc len=" + len);
    const wide = "c".repeat(len) + "\u4e2d\u6587";
    eq(JSON.parse(JSON.stringify(wide)), wide, "json wide len=" + len);
  }

  sectionsCompleted++;
})();

async function* asyncGenTest(n) {
  for (let i = 0; i < n; i++) {
    const a = await Promise.resolve(i);
    const b = await (i & 1
      ? {
          then(res) {
            res(i * 2);
          },
        }
      : i * 2);
    yield a + b;
  }
}

(async function testAsyncGeneratorCapability() {
  let sum = 0;
  let count = 0;
  for await (const v of asyncGenTest(150)) {
    eq(v, count * 3, "async gen item");
    sum += v;
    count++;
  }
  eq(count, 150, "async gen count");
  eq(sum, (149 * 150 * 3) / 2, "async gen sum");

  async function* throwingGen() {
    yield await Promise.resolve(11);
    throw new RangeError("boom");
  }
  let caught = false;
  let first = 0;
  try {
    for await (const v of throwingGen()) first = v;
  } catch (e) {
    caught = e instanceof RangeError && e.message === "boom";
  }
  eq(first, 11, "async gen before throw");
  eq(caught, true, "async gen catch");
  sectionsCompleted++;
  eq(sectionsCompleted, 8, "all 8 test sections completed");

  console.log("INTERP_P0_P2_OK checks=" + checkCount);
})().catch((e) => {
  console.log("INTERP_P0_P2_FAIL " + (e && e.stack ? e.stack : String(e)));
  throw e;
});
