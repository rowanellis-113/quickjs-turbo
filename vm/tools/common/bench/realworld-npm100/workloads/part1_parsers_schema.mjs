/* Workloads Part 1 (26 packages): Parsers & AST (10), Schema & Validation (9), Markdown & Templates (7). */
import { fnv1aHex } from "../shim.mjs";

const SAMPLE_CSS = Array.from(
  { length: 24 },
  (_, i) =>
    `.card-${i} > .title[data-state="active"]:hover { color: rgb(${(i * 11) % 255}, ${(i * 29) % 255}, 180); margin: ${i}px ${i + 4}px; display: flex; gap: 0.75rem; }\n@media (min-width: ${480 + i * 20}px) { .card-${i} { grid-template-columns: repeat(3, minmax(0, 1fr)); } }`,
).join("\n");

const SAMPLE_JS = Array.from(
  { length: 16 },
  (_, i) =>
    `export class Service_${i} { #count = ${i}; compute(items, factor = ${i + 1}) { let acc = 0; for (const item of items) { acc += (item?.value ?? 0) * factor + this.#count; } return { id: "svc_${i}", acc, ok: acc >= 0 }; } }`,
).join("\n");

const SAMPLE_JSX = `export function App({ items }) { return <main className="grid">{items.map((x, i) => <article key={i} data-id={x.id}><h2>{x.name}</h2><p>{x.score * 2}</p></article>)}</main>; }\n`;

const SAMPLE_HTML = `<!doctype html><html lang="en"><head><meta charset="utf-8"><title>Demo</title></head><body><main id="app">${Array.from(
  { length: 30 },
  (_, i) =>
    `<section class="item" data-idx="${i}"><h3>Item &amp; #${i}</h3><p>Price: <strong>$${(i + 1) * 3}.99</strong> &mdash; <a href="/p/${i}?ref=nav">View</a></p></section>`,
).join("")}</main></body></html>`;

const SAMPLE_MD = Array.from(
  { length: 12 },
  (_, i) =>
    `# Section ${i}\n\nParagraph with **bold**, *italic*, \`inline_${i}()\`, and [link](https://example.com/${i}).\n\n- item ${i}.1\n- item ${i}.2\n\n| Col A | Col B |\n| --- | ---: |\n| alpha_${i} | ${i * 10} |\n\n\`\`\`js\nconst x${i} = ${i} * 2;\n\`\`\`\n`,
).join("\n");

const SAMPLE_USERS = Array.from({ length: 60 }, (_, i) => ({
  id: i + 1,
  name: `User_${i}`,
  email: `user${i}@example.com`,
  age: 18 + (i % 50),
  active: i % 3 !== 0,
  tags: [`role-${i % 4}`, `team-${i % 7}`],
  score: (i * 17) % 100,
}));

