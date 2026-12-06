"use strict";

let checks = 0;
function eq(a, b, msg) {
  if (!Object.is(a, b)) {
    throw new Error(
      "FAIL" + (msg ? " (" + msg + ")" : "") + ": got " + String(a) + ", expected " + String(b),
    );
  }
  checks++;
}

// Regression matrix for numeric string object keys produced by charAt /
// string indexing / slice / UTF-16 wide slices / str_key_cache warmup.
// Runs independently of QJS_PROPERTY_IC.
{
  const digits = "0123456789";
  const wideDigits = "\u26030123456789";
  const obj = {
    0: "ZERO",
    5: "FIVE",
    9: "NINE",
    "00": "DZ",
    "01": "O1",
    "-0": "NEGZERO",
    2147483647: "MAX_INT32",
    2147483648: "INT32_PLUS_1",
    4294967294: "MAX_ARRAY_IDX",
    4294967295: "UINT32_MAX",
    9999999999: "BIG",
  };
  const nullObj = Object.create(null);
  nullObj["0"] = "N0";
  nullObj["3"] = "N3";

  const protoBase = { 0: "P0", 2: "P2" };
  const child = Object.create(protoBase);
  child["2"] = "C2";

  let getterHits = 0;
  let setterVal = "";
  const withAccessor = {};
  Object.defineProperty(withAccessor, "0", {
    get() {
      getterHits++;
      return "G0:" + setterVal;
    },
    set(v) {
      setterVal = v;
    },
    configurable: true,
  });

  const readOnlyObj = {};
  Object.defineProperty(readOnlyObj, "0", {
    value: "RO0",
    writable: false,
    enumerable: true,
    configurable: false,
  });

  const arr = ["A0", "A1", "A2"];
  const sparse = [];
  sparse[5] = "S5";
  const u8 = new Uint8Array([10, 20, 30]);
  const proxyTarget = { 0: "PX0" };
  const proxy = new Proxy(proxyTarget, {
    get(t, k, r) {
      return Reflect.get(t, k, r);
    },
    has(t, k) {
      return Reflect.has(t, k);
    },
  });

  for (let round = 0; round < 64; round++) {
    const k0 = digits.charAt(0);
    const k5 = digits[5];
    const k9 = digits.slice(9, 10);
    const wk0 = wideDigits.slice(1, 2);
    const wk5 = wideDigits.charAt(6);

    eq(obj[k0], "ZERO", "charAt(0)");
    eq(obj[digits[0]], "ZERO", "s[0]");
    eq(obj[k5], "FIVE", "s[5]");
    eq(obj[k9], "NINE", "slice(9,10)");
    eq(obj[wk0], "ZERO", "wide slice(1,2)");
    eq(obj[wk5], "FIVE", "wide charAt(6)");
    eq(obj[k0], Reflect.get(obj, k0), "Reflect.get charAt(0)");
    eq(obj[wk0], Reflect.get(obj, wk0), "Reflect.get wide");
    eq(k0 in obj, true, "charAt(0) in obj");
    eq(digits[0] in obj, true, "s[0] in obj");
    eq(wk0 in obj, true, "wide in obj");
    eq(digits.charAt(1) in obj, false, "absent charAt(1) in obj");
    eq(Object.prototype.hasOwnProperty.call(obj, k0), true, "hasOwnProperty charAt(0)");

    // Non-canonical leading-digit keys and tagged-int / uint32 boundaries.
    eq(obj["0" + "0"], "DZ", "00");
    eq(obj[digits.charAt(0) + digits.charAt(1)], "O1", "01");
    eq(obj["-" + k0], "NEGZERO", "-0");
    eq(obj["214748364" + digits.charAt(7)], "MAX_INT32", "2^31-1");
    eq(obj["214748364" + digits.charAt(8)], "INT32_PLUS_1", "2^31");
    eq(obj["429496729" + digits.charAt(4)], "MAX_ARRAY_IDX", "2^32-2");
    eq(obj["429496729" + digits.charAt(5)], "UINT32_MAX", "2^32-1");
    eq(obj["9".repeat(10)], "BIG", "9999999999");

    // Null-prototype, prototype chain, accessors, read-only, arrays, TypedArray, Proxy.
    eq(nullObj[k0], "N0", "nullObj[k0]");
    eq(nullObj[digits[3]], "N3", "nullObj[s[3]]");
    eq(k0 in nullObj, true, "k0 in nullObj");
    eq(child[k0], "P0", "proto[k0]");
    eq(child[digits.charAt(2)], "C2", "own shadow[charAt(2)]");
    eq(k0 in child, true, "k0 in child");

    withAccessor[k0] = "r" + round;
    eq(withAccessor[k0], "G0:r" + round, "accessor[k0]");
    eq(withAccessor[wk0], "G0:r" + round, "accessor[wk0]");

    eq(readOnlyObj[k0], "RO0", "readonly[k0]");
    let threw = false;
    try {
      readOnlyObj[k0] = "NOPE";
    } catch (e) {
      threw = e instanceof TypeError;
    }
    eq(threw, true, "readonly strict set throws");
    eq(readOnlyObj["0"], "RO0", "readonly preserved");

    eq(arr[k0], "A0", "arr[k0]");
    eq(arr[wk0], "A0", "arr[wk0]");
    eq(sparse[k5], "S5", "sparse[k5]");
    eq(k0 in sparse, false, "hole in sparse");
    eq(k5 in sparse, true, "present in sparse");
    eq(u8[k0], 10, "u8[k0]");
    eq(u8[wk0], 10, "u8[wk0]");
    eq(proxy[k0], "PX0", "proxy[k0]");
    eq(k0 in proxy, true, "k0 in proxy");

    // Dynamic set with interned single-digit string keys must update the tagged-int
    // slot rather than creating a shadowed string-atom property or poisoning str_key_cache.
    const mut = { 0: "init" };
    mut[k0] = "updated-" + round;
    eq(mut["0"], "updated-" + round, "mut['0']");
    eq(mut[0], "updated-" + round, "mut[0]");
    eq(mut[k0], "updated-" + round, "mut[k0]");
    eq(Object.keys(mut).length, 1, "mut keys length");

    const mutNull = Object.create(null);
    mutNull[k0] = "null-" + round;
    eq(mutNull["0"], "null-" + round, "mutNull['0']");
    eq(mutNull[0], "null-" + round, "mutNull[0]");
    eq(Object.keys(mutNull).length, 1, "mutNull keys length");
  }
  eq(getterHits, 128, "getterHits");
}

print("STRING_KEY_NUMERIC_OK", checks, "PASS");
