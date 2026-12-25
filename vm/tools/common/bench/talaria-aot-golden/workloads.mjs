/* Workload definitions for the 15-workload Talaria AOT Golden Benchmark Suite. */

export const SHARED_PRELUDE = `
function fnv1aHex(str) {
  let h = 0x811c9dc5;
  for (let i = 0; i < str.length; i++) {
    h ^= str.charCodeAt(i);
    h = Math.imul(h, 0x01000193);
  }
  return (h >>> 0).toString(16).padStart(8, "0");
}

function makePrng(seed) {
  let s = seed >>> 0;
  return () => {
    s = (s + 0x6d2b79f5) >>> 0;
    let t = Math.imul(s ^ (s >>> 15), 1 | s);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

const SAMPLE_HTML = \`<!doctype html><html lang="en"><head><meta charset="utf-8"><title>Golden Demo</title></head><body><main id="app">\${Array.from(
  { length: 32 },
  (_, i) =>
    \`<section class="item" data-idx="\${i}"><h3>Item &amp; #\${i}</h3><p>Price: <strong>$\${(i + 1) * 3}.99</strong> &mdash; <a href="/p/\${i}?ref=nav">View</a></p><ul><li>a\${i}</li><li>b\${i}</li></ul></section>\`,
).join("")}</main></body></html>\`;

const SAMPLE_MD = Array.from(
  { length: 14 },
  (_, i) =>
    \`# Section \${i}\\n\\nParagraph with **bold**, *italic*, \\\`inline_\${i}()\\\`, and [link](https://example.com/\${i}).\\n\\n- item \${i}.1\\n- item \${i}.2\\n\\n| Col A | Col B |\\n| --- | ---: |\\n| alpha_\${i} | \${i * 10} |\\n\\n\\\`\\\`\\\`js\\nconst x\${i} = \${i} * 2;\\n\\\`\\\`\\\`\\n\`,
).join("\\n");

const SAMPLE_CSV = \`id,name,region,amount,active\\n\${Array.from(
  { length: 220 },
  (_, i) => \`\${i},"Item, #\${i}",region-\${i % 5},\${(i * 1.37).toFixed(2)},\${i % 2 === 0}\`,
).join("\\n")}\`;

const SAMPLE_CSS = Array.from(
  { length: 28 },
  (_, i) =>
    \`.card-\${i} > .title[data-state="active"]:hover { color: rgb(\${(i * 11) % 255}, \${(i * 29) % 255}, 180); margin: \${i}px \${i + 4}px; display: flex; gap: 0.75rem; }\\n@media (min-width: \${480 + i * 20}px) { .card-\${i} { grid-template-columns: repeat(3, minmax(0, 1fr)); } }\`,
).join("\\n");

const SAMPLE_JS = Array.from(
  { length: 18 },
  (_, i) =>
    \`export class Service_\${i} { #count = \${i}; get current() { return this.#count; } compute(items, factor = \${i + 1}) { let acc = 0; for (let k = 0; k < items.length; k++) { const v = items[k].value; acc = (acc + ((v * factor + this.#count) | 0)) | 0; } return { id: "svc_\${i}", acc, ok: acc >= 0 }; } }\`,
).join("\\n");

const SAMPLE_YAML = \`apiVersion: apps/v1\\nkind: Deployment\\nmetadata:\\n  name: quickjs-turbo\\n  labels:\\n    app: turbo\\n    tier: runtime\\nspec:\\n  replicas: 4\\n  items:\\n\${Array.from(
  { length: 24 },
  (_, i) => \`    - id: \${i}\\n      name: worker-\${i}\\n      enabled: \${i % 2 === 0}\\n      ratio: \${(i + 1) * 0.25}\\n      tags: [alpha, beta-\${i}]\`,
).join("\\n")}\\n\`;

const SAMPLE_USERS = Array.from({ length: 64 }, (_, i) => ({
  id: i + 1,
  name: \`User_\${i}\`,
  email: \`user\${i}@example.com\`,
  age: 18 + (i % 50),
  active: i % 3 !== 0,
  tags: [\`role-\${i % 4}\`, \`team-\${i % 7}\`],
  score: (i * 17) % 100,
}));

const SAMPLE_OBJ = {
  service: "quickjs-turbo",
  version: 10,
  flags: [true, false, true],
  items: Array.from({ length: 48 }, (_, i) => ({
    id: i,
    label: \`entry-\${i}\`,
    score: i * 0.75,
    ok: i % 2 === 0,
    tags: [\`t\${i % 5}\`, \`g\${i % 3}\`],
  })),
};

const SAMPLE_BYTES = (() => {
  const s = JSON.stringify(SAMPLE_OBJ);
  const b = new Uint8Array(s.length);
  for (let i = 0; i < s.length; i++) b[i] = s.charCodeAt(i) & 0xff;
  return b;
})();
`;