export const PART1 = {
  postcss: {
    importCode: `import postcss from "postcss";`,
    body: (iters) => {
      let nodes = 0;
      let outLen = 0;
      for (let i = 0; i < iters; i++) {
        const root = postcss.parse(SAMPLE_CSS);
        root.walkDecls((d) => {
          nodes++;
          if (d.prop === "display") d.value = "grid";
        });
        outLen += root.toString().length;
      }
      if (nodes === 0) throw new Error("postcss walked 0 decls");
      return `nodes=${nodes}:len=${outLen}`;
    },
    iters: 12,
  },
  babel__parser: {
    importCode: `import * as babelParser from "@babel/parser";`,
    body: (iters) => {
      let bodyCount = 0;
      let tokenCount = 0;
      for (let i = 0; i < iters; i++) {
        const ast = babelParser.parse(SAMPLE_JS, { sourceType: "module", tokens: true });
        bodyCount += ast.program.body.length;
        tokenCount += ast.tokens.length;
      }
      if (bodyCount !== iters * 16) throw new Error("babel body mismatch");
      return `body=${bodyCount}:tok=${tokenCount}`;
    },
    iters: 10,
  },
  "js-tokens": {
    importCode: `import jsTokens from "js-tokens";`,
    body: (iters) => {
      let count = 0;
      let idCount = 0;
      for (let i = 0; i < iters; i++) {
        for (const tok of jsTokens(SAMPLE_JS)) {
          count++;
          if (tok.type === "IdentifierName") idCount++;
        }
      }
      if (idCount === 0) throw new Error("js-tokens 0 ids");
      return `tok=${count}:id=${idCount}`;
    },
    iters: 40,
  },
  acorn: {
    importCode: `import * as acorn from "acorn";`,
    body: (iters) => {
      let bodyCount = 0;
      for (let i = 0; i < iters; i++) {
        const ast = acorn.parse(SAMPLE_JS, { ecmaVersion: 2024, sourceType: "module" });
        bodyCount += ast.body.length;
      }
      if (bodyCount !== iters * 16) throw new Error("acorn body mismatch");
      return `body=${bodyCount}`;
    },
    iters: 25,
  },
  parse5: {
    importCode: `import * as parse5 from "parse5";`,
    body: (iters) => {
      let hash = "";
      let totalLen = 0;
      for (let i = 0; i < iters; i++) {
        const doc = parse5.parse(SAMPLE_HTML);
        const html = parse5.serialize(doc);
        totalLen += html.length;
        if (i === 0) hash = fnv1aHex(html);
      }
      if (totalLen === 0) throw new Error("parse5 empty");
      return `len=${totalLen}:h=${hash}`;
    },
    iters: 15,
  },
  espree: {
    importCode: `import * as espree from "espree";`,
    body: (iters) => {
      let stmts = 0;
      let toks = 0;
      for (let i = 0; i < iters; i++) {
        const a1 = espree.parse(SAMPLE_JS, {
          ecmaVersion: 2024,
          sourceType: "module",
          tokens: true,
        });
        const a2 = espree.parse(SAMPLE_JSX, {
          ecmaVersion: 2024,
          sourceType: "module",
          ecmaFeatures: { jsx: true },
        });
        stmts += a1.body.length + a2.body.length;
        toks += a1.tokens.length;
      }
      if (stmts !== iters * 17) throw new Error("espree mismatch");
      return `stmts=${stmts}:toks=${toks}`;
    },
    iters: 18,
  },
  "css-tree": {
    importCode: `import * as csstree from "css-tree";`,
    body: (iters) => {
      let decls = 0;
      let outLen = 0;
      for (let i = 0; i < iters; i++) {
        const ast = csstree.parse(SAMPLE_CSS);
        csstree.walk(ast, {
          visit: "Declaration",
          enter() {
            decls++;
          },
        });
        outLen += csstree.generate(ast).length;
      }
      if (decls === 0) throw new Error("csstree 0 decls");
      return `decls=${decls}:len=${outLen}`;
    },
    iters: 15,
  },
  htmlparser2: {
    importCode: `import { Parser } from "htmlparser2";`,
    body: (iters) => {
      let tags = 0;
      let textLen = 0;
      for (let i = 0; i < iters; i++) {
        const parser = new Parser({
          onopentag() {
            tags++;
          },
          ontext(t) {
            textLen += t.length;
          },
        });
        parser.write(SAMPLE_HTML);
        parser.end();
      }
      if (tags === 0) throw new Error("htmlparser2 0 tags");
      return `tags=${tags}:text=${textLen}`;
    },
    iters: 40,
  },
  graphql: {
    importCode: `import { buildSchema, graphqlSync, parse, validate } from "graphql";`,
    body: (iters) => {
      const schema = buildSchema(
        `type User { id: Int! name: String! score: Int! } type Query { users: [User!]! total: Int! }`,
      );
      const doc = parse(`query Q { total users { id name score } }`);
      const root = {
        users: () => SAMPLE_USERS.slice(0, 15),
        total: () => SAMPLE_USERS.length,
      };
      let sum = 0;
      for (let i = 0; i < iters; i++) {
        const errs = validate(schema, doc);
        if (errs.length !== 0) throw new Error("graphql validate failed");
        const res = graphqlSync({
          schema,
          source: `query Q { total users { id name score } }`,
          rootValue: root,
        });
        if (res.errors) throw new Error("graphql exec failed");
        sum += res.data.total + res.data.users.length;
      }
      return `sum=${sum}`;
    },
    iters: 20,
  },
  meriyah: {
    importCode: `import { parseModule } from "meriyah";`,
    body: (iters) => {
      let bodyCount = 0;
      for (let i = 0; i < iters; i++) {
        const ast = parseModule(SAMPLE_JS, { next: true });
        bodyCount += ast.body.length;
      }
      if (bodyCount !== iters * 16) throw new Error("meriyah mismatch");
      return `body=${bodyCount}`;
    },
    iters: 30,
  },
  ajv: {
    importCode: `import Ajv from "ajv";`,
    body: (iters) => {
      const ajv = new Ajv();
      const validate = ajv.compile({
        type: "object",
        properties: {
          id: { type: "integer", minimum: 1 },
          name: { type: "string", minLength: 2 },
          email: { type: "string" },
          age: { type: "integer", minimum: 0, maximum: 130 },
          active: { type: "boolean" },
          tags: { type: "array", items: { type: "string" } },
          score: { type: "number" },
        },
        required: ["id", "name", "email", "age", "active", "tags"],
      });
      let ok = 0;
      for (let i = 0; i < iters; i++) {
        for (const u of SAMPLE_USERS) {
          if (validate(u)) ok++;
        }
      }
      if (ok !== iters * SAMPLE_USERS.length) throw new Error("ajv failed");
      return `ok=${ok}`;
    },
    iters: 60,
  },
  zod: {
    importCode: `import { z } from "zod";`,
    body: (iters) => {
      const schema = z.object({
        id: z.number().int().positive(),
        name: z.string().min(2),
        email: z.string().includes("@"),
        age: z.number().int().min(0).max(130),
        active: z.boolean(),
        tags: z.array(z.string()),
        score: z.number(),
      });
      let ok = 0;
      for (let i = 0; i < iters; i++) {
        for (const u of SAMPLE_USERS) {
          if (schema.safeParse(u).success) ok++;
        }
      }
      if (ok !== iters * SAMPLE_USERS.length) throw new Error("zod failed");
      return `ok=${ok}`;
    },
    iters: 15,
  },
  sinclair__typebox: {
    importCode: `import { Type } from "@sinclair/typebox";\nimport { TypeCompiler } from "@sinclair/typebox/compiler";`,
    body: (iters) => {
      const T = Type.Object({
        id: Type.Integer({ minimum: 1 }),
        name: Type.String({ minLength: 2 }),
        email: Type.String(),
        age: Type.Integer({ minimum: 0, maximum: 130 }),
        active: Type.Boolean(),
        tags: Type.Array(Type.String()),
        score: Type.Number(),
      });
      const C = TypeCompiler.Compile(T);
      let ok = 0;
      for (let i = 0; i < iters; i++) {
        for (const u of SAMPLE_USERS) {
          if (C.Check(u)) ok++;
        }
      }
      if (ok !== iters * SAMPLE_USERS.length) throw new Error("typebox failed");
      return `ok=${ok}`;
    },
    iters: 80,
  },
  validator: {
    importCode: `import validator from "validator";`,
    body: (iters) => {
      let ok = 0;
      for (let i = 0; i < iters; i++) {
        for (const u of SAMPLE_USERS) {
          if (validator.isEmail(u.email)) ok++;
          if (validator.isURL(`https://example.com/u/${u.id}?a=1`)) ok++;
          if (validator.isInt(String(u.age), { min: 0, max: 130 })) ok++;
        }
      }
      if (ok !== iters * SAMPLE_USERS.length * 3) throw new Error("validator failed");
      return `ok=${ok}`;
    },
    iters: 15,
  },
  valibot: {
    importCode: `import * as v from "valibot";`,
    body: (iters) => {
      const schema = v.object({
        id: v.pipe(v.number(), v.integer(), v.minValue(1)),
        name: v.pipe(v.string(), v.minLength(2)),
        email: v.string(),
        age: v.pipe(v.number(), v.integer(), v.minValue(0), v.maxValue(130)),
        active: v.boolean(),
        tags: v.array(v.string()),
        score: v.number(),
      });
      let ok = 0;
      for (let i = 0; i < iters; i++) {
        for (const u of SAMPLE_USERS) {
          if (v.safeParse(schema, u).success) ok++;
        }
      }
      if (ok !== iters * SAMPLE_USERS.length) throw new Error("valibot failed");
      return `ok=${ok}`;
    },
    iters: 20,
  },
  yup: {
    importCode: `import * as yup from "yup";`,
    body: (iters) => {
      const schema = yup.object({
        id: yup.number().integer().positive().required(),
        name: yup.string().min(2).required(),
        email: yup.string().email().required(),
        age: yup.number().integer().min(0).max(130).required(),
        active: yup.boolean().required(),
        tags: yup.array().of(yup.string().required()).required(),
        score: yup.number().required(),
      });
      let ok = 0;
      for (let i = 0; i < iters; i++) {
        for (const u of SAMPLE_USERS.slice(0, 20)) {
          if (schema.isValidSync(u)) ok++;
        }
      }
      if (ok !== iters * 20) throw new Error("yup failed");
      return `ok=${ok}`;
    },
    iters: 10,
  },
  "fast-json-patch": {
    importCode: `import jsonpatch from "fast-json-patch";`,
    body: (iters) => {
      const a = { users: SAMPLE_USERS.slice(0, 30), meta: { v: 1, tag: "a" } };
      const b = {
        users: SAMPLE_USERS.slice(0, 30).map((u, idx) =>
          idx % 3 === 0 ? { ...u, score: u.score + 5, active: !u.active } : u,
        ),
        meta: { v: 2, tag: "b" },
      };
      let ops = 0;
      for (let i = 0; i < iters; i++) {
        const diff = jsonpatch.compare(a, b);
        ops += diff.length;
        const patched = jsonpatch.applyPatch(jsonpatch.deepClone(a), diff).newDocument;
        if (patched.meta.v !== 2) throw new Error("jsonpatch mismatch");
      }
      return `ops=${ops}`;
    },
    iters: 40,
  },
  superstruct: {
    importCode: `import * as s from "superstruct";`,
    body: (iters) => {
      const User = s.object({
        id: s.number(),
        name: s.string(),
        email: s.string(),
        age: s.number(),
        active: s.boolean(),
        tags: s.array(s.string()),
        score: s.number(),
      });
      let ok = 0;
      for (let i = 0; i < iters; i++) {
        for (const u of SAMPLE_USERS) {
          if (s.is(u, User)) ok++;
        }
      }
      if (ok !== iters * SAMPLE_USERS.length) throw new Error("superstruct failed");
      return `ok=${ok}`;
    },
    iters: 15,
  },
  arktype: {
    importCode: `import { type } from "arktype";`,
    body: (iters) => {
      const User = type({
        id: "number.integer > 0",
        name: "string >= 2",
        email: "string",
        age: "0 <= number.integer <= 130",
        active: "boolean",
        tags: "string[]",
        score: "number",
      });
      let ok = 0;
      for (let i = 0; i < iters; i++) {
        for (const u of SAMPLE_USERS) {
          const out = User(u);
          if (!(out instanceof type.errors)) ok++;
        }
      }
      if (ok !== iters * SAMPLE_USERS.length) throw new Error("arktype failed");
      return `ok=${ok}`;
    },
    iters: 25,
  },
  marked: {
    importCode: `import { marked } from "marked";`,
    body: (iters) => {
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const html = marked.parse(SAMPLE_MD);
        total += html.length;
        if (i === 0) h = fnv1aHex(html);
      }
      return `len=${total}:h=${h}`;
    },
    iters: 15,
  },
  micromark: {
    importCode: `import { micromark } from "micromark";`,
    body: (iters) => {
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const html = micromark(SAMPLE_MD);
        total += html.length;
        if (i === 0) h = fnv1aHex(html);
      }
      return `len=${total}:h=${h}`;
    },
    iters: 10,
  },
  handlebars: {
    importCode: `import Handlebars from "handlebars";`,
    body: (iters) => {
      const tpl = Handlebars.compile(
        `<ul>{{#each users}}<li class="{{#if active}}on{{else}}off{{/if}}">{{name}} ({{score}})</li>{{/each}}</ul>`,
      );
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const out = tpl({ users: SAMPLE_USERS });
        total += out.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return `len=${total}:h=${h}`;
    },
    iters: 40,
  },
  "markdown-it": {
    importCode: `import MarkdownIt from "markdown-it";`,
    body: (iters) => {
      const md = new MarkdownIt({ linkify: true });
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const html = md.render(SAMPLE_MD);
        total += html.length;
        if (i === 0) h = fnv1aHex(html);
      }
      return `len=${total}:h=${h}`;
    },
    iters: 15,
  },
  mustache: {
    importCode: `import Mustache from "mustache";`,
    body: (iters) => {
      const tmpl = `<ul>{{#users}}<li>{{name}}: {{score}}</li>{{/users}}</ul>`;
      Mustache.parse(tmpl);
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const out = Mustache.render(tmpl, { users: SAMPLE_USERS });
        total += out.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return `len=${total}:h=${h}`;
    },
    iters: 50,
  },
  eta: {
    importCode: `import { Eta } from "eta/core";`,
    body: (iters) => {
      const eta = new Eta();
      const fn = eta.compile(
        `<ul><% it.users.forEach(function(u){ %><li><%= u.name %>:<%= u.score %></li><% }) %></ul>`,
      );
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const out = eta.render(fn, { users: SAMPLE_USERS });
        total += out.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return `len=${total}:h=${h}`;
    },
    iters: 50,
  },
  liquidjs: {
    importCode: `import { Liquid } from "liquidjs";`,
    body: (iters) => {
      const engine = new Liquid();
      const tpl = engine.parse(
        `<ul>{% for u in users %}<li>{{ u.name | upcase }}:{{ u.score }}</li>{% endfor %}</ul>`,
      );
      let total = 0;
      let h = "";
      for (let i = 0; i < iters; i++) {
        const out = engine.renderSync(tpl, { users: SAMPLE_USERS });
        total += out.length;
        if (i === 0) h = fnv1aHex(out);
      }
      return `len=${total}:h=${h}`;
    },
    iters: 20,
  },
};
