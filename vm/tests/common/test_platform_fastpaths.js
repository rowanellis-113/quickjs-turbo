function eq(a, b, msg) {
  const sa = JSON.stringify(a);
  const sb = JSON.stringify(b);
  if (sa !== sb) throw new Error(`FAIL ${msg}: got ${sa}, expected ${sb}`);
}
function throwsType(fn, ErrCtor, msg) {
  let ok = false;
  try {
    fn();
  } catch (e) {
    ok = e instanceof ErrCtor;
  }
  if (!ok) throw new Error(`FAIL ${msg}: expected ${ErrCtor.name}`);
}

// 1. ASCII single-char cache, immutability, split(""), String.fromCharCode (incl. multi-arg zero-sf path)
{
  const a1 = String.fromCharCode(65);
  const a2 = "ABC"[0];
  const a3 = "ABC".slice(0, 1);
  eq(a1, "A", "fromCharCode 65");
  eq(a2, "A", "index 0");
  eq(a3, "A", "slice 0..1");
  let s = a1;
  s += "XYZ";
  eq(s, "AXYZ", "concat result");
  eq(String.fromCharCode(65), "A", "cached A unmutated after concat");
  eq("ABC"[0], "A", "cached A unmutated on index");
  eq(String.fromCharCode(0).charCodeAt(0), 0, "NUL char");
  eq(String.fromCharCode(127).charCodeAt(0), 127, "DEL char");
  eq(String.fromCharCode(0x10041), "A", "fromCharCode wrap 16-bit");
  eq(String.fromCharCode(0xe9), "\u00e9", "latin1 char");
  eq(String.fromCharCode(0x4e2d), "\u4e2d", "wide char");
  eq(String.fromCharCode(65, 66, 67, 68, 69), "ABCDE", "fromCharCode multi-arg");
  let voHits = 0;
  eq(
    String.fromCharCode(
      65,
      {
        valueOf() {
          voHits++;
          return 66;
        },
      },
      67,
    ),
    "ABC",
    "fromCharCode valueOf side effect",
  );
  eq(voHits, 1, "fromCharCode valueOf called once");
  throwsType(
    () =>
      String.fromCharCode(65, {
        valueOf() {
          throw new RangeError("boom");
        },
      }),
    RangeError,
    "fromCharCode valueOf throws",
  );
  eq("hello".split(""), ["h", "e", "l", "l", "o"], "split('') ascii");
  eq("hello".split("", 3), ["h", "e", "l"], "split('', 3)");
  eq("hello".split("", 0), [], "split('', 0)");
  eq("".split(""), [], "empty split('')");
  eq("a\u00e9b".split(""), ["a", "\u00e9", "b"], "split('') latin1");
  eq("a\u4e2db".split(""), ["a", "\u4e2d", "b"], "split('') wide");
}

// 2. String.prototype.normalize() SWAR ASCII fastpath + boundary bytes + ropes
{
  const longAscii = "Hello World 0123456789!@#$%^&*()_+-=[]{}|;':,./<>?";
  eq(longAscii.normalize(), longAscii, "normalize long ascii default");
  eq(longAscii.normalize("NFC"), longAscii, "normalize long NFC");
  eq(longAscii.normalize("NFD"), longAscii, "normalize long NFD");
  eq(longAscii.normalize("NFKC"), longAscii, "normalize long NFKC");
  eq(longAscii.normalize("NFKD"), longAscii, "normalize long NFKD");
  eq("Hello".normalize(undefined), "Hello", "normalize undefined");
  throwsType(() => "Hello".normalize("BAD"), RangeError, "normalize bad form");
  let formCalls = 0;
  eq(
    "Hello".normalize({
      toString() {
        formCalls++;
        return "NFC";
      },
    }),
    "Hello",
    "normalize custom form obj",
  );
  eq(formCalls, 1, "normalize custom form toString called once");
  eq("e\u0301".normalize("NFC"), "\u00e9", "normalize non-ascii NFC");
  eq("\u00e9".normalize("NFD"), "e\u0301", "normalize non-ascii NFD");
  // Non-ASCII at SWAR word boundaries (pos 0, 7, 8, 15, 16, tail)
  for (const pos of [0, 7, 8, 15, 16, 17, 19]) {
    const str = "a".repeat(pos) + "\u00e9" + "b".repeat(20 - pos);
    eq(
      str.normalize("NFD"),
      "a".repeat(pos) + "e\u0301" + "b".repeat(20 - pos),
      `normalize boundary ${pos}`,
    );
  }
  const ropeAscii = "a".repeat(200) + "b".repeat(200);
  eq(ropeAscii.normalize().length, 400, "normalize ascii rope");
  const ropeUni = "e".repeat(200) + "\u0301" + "a".repeat(200);
  eq(ropeUni.normalize("NFC").length, 400, "normalize unicode rope");
}

