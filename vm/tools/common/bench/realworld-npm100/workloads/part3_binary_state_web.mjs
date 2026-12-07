/* Workloads Part 3 (24 packages): Binary & Compression (7), State & Reactivity (9), Web & Routing (8). */
import { fnv1aHex } from "../shim.mjs";

const SAMPLE_BYTES = (() => {
  const s = JSON.stringify(
    Array.from({ length: 80 }, (_, i) => ({
      id: i,
      title: `QuickJS-Turbo item #${i}`,
      tags: ["vm", "jitless", `tag-${i % 7}`],
      score: i * 1.25,
    })),
  );
  const b = new Uint8Array(s.length);
  for (let i = 0; i < s.length; i++) b[i] = s.charCodeAt(i) & 0xff;
  return b;
})();

const SAMPLE_OBJ = {
  service: "quickjs-turbo",
  version: 10,
  flags: [true, false, true],
  metrics: { v8: 2374.4, micro56: 35.99, js17: 128.66 },
  items: Array.from({ length: 40 }, (_, i) => ({
    id: i,
    name: `node-${i}`,
    values: [i, i * 2, i * 3],
  })),
};

export const PART3 = {
  pako: {
    importCode: `import * as pako from "pako";`,
    body: (iters) => {
      let compLen = 0;
      for (let i = 0; i < iters; i++) {
        const z = pako.deflate(SAMPLE_BYTES);
        const back = pako.inflate(z);
        if (back.length !== SAMPLE_BYTES.length || back[50] !== SAMPLE_BYTES[50]) {
          throw new Error("pako mismatch");
        }
        compLen += z.length;
      }
      return `comp=${compLen}`;
    },
    iters: 25,
  },
  ieee754: {
    importCode: `import * as ieee754 from "ieee754";`,
    body: (iters) => {
      const vals = [0, -0, 1, -1, 3.141592653589793, 1e-300, 1e200, 65536.25, -42.125];
      const buf = new Uint8Array(8);
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        for (const v of vals) {
          ieee754.write(buf, v, 0, false, 52, 8);
          const r = ieee754.read(buf, 0, false, 52, 8);
          if (r !== v) throw new Error("ieee754 mismatch");
          acc += buf[0] + buf[7];
        }
      }
      return `acc=${acc}`;
    },
    iters: 3000,
  },
  fflate: {
    importCode: `import { deflateSync, inflateSync } from "fflate";`,
    body: (iters) => {
      let compLen = 0;
      for (let i = 0; i < iters; i++) {
        const z = deflateSync(SAMPLE_BYTES);
        const back = inflateSync(z);
        if (back.length !== SAMPLE_BYTES.length || back[50] !== SAMPLE_BYTES[50]) {
          throw new Error("fflate mismatch");
        }
        compLen += z.length;
      }
      return `comp=${compLen}`;
    },
    iters: 30,
  },
  protobufjs: {
    importCode: `import protobuf from "protobufjs/minimal.js";`,
    body: (iters) => {
      const { Writer, Reader } = protobuf;
      let total = 0;
      for (let i = 0; i < iters; i++) {
        const w = Writer.create();
        for (let k = 0; k < 20; k++) {
          w.uint32((1 << 3) | 0).uint32(i + k);
          w.uint32((2 << 3) | 2).string(`msg-${k}`);
        }
        const buf = w.finish();
        const r = Reader.create(buf);
        let sum = 0;
        while (r.pos < r.len) {
          const tag = r.uint32();
          if (tag >>> 3 === 1) sum += r.uint32();
          else sum += r.string().length;
        }
        total += sum;
      }
      return `t=${total}`;
    },
    iters: 200,
  },
  "lz-string": {
    importCode: `import LZString from "lz-string";`,
    body: (iters) => {
      const src = "QuickJS-Turbo pure interpreter compression test! ".repeat(50);
      let compLen = 0;
      for (let i = 0; i < iters; i++) {
        const c = LZString.compressToUTF16(src);
        const d = LZString.decompressFromUTF16(c);
        if (d !== src) throw new Error("lz-string mismatch");
        compLen += c.length;
      }
      return `comp=${compLen}`;
    },
    iters: 25,
  },
  msgpack__msgpack: {
    importCode: `import { decode, encode } from "@msgpack/msgpack";`,
    body: (iters) => {
      let total = 0;
      for (let i = 0; i < iters; i++) {
        const bin = encode(SAMPLE_OBJ);
        const back = decode(bin);
        if (back.items.length !== 40 || back.version !== 10) throw new Error("msgpack mismatch");
        total += bin.length;
      }
      return `t=${total}`;
    },
    iters: 40,
  },
  "cbor-x": {
    importCode: `import { decode, encode } from "cbor-x";`,
    body: (iters) => {
      let total = 0;
      for (let i = 0; i < iters; i++) {
        const bin = encode(SAMPLE_OBJ);
        const back = decode(bin);
        if (back.items.length !== 40 || back.version !== 10) throw new Error("cbor-x mismatch");
        total += bin.length;
      }
      return `t=${total}`;
    },
    iters: 50,
  },
  "p-limit": {
    importCode: `import pLimit from "p-limit";`,
    async: true,
    body: async (iters) => {
      const limit = pLimit(4);
      let sum = 0;
      for (let r = 0; r < iters; r++) {
        const tasks = [];
        for (let i = 0; i < 40; i++) {
          tasks.push(limit(async () => i * 2 + 1));
        }
        const vals = await Promise.all(tasks);
        for (const v of vals) sum += v;
      }
      return `sum=${sum}`;
    },
    iters: 20,
  },
  rxjs: {
    importCode: `import { filter, map, of, reduce } from "rxjs";`,
    body: (iters) => {
      const arr = Array.from({ length: 200 }, (_, i) => i + 1);
      let sum = 0;
      for (let i = 0; i < iters; i++) {
        of(...arr)
          .pipe(
            filter((x) => (x & 1) === 0),
            map((x) => x * 3),
            reduce((a, b) => a + b, 0),
          )
          .subscribe((v) => {
            sum += v;
          });
      }
      return `sum=${sum}`;
    },
    iters: 80,
  },
  immer: {
    importCode: `import { produce } from "immer";`,
    body: (iters) => {
      let state = {
        count: 0,
        items: Array.from({ length: 50 }, (_, i) => ({ id: i, val: i * 2, done: false })),
      };
      for (let i = 0; i < iters; i++) {
        state = produce(state, (draft) => {
          draft.count += 1;
          const idx = i % draft.items.length;
          draft.items[idx].val += 3;
          draft.items[idx].done = !draft.items[idx].done;
        });
      }
      return `c=${state.count}:v0=${state.items[0].val}`;
    },
    iters: 150,
  },
  zustand: {
    importCode: `import { createStore } from "zustand/vanilla";`,
    body: (iters) => {
      const store = createStore((set) => ({
        count: 0,
        total: 0,
        inc: (n) => set((s) => ({ count: s.count + 1, total: s.total + n })),
      }));
      let seen = 0;
      const unsub = store.subscribe((s) => {
        seen += s.count & 7;
      });
      for (let i = 0; i < iters; i++) {
        store.getState().inc(i % 10);
      }
      unsub();
      const fin = store.getState();
      return `c=${fin.count}:t=${fin.total}:s=${seen}`;
    },
    iters: 10000,
  },
  "p-queue": {
    importCode: `import PQueue from "p-queue";`,
    async: true,
    body: async (iters) => {
      const q = new PQueue({ concurrency: 4 });
      let sum = 0;
      for (let r = 0; r < iters; r++) {
        const tasks = [];
        for (let i = 0; i < 25; i++) {
          tasks.push(q.add(async () => i + r, { priority: i % 5 }));
        }
        const vals = await Promise.all(tasks);
        for (const v of vals) sum += v;
      }
      return `sum=${sum}`;
    },
    iters: 15,
  },
  mitt: {
    importCode: `import mitt from "mitt";`,
    body: (iters) => {
      const emitter = mitt();
      let sum = 0;
      emitter.on("tick", (n) => {
        sum += n;
      });
      emitter.on("*", (_t, n) => {
        sum += n & 3;
      });
      for (let i = 0; i < iters; i++) {
        emitter.emit("tick", i & 255);
      }
      return `sum=${sum}`;
    },
    iters: 40000,
  },
  "preact__signals-core": {
    importCode: `import { computed, effect, signal } from "@preact/signals-core";`,
    body: (iters) => {
      const a = signal(1);
      const b = computed(() => a.value * 2);
      const c = computed(() => a.value + 3);
      const d = computed(() => b.value + c.value);
      let acc = 0;
      const dispose = effect(() => {
        acc += d.value;
      });
      for (let i = 0; i < iters; i++) {
        a.value = i & 1023;
      }
      dispose();
      return `acc=${acc}`;
    },
    iters: 20000,
  },
  xstate: {
    importCode: `import { assign, createActor, createMachine } from "xstate";`,
    body: (iters) => {
      const machine = createMachine({
        id: "toggle",
        initial: "idle",
        context: { count: 0 },
        states: {
          idle: {
            on: {
              GO: {
                target: "active",
                actions: assign({ count: ({ context }) => context.count + 1 }),
              },
            },
          },
          active: {
            on: {
              STOP: {
                target: "idle",
                actions: assign({ count: ({ context }) => context.count + 2 }),
              },
            },
          },
        },
      });
      const actor = createActor(machine).start();
      for (let i = 0; i < iters; i++) {
        actor.send({ type: i % 2 === 0 ? "GO" : "STOP" });
      }
      const snap = actor.getSnapshot();
      actor.stop();
      return `s=${snap.value}:c=${snap.context.count}`;
    },
    iters: 1500,
  },
  mobx: {
    importCode: `import { autorun, makeAutoObservable, runInAction } from "mobx";`,
    body: (iters) => {
      const store = makeAutoObservable({
        n: 0,
        get doubled() {
          return this.n * 2;
        },
      });
      let acc = 0;
      const dispose = autorun(() => {
        acc += store.doubled;
      });
      for (let i = 0; i < iters; i++) {
        runInAction(() => {
          store.n = i & 255;
        });
      }
      dispose();
      return `acc=${acc}`;
    },
    iters: 4000,
  },
  "content-type": {
    importCode: `import * as contentType from "content-type";`,
    body: (iters) => {
      const headers = [
        "application/json; charset=utf-8",
        'text/html; charset="utf-8"; boundary=abc',
        "multipart/form-data; boundary=----WebKitFormBoundary7MA4YWxkTrZu0gW",
      ];
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        for (const h of headers) {
          const p = contentType.parse(h);
          const f = contentType.format(p);
          acc += f.length;
        }
      }
      return `acc=${acc}`;
    },
    iters: 2000,
  },
  cookie: {
    importCode: `import { parseCookie, stringifySetCookie } from "cookie";`,
    body: (iters) => {
      const raw = "sid=abc123def456; theme=dark; lang=zh-CN; prefs=%7B%22a%22%3A1%7D";
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const parsed = parseCookie(raw);
        const ser = stringifySetCookie({
          name: "sid",
          value: parsed.sid,
          httpOnly: true,
          path: "/",
          maxAge: 3600,
        });
        acc += ser.length + parsed.theme.length;
      }
      return `acc=${acc}`;
    },
    iters: 2000,
  },
  "path-to-regexp": {
    importCode: `import { match } from "path-to-regexp";`,
    body: (iters) => {
      const m1 = match("/api/v1/orgs/:org/repos/:repo/issues/:id");
      const m2 = match("/static/*path");
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const r1 = m1(`/api/v1/orgs/turbo/repos/qjs/issues/${i}`);
        const r2 = m2(`/static/js/chunk-${i}.mjs`);
        if (!r1 || !r2) throw new Error("path-to-regexp mismatch");
        acc += r1.params.id.length + r2.params.path.length;
      }
      return `acc=${acc}`;
    },
    iters: 3000,
  },
  hono: {
    importCode: `import { Hono } from "hono";`,
    async: true,
    body: async (iters) => {
      const app = new Hono();
      app.get("/health", (c) => c.json({ ok: true }));
      app.get("/orders/:id", (c) => c.json({ id: c.req.param("id"), total: 42 }));
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const r1 = await app.request("http://localhost/health");
        const r2 = await app.request(`http://localhost/orders/${i}`);
        acc += r1.status + r2.status + (await r2.text()).length;
      }
      return `acc=${acc}`;
    },
    iters: 200,
  },
  rou3: {
    importCode: `import { addRoute, createRouter, findRoute } from "rou3";`,
    body: (iters) => {
      const r = createRouter();
      addRoute(r, "GET", "/health", "health");
      addRoute(r, "GET", "/api/users/:id", "user");
      addRoute(r, "POST", "/api/orders/:org/:id", "order");
      addRoute(r, "GET", "/assets/**", "asset");
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const a = findRoute(r, "GET", `/api/users/${i}`);
        const b = findRoute(r, "POST", `/api/orders/acme/${i}`);
        const c = findRoute(r, "GET", `/assets/img/${i}.png`);
        if (!a || !b || !c) throw new Error("rou3 miss");
        acc += a.params.id.length + b.params.org.length;
      }
      return `acc=${acc}`;
    },
    iters: 10000,
  },
  "find-my-way": {
    importCode: `import FindMyWay from "find-my-way";`,
    body: (iters) => {
      const r = FindMyWay();
      r.on("GET", "/health", () => 1);
      r.on("GET", "/api/users/:id", () => 2);
      r.on("POST", "/api/orders/:org/:id", () => 3);
      r.on("GET", "/assets/*", () => 4);
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const a = r.find("GET", `/api/users/${i}`);
        const b = r.find("POST", `/api/orders/acme/${i}`);
        const c = r.find("GET", `/assets/img/${i}.png`);
        if (!a || !b || !c) throw new Error("find-my-way miss");
        acc += a.params.id.length + b.params.org.length;
      }
      return `acc=${acc}`;
    },
    iters: 10000,
  },
  radix3: {
    importCode: `import { createRouter } from "radix3";`,
    body: (iters) => {
      const r = createRouter({
        routes: {
          "/health": { h: 1 },
          "/api/users/:id": { h: 2 },
          "/api/orders/:org/:id": { h: 3 },
          "/assets/**": { h: 4 },
        },
      });
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const a = r.lookup(`/api/users/${i}`);
        const b = r.lookup(`/api/orders/acme/${i}`);
        const c = r.lookup(`/assets/img/${i}.png`);
        if (!a || !b || !c) throw new Error("radix3 miss");
        acc += a.h + b.h + c.h;
      }
      return `acc=${acc}`;
    },
    iters: 10000,
  },
  "itty-router": {
    importCode: `import { AutoRouter } from "itty-router";`,
    async: true,
    body: async (iters) => {
      const router = AutoRouter();
      router.get("/health", () => ({ ok: true }));
      router.get("/orders/:id", ({ params }) => ({ id: params.id, total: 42 }));
      let acc = 0;
      for (let i = 0; i < iters; i++) {
        const r1 = await router.fetch(new Request("http://localhost/health"));
        const r2 = await router.fetch(new Request(`http://localhost/orders/${i}`));
        acc += r1.status + r2.status + (await r2.text()).length;
      }
      return `acc=${acc}`;
    },
    iters: 200,
  },
};
