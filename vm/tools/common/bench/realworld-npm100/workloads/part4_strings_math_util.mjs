/* Workloads Part 4 (25 packages): Strings, Glob & Search (9), Math & Geometry (8), Utilities & Algorithms (8). */
import { fnv1aHex, makePrng } from "../shim.mjs";

const PATHS = Array.from(
  { length: 120 },
  (_, i) =>
    `packages/pkg-${i % 8}/src/${i % 2 === 0 ? "components" : "utils"}/file_${i}.${i % 3 === 0 ? "ts" : "js"}`,
);

const DOCS = Array.from({ length: 120 }, (_, i) => ({
  id: i + 1,
  title: `QuickJS Turbo Engine Module ${i} ${i % 4 === 0 ? "WebAssembly" : "Native"}`,
  body: `Fast interpreter dispatch property inline cache hybrid gc benchmark case ${i} region ${i % 7}`,
}));

export const PART4 = {
  semver: {
    importCode: `import semver from "semver";`,
    body: (iters) => {
      const vers = ["0.17.0-turbo.10", "1.2.3", "2.0.0-alpha.1", "1.9.5", "3.4.0", "1.2.4-rc.2"];
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const sorted = semver.sort([...vers]);
        for (const v of sorted) {
          if (semver.satisfies(v, ">=1.0.0 <3.0.0")) acc++;
        }
        acc += semver.compare(sorted[0], sorted[sorted.length - 1]);
      }
      return `acc=${acc}`;
    },
    iters: 400,
  },
  minimatch: {
    importCode: `import { minimatch } from "minimatch";`,
    body: (iters) => {
      let hits = 0;
      for (let i = 0; i < iters; i++) {
        for (const p of PATHS) {
          if (minimatch(p, "packages/**/components/*.{ts,js}")) hits++;
        }
      }
      return `hits=${hits}`;
    },
    iters: 25,
  },
  picomatch: {
    importCode: `import picomatch from "picomatch";`,
    body: (iters) => {
      const isMatch = picomatch("packages/**/components/*.{ts,js}");
      let hits = 0;
      for (let i = 0; i < iters; i++) {
        for (const p of PATHS) {
          if (isMatch(p)) hits++;
        }
      }
      return `hits=${hits}`;
    },
    iters: 300,
  },
  "strip-ansi": {
    importCode: `import stripAnsi from "strip-ansi";`,
    body: (iters) => {
      const colored = Array.from(
        { length: 40 },
        (_, i) =>
          `\u001b[32mPASS\u001b[0m \u001b[1mtest_${i}.js\u001b[22m (\u001b[36m${i}.4 ms\u001b[39m)`,
      ).join("\n");
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const clean = stripAnsi(colored);
        total += clean.length;
        if (i === 0) h = fnv1aHex(clean);
      }
      return `t=${total}:h=${h}`;
    },
    iters: 250,
  },
  diff: {
    importCode: `import * as Diff from "diff";`,
    body: (iters) => {
      const a = Array.from({ length: 60 }, (_, i) => `line ${i}: const val_${i} = ${i * 2};`).join(
        "\n",
      );
      const b = Array.from({ length: 60 }, (_, i) =>
        i % 7 === 0
          ? `line ${i}: const val_${i} = ${i * 3 + 1};`
          : `line ${i}: const val_${i} = ${i * 2};`,
      ).join("\n");
      let parts = 0;
      for (let i = 0; i < iters; i++) {
        const d = Diff.diffLines(a, b);
        const patch = Diff.createPatch("app.js", a, b);
        const applied = Diff.applyPatch(a, patch);
        if (applied !== b) throw new Error("diff applyPatch mismatch");
        parts += d.length;
      }
      return `parts=${parts}`;
    },
    iters: 40,
  },
  "change-case": {
    importCode: `import { camelCase, kebabCase, pascalCase, snakeCase } from "change-case";`,
    body: (iters) => {
      const inputs = [
        "QuickJS-Turbo VM",
        "HTTP_STATUS_CODE",
        "parseHTMLDocument2",
        "user_profile_id",
      ];
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        for (const s of inputs) {
          acc +=
            camelCase(s).length + snakeCase(s).length + kebabCase(s).length + pascalCase(s).length;
        }
      }
      return `acc=${acc}`;
    },
    iters: 400,
  },
  slugify: {
    importCode: `import slugify from "slugify";`,
    body: (iters) => {
      const titles = [
        "QuickJS-Turbo: V8 --jitless Speed & Zero JIT!",
        "Café & Crème Brûlée — 100% Pure JS",
        "Über-fast WebAssembly (wasm32) Runtime",
      ];
      let acc = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        for (const t of titles) {
          const out = slugify(t, { lower: true, strict: true });
          acc += out.length;
          if (i === 0) h += out + "|";
        }
      }
      return `acc=${acc}:h=${fnv1aHex(h)}`;
    },
    iters: 400,
  },
  fuse_js: {
    importCode: `import Fuse from "fuse.js";`,
    body: (iters) => {
      const fuse = new Fuse(DOCS, {
        keys: ["title", "body"],
        threshold: 0.35,
        ignoreLocation: true,
      });
      let hits = 0;
      for (let i = 0; i < iters; i++) {
        hits += fuse.search("WebAssemby").length;
        hits += fuse.search("hybrid gc").length;
      }
      if (hits === 0) throw new Error("fuse 0 hits");
      return `hits=${hits}`;
    },
    iters: 15,
  },
  minisearch: {
    importCode: `import MiniSearch from "minisearch";`,
    body: (iters) => {
      let hits = 0;
      for (let i = 0; i < iters; i++) {
        const ms = new MiniSearch({ fields: ["title", "body"], storeFields: ["title"] });
        ms.addAll(DOCS);
        hits += ms.search("WebAssembly", { prefix: true }).length;
        hits += ms.search("interprter", { fuzzy: 0.2 }).length;
      }
      if (hits === 0) throw new Error("minisearch 0 hits");
      return `hits=${hits}`;
    },
    iters: 15,
  },
  "d3-array": {
    importCode: `import { bin, deviation, group, mean, quantile } from "d3-array";`,
    body: (iters) => {
      const rnd = makePrng(42);
      const data = Array.from({ length: 1000 }, (_, i) => ({ g: i % 10, v: rnd() * 1000 }));
      const nums = data.map((d) => d.v);
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const m = mean(nums);
        const s = deviation(nums);
        const q = quantile(nums, 0.95);
        const b = bin()(nums);
        const g = group(data, (d) => d.g);
        acc += Math.round(m + s + q) + b.length + g.size;
      }
      return `acc=${acc}`;
    },
    iters: 40,
  },
  decimal_js: {
    importCode: `import Decimal from "decimal.js";`,
    body: (iters) => {
      Decimal.set({ precision: 30 });
      let last = "";
      for (let i = 0; i < iters; i++) {
        const a = new Decimal("1234567890.123456789").plus(i);
        const b = a.sqrt().times("3.14159265358979323846").div("2.718281828459045");
        if (i === iters - 1) last = b.toFixed(12);
      }
      return `last=${last}`;
    },
    iters: 200,
  },
  bignumber_js: {
    importCode: `import BigNumber from "bignumber.js";`,
    body: (iters) => {
      let last = "";
      for (let i = 0; i < iters; i++) {
        const a = new BigNumber("98765432109876543210.12345").plus(i);
        const b = a.multipliedBy("1.0825").dividedBy("3.7").sqrt();
        if (i === iters - 1) last = b.toFixed(10);
      }
      return `last=${last}`;
    },
    iters: 300,
  },
  fraction_js: {
    importCode: `import Fraction from "fraction.js";`,
    body: (iters) => {
      let acc = new Fraction(0);
      for (let i = 1; i <= iters; i++) {
        acc = acc.add(new Fraction(1, i + 1)).sub(new Fraction(1, i + 2));
      }
      return `f=${acc.toFraction()}`;
    },
    iters: 1500,
  },
  earcut: {
    importCode: `import earcut, { deviation } from "earcut";`,
    body: (iters) => {
      const coords = [];
      const n = 64;
      for (let i = 0; i < n; i++) {
        const ang = (i / n) * Math.PI * 2;
        const r = i % 2 === 0 ? 100 : 60;
        coords.push(Math.cos(ang) * r, Math.sin(ang) * r);
      }
      let tris = 0;
      for (let i = 0; i < iters; i++) {
        const idx = earcut(coords);
        if (deviation(coords, null, 2, idx) > 1e-6) throw new Error("earcut deviation");
        tris += idx.length;
      }
      return `tris=${tris}`;
    },
    iters: 200,
  },
  "gl-matrix": {
    importCode: `import { mat4, quat, vec3 } from "gl-matrix";`,
    body: (iters) => {
      const m1 = mat4.create();
      const m2 = mat4.create();
      const out = mat4.create();
      const q = quat.create();
      const v = vec3.fromValues(1, 2, 3);
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        quat.fromEuler(q, i % 360, (i * 2) % 360, (i * 3) % 360);
        mat4.fromRotationTranslationScale(m1, q, v, [1.5, 1.5, 1.5]);
        mat4.invert(m2, m1);
        mat4.multiply(out, m1, m2);
        acc += Math.round(out[0] + out[5] + out[10] + out[15]);
      }
      return `acc=${acc}`;
    },
    iters: 4000,
  },
  rbush: {
    importCode: `import RBush from "rbush";`,
    body: (iters) => {
      const rnd = makePrng(99);
      const items = Array.from({ length: 1000 }, (_, i) => {
        const x = rnd() * 1000;
        const y = rnd() * 1000;
        return { minX: x, minY: y, maxX: x + 15, maxY: y + 15, id: i };
      });
      let hits = 0;
      for (let i = 0; i < iters; i++) {
        const tree = new RBush();
        tree.load(items);
        for (let q = 0; q < 20; q++) {
          hits += tree.search({
            minX: q * 40,
            minY: q * 40,
            maxX: q * 40 + 120,
            maxY: q * 40 + 120,
          }).length;
        }
      }
      return `hits=${hits}`;
    },
    iters: 15,
  },
  mathjs: {
    importCode: `import { compile, derivative, multiply } from "mathjs";`,
    body: (iters) => {
      const expr = compile("a * x^2 + b * x + sin(x)");
      const d = derivative("x^3 + 2 * x^2 + 5 * x", "x").toString();
      const mA = [
        [1, 2, 3],
        [4, 5, 6],
        [7, 8, 10],
      ];
      let sum = 0;
      for (let i = 0; i < iters; i++) {
        sum += Math.round(expr.evaluate({ a: 2, b: 3, x: (i % 20) * 0.1 }) * 1000);
        const prod = multiply(mA, mA);
        sum += prod[0][0] + prod[2][2];
      }
      return `sum=${sum}:d=${d}`;
    },
    iters: 150,
  },
  "lru-cache": {
    importCode: `import { LRUCache } from "lru-cache";`,
    body: (iters) => {
      const cache = new LRUCache({ max: 256 });
      let hits = 0;
      for (let i = 0; i < iters; i++) {
        const k = `k_${i & 511}`;
        cache.set(k, i);
        const v = cache.get(`k_${(i - 64) & 511}`);
        if (v !== undefined) hits++;
      }
      return `hits=${hits}:sz=${cache.size}`;
    },
    iters: 25000,
  },
  "fast-deep-equal": {
    importCode: `import equal from "fast-deep-equal/es6/index.js";`,
    body: (iters) => {
      const make = () => ({
        a: [1, 2, { x: "hello", y: new Set([1, 2, 3]), m: new Map([["k", 42]]) }],
        b: { nested: Array.from({ length: 20 }, (_, i) => ({ i, ok: i % 2 === 0 })) },
      });
      const o1 = make();
      const o2 = make();
      let ok = 0;
      for (let i = 0; i < iters; i++) {
        if (equal(o1, o2)) ok++;
      }
      if (ok !== iters) throw new Error("fast-deep-equal mismatch");
      return `ok=${ok}`;
    },
    iters: 1000,
  },
  "es-toolkit": {
    importCode: `import { chunk, groupBy, merge, uniqBy } from "es-toolkit";`,
    body: (iters) => {
      const items = Array.from({ length: 200 }, (_, i) => ({ id: i % 80, cat: i % 7, v: i }));
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const u = uniqBy(items, (x) => x.id);
        const g = groupBy(u, (x) => x.cat);
        const c = chunk(u, 10);
        const m = merge({ a: { x: 1 }, b: 2 }, { a: { y: 3 }, c: 4 });
        acc += u.length + Object.keys(g).length + c.length + m.a.y;
      }
      return `acc=${acc}`;
    },
    iters: 200,
  },
  rfdc: {
    importCode: `import rfdc from "rfdc";`,
    body: (iters) => {
      const clone = rfdc();
      const src = {
        meta: { id: 1, tags: ["a", "b", "c"], d: new Date("2026-12-07T00:00:00Z") },
        rows: Array.from({ length: 60 }, (_, i) => ({
          i,
          name: `r_${i}`,
          vals: [i, i + 1, i + 2],
        })),
      };
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const c = clone(src);
        acc += c.rows.length + c.rows[59].vals[2];
      }
      return `acc=${acc}`;
    },
    iters: 200,
  },
  "lodash-es": {
    importCode: `import { cloneDeep, groupBy, merge, orderBy } from "lodash-es";`,
    body: (iters) => {
      const items = Array.from({ length: 120 }, (_, i) => ({
        id: i,
        cat: i % 5,
        score: (i * 37) % 100,
      }));
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const ord = orderBy(items, ["score", "id"], ["desc", "asc"]);
        const grp = groupBy(ord, "cat");
        const m = merge(cloneDeep({ a: { x: 1 } }), { a: { y: 2 } });
        acc += ord[0].score + Object.keys(grp).length + m.a.y;
      }
      return `acc=${acc}`;
    },
    iters: 60,
  },
  colord: {
    importCode: `import { colord } from "colord";`,
    body: (iters) => {
      const inputs = [
        "#f59e0b",
        "rgb(56, 189, 248)",
        "hsl(142, 71%, 45%)",
        "rgba(239, 68, 68, 0.8)",
      ];
      let acc = 0;
      let sample = "";
      for (let i = 0; i < iters; i++) {
        for (const c of inputs) {
          const out = colord(c).lighten(0.1).saturate(0.15).toHex();
          acc += out.length;
          if (i === 0 && !sample) sample = out;
        }
      }
      return `acc=${acc}:s=${sample}`;
    },
    iters: 600,
  },
  mnemonist: {
    importCode: `import { BloomFilter, FixedStack, Heap, Trie } from "mnemonist";`,
    body: (iters) => {
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const h = new Heap();
        const t = new Trie();
        const bf = new BloomFilter(256, 4);
        const st = new FixedStack(Int32Array, 128);
        for (let k = 0; k < 100; k++) {
          h.push((k * 37) % 97);
          const w = `word_${k}`;
          t.add(w);
          bf.add(w);
          st.push(k);
        }
        acc += h.pop() + t.find("word_1").length + (bf.test("word_42") ? 1 : 0) + st.pop();
      }
      return `acc=${acc}`;
    },
    iters: 60,
  },
  remeda: {
    importCode: `import * as R from "remeda";`,
    body: (iters) => {
      const items = Array.from({ length: 200 }, (_, i) => ({
        id: i,
        cat: i % 6,
        score: (i * 29) % 100,
      }));
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const out = R.pipe(
          items,
          R.filter((x) => x.score >= 30),
          R.sortBy([(x) => x.score, "desc"]),
          R.take(50),
          R.groupBy((x) => String(x.cat)),
        );
        acc += Object.keys(out).length;
      }
      return `acc=${acc}`;
    },
    iters: 200,
  },
};
