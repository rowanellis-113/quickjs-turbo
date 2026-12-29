import { factor, mul } from "./dep.mjs";

const answer = mul(factor, 7);
if (answer !== 42) {
  throw new Error(`unexpected qjsc -e result: ${answer}`);
}
console.log(`QJSC_E_TWO_MODULE_OK ${answer}`);
