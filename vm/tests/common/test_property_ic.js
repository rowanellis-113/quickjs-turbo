let checks = 0;
function eq(a, b) {
  checks++;
  if (!Object.is(a, b)) throw Error(checks + ": " + String(a) + " != " + String(b));
}
function read(o) {
  return o.value;
}
function write(o, v) {
  o.value = v;
}
function absent(o) {
  return o.missing;
}
function invoke(o) {
  return o.method();
}
function build(x) {
  this.a = x;
  this.b = x + 1;
  this.c = "c" + x;
  this.d = { x };
  this.e = x + 4;
  this.f = x + 5;
}
let objects = [];
for (let i = 0; i < 6; ++i) {
  let o = {};
  for (let j = 0; j < i; ++j) o["pad" + j] = j;
  o.value = i;
  objects.push(o);
}
for (let i = 0; i < 5000; ++i) {
  let o = objects[i % 4];
  write(o, i & 1 ? { i } : "s" + i);
  eq(read(o), o.value);
  let b = new build(i);
  eq(b.a, i);
  eq(b.b, i + 1);
  eq(b.c, "c" + i);
  eq(b.d.x, i);
  eq(b.e, i + 4);
  eq(b.f, i + 5);
}
for (let i = 0; i < 1000; ++i) eq(read(objects[i % 6]), objects[i % 6].value);
let grand = {
    value: 21,
    method() {
      return this.own;
    },
  },
  proto = Object.create(grand),
  obj = Object.create(proto);