// 3. RegExp direct C test / @@replace (empty & literal) / @@match (global) / @@split
{
  const rg = /a/g;
  eq(rg.test("aba"), true, "test g 1");
  eq(rg.lastIndex, 1, "test g lastIndex 1");
  eq(rg.test("aba"), true, "test g 2");
  eq(rg.lastIndex, 3, "test g lastIndex 2");
  eq(rg.test("aba"), false, "test g 3");
  eq(rg.lastIndex, 0, "test g lastIndex reset");

  const ry = /b/y;
  ry.lastIndex = 1;
  eq(ry.test("abc"), true, "test y hit");
  eq(ry.lastIndex, 2, "test y lastIndex");
  eq(ry.test("abc"), false, "test y miss");
  eq(ry.lastIndex, 0, "test y reset");

  const rObj = /a/g;
  let liHits = 0;
  rObj.lastIndex = {
    valueOf() {
      liHits++;
      return 2;
    },
  };
  eq(rObj.test("abca"), true, "test obj lastIndex");
  eq(liHits, 1, "lastIndex valueOf once");

  const rExec = /a/;
  let execHits = 0;
  rExec.exec = function () {
    execHits++;
    return null;
  };
  eq(rExec.test("a"), false, "own exec override");
  eq(execHits, 1, "own exec called");

  // @@replace (literal & empty & >64 capture slots & subclass)
  eq("a b  c".replace(/\s+/g, "-"), "a-b-c", "replace g non-empty");
  eq("a b  c".replace(/\s+/, "-"), "a-b  c", "replace non-g non-empty");
  eq("abc".replace(/\d+/g, "-"), "abc", "replace g miss");
  eq("a1b2c".replace(/\d/g, ""), "abc", "replace g empty");
  eq("a1b2c".replace(/(\d)/g, "[$1]"), "a[1]b[2]c", "replace $1 fallback");
  eq("a1b2c".replace(/\d/g, "$$"), "a$b$c", "replace $$ fallback");
  eq("a1b2c".replace(/\d/g, "$&!"), "a1!b2!c", "replace $& fallback");
  eq("ab".replace(/(?:)/g, "-"), "-a-b-", "replace zero-width g");
  eq("a\u{1F600}b".replace(/(?:)/gu, "|"), "|a|\u{1F600}|b|", "replace zero-width gu surrogate");
  const bigRe = new RegExp("(a?)".repeat(80), "g");
  eq("aaaZaaa".replace(bigRe, "X"), "XXZXX", "replace >64 captures literal");
  eq("aaaZaaa".match(bigRe), ["aaa", "", "aaa", ""], "match >64 captures global");

  class CustomRe extends RegExp {
    [Symbol.replace](s, r) {
      return "SUB:" + s + ":" + r;
    }
  }
  eq("hello".replace(new CustomRe("l", "g"), "x"), "SUB:hello:x", "replace RegExp subclass");
  throwsType(
    () =>
      "abc".replace(/a/g, () => {
        throw new RangeError("rep");
      }),
    RangeError,
    "replace callback throws",
  );

  const origGlobal = Object.getOwnPropertyDescriptor(RegExp.prototype, "global");
  let gCalls = 0;
  Object.defineProperty(RegExp.prototype, "global", {
    configurable: true,
    get() {
      gCalls++;
      return origGlobal.get.call(this);
    },
  });
  try {
    eq("a b c".replace(/\s+/g, "-"), "a-b-c", "replace with custom proto.global");
    if (gCalls === 0) throw new Error("FAIL proto.global getter not observed");
  } finally {
    Object.defineProperty(RegExp.prototype, "global", origGlobal);
  }

  // @@match global
  eq("a1b22c333".match(/\d+/g), ["1", "22", "333"], "match g");
  eq("abc".match(/\d+/g), null, "match g null");
  eq("ab".match(/(?:)/g), ["", "", ""], "match zero-width g");
  eq("a\u{1F600}b".match(/(?:)/gu), ["", "", "", ""], "match zero-width gu");
  const rm = /\d+/g;
  rm.lastIndex = 99;
  eq("x42y".match(rm), ["42"], "match g resets lastIndex");
  eq(rm.lastIndex, 0, "match g ends lastIndex 0");

  // @@split edge cases + Symbol.species
  eq("ab".split(/$/), ["ab"], "split /$/.");
  eq("ab".split(/^/), ["ab"], "split /^/");
  eq("abc".split(/(?=b)/), ["a", "bc"], "split lookahead");
  eq("ab".split(/(?:)/), ["a", "b"], "split empty re");
  eq("".split(/a/), [""], "split empty str miss");
  eq("".split(/(?:)/), [], "split empty str match");
  eq("a1b2c".split(/(\d)/, 3), ["a", "1", "b"], "split capture limit 3");
  eq("ab".split(/(x)?/), ["a", undefined, "b"], "split optional capture");
  eq("a\u{1F600}b".split(/(?:)/u), ["a", "\u{1F600}", "b"], "split surrogate u");
  const origSpecies = Object.getOwnPropertyDescriptor(RegExp, Symbol.species);
  let spCalls = 0;
  Object.defineProperty(RegExp, Symbol.species, {
    configurable: true,
    get() {
      spCalls++;
      return RegExp;
    },
  });
  try {
    eq("a,b".split(/,/), ["a", "b"], "split with custom species");
    if (spCalls === 0) throw new Error("FAIL RegExp[Symbol.species] not observed");
  } finally {
    Object.defineProperty(RegExp, Symbol.species, origSpecies);
  }
}

