/* Workloads Part 2 (25 packages): Data Formats (10), Date & Time (6), Crypto & IDs (9). */
import { fnv1aHex } from "../shim.mjs";

const SAMPLE_YAML = `apiVersion: apps/v1\nkind: Deployment\nmetadata:\n  name: quickjs-turbo\n  labels:\n    app: turbo\n    tier: runtime\nspec:\n  replicas: 4\n  items:\n${Array.from(
  { length: 24 },
  (_, i) =>
    `    - id: ${i}\n      name: worker-${i}\n      enabled: ${i % 2 === 0}\n      ratio: ${(i + 1) * 0.25}\n      tags: [alpha, beta-${i}]`,
).join("\n")}\n`;

const SAMPLE_JSON5 = `{\n  // config file\n  app: 'quickjs-turbo',\n  version: 0x11,\n  /* items list */\n  items: [${Array.from({ length: 40 }, (_, i) => `{ id: ${i}, name: 'k_${i}', ok: ${i % 2 === 0}, }`).join(",")}],\n}\n`;

const SAMPLE_INI = Array.from(
  { length: 30 },
  (_, i) =>
    `[section_${i}]\nhost = 10.0.0.${i}\nport = ${8000 + i}\nenabled = ${i % 2 === 0}\nlabel = worker_${i}\n`,
).join("\n");