obj.own = 44;
for (let i = 0; i < 1000; ++i) {
  eq(read(obj), 21);
  eq(absent(obj), undefined);
  eq(invoke(obj), 44);
}
grand.value = "changed";
eq(read(obj), "changed");
proto.value = 31;
eq(read(obj), 31);
delete proto.value;
eq(read(obj), "changed");
Object.defineProperty(proto, "value", {
  get() {
    gc();
    return this.own + 1;
  },
  configurable: true,
});
eq(read(obj), 45);
delete proto.value;
eq(read(obj), "changed");
grand.missing = 7;
eq(absent(obj), 7);
delete grand.missing;
eq(absent(obj), undefined);
Object.setPrototypeOf(proto, { value: 99 });
eq(read(obj), 99);
Object.defineProperty(proto, "value", { value: 100, writable: false, configurable: true });
let threw = false;
try {
  write(obj, 1);
} catch (e) {
  threw = e instanceof TypeError;
}
eq(threw, true);
eq(read(obj), 100);
delete proto.value;
let setters = 0;
Object.defineProperty(proto, "value", {
  set(v) {
    setters += v;
    gc();
  },
  get() {
    return 8;
  },
  configurable: true,
});
write(obj, 2);
write(obj, 3);
eq(setters, 5);
eq(read(obj), 8);
let seen = [];
let proxy = new Proxy(Object.create(null), {
  get(t, k, r) {
    seen.push("g" + String(k));
    return 123;
  },
  set(t, k, v, r) {
    seen.push("s" + String(k));
    return true;
  },
});
for (let i = 0; i < 100; ++i) {
  eq(read(proxy), 123);
  write(proxy, i);
  eq(absent(proxy), 123);
}
eq(seen.length, 300);
let nullProto = Object.create(null);
nullProto.value = 7;
for (let i = 0; i < 100; ++i) {
  eq(read(nullProto), 7);
  eq(absent(nullProto), undefined);
  eq(absent(proxy), 123);
}
let frozen = Object.freeze({ value: 8 });
threw = false;
try {
  write(frozen, 9);
} catch (e) {
  threw = e instanceof TypeError;
}
eq(threw, true);
eq(read(frozen), 8);
let sealed = Object.preventExtensions({});
threw = false;
try {
  write(sealed, 9);
} catch (e) {
  threw = e instanceof TypeError;
}
eq(threw, true);
eq(read(sealed), undefined);
function transition(o, x) {
  o.value = x;
}
for (let i = 0; i < 1000; ++i) {
  let o = Object.create(grand);
  transition(o, i);
  eq(o.value, i);
}
Object.defineProperty(grand, "value", {
  set(x) {
    setters += x;
  },
  get() {
    return 81;
  },
  configurable: true,
});
let changed = Object.create(grand);
transition(changed, 4);
eq(setters, 9);
eq(changed.value, 81);
eq(Object.hasOwn(changed, "value"), false);
delete grand.value;
Object.defineProperty(grand, "value", { value: 4, writable: false, configurable: true });
threw = false;
try {
  transition(Object.create(grand), 5);
} catch (e) {
  threw = e instanceof TypeError;
}
eq(threw, true);
delete grand.value;
for (let i = 0; i < 1000; ++i) {
  let p = {},
    a = Object.create(p);
  eq(absent(a), undefined);
  p.missing = i;
  eq(absent(a), i);
  delete p.missing;
}
let a = [];
for (let i = 0; i < 1000; ++i) {
  a.value = i;
  eq(read(a), i);
}
Object.defineProperty(a, "length", { writable: false });
function length(o) {
  return o.length;
}
for (let i = 0; i < 100; ++i) eq(length(a), 0);
let ta = new Uint8Array(4);
ta.value = 6;
for (let i = 0; i < 100; ++i) {
  eq(read(ta), 6);
  eq(length(ta), 4);
}
function ownGone(o) {
  return o.value;
}
for (let i = 0; i < 1000; ++i) {
  let o = { value: i };
  eq(ownGone(o), i);
  delete o.value;
  eq(ownGone(o), undefined);
  o.value = i + 2;
  eq(ownGone(o), i + 2);
  for (let j = 0; j < 35; ++j) o["x" + j] = j;
  for (let j = 0; j < 25; ++j) delete o["x" + j];
  eq(ownGone(o), i + 2);
  if (!(i % 50)) gc();
}
let before = Object.prototype.value;
try {
  for (let i = 0; i < 200; ++i) {
    let o = {};
    transition(o, i);
    eq(o.value, i);
  }
  Object.defineProperty(Object.prototype, "value", {
    set(x) {
      setters += x;
    },
    configurable: true,
  });
  let o = {};
  transition(o, 8);
  eq(Object.hasOwn(o, "value"), false);
  eq(setters, 17);
} finally {
  delete Object.prototype.value;
  if (before !== undefined) Object.prototype.value = before;
}
for (let i = 0; i < 1000; ++i) {
  // Bytecode -> cached shape -> prototype -> function/bytecode cycle.
  let p = {},
    o = Object.create(p),
    f = Function("o", "return o.value");
  p.f = f;
  p.value = i;
  eq(f(o), i);
  if (!(i % 20)) gc();
}
{
  // Nested JS getter -> native C getter must preserve outer JS frame on throw.
  const gp = {
    get outer() {
      return this.box.size;
    },
  };
  const go = Object.create(gp);
  go.box = new Map();
  function readOuterGetter(obj) {
    return obj.outer;
  }
  for (let i = 0; i < 30; ++i) eq(readOuterGetter(go), 0);
  go.box = Object.create(Map.prototype);
  let stack = "";
  try {
    readOuterGetter(go);
    throw Error("expected TypeError");
  } catch (e) {
    eq(e instanceof TypeError, true);
    stack = String(e.stack);
  }
  const iSize = stack.indexOf("get size");
  const iOuter = stack.indexOf("get outer");
  const iRead = stack.indexOf("readOuterGetter");
  eq(iSize >= 0 && iOuter > iSize && iRead > iOuter, true);
}
{
  // Long decimal exponents must never clamp/cancel against fractional digits.
  const posInf = ["0.", "0".repeat(9999), "1e100000"].join("");
  const negInf = ["-0.", "0".repeat(9999), "1e100000"].join("");
  const plusInf = ["0.", "0".repeat(9999), "1e+100000"].join("");
  const extraZeroInf = ["0.", "0".repeat(10000), "1e100000"].join("");
  const exactOne = ["0.", "0".repeat(9999), "1e10000"].join("");
  const exactTenth = ["0.", "0".repeat(10000), "1e10000"].join("");
  const posZero = ["0.", "0".repeat(9999), "1e-100000"].join("");
  const negZero = ["-0.", "0".repeat(9999), "1e-100000"].join("");
  const trailing = ["0.", "0".repeat(9999), "1e100000xyz"].join("");
  for (const s of [posInf, extraZeroInf]) {
    eq(Number(s), Infinity);
    eq(parseFloat(s), Infinity);
    eq(JSON.parse(s), Infinity);
  }
  eq(Number(plusInf), Infinity);
  eq(parseFloat(plusInf), Infinity);
  eq(Number(negInf), -Infinity);
  eq(parseFloat(negInf), -Infinity);
  eq(JSON.parse(negInf), -Infinity);
  eq(Number(exactOne), 1);
  eq(parseFloat(exactOne), 1);
  eq(JSON.parse(exactOne), 1);
  eq(Number(exactTenth), 0.1);
  eq(parseFloat(exactTenth), 0.1);
  eq(JSON.parse(exactTenth), 0.1);
  eq(1 / Number(posZero), Infinity);
  eq(1 / parseFloat(posZero), Infinity);
  eq(1 / Number(negZero), -Infinity);
  eq(1 / parseFloat(negZero), -Infinity);
  eq(Number.isNaN(Number(trailing)), true);
  eq(parseFloat(trailing), Infinity);
}