// 4. Dense Array HOF (every/some/forEach/map/filter) — nested, mutation, exceptions, species, thisArg
{
  const nums = [1, 2, 3, 4, 5];
  eq(
    nums.map((x) => x * 2),
    [2, 4, 6, 8, 10],
    "map dense",
  );
  eq(
    nums.filter((x) => (x & 1) === 1),
    [1, 3, 5],
    "filter dense",
  );
  eq(
    nums.every((x) => x > 0),
    true,
    "every true",
  );
  eq(
    nums.every((x) => x < 4),
    false,
    "every short-circuit",
  );
  eq(
    nums.some((x) => x === 4),
    true,
    "some short-circuit",
  );
  eq(
    nums.some((x) => x === 99),
    false,
    "some false",
  );
  eq(
    [].map((x) => x),
    [],
    "map empty",
  );
  eq(
    [].every(() => false),
    true,
    "every empty",
  );
  eq(
    [].some(() => true),
    false,
    "some empty",
  );

  // Nested HOF (re-entrant prepared callback / native subframe)
  eq(
    [1, 2, 3].map((x) => [10, 20, 30].filter((y) => y > x * 10).map((z) => z + x)),
    [[21, 31], [32], []],
    "nested map->filter->map",
  );

  // Exception unwind inside HOF
  throwsType(
    () =>
      [1, 2, 3].map((x) => {
        if (x === 2) throw new RangeError("hof-err");
        return x;
      }),
    RangeError,
    "map throws mid-loop",
  );

  // Mid-callback shrink + delete + Array.prototype fallback
  const mut1 = [1, 2, 3, 4];
  const mapped1 = mut1.map((v, i, a) => {
    if (i === 0) a.length = 2;
    return v * 10;
  });
  eq(mapped1.length, 4, "map preserves original length after shrink");
  eq(
    0 in mapped1 && 1 in mapped1 && !(2 in mapped1) && !(3 in mapped1),
    true,
    "map holes after shrink",
  );

  Object.defineProperty(Array.prototype, 2, { configurable: true, value: 777 });
  try {
    const mut2 = [10, 20, 30];
    const mapped2 = mut2.map((v, i, a) => {
      if (i === 0) delete a[2];
      return v;
    });
    eq(mapped2, [10, 20, 777], "map observes Array.prototype after delete");
  } finally {
    delete Array.prototype[2];
  }

  // Custom Array[Symbol.species] observed
  class SubArr extends Array {}
  const subA = new SubArr(1, 2, 3);
  eq(subA.map((x) => x + 1) instanceof SubArr, true, "map subclass species");
  eq(subA.filter((x) => x > 1) instanceof SubArr, true, "filter subclass species");

  // Explicit thisArg + sloppy-mode this boxing (checked when running under --script)
  const ctxObj = { add: 5 };
  eq(
    [1, 2].map(function (x) {
      return x + this.add;
    }, ctxObj),
    [6, 7],
    "map thisArg",
  );
  const isStrict = (function () {
    return this === undefined;
  })();
  if (!isStrict) {
    eq(
      [1, 2].map(function () {
        return this === globalThis;
      }),
      [true, true],
      "sloppy map undefined->globalThis",
    );
    eq(
      [1, 2].map(function () {
        return typeof this;
      }, 42),
      ["object", "object"],
      "sloppy map primitive->Object",
    );
  }
}

