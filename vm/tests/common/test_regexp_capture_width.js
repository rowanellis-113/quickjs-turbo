/* Public v29 RegExp exchange, including the boundary where group zero
 * no longer fits in the compact header's one-byte capture count. */
function check(ok, label) {
  if (!ok) throw Error(label);
}
function encode(re) {
  return new Uint8Array(bjson.write(re, bjson.WRITE_OBJ_BYTECODE));
}
function decode(bytes) {
  return bjson.read(bytes.buffer, bytes.byteOffset, bytes.byteLength, bjson.READ_OBJ_BYTECODE);
}
// Produced by main@a6c99d57 with the default RegExp compiler.
const legacy =
  "1d14e6000a0011205e28616229285b302d395d2b295c312472000003003100000028080000002401006100610011130009130101610001620014011302240100300039000ef4ffffff14022001010b140010";
const bytes = Uint8Array.from(legacy.match(/../g), (n) => parseInt(n, 16));
check(decode(bytes).exec("ab42ab")[2] === "42", "legacy reader");
const compact = encode(/^(ab)([0-9]+)\1$/);
check(compact.length === bytes.length && compact.every((v, i) => v === bytes[i]), "legacy writer");
for (const count of [254, 255, 256, 300]) {
  const prefix = "^" + "()".repeat(count - 1);
  for (const [ref, options, hit, miss] of [
    ["\\" + count, "u", "aa", "ab"],
    ["\\k<last>", "iu", "Aa", "Ab"],
    ["\\k<last>", "u", "\u6771\u6771", "\u6771a"],
  ]) {
    const re = new RegExp(prefix + "(?<last>a|b|\u6771)" + ref + "$", options);
    for (const rx of [re, decode(encode(re))]) {
      const m = rx.exec(hit);
      check(m && m.length === count + 1 && m[count] === m.groups.last, "capture " + count);
      check(!rx.test(miss), "backreference " + count);
    }
  }
  const reset = decode(encode(new RegExp(prefix + "(?:(a)|b)+$")));
  check(reset.exec("ab")[count] === undefined, "quantified capture reset");
  const forward = decode(encode(new RegExp("^\\k<z>" + "()".repeat(count - 1) + "(?<z>a)$", "u")));
  check(forward.exec("a").groups.z === "a", "forward named reference");
}
const max = new RegExp("()".repeat(65535));
check(decode(encode(max)).exec("").length === 65536, "maximum group count");
let rejected = false;
try {
  new RegExp("()".repeat(65536));
} catch (e) {
  rejected = e instanceof SyntaxError;
}
check(rejected, "capture count limit");