// Regression: numeric string object keys produced by charAt / string indexing /
// UTF-16 wide slices / dynamic cache warmup, across get, set, 'in', Reflect,
// null-prototype objects, prototype chains, accessors, and non-index digit keys.
{
  const digits = "0123456789";
  const wideDigits = "\u26030123456789";
  const obj = { 0: "ZERO", 5: "FIVE", 9: "NINE", "00": "DZ", "01": "O1", 9999999999: "BIG" };
  const nullObj = Object.create(null);
  nullObj["0"] = "N0";
  nullObj["3"] = "N3";
  const protoBase = { 0: "P0", 2: "P2" };
  const child = Object.create(protoBase);
  child["2"] = "C2";
  const withGetter = {};
  Object.defineProperty(withGetter, "0", {
    get() {
      return "G0";
    },
    configurable: true,
  });
  const arr = ["A0", "A1", "A2"];

  for (let round = 0; round < 64; round++) {
    const k0 = digits.charAt(0);
    const k5 = digits[5];
    const k9 = digits.slice(9, 10);
    const wk0 = wideDigits.slice(1, 2);
    const wk5 = wideDigits.charAt(6);

    eq(obj[k0], "ZERO");
    eq(obj[digits[0]], "ZERO");
    eq(obj[k5], "FIVE");
    eq(obj[k9], "NINE");
    eq(obj[wk0], "ZERO");
    eq(obj[wk5], "FIVE");
    eq(obj[k0], Reflect.get(obj, k0));
    eq(obj[wk0], Reflect.get(obj, wk0));
    eq(k0 in obj, true);
    eq(digits[0] in obj, true);
    eq(wk0 in obj, true);
    eq(digits.charAt(1) in obj, false);

    // Non-index leading-digit strings stay ordinary string keys.
    eq(obj["0" + "0"], "DZ");
    eq(obj[digits.charAt(0) + digits.charAt(1)], "O1");
    eq(obj["9".repeat(10)], "BIG");

    // Null-prototype, prototype chain, getter, and array.
    eq(nullObj[k0], "N0");
    eq(nullObj[digits[3]], "N3");
    eq(k0 in nullObj, true);
    eq(child[k0], "P0");
    eq(child[digits.charAt(2)], "C2");
    eq(k0 in child, true);
    eq(withGetter[k0], "G0");
    eq(arr[k0], "A0");
    eq(arr[wk0], "A0");

    // Dynamic set with interned single-digit string keys must update the tagged-int slot
    // rather than creating a shadowed string-atom property or poisoning str_key_cache.
    const mut = { 0: "init" };
    mut[k0] = "updated-" + round;
    eq(mut["0"], "updated-" + round);
    eq(mut[0], "updated-" + round);
    eq(mut[k0], "updated-" + round);
    eq(Object.keys(mut).length, 1);

    const mutNull = Object.create(null);
    mutNull[k0] = "null-" + round;
    eq(mutNull["0"], "null-" + round);
    eq(mutNull[0], "null-" + round);
    eq(Object.keys(mutNull).length, 1);
  }
}

// Regression: Property IC transition on objects/iterators whose p->prop starts NULL
// (must not dereference NULL under !QJS_HYBRID_INLINE_PROPERTIES / PORTABLE).
{
  function stamp(o, v) {
    o.x = v;
    o.y = v + 1;
    return o.x + o.y;
  }
  for (let i = 0; i < 64; i++) {
    const it = [1, 2][Symbol.iterator]();
    eq(stamp(it, i), i * 2 + 1);
    const sit = "ab"[Symbol.iterator]();
    eq(stamp(sit, i), i * 2 + 1);
  }
}

gc();
print("PROPERTY_IC_SMOKE", checks, "PASS");