// 5. Dense Array.prototype.reduce & reduceRight (incl. Bug #1 regression: 0-arg & trailing-hole)
{
  eq(
    [1, 2, 3, 4].reduce((a, b) => a + b),
    10,
    "reduce no init",
  );
  eq(
    [1, 2, 3, 4].reduce((a, b) => a + b, 100),
    110,
    "reduce with init",
  );
  eq(
    [1, 2, 3].reduceRight((a, b) => a + String(b), ""),
    "321",
    "reduceRight",
  );
  throwsType(() => [].reduce(), TypeError, "reduce 0 args throws");
  throwsType(() => [1].reduce(), TypeError, "reduce 1-elem 0 args throws");
  throwsType(() => [].reduce((a, b) => a + b), TypeError, "reduce empty throws");
  throwsType(() => [].reduceRight((a, b) => a + b), TypeError, "reduceRight empty throws");

  // Trailing-hole fast_array must NOT skip prototype indices!
  Object.defineProperty(Array.prototype, 3, { configurable: true, value: 99 });
  try {
    const holey = [1, 2];
    holey.length = 4;
    eq(
      holey.reduce((a, b) => a + b, 0),
      102,
      "reduce trailing hole proto fallback",
    );
    eq(
      holey.reduceRight((a, b) => a + b),
      102,
      "reduceRight trailing hole proto fallback",
    );
    const onlyHoles = new Array(4);
    eq(
      onlyHoles.reduce((a, b) => a + b),
      99,
      "reduce all-holes proto fallback",
    );
  } finally {
    delete Array.prototype[3];
  }

  const arr = [1, 2, 3, 4];
  eq(
    arr.reduce((acc, v, i, a) => {
      if (i === 1) a.length = 2;
      return acc + v;
    }, 0),
    3,
    "reduce shrink during callback",
  );
  eq(
    [1, , 3].reduce((a, b) => a + b, 0),
    4,
    "reduce sparse",
  );
}

// 6. Zero-iterator OP_append ([...arr]) & Object.fromEntries
{
  const a = [1, 2, 3];
  eq([...a], [1, 2, 3], "spread dense");
  eq([0, ...a, 4, ...a], [0, 1, 2, 3, 4, 1, 2, 3], "spread mixed");
  eq([...[]], [], "spread empty");
  eq([...[,]].length, 1, "spread trailing hole length");
  eq([...[1, , 3]], [1, null, 3], "spread sparse");
  eq(
    Object.fromEntries([
      ["a", 1],
      ["b", 2],
    ]),
    { a: 1, b: 2 },
    "fromEntries dense",
  );

  const origIter = Array.prototype[Symbol.iterator];
  let customCalls = 0;
  Array.prototype[Symbol.iterator] = function* () {
    customCalls++;
    yield ["k", 99];
  };
  try {
    eq([...a], [["k", 99]], "spread custom Symbol.iterator");
    eq(Object.fromEntries([["a", 1]]), { k: 99 }, "fromEntries custom Symbol.iterator");
    eq(customCalls, 2, "custom iterator called twice");
  } finally {
    Array.prototype[Symbol.iterator] = origIter;
  }
}