const SAMPLE_XML = `<catalog>${Array.from(
  { length: 40 },
  (_, i) =>
    `<book id="bk${i}"><author>Author ${i}</author><title>Book &amp; #${i}</title><price>${(10 + i * 0.5).toFixed(2)}</price></book>`,
).join("")}</catalog>`;

const SAMPLE_TOML = `title = "quickjs-turbo"\n\n${Array.from(
  { length: 24 },
  (_, i) =>
    `[[workers]]\nid = ${i}\nname = "w-${i}"\nactive = ${i % 2 === 0}\ncreated = 2026-12-07T08:00:${String(i % 60).padStart(2, "0")}Z\nports = [${8000 + i}, ${9000 + i}]\n`,
).join("\n")}`;

const SAMPLE_CSV = `id,name,region,amount,active\n${Array.from(
  { length: 200 },
  (_, i) => `${i},"Item, #${i}",region-${i % 5},${(i * 1.37).toFixed(2)},${i % 2 === 0}`,
).join("\n")}`;

export const PART2 = {
  "js-yaml": {
    importCode: `import * as yaml from "js-yaml";`,
    body: (iters) => {
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const obj = yaml.load(SAMPLE_YAML);
        const dumped = yaml.dump(obj);
        total += dumped.length + obj.spec.items.length;
        if (i === 0) h = fnv1aHex(dumped);
      }
      return `t=${total}:h=${h}`;
    },
    iters: 20,
  },
  yaml: {
    importCode: `import * as YAML from "yaml";`,
    body: (iters) => {
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const obj = YAML.parse(SAMPLE_YAML);
        const out = YAML.stringify(obj);
        total += out.length + obj.spec.items.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return `t=${total}:h=${h}`;
    },
    iters: 12,
  },
  json5: {
    importCode: `import JSON5 from "json5";`,
    body: (iters) => {
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const obj = JSON5.parse(SAMPLE_JSON5);
        const out = JSON5.stringify(obj);
        total += out.length + obj.items.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return `t=${total}:h=${h}`;
    },
    iters: 25,
  },
  qs: {
    importCode: `import qs from "qs";`,
    body: (iters) => {
      const q =
        "filter[status]=active&filter[roles][0]=admin&filter[roles][1]=dev&page[size]=50&page[num]=2&sort=-created_at&tags[a]=hello%20world&tags[b]=x%2Fy";
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const parsed = qs.parse(q);
        const out = qs.stringify(parsed);
        total += out.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return `t=${total}:h=${h}`;
    },
    iters: 150,
  },
  ini: {
    importCode: `import * as ini from "ini";`,
    body: (iters) => {
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const parsed = ini.parse(SAMPLE_INI);
        const out = ini.stringify(parsed);
        total += out.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return `t=${total}:h=${h}`;
    },
    iters: 60,
  },
  "fast-xml-parser": {
    importCode: `import { XMLBuilder, XMLParser } from "fast-xml-parser";`,
    body: (iters) => {
      const parser = new XMLParser({ ignoreAttributes: false });
      const builder = new XMLBuilder({ ignoreAttributes: false });
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const obj = parser.parse(SAMPLE_XML);
        const out = builder.build(obj);
        total += out.length + obj.catalog.book.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return `t=${total}:h=${h}`;
    },
    iters: 20,
  },
  "jsonc-parser": {
    importCode: `import { parse, parseTree } from "jsonc-parser";`,
    body: (iters) => {
      const doc = `{\n  // header\n  "name": "turbo",\n  "items": [${Array.from({ length: 40 }, (_, i) => `{"id": ${i}, "v": ${i * 3}}`).join(",")}],\n}\n`;
      let total = 0;
      for (let i = 0; i < iters; i++) {
        const obj = parse(doc);
        const tree = parseTree(doc);
        total += obj.items.length + tree.children.length;
      }
      return `t=${total}`;
    },
    iters: 40,
  },
  "smol-toml": {
    importCode: `import { parse, stringify } from "smol-toml";`,
    body: (iters) => {
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const obj = parse(SAMPLE_TOML);
        const out = stringify(obj);
        total += out.length + obj.workers.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return `t=${total}:h=${h}`;
    },
    iters: 30,
  },
  papaparse: {
    importCode: `import Papa from "papaparse";`,
    body: (iters) => {
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const res = Papa.parse(SAMPLE_CSV, { header: true, dynamicTyping: true });
        const out = Papa.unparse(res.data);
        total += out.length + res.data.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return `t=${total}:h=${h}`;
    },
    iters: 20,
  },
  superjson: {
    importCode: `import superjson from "superjson";`,
    body: (iters) => {
      const payload = {
        ts: new Date("2026-12-07T00:00:00.000Z"),
        big: 90071992547409931234n,
        re: /quickjs-turbo/gi,
        set: new Set([1, 2, 3, 4, 5]),
        map: new Map([
          ["a", 1],
          ["b", 2],
        ]),
        items: Array.from({ length: 30 }, (_, i) => ({ i, d: new Date(1700000000000 + i * 1000) })),
      };
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const s = superjson.stringify(payload);
        const back = superjson.parse(s);
        if (back.big !== payload.big || back.map.get("b") !== 2)
          throw new Error("superjson mismatch");
        total += s.length;
        if (i === 0) h = fnv1aHex(s);
      }
      return `t=${total}:h=${h}`;
    },
    iters: 30,
  },
  ms: {
    importCode: `import ms from "ms";`,
    body: (iters) => {
      const samples = ["2 days", "1d", "10h", "2.5 hrs", "2h", "1m", "5s", "1y", "100", "-3 days"];
      let sum = 0;
      for (let i = 0; i < iters; i++) {
        for (const s of samples) {
          const v = ms(s);
          sum += Math.abs(v) + ms(v, { long: true }).length;
        }
      }
      return `sum=${sum}`;
    },
    iters: 1500,
  },
  "date-fns": {
    importCode: `import { addDays, addHours, differenceInMinutes, format, isAfter, subWeeks } from "date-fns";`,
    body: (iters) => {
      const base = new Date(Date.UTC(2026, 11, 7, 12, 0, 0));
      let acc = 0;
      let sample = "";
      for (let i = 0; i < iters; i++) {
        const d1 = addHours(addDays(base, i % 90), i % 24);
        const d2 = subWeeks(d1, 2);
        const mins = differenceInMinutes(d1, d2);
        if (!isAfter(d1, d2)) throw new Error("date-fns order");
        const f = format(d1, "yyyy-MM-dd");
        acc += mins + f.length;
        if (i === 0) sample = f;
      }
      return `acc=${acc}:s=${sample}`;
    },
    iters: 400,
  },
  dayjs: {
    importCode: `import dayjs from "dayjs";`,
    body: (iters) => {
      const base = dayjs("2026-12-07T12:00:00Z");
      let acc = 0;
      let sample = "";
      for (let i = 0; i < iters; i++) {
        const d = base.add(i % 60, "day").subtract(3, "hour");
        const s = d.format("YYYY-MM-DD HH:mm");
        acc += d.diff(base, "minute") + s.length;
        if (i === 0) sample = s;
      }
      return `acc=${acc}:s=${sample}`;
    },
    iters: 400,
  },
  croner: {
    importCode: `import { Cron } from "croner";`,
    body: (iters) => {
      const start = new Date(2026, 11, 7, 0, 0, 0);
      const job = new Cron("*/15 8-18 * * 1-5", { paused: true });
      let acc = 0;
      let first = "";
      for (let i = 0; i < iters; i++) {
        const runs = job.nextRuns(12, start);
        acc += runs.length + runs[11].getMinutes();
        if (i === 0)
          first = `${runs[0].getFullYear()}-${runs[0].getMonth() + 1}-${runs[0].getDate()}-${runs[0].getHours()}:${runs[0].getMinutes()}`;
      }
      job.stop();
      return `acc=${acc}:f=${first}`;
    },
    iters: 80,
  },
  rrule: {
    importCode: `import { RRule } from "rrule";`,
    body: (iters) => {
      const rule = new RRule({
        freq: RRule.WEEKLY,
        interval: 2,
        byweekday: [RRule.MO, RRule.WE, RRule.FR],
        dtstart: new Date(Date.UTC(2026, 0, 1, 9, 0, 0)),
        count: 25,
      });
      let acc = 0;
      let first = "";
      for (let i = 0; i < iters; i++) {
        const all = rule.all();
        acc += all.length + all[all.length - 1].getUTCDate();
        if (i === 0) first = all[0].toISOString();
      }
      return `acc=${acc}:f=${first}`;
    },
    iters: 80,
  },
  "chrono-node": {
    importCode: `import * as chrono from "chrono-node";`,
    body: (iters) => {
      const ref = new Date("2026-12-07T12:00:00Z");
      const texts = [
        "Meet on December 25, 2026 at 10:30 AM",
        "Deploy 3 days from now at 14:00 UTC",
        "Deadline was 2026-11-15 08:00",
        "Next Monday at noon",
      ];
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        for (const t of texts) {
          const r = chrono.parse(t, ref);
          acc += r.length;
        }
      }
      if (acc === 0) throw new Error("chrono parsed 0");
      return `acc=${acc}`;
    },
    iters: 60,
  },
  uuid: {
    importCode: `import { parse, stringify, v5 } from "uuid";`,
    body: (iters) => {
      let acc = 0;
      let sample = "";
      for (let i = 0; i < iters; i++) {
        const id = v5(`item-${i}`, v5.DNS);
        const bytes = parse(id);
        const back = stringify(bytes);
        if (back !== id) throw new Error("uuid roundtrip");
        acc += bytes[0] + bytes[15];
        if (i === 0) sample = id;
      }
      return `acc=${acc}:s=${sample}`;
    },
    iters: 400,
  },
  nanoid: {
    importCode: `import { customRandom } from "nanoid";`,
    body: (iters) => {
      let s = 0x2468ace1;
      const gen = customRandom("0123456789abcdefghijklmnopqrstuvwxyz", 21, (size) => {
        const arr = new Uint8Array(size);
        for (let i = 0; i < size; i++) {
          s = (Math.imul(s ^ (s >>> 13), 0x5bd1e995) + 0x9e3779b9) | 0;
          arr[i] = (s >>> 24) & 0xff;
        }
        return arr;
      });
      let total = 0;
      let first = "";
      for (let i = 0; i < iters; i++) {
        const id = gen();
        total += id.length;
        if (i === 0) first = id;
      }
      return `t=${total}:f=${first}`;
    },
    iters: 800,
  },
  noble__hashes: {
    importCode: `import { sha256 } from "@noble/hashes/sha2.js";\nimport { blake3 } from "@noble/hashes/blake3.js";\nimport { bytesToHex } from "@noble/hashes/utils.js";`,
    body: (iters) => {
      const buf = new Uint8Array(4096);
      for (let i = 0; i < buf.length; i++) buf[i] = (i * 31) & 0xff;
      let h1 = "";
      let h2 = "";
      for (let i = 0; i < iters; i++) {
        buf[0] = i & 0xff;
        const d1 = sha256(buf);
        const d2 = blake3(buf);
        if (i === iters - 1) {
          h1 = bytesToHex(d1).slice(0, 16);
          h2 = bytesToHex(d2).slice(0, 16);
        }
      }
      return `s256=${h1}:b3=${h2}`;
    },
    iters: 40,
  },
  "crc-32": {
    importCode: `import CRC32 from "crc-32";`,
    body: (iters) => {
      const buf = new Uint8Array(8192);
      for (let i = 0; i < buf.length; i++) buf[i] = (i * 17 + 3) & 0xff;
      let crc = 0;
      for (let i = 0; i < iters; i++) {
        crc = CRC32.buf(buf, crc);
      }
      return `crc=${(crc >>> 0).toString(16)}`;
    },
    iters: 150,
  },
  noble__ciphers: {
    importCode: `import { gcm } from "@noble/ciphers/aes.js";\nimport { chacha20poly1305 } from "@noble/ciphers/chacha.js";`,
    body: (iters) => {
      const key = new Uint8Array(32).fill(7);
      const nonce = new Uint8Array(12).fill(3);
      const plain = new Uint8Array(2048);
      for (let i = 0; i < plain.length; i++) plain[i] = i & 0xff;
      let sum = 0;
      for (let i = 0; i < iters; i++) {
        const a = gcm(key, nonce);
        const ct = a.encrypt(plain);
        const pt = a.decrypt(ct);
        if (pt[100] !== plain[100]) throw new Error("aes-gcm mismatch");
        const c = chacha20poly1305(key, nonce);
        const ct2 = c.encrypt(plain);
        const pt2 = c.decrypt(ct2);
        if (pt2[100] !== plain[100]) throw new Error("chacha mismatch");
        sum += ct[0] + ct2[0];
      }
      return `sum=${sum}`;
    },
    iters: 20,
  },
  tweetnacl: {
    importCode: `import nacl from "tweetnacl";`,
    body: (iters) => {
      const seed = new Uint8Array(32).fill(42);
      const kp = nacl.sign.keyPair.fromSeed(seed);
      const msg = new Uint8Array(256).fill(9);
      let ok = 0;
      for (let i = 0; i < iters; i++) {
        msg[0] = i & 0xff;
        const sig = nacl.sign.detached(msg, kp.secretKey);
        if (nacl.sign.detached.verify(msg, sig, kp.publicKey)) ok++;
      }
      if (ok !== iters) throw new Error("tweetnacl verify failed");
      return `ok=${ok}`;
    },
    iters: 6,
  },
  noble__curves: {
    importCode: `import { ed25519 } from "@noble/curves/ed25519.js";`,
    body: (iters) => {
      const priv = new Uint8Array(32).fill(11);
      const pub = ed25519.getPublicKey(priv);
      const msg = new Uint8Array(64).fill(5);
      let ok = 0;
      for (let i = 0; i < iters; i++) {
        msg[0] = i & 0xff;
        const sig = ed25519.sign(msg, priv);
        if (ed25519.verify(sig, msg, pub)) ok++;
      }
      if (ok !== iters) throw new Error("noble curves verify failed");
      return `ok=${ok}`;
    },
    iters: 6,
  },
  "js-base64": {
    importCode: `import { Base64 } from "js-base64";`,
    body: (iters) => {
      const src = "QuickJS-Turbo ⚡ 高性能纯解释器 — UTF-8 roundtrip! ".repeat(40);
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const enc = Base64.encode(src);
        const dec = Base64.decode(enc);
        if (dec !== src) throw new Error("base64 roundtrip");
        total += enc.length;
        if (i === 0) h = fnv1aHex(enc);
      }
      return `t=${total}:h=${h}`;
    },
    iters: 80,
  },
  ulid: {
    importCode: `import { decodeTime, monotonicFactory } from "ulid";`,
    body: (iters) => {
      let s = 0x13579bdf;
      const gen = monotonicFactory(() => {
        s = (Math.imul(s ^ (s >>> 15), 0x85ebca6b) + 0x9e3779b9) | 0;
        return (s >>> 0) / 4294967296;
      });
      const ts = 1765094400000;
      let acc = 0;
      let first = "";
      for (let i = 0; i < iters; i++) {
        const id = gen(ts + (i >> 4));
        if (decodeTime(id) !== ts + (i >> 4)) throw new Error("ulid decode");
        acc += id.charCodeAt(25);
        if (i === 0) first = id;
      }
      return `acc=${acc}:f=${first}`;
    },
    iters: 800,
  },
};
