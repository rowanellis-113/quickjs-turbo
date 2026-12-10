/* Structural exec-result oracle. Not a timing workload. */
var checks = 0,
  hash = 2166136261;
function record(value) {
  var text = JSON.stringify(value);
  for (var i = 0; i < text.length; ++i) hash = Math.imul(hash ^ text.charCodeAt(i), 16777619) >>> 0;
  ++checks;
}
function snapshot(re, result) {
  if (result === null) return [null, String(re.lastIndex)];
  var keys = Object.getOwnPropertyNames(result),
    descriptors = [];
  for (var key of keys) {
    var d = Object.getOwnPropertyDescriptor(result, key);
    descriptors.push([
      key,
      d.writable,
      d.enumerable,
      d.configurable,
      Object.prototype.hasOwnProperty.call(d, "value"),
    ]);
  }
  var slots = [];
  for (var i = 0; i < result.length; ++i)
    slots.push([
      i in result,
      Object.prototype.hasOwnProperty.call(result, i),
      typeof result[i],
      result[i],
    ]);
  return [
    String(re.lastIndex),
    result.length,
    result.index,
    result.input,
    Object.getPrototypeOf(result) === Array.prototype,
    slots,
    descriptors,
    result.groups === undefined
      ? null
      : [Object.getPrototypeOf(result.groups) === null, result.groups],
    result.indices === undefined
      ? null
      : [
          result.indices,
          result.indices.groups === undefined
            ? null
            : [Object.getPrototypeOf(result.indices.groups) === null, result.indices.groups],
        ],
  ];
}
var patterns = [
  "",
  "a",
  "(a)?(b)",
  "(a)(b)(c)",
  "(?<x>a)?(?<y>b)",
  "((a|b)+)(c?)",
  "(?<=x)(a+)",
  "(a)\\1",
  "(?<=(a))b",
  "(?<a>a)|(?<b>b)",
  "(a*)*b",
  "[\\s\\S]+",
];
var flags = ["", "g", "y", "d", "dg", "dy", "i", "du", "v"];
var strings = [
  "",
  "a",
  "ab",
  "xab",
  "aaaaab",
  "\ud83d\ude00a",
  "\ud800a",
  "\udc00b",
  "a\nb",
  "ababab",
];
for (var pattern of patterns)
  for (var flag of flags)
    for (var input of strings) {
      var re;
      try {
        re = new RegExp(pattern, flag);
      } catch (e) {
        record(["compile", e.name]);
        continue;
      }
      for (var offset of [0, 1, 3, 100, 1.5, -1, Infinity, NaN]) {
        re.lastIndex = offset;
        record(snapshot(re, re.exec(input)));
      }
    }
for (var count of [0, 1, 14, 15, 16, 17, 31, 32, 64, 128]) {
  var source = "(a)".repeat(count) + "(b)?";
  for (var flag of ["", "d", "g", "dg", "du"]) {
    var re = new RegExp(source, flag);
    var result = re.exec("a".repeat(count));
    record(snapshot(re, result));
    if (result) {
      delete result[0];
      result.push("tail");
      result.length = Math.min(3, result.length);
      record([Object.keys(result), result.length, result.slice()]);
    }
  }
}
for (var flag of ["g", "y", "dg", "dy"]) {
  var re = new RegExp("(?<x>a)?(b)", flag);
  Object.defineProperty(re, "lastIndex", { writable: false });
  try {
    record(["readonly", snapshot(re, re.exec("ab"))]);
  } catch (e) {
    record(["readonly", e.name, re.lastIndex]);
  }
}
var setterCalls = 0,
  inheritedResult,
  inheritedError;