// 7. Numeric-string dense array writes + Object.prototype.hasOwnProperty + for..in
{
  const a2 = new Array(5);
  for (let i = 0; i < 5; i++) a2[String(i)] = i * 10;
  eq(a2, [0, 10, 20, 30, 40], "numeric-string dense append");
  a2["2"] = 999;
  eq(a2, [0, 10, 999, 30, 40], "numeric-string dense overwrite");

  let trapped = 0;
  Object.defineProperty(Array.prototype, 0, {
    configurable: true,
    set(v) {
      trapped = v;
    },
  });
  try {
    const a3 = new Array(2);
    a3["0"] = 42;
    eq(trapped, 42, "proto setter trap observed");
  } finally {
    delete Array.prototype[0];
  }

  const roArr = [];
  Object.defineProperty(roArr, "length", { writable: false });
  throwsType(
    () => {
      "use strict";
      roArr["0"] = 1;
    },
    TypeError,
    "non-writable array length throws",
  );

  const obj = { foo: 1, bar: undefined };
  const hop = Object.prototype.hasOwnProperty;
  eq(hop.call(obj, "foo"), true, "hop foo");
  eq(hop.call(obj, "bar"), true, "hop bar");
  eq(hop.call(obj, "toString"), false, "hop toString");
  eq(hop.call(obj, "never_interned_key_98765"), false, "hop missing non-interned");
  eq(hop.call({ undefined: 1 }), true, "hop 0-arg checks 'undefined'");
  eq(hop.call([10, 20], "0"), true, "hop array index");
  eq(hop.call("abc", "1"), true, "hop string index");

  let ks = "";
  for (const k in { x: 1, y: 2, z: 3 }) ks += k;
  eq(ks, "xyz", "for..in fast shape");
}

// 8. OP_instanceof (incl. deep chain, Proxy, Bug #2 self ref_count==2) & OP_close_loc
{
  class Base {}
  class Sub extends Base {}
  const sub = new Sub();
  eq(sub instanceof Sub, true, "sub instanceof Sub");
  eq(sub instanceof Base, true, "sub instanceof Base");
  eq(sub instanceof Object, true, "sub instanceof Object");
  eq(sub instanceof Array, false, "sub instanceof Array");
  eq(null instanceof Base, false, "null instanceof Base");
  eq(42 instanceof Base, false, "int instanceof Base");
  eq(new Date() instanceof Date, true, "Date instanceof Date");
  eq(new Uint8Array(4) instanceof Uint8Array, true, "Uint8Array instanceof");

  // Deep chain > 8 prototypes (exercises fallback beyond depth-8 inline loop)
  let proto = Base.prototype;
  for (let i = 0; i < 12; i++) proto = Object.create(proto);
  eq(proto instanceof Base, true, "deep prototype chain > 8");

  class Custom {
    static [Symbol.hasInstance](x) {
      return x === 42;
    }
  }
  eq(42 instanceof Custom, true, "custom hasInstance");
  eq(42 instanceof Custom.bind(null), true, "bound custom hasInstance");
  eq(sub instanceof Sub.bind(null), true, "bound normal instanceof");

  function BadProto() {}
  BadProto.prototype = 123;
  throwsType(() => ({}) instanceof BadProto, TypeError, "non-object prototype throws");
  eq(123 instanceof BadProto, false, "primitive bad prototype false");

  let protoTraps = 0;
  const px = new Proxy(
    {},
    {
      getPrototypeOf() {
        protoTraps++;
        return Base.prototype;
      },
    },
  );
  eq(px instanceof Base, true, "proxy instanceof Base");
  eq(protoTraps, 1, "proxy getPrototypeOf called");

  // Acyclic self-instanceof ref_count == 2 regression (native instanceof leaf)
  function popArr(arr) {
    const x = arr[0];
    arr[0] = null;
    return x;
  }
  const box = [null];
  for (let i = 0; i < 200; i++) {
    box[0] = function () {};
    delete box[0].prototype.constructor;
    if (box[0] instanceof popArr(box)) throw new Error("self instanceof must be false");
  }

  // OP_close_loc: 0 closures, 1..4 closures, >4 closures
  let sum = 0;
  for (let i = 0; i < 50; i++) {
    let t = i * 2;
    sum += t;
  }
  eq(sum, 2450, "close_loc no closure");
  const fns = [];
  for (let i = 0; i < 6; i++) {
    let a = i,
      b = i + 1,
      c = i + 2,
      d = i + 3,
      e = i + 4;
    fns.push(() => a + b + c + d + e);
  }
  eq(
    fns.map((f) => f()),
    [10, 15, 20, 25, 30, 35],
    "close_loc >4 closures",
  );
}