export const GOLDEN_WORKLOADS = {
  htmlparser2: {
    importCode: `import { Parser } from "htmlparser2";`,
    runCode: `function runWorkload(iters) {
      let tags = 0;
      let attrs = 0;
      let textLen = 0;
      for (let i = 0; i < iters; i++) {
        const parser = new Parser({
          onopentag(_name, attribs) {
            tags++;
            for (const k in attribs) if (attribs[k]) attrs++;
          },
          ontext(t) {
            textLen += t.length;
          },
        });
        parser.write(SAMPLE_HTML);
        parser.end();
      }
      if (tags === 0 || textLen === 0) throw new Error("htmlparser2 invalid count");
      return \`tags=\${tags}:attrs=\${attrs}:text=\${textLen}\`;
    }`,
  },

  "markdown-it": {
    importCode: `import MarkdownIt from "markdown-it";`,
    runCode: `const __md = new MarkdownIt({ linkify: true });
    function runWorkload(iters) {
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const html = __md.render(SAMPLE_MD);
        total += html.length;
        if (i === 0) h = fnv1aHex(html);
      }
      return \`len=\${total}:h=\${h}\`;
    }`,
  },

  papaparse: {
    importCode: `import Papa from "papaparse";`,
    runCode: `function runWorkload(iters) {
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const res = Papa.parse(SAMPLE_CSV, { header: true, dynamicTyping: true });
        const out = Papa.unparse(res.data);
        total += out.length + res.data.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return \`t=\${total}:h=\${h}\`;
    }`,
  },

  "parse5-dom": {
    importCode: `import * as parse5 from "parse5";`,
    runCode: `function walkParse5(root) {
      const stack = [root];
      let nodes = 0;
      let attrCount = 0;
      let textChars = 0;
      while (stack.length > 0) {
        const n = stack.pop();
        nodes++;
        if (n.attrs) attrCount += n.attrs.length;
        if (typeof n.value === "string") textChars += n.value.length;
        const kids = n.childNodes;
        if (kids) {
          for (let i = kids.length - 1; i >= 0; i--) stack.push(kids[i]);
        }
      }
      return ((nodes * 31 + attrCount * 7 + textChars) | 0);
    }
    function runWorkload(iters) {
      let hash = "";
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const doc = parse5.parse(SAMPLE_HTML);
        acc = (acc + walkParse5(doc)) | 0;
        const html = parse5.serialize(doc);
        acc = (acc + html.length) | 0;
        if (i === 0) hash = fnv1aHex(html);
      }
      return \`acc=\${acc}:h=\${hash}\`;
    }`,
  },

  "css-tree": {
    importCode: `import * as csstree from "css-tree";`,
    runCode: `function runWorkload(iters) {
      let decls = 0;
      let outLen = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const ast = csstree.parse(SAMPLE_CSS);
        csstree.walk(ast, {
          visit: "Declaration",
          enter() {
            decls++;
          },
        });
        const out = csstree.generate(ast);
        outLen += out.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return \`decls=\${decls}:len=\${outLen}:h=\${h}\`;
    }`,
  },

  "acorn-ast": {
    importCode: `import * as acorn from "acorn";`,
    runCode: `function countAstNodes(root) {
      const stack = [root];
      let nodes = 0;
      let ids = 0;
      while (stack.length > 0) {
        const nd = stack.pop();
        if (!nd || typeof nd !== "object") continue;
        if (typeof nd.type === "string") {
          nodes++;
          if (nd.type === "Identifier") ids++;
        }
        for (const k in nd) {
          if (k === "start" || k === "end" || k === "loc") continue;
          const v = nd[k];
          if (Array.isArray(v)) {
            for (let i = v.length - 1; i >= 0; i--) {
              if (v[i] && typeof v[i] === "object") stack.push(v[i]);
            }
          } else if (v && typeof v === "object") {
            stack.push(v);
          }
        }
      }
      return (nodes * 17 + ids) | 0;
    }
    function runWorkload(iters) {
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const ast = acorn.parse(SAMPLE_JS, { ecmaVersion: 2024, sourceType: "module" });
        acc = (acc + ast.body.length + countAstNodes(ast)) | 0;
      }
      return \`acc=\${acc}\`;
    }`,
  },

  "talaria-self": {
    importCode: ``,
    runCode: `function runCompilerPipeline(seed) {
      const numBlocks = 96;
      const succs = Array.from({ length: numBlocks }, () => []);
      const defs = Array.from({ length: numBlocks }, () => new Set());
      const uses = Array.from({ length: numBlocks }, () => new Set());
      for (let b = 0; b < numBlocks; b++) {
        if (b + 1 < numBlocks) succs[b].push(b + 1);
        if (b % 5 === 0 && b + 3 < numBlocks) succs[b].push(b + 3);
        if (b > 8 && b % 11 === 0) succs[b].push(b - 6);
        const v0 = (b * 3 + seed) & 63;
        const v1 = (b * 7 + 5) & 63;
        const v2 = (b * 5 + 11) & 63;
        uses[b].add(v0);
        if (!defs[b].has(v1)) uses[b].add(v1);
        defs[b].add(v2);
        defs[b].add((v0 + 1) & 63);
      }
      const liveIn = Array.from({ length: numBlocks }, () => new Set());
      const liveOut = Array.from({ length: numBlocks }, () => new Set());
      let changed = true;
      let rounds = 0;
      while (changed && rounds < 32) {
        changed = false;
        rounds++;
        for (let b = numBlocks - 1; b >= 0; b--) {
          const outSet = liveOut[b];
          for (const s of succs[b]) {
            for (const v of liveIn[s]) {
              if (!outSet.has(v)) {
                outSet.add(v);
                changed = true;
              }
            }
          }
          const inSet = liveIn[b];
          for (const u of uses[b]) {
            if (!inSet.has(u)) {
              inSet.add(u);
              changed = true;
            }
          }
          for (const v of outSet) {
            if (!defs[b].has(v) && !inSet.has(v)) {
              inSet.add(v);
              changed = true;
            }
          }
        }
      }
      const startMap = new Map();
      const endMap = new Map();
      for (let b = 0; b < numBlocks; b++) {
        for (const v of liveIn[b]) {
          if (!startMap.has(v)) startMap.set(v, b);
          endMap.set(v, b);
        }
        for (const v of defs[b]) {
          if (!startMap.has(v)) startMap.set(v, b);
          if (!endMap.has(v) || endMap.get(v) < b) endMap.set(v, b);
        }
      }
      const intervals = [];
      for (const [v, st] of startMap.entries()) {
        intervals.push({ v, st, en: endMap.get(v) ?? st, reg: -1 });
      }
      intervals.sort((a, b) => a.st - b.st || a.v - b.v);
      const active = [];
      const freeRegs = [0, 1, 2, 3, 4, 5, 6, 7];
      let spills = 0;
      for (const cur of intervals) {
        for (let i = active.length - 1; i >= 0; i--) {
          if (active[i].en < cur.st) {
            freeRegs.push(active[i].reg);
            active.splice(i, 1);
          }
        }
        if (freeRegs.length > 0) {
          cur.reg = freeRegs.pop();
          active.push(cur);
        } else {
          spills++;
        }
      }
      return ((rounds << 16) ^ (intervals.length << 6) ^ spills) | 0;
    }
    function runWorkload(iters) {
      let acc = 0;
      for (let n = 0; n < iters * 16; n++) {
        acc = (acc + runCompilerPipeline(n & 15)) | 0;
      }
      return \`ssa=\${acc}\`;
    }`,
  },

  yaml: {
    importCode: `import * as YAML from "yaml";`,
    runCode: `function runWorkload(iters) {
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const obj = YAML.parse(SAMPLE_YAML);
        const out = YAML.stringify(obj);
        total += out.length + obj.spec.items.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return \`t=\${total}:h=\${h}\`;
    }`,
  },

  "valibot-diff": {
    importCode: `import * as v from "valibot";\nimport * as Diff from "diff";`,
    runCode: `const __userSchema = v.object({
      id: v.pipe(v.number(), v.integer(), v.minValue(1)),
      name: v.pipe(v.string(), v.minLength(2)),
      email: v.string(),
      age: v.pipe(v.number(), v.integer(), v.minValue(0), v.maxValue(130)),
      active: v.boolean(),
      tags: v.array(v.string()),
      score: v.number(),
    });
    const __srcA = Array.from({ length: 48 }, (_, i) => \`line \${i}: const val_\${i} = \${i * 2};\`).join("\\n");
    const __srcB = Array.from({ length: 48 }, (_, i) =>
      i % 7 === 0 ? \`line \${i}: const val_\${i} = \${i * 3 + 1};\` : \`line \${i}: const val_\${i} = \${i * 2};\`,
    ).join("\\n");
    function runWorkload(iters) {
      let ok = 0;
      let parts = 0;
      for (let i = 0; i < iters; i++) {
        for (let j = 0; j < SAMPLE_USERS.length; j++) {
          if (v.safeParse(__userSchema, SAMPLE_USERS[j]).success) ok++;
        }
        const d = Diff.diffLines(__srcA, __srcB);
        const patch = Diff.createPatch("app.js", __srcA, __srcB);
        const applied = Diff.applyPatch(__srcA, patch);
        if (applied !== __srcB) throw new Error("diff mismatch");
        parts += d.length;
      }
      return \`ok=\${ok}:parts=\${parts}\`;
    }`,
  },

  "dom-hierarchy-etl": {
    importCode: ``,
    runCode: `const SYM_NEXT = Symbol("next");
    const SYM_END = Symbol("end");
    const ELEMENT_NODE = 1;
    const ATTR_NODE = 2;
    const TEXT_NODE = 3;
    const DOC_NODE = 9;

    class NodeList extends Array {}

    class EventTarget {
      constructor() {
        this._listeners = null;
      }
    }

    class DomNode extends EventTarget {
      constructor(nodeType, localName) {
        super();
        this.nodeType = nodeType;
        this.localName = localName;
        this.parentNode = null;
        this[SYM_NEXT] = null;
        this[SYM_END] = this;
      }
      get firstChild() {
        return null;
      }
      get childNodes() {
        return new NodeList();
      }
      get nextSibling() {
        const nx = this[SYM_END][SYM_NEXT];
        return nx && nx.nodeType !== 0 ? nx : null;
      }
      get textContent() {
        return "";
      }
    }

    class CharacterData extends DomNode {
      constructor(data) {
        super(TEXT_NODE, "#text");
        this.data = data;
      }
      get textContent() {
        return this.data;
      }
    }

    class AttrNode extends DomNode {
      constructor(name, value) {
        super(ATTR_NODE, name);
        this.value = value;
      }
    }

    class EndMarker extends DomNode {
      constructor(owner) {
        super(0, "#end");
        this.owner = owner;
      }
    }

    class ParentNode extends DomNode {
      constructor(nodeType, localName) {
        super(nodeType, localName);
        const end = new EndMarker(this);
        this[SYM_NEXT] = end;
        this[SYM_END] = end;
      }
      appendChild(child) {
        const end = this[SYM_END];
        let prev = this;
        while (prev[SYM_NEXT] !== end) prev = prev[SYM_NEXT];
        prev[SYM_NEXT] = child;
        child[SYM_END][SYM_NEXT] = end;
        child.parentNode = this;
        return child;
      }
      get firstChild() {
        let next = this[SYM_NEXT];
        const end = this[SYM_END];
        while (next.nodeType === ATTR_NODE) next = next[SYM_NEXT];
        return next === end ? null : next;
      }
      get childNodes() {
        const list = new NodeList();
        let cur = this.firstChild;
        while (cur) {
          list.push(cur);
          cur = cur.nextSibling;
        }
        return list;
      }
      get firstElementChild() {
        let cur = this.firstChild;
        while (cur && cur.nodeType !== ELEMENT_NODE) cur = cur.nextSibling;
        return cur;
      }
      get textContent() {
        const out = [];
        let cur = this.firstChild;
        while (cur) {
          if (cur.nodeType === TEXT_NODE || cur.nodeType === ELEMENT_NODE) {
            out.push(cur.textContent);
          }
          cur = cur.nextSibling;
        }
        return out.join("");
      }
    }

    class DomElement extends ParentNode {
      constructor(tag, weight) {
        super(ELEMENT_NODE, tag);
        this.weight = weight;
      }
      setAttribute(k, v) {
        const a = new AttrNode(k, v);
        a[SYM_NEXT] = this[SYM_NEXT];
        this[SYM_NEXT] = a;
      }
    }

    class HtmlElement extends DomElement {}
    class DivEl extends HtmlElement { constructor(w) { super("div", w); } }
    class SectionEl extends HtmlElement { constructor(w) { super("section", w); } }
    class HeadingEl extends HtmlElement { constructor(w) { super("h2", w); } }
    class ParaEl extends HtmlElement { constructor(w) { super("p", w); } }
    class SpanEl extends HtmlElement { constructor(w) { super("span", w); } }
    class BoldEl extends HtmlElement { constructor(w) { super("b", w); } }
    class ItalicEl extends HtmlElement { constructor(w) { super("i", w); } }
    class ListEl extends HtmlElement { constructor(w) { super("ul", w); } }
    class ItemEl extends HtmlElement { constructor(w) { super("li", w); } }
    class TableEl extends HtmlElement { constructor(w) { super("table", w); } }
    class RowEl extends HtmlElement { constructor(w) { super("tr", w); } }
    class CellEl extends HtmlElement { constructor(w) { super("td", w); } }
    class DomDocument extends ParentNode { constructor() { super(DOC_NODE, "#document"); } }

    function buildSyntheticDom(seed) {
      const doc = new DomDocument();
      const root = doc.appendChild(new DivEl(seed));
      root.setAttribute("id", "root");
      for (let s = 0; s < 10; s++) {
        const sec = root.appendChild(new SectionEl((s * 7 + seed) & 255));
        sec.setAttribute("data-sec", String(s));
        const h = sec.appendChild(new HeadingEl(s));
        h.appendChild(new CharacterData("Head_" + s + " "));
        const p = sec.appendChild(new ParaEl(s + 1));
        p.appendChild(new BoldEl(1)).appendChild(new CharacterData("B" + s));
        p.appendChild(new ItalicEl(2)).appendChild(new CharacterData("I" + s));
        p.appendChild(new SpanEl(3)).appendChild(new CharacterData("S" + s));
        const ul = sec.appendChild(new ListEl(s + 2));
        for (let k = 0; k < 3; k++) {
          ul.appendChild(new ItemEl(k)).appendChild(new CharacterData("item-" + k + ";"));
        }
        const tbl = sec.appendChild(new TableEl(s + 3));
        const tr = tbl.appendChild(new RowEl(s));
        tr.appendChild(new CellEl(1)).appendChild(new CharacterData("c1"));
        tr.appendChild(new CellEl(2)).appendChild(new CharacterData("c2"));
      }
      return doc;
    }

    function walkAndRankDom(doc) {
      const stack = [doc];
      const weights = [];
      let nodes = 0;
      let firstHits = 0;
      while (stack.length > 0) {
        const n = stack.pop();
        nodes++;
        if (n.firstChild) firstHits++;
        if (n.nodeType === ELEMENT_NODE) weights.push(n.weight);
        const kids = n.childNodes;
        for (let j = kids.length - 1; j >= 0; j--) stack.push(kids[j]);
      }
      weights.sort((a, b) => a - b);
      const top = doc.firstElementChild;
      const textLen = top ? top.textContent.length : 0;
      return ((nodes * 13 + firstHits * 5 + textLen + weights[weights.length >> 1]) | 0);
    }

    function runWorkload(iters) {
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const doc = buildSyntheticDom(i & 15);
        acc = (acc + walkAndRankDom(doc)) | 0;
      }
      return \`acc=\${acc}\`;
    }`,
  },

  "mustache-ssr": {
    importCode: `import Mustache from "mustache";`,
    runCode: `const __tpl = \`<div class="users">{{#users}}<article data-id="{{id}}"><h4>{{name}}</h4><span>{{email}} ({{score}})</span><ul>{{#tags}}<li>{{.}}</li>{{/tags}}</ul></article>{{/users}}</div>\`;
    Mustache.parse(__tpl);
    function runWorkload(iters) {
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const out = Mustache.render(__tpl, { users: SAMPLE_USERS });
        total += out.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return \`len=\${total}:h=\${h}\`;
    }`,
  },

  "cbor-x": {
    importCode: `import { decode, encode } from "cbor-x";`,
    runCode: `function runWorkload(iters) {
      let total = 0;
      for (let i = 0; i < iters; i++) {
        const bin = encode(SAMPLE_OBJ);
        const back = decode(bin);
        if (back.items.length !== 48 || back.version !== 10) throw new Error("cbor-x mismatch");
        total += bin.length;
      }
      return \`t=\${total}\`;
    }`,
  },

  fflate: {
    importCode: `import { deflateSync, inflateSync } from "fflate";`,
    runCode: `function runWorkload(iters) {
      let compLen = 0;
      for (let i = 0; i < iters; i++) {
        const z = deflateSync(SAMPLE_BYTES);
        const back = inflateSync(z);
        if (back.length !== SAMPLE_BYTES.length || back[32] !== SAMPLE_BYTES[32]) {
          throw new Error("fflate mismatch");
        }
        compLen += z.length;
      }
      return \`comp=\${compLen}\`;
    }`,
  },

  "noble-hashes": {
    importCode: `import { sha256 } from "@noble/hashes/sha2.js";\nimport { blake3 } from "@noble/hashes/blake3.js";\nimport { bytesToHex } from "@noble/hashes/utils.js";`,
    runCode: `function runWorkload(iters) {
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
      return \`s256=\${h1}:b3=\${h2}\`;
    }`,
  },

  "earcut-rbush": {
    importCode: `import earcut, { deviation } from "earcut";\nimport RBush from "rbush";`,
    runCode: `const __coords = (() => {
      const c = [];
      const n = 64;
      for (let i = 0; i < n; i++) {
        const ang = (i / n) * Math.PI * 2;
        const r = i % 2 === 0 ? 100 : 60;
        c.push(Math.cos(ang) * r, Math.sin(ang) * r);
      }
      return c;
    })();
    const __boxes = (() => {
      const rnd = makePrng(99);
      return Array.from({ length: 600 }, (_, i) => {
        const x = rnd() * 1000;
        const y = rnd() * 1000;
        return { minX: x, minY: y, maxX: x + 15, maxY: y + 15, id: i };
      });
    })();
    function runWorkload(iters) {
      let tris = 0;
      let hits = 0;
      for (let i = 0; i < iters; i++) {
        const idx = earcut(__coords);
        if (deviation(__coords, null, 2, idx) > 1e-6) throw new Error("earcut deviation");
        tris += idx.length;
        const tree = new RBush();
        tree.load(__boxes);
        for (let q = 0; q < 16; q++) {
          hits += tree.search({
            minX: q * 50,
            minY: q * 50,
            maxX: q * 50 + 140,
            maxY: q * 50 + 140,
          }).length;
        }
      }
      return \`tris=\${tris}:hits=\${hits}\`;
    }`,
  },
};