Object.defineProperty(Array.prototype, "0", {
  configurable: true,
  set: function () {
    ++setterCalls;
  },
});
try {
  inheritedResult = /(?<a>a)?(b)/d.exec("b");
} catch (e) {
  inheritedError = e.name;
} finally {
  delete Array.prototype[0];
}
record(["prototype-index", setterCalls, inheritedError, snapshot(/x/, inheritedResult)]);
var trace = [];
var reentrantInput = {
  toString: function () {
    trace.push("string");
    record(["inner", snapshot(/(?<x>a)/d, /(?<x>a)/d.exec("a"))]);
    if (typeof std === "object" && typeof std.gc === "function") std.gc();
    return "ab";
  },
};
var outer = /(?<x>a)(b)/dg;
outer.lastIndex = {
  valueOf: function () {
    trace.push("index");
    /a/.exec("a");
    return 0;
  },
};
record(["reentry", snapshot(outer, outer.exec(reentrantInput)), trace]);
for (var receiver of [{}, "a", null, new Proxy(/a/, {})]) {
  var observed = 0;
  try {
    RegExp.prototype.exec.call(receiver, {
      toString: function () {
        ++observed;
        return "a";
      },
    });
  } catch (e) {
    record(["receiver", e.name, observed]);
  }
}
for (var value of [undefined, null, 42, Symbol("x")]) {
  var re = /a/d;
  try {
    record(["input", snapshot(re, re.exec(value))]);
  } catch (e) {
    record(["input", e.name]);
  }
}
for (var method of [
  null,
  undefined,
  {},
  function () {
    return null;
  },
  function () {
    return {};
  },
]) {
  var re = /a/;
  re.exec = method;
  try {
    record(["override", re.test("a")]);
  } catch (e) {
    record(["override", e.name]);
  }
}
// Exercise inclusive endpoints, gaps in one word and full interior words on both
// inline small-range loops and lazy 256-bit bitmap paths (REOP_range n>=5,
// REOP_range32 /u negated classes, and unanchored start-filter scans >= 64 bytes).
var reRange5Star = /^[\x00\x03-\x3f\x41-\x7f\x81-\xbf\xc1-\xff]*$/;
var reRange5Plus = /^[\x00\x03-\x3f\x41-\x7f\x81-\xbf\xc1-\xff]+$/;
var reRange32Star = /^[\x00\x03-\x3f\x41-\xff\u{10000}]*$/u;
var reNeg32Plus = /^[^\x01\x02\x40\u{10000}]+$/u;
var reFilter = /[\x00\x03-\x3f\x41-\xff]/;
var longMatchPrefix = "\x03".repeat(64);
var filterMissPrefix = "\x01".repeat(20);
var filterMissTail = "\x02".repeat(64);
for (var byte = 0; byte < 256; ++byte) {
  var ch = String.fromCharCode(byte);
  var member = byte === 0 || (byte >= 3 && byte <= 63) || (byte >= 65 && byte <= 255);
  var member5 = member && byte !== 128 && byte !== 192;
  var shortInput = "\x03" + ch;
  var longInput = longMatchPrefix + ch;
  var filterInput = filterMissPrefix + ch + filterMissTail;
  if (
    /^[\x00\x03-\x3f\x41-\xff]*$/.test(shortInput) !== member ||
    /^[\x00\x03-\x3f\x41-\xff]+$/.test(shortInput) !== member ||
    /^[^\x01\x02\x40]*$/.test(shortInput) !== member ||
    reRange5Star.test(longInput) !== member5 ||
    reRange5Plus.test(longInput) !== member5 ||
    reRange32Star.test(longInput) !== member ||
    reNeg32Plus.test(longInput) !== member ||
    reFilter.test(filterInput) !== member
  )
    throw Error("RegExp byte class mismatch at " + byte);
}
// A delimiter stops the greedy scan. At end of input it must give the last "a" back.
for (const [re, delimiters] of [
  [/^([^/:]*)(a|[/:])/d, "/:"],
  [/^([^#?]*)(a|[#?])/d, "#?"],
  [/^([^/;]*)(a|[/;])/d, "/;"],
  [/^([^AB]*)(a|[AB])/d, "AB"],
  [/^([^BCD]*)(a|[BCD])/d, "BCD"],
  [/^([^\x00\x01]*)(a|[\x00\x01])/d, "\x00\x01"],
  [/^([^\x00\x7f]*)(a|[\x00\x7f])/d, "\x00\x7f"],
]) {
  for (let byte = 0; byte < 256; ++byte) {
    const ch = String.fromCharCode(byte);
    const input = "x" + ch + "a";
    const end = delimiters.includes(ch) ? 1 : 2;
    const match = re.exec(input);
    if (
      !match ||
      match[1] !== input.slice(0, end) ||
      match[2] !== input[end] ||
      match.indices[1][1] !== end ||
      match.indices[2][0] !== end
    )
      throw Error("RegExp delimiter capture mismatch for " + re + " at " + byte);
  }
}
print("REGEXP_EXEC_RESULT " + JSON.stringify({ checks: checks, hash: hash }));

if (checks !== 8760 || hash !== 3904843604) throw Error("RegExp exec structural result changed");