// 9. Date timezone offset consistency (tick-guarded TZ cache)
{
  const d1 = new Date(2026, 0, 15, 12, 0, 0);
  const d2 = new Date(2026, 6, 15, 12, 0, 0);
  const o1 = d1.getTimezoneOffset();
  const o2 = d2.getTimezoneOffset();
  for (let i = 0; i < 200; i++) {
    if (d1.getTimezoneOffset() !== o1 || d2.getTimezoneOffset() !== o2)
      throw new Error("timezone offset inconsistency");
  }
}

// 10. Property IC Accessor Direct Dispatch (JS_IC_GETTER_FIELD/BOOL/GETTER/SETTER)
{
  // Field & boolean inline getters
  class SimpleAcc {
    constructor(v) {
      this._v = v;
    }
    get v() {
      return this._v;
    }
    get ok() {
      return true;
    }
  }
  const sa = new SimpleAcc(42);
  let acc = 0;
  for (let i = 0; i < 200; i++) acc += sa.v + (sa.ok ? 1 : 0);
  eq(acc, 200 * 43, "IC getter field/bool");

  // Full bytecode getter/setter (tail call, arg0 mutation, discarded heap return, get_field2)
  function tailAdd(x) {
    return x + 7;
  }
  class CounterAcc {
    constructor(n) {
      this._n = n;
    }
    get val() {
      return tailAdd(this._n);
    }
    set val(v) {
      v = v * 2;
      this._n = v;
      return { unused: "heap-" + v };
    }
    get fn() {
      return function (k) {
        return this._n + k;
      };
    }
  }
  const ca = new CounterAcc(1);
  for (let i = 0; i < 200; i++) {
    ca.val = i;
    eq(ca.val, i * 2 + 7, "IC getter/setter value");
    eq(ca.fn(3), i * 2 + 3, "IC get_field2 getter call");
  }

  // Self-deleting getter (must hold owned function ref during invocation)
  const sd = {};
  let sdHits = 0;
  Object.defineProperty(sd, "p", {
    configurable: true,
    get() {
      sdHits++;
      if (sdHits === 50) delete this.p;
      return sdHits;
    },
  });
  for (let i = 0; i < 55; i++) {
    const r = sd.p;
    if (i < 50) eq(r, i + 1, "self-deleting getter");
  }
  eq(sdHits, 50, "self-deleting getter stop count");
  eq(sd.p, undefined, "self-deleting getter removed");

  // Self-deleting setter (real writes warm JS_IC_SETTER, delete mid-call, then assign plain data)
  const sdSet = {};
  let sdSetHits = 0;
  Object.defineProperty(sdSet, "p", {
    configurable: true,
    set(v) {
      sdSetHits += v;
      if (sdSetHits >= 50) delete this.p;
    },
  });
  for (let i = 1; i <= 15; i++) sdSet.p = i;
  eq(sdSetHits, 55, "self-deleting setter stop count");
  eq(sdSet.p, 15, "self-deleting setter replaced by plain property");
  eq(Object.getOwnPropertyDescriptor(sdSet, "p").set, undefined, "self-deleting setter removed");

  // Throwing getter/setter unwind + recursive getter stack overflow
  class BoomAcc {
    get boom() {
      throw new TypeError("get-boom");
    }
    set boom(v) {
      throw new RangeError("set-boom-" + v);
    }
  }
  const ba = new BoomAcc();
  let caught = 0;
  for (let i = 0; i < 40; i++) {
    try {
      void ba.boom;
    } catch (e) {
      if (e instanceof TypeError) caught++;
    }
    try {
      ba.boom = i;
    } catch (e) {
      if (e instanceof RangeError) caught++;
    }
  }
  eq(caught, 80, "IC getter/setter exception unwind");

  // Use a 1024-local frame (matching tests/wasi-stack-limit.js) so QuickJS's linear-memory
  // stack guard trips cleanly before Wasmtime's independent host call stack even when
  // QJS_DISABLE_PROPERTY_IC=1 or QJS_DISABLE_INTERP_FRAME=1 forces C recursion.
  const rec = {};
  Object.defineProperty(rec, "x", {
    get: Function(
      "let " +
        Array.from({ length: 1024 }, (_, i) => "v" + i + "=0").join(",") +
        "; return this.x;",
    ),
  });
  let ovf = 0;
  for (let i = 0; i < 4; i++) {
    try {
      void rec.x;
    } catch (e) {
      if (e instanceof RangeError) ovf++;
    }
  }
  eq(ovf, 4, "IC recursive getter stack overflow");
}

print("PLATFORM_FASTPATHS_OK");
