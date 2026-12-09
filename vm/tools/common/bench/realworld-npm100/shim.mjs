/* Minimal pure-JS Web API shim for L1 real-world npm libraries on bare QuickJS engines.
 * Installs missing globals only (never overrides native Node.js globals).
 * Zero native/C modifications required.
 */

export function installWebShim() {
  const g = globalThis;

  if (typeof g.global === "undefined") {
    g.global = g;
  }
  if (typeof g.self === "undefined") {
    g.self = g;
  }
  if (typeof g.process === "undefined") {
    g.process = {
      env: {},
      argv: [],
      platform: "linux",
      versions: {},
      nextTick(fn, ...args) {
        Promise.resolve().then(() => fn(...args));
      },
    };
  }

  if (typeof g.performance === "undefined") {
    const start = Date.now();
    g.performance = {
      now() {
        return Date.now() - start;
      },
      timeOrigin: start,
    };
  }

  if (typeof g.queueMicrotask !== "function") {
    g.queueMicrotask = (fn) => {
      Promise.resolve().then(fn);
    };
  }

  if (typeof g.setTimeout !== "function") {
    let nextTimerId = 1;
    const cancelled = new Set();
    g.setTimeout = (fn, _ms = 0, ...args) => {
      const id = nextTimerId++;
      Promise.resolve().then(() => {
        if (!cancelled.has(id)) {
          fn(...args);
        }
      });
      return id;
    };
    g.clearTimeout = (id) => {
      cancelled.add(id);
    };
  }

  if (typeof g.TextEncoder === "undefined") {
    g.TextEncoder = class TextEncoder {
      get encoding() {
        return "utf-8";
      }
      encode(str = "") {
        const s = String(str);
        const out = [];
        for (let i = 0; i < s.length; i++) {
          let cp = s.charCodeAt(i);
          if (cp >= 0xd800 && cp <= 0xdbff && i + 1 < s.length) {
            const lo = s.charCodeAt(i + 1);
            if (lo >= 0xdc00 && lo <= 0xdfff) {
              cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
              i++;
            }
          }
          if (cp < 0x80) {
            out.push(cp);
          } else if (cp < 0x800) {
            out.push(0xc0 | (cp >> 6), 0x80 | (cp & 0x3f));
          } else if (cp < 0x10000) {
            out.push(0xe0 | (cp >> 12), 0x80 | ((cp >> 6) & 0x3f), 0x80 | (cp & 0x3f));
          } else {
            out.push(
              0xf0 | (cp >> 18),
              0x80 | ((cp >> 12) & 0x3f),
              0x80 | ((cp >> 6) & 0x3f),
              0x80 | (cp & 0x3f),
            );
          }
        }
        return new Uint8Array(out);
      }
      encodeInto(src, dst) {
        const bytes = this.encode(src);
        const n = Math.min(bytes.length, dst.length);
        dst.set(bytes.subarray(0, n));
        return { read: src.length, written: n };
      }
    };
  }

  if (typeof g.TextDecoder === "undefined") {
    g.TextDecoder = class TextDecoder {
      constructor(encoding = "utf-8") {
        this.encoding = String(encoding).toLowerCase();
      }
      decode(input) {
        if (!input) return "";
        const bytes =
          input instanceof Uint8Array
            ? input
            : ArrayBuffer.isView(input)
              ? new Uint8Array(input.buffer, input.byteOffset, input.byteLength)
              : new Uint8Array(input);
        let out = "";
        let i = 0;
        const len = bytes.length;
        while (i < len) {
          const b0 = bytes[i++];
          if (b0 < 0x80) {
            out += String.fromCharCode(b0);
          } else if ((b0 & 0xe0) === 0xc0 && i < len) {
            const b1 = bytes[i++];
            out += String.fromCharCode(((b0 & 0x1f) << 6) | (b1 & 0x3f));
          } else if ((b0 & 0xf0) === 0xe0 && i + 1 < len) {
            const b1 = bytes[i++];
            const b2 = bytes[i++];
            out += String.fromCharCode(((b0 & 0x0f) << 12) | ((b1 & 0x3f) << 6) | (b2 & 0x3f));
          } else if ((b0 & 0xf8) === 0xf0 && i + 2 < len) {
            const b1 = bytes[i++];
            const b2 = bytes[i++];
            const b3 = bytes[i++];
            let cp = ((b0 & 0x07) << 18) | ((b1 & 0x3f) << 12) | ((b2 & 0x3f) << 6) | (b3 & 0x3f);
            cp -= 0x10000;
            out += String.fromCharCode(0xd800 + (cp >> 10), 0xdc00 + (cp & 0x3ff));
          } else {
            out += "\ufffd";
          }
        }
        return out;
      }
    };
  }

  if (typeof g.atob !== "function") {
    const B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    g.btoa = (str) => {
      const s = String(str);
      let out = "";
      for (let i = 0; i < s.length; i += 3) {
        const a = s.charCodeAt(i);
        const b = i + 1 < s.length ? s.charCodeAt(i + 1) : 0;
        const c = i + 2 < s.length ? s.charCodeAt(i + 2) : 0;
        const n = (a << 16) | (b << 8) | c;
        out += B64[(n >> 18) & 63] + B64[(n >> 12) & 63];
        out += i + 1 < s.length ? B64[(n >> 6) & 63] : "=";
        out += i + 2 < s.length ? B64[n & 63] : "=";
      }
      return out;
    };
    g.atob = (str) => {
      const s = String(str).replace(/=+$/, "");
      let out = "";
      for (let i = 0; i < s.length; i += 4) {
        const n =
          (B64.indexOf(s[i]) << 18) |
          (B64.indexOf(s[i + 1]) << 12) |
          ((i + 2 < s.length ? B64.indexOf(s[i + 2]) : 0) << 6) |
          (i + 3 < s.length ? B64.indexOf(s[i + 3]) : 0);
        out += String.fromCharCode((n >> 16) & 255);
        if (i + 2 < s.length) out += String.fromCharCode((n >> 8) & 255);
        if (i + 3 < s.length) out += String.fromCharCode(n & 255);
      }
      return out;
    };
  }

  if (typeof g.crypto === "undefined") {
    let seed = 0x12345678;
    g.crypto = {
      getRandomValues(arr) {
        for (let i = 0; i < arr.length; i++) {
          seed = (Math.imul(seed ^ (seed >>> 15), 0x735a2d97) + 0x9e3779b9) | 0;
          arr[i] = (seed >>> 24) & 0xff;
        }
        return arr;
      },
    };
  }

  if (typeof g.Event === "undefined") {
    g.Event = class Event {
      constructor(type, init = {}) {
        this.type = String(type);
        this.bubbles = Boolean(init.bubbles);
        this.cancelable = Boolean(init.cancelable);
        this.defaultPrevented = false;
      }
      preventDefault() {
        this.defaultPrevented = true;
      }
    };
  }

  if (typeof g.CustomEvent === "undefined") {
    g.CustomEvent = class CustomEvent extends g.Event {
      constructor(type, init = {}) {
        super(type, init);
        this.detail = init.detail !== undefined ? init.detail : null;
      }
    };
  }

  if (typeof g.EventTarget === "undefined") {
    g.EventTarget = class EventTarget {
      constructor() {
        this._listeners = new Map();
      }
      addEventListener(type, fn, opts) {
        if (typeof fn !== "function") return;
        let list = this._listeners.get(type);
        if (!list) {
          list = [];
          this._listeners.set(type, list);
        }
        list.push({ fn, once: Boolean(opts && opts.once) });
      }
      removeEventListener(type, fn) {
        const list = this._listeners.get(type);
        if (!list) return;
        const idx = list.findIndex((item) => item.fn === fn);
        if (idx >= 0) list.splice(idx, 1);
      }
      dispatchEvent(ev) {
        const list = this._listeners.get(ev.type);
        if (!list) return true;
        for (const item of [...list]) {
          if (item.once) this.removeEventListener(ev.type, item.fn);
          item.fn.call(this, ev);
        }
        return !ev.defaultPrevented;
      }
    };
  }

  if (typeof g.URLSearchParams === "undefined") {
    g.URLSearchParams = class URLSearchParams {
      constructor(init = "") {
        this._pairs = [];
        if (typeof init === "string") {
          const s = init.startsWith("?") ? init.slice(1) : init;
          if (s) {
            for (const part of s.split("&")) {
              const eq = part.indexOf("=");
              const k = decodeURIComponent(
                (eq >= 0 ? part.slice(0, eq) : part).replace(/\+/g, " "),
              );
              const v = decodeURIComponent((eq >= 0 ? part.slice(eq + 1) : "").replace(/\+/g, " "));
              this._pairs.push([k, v]);
            }
          }
        } else if (init && typeof init === "object") {
          for (const [k, v] of Object.entries(init)) {
            this._pairs.push([String(k), String(v)]);
          }
        }
      }
      get(key) {
        const hit = this._pairs.find(([k]) => k === key);
        return hit ? hit[1] : null;
      }
      getAll(key) {
        return this._pairs.filter(([k]) => k === key).map(([, v]) => v);
      }
      has(key) {
        return this._pairs.some(([k]) => k === key);
      }
      append(key, val) {
        this._pairs.push([String(key), String(val)]);
      }
      set(key, val) {
        this.delete(key);
        this.append(key, val);
      }
      delete(key) {
        this._pairs = this._pairs.filter(([k]) => k !== key);
      }
      entries() {
        return this._pairs[Symbol.iterator]();
      }
      [Symbol.iterator]() {
        return this.entries();
      }
      toString() {
        return this._pairs
          .map(([k, v]) => `${encodeURIComponent(k)}=${encodeURIComponent(v)}`)
          .join("&");
      }
    };
  }

  if (typeof g.URL === "undefined") {
    g.URL = class URL {
      constructor(input, base) {
        let raw = String(input);
        if (base && !/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(raw)) {
          const b = new URL(base);
          raw = raw.startsWith("/") ? `${b.origin}${raw}` : `${b.origin}/${raw}`;
        }
        const m = /^([a-zA-Z][a-zA-Z0-9+.-]*:)\/\/([^/?#]*)([^?#]*)(\?[^#]*)?(#.*)?$/.exec(raw);
        if (!m) throw new TypeError(`Invalid URL: ${raw}`);
        this.protocol = m[1].toLowerCase();
        this.host = m[2];
        const colon = this.host.lastIndexOf(":");
        this.hostname = colon >= 0 ? this.host.slice(0, colon) : this.host;
        this.port = colon >= 0 ? this.host.slice(colon + 1) : "";
        this.origin = `${this.protocol}//${this.host}`;
        this.pathname = m[3] || "/";
        this.search = m[4] || "";
        this.hash = m[5] || "";
        this.searchParams = new g.URLSearchParams(this.search);
        this.href = `${this.origin}${this.pathname}${this.search}${this.hash}`;
      }
      toString() {
        return this.href;
      }
    };
  }

  if (typeof g.Headers === "undefined") {
    g.Headers = class Headers {
      constructor(init) {
        this._map = new Map();
        if (init instanceof Headers) {
          for (const [k, v] of init.entries()) this._map.set(k, v);
        } else if (Array.isArray(init)) {
          for (const [k, v] of init) this.append(k, v);
        } else if (init && typeof init === "object") {
          for (const [k, v] of Object.entries(init)) this.set(k, v);
        }
      }
      get(name) {
        const v = this._map.get(String(name).toLowerCase());
        return v === undefined ? null : v;
      }
      has(name) {
        return this._map.has(String(name).toLowerCase());
      }
      set(name, val) {
        this._map.set(String(name).toLowerCase(), String(val));
      }
      append(name, val) {
        const k = String(name).toLowerCase();
        const prev = this._map.get(k);
        this._map.set(k, prev ? `${prev}, ${val}` : String(val));
      }
      delete(name) {
        this._map.delete(String(name).toLowerCase());
      }
      forEach(cb, thisArg) {
        for (const [k, v] of this._map) cb.call(thisArg, v, k, this);
      }
      entries() {
        return this._map.entries();
      }
      keys() {
        return this._map.keys();
      }
      values() {
        return this._map.values();
      }
      [Symbol.iterator]() {
        return this._map.entries();
      }
    };
  }

  if (typeof g.Request === "undefined") {
    g.Request = class Request {
      constructor(input, init = {}) {
        if (input instanceof Request) {
          this.url = input.url;
          this.method = (init.method || input.method || "GET").toUpperCase();
          this.headers = new g.Headers(init.headers || input.headers);
          this._body = init.body !== undefined ? init.body : input._body;
        } else {
          this.url = String(input);
          this.method = (init.method || "GET").toUpperCase();
          this.headers = new g.Headers(init.headers);
          this._body = init.body !== undefined ? init.body : null;
        }
      }
      async text() {
        return this._body == null ? "" : String(this._body);
      }
      async json() {
        return JSON.parse(await this.text());
      }
      clone() {
        return new Request(this);
      }
    };
  }

  if (typeof g.Response === "undefined") {
    g.Response = class Response {
      constructor(body = null, init = {}) {
        this._body = body;
        this.status = init.status !== undefined ? init.status : 200;
        this.statusText = init.statusText || "";
        this.ok = this.status >= 200 && this.status < 300;
        this.headers = new g.Headers(init.headers);
      }
      async text() {
        return this._body == null ? "" : String(this._body);
      }
      async json() {
        return JSON.parse(await this.text());
      }
      static json(data, init = {}) {
        const headers = new g.Headers(init.headers);
        if (!headers.has("content-type")) headers.set("content-type", "application/json");
        return new Response(JSON.stringify(data), { ...init, headers });
      }
    };
  }

  if (typeof g.AbortSignal === "undefined") {
    g.AbortSignal = class AbortSignal extends g.EventTarget {
      constructor() {
        super();
        this.aborted = false;
        this.reason = undefined;
      }
      throwIfAborted() {
        if (this.aborted) throw this.reason;
      }
    };
    g.AbortController = class AbortController {
      constructor() {
        this.signal = new g.AbortSignal();
      }
      abort(reason) {
        if (this.signal.aborted) return;
        this.signal.aborted = true;
        this.signal.reason = reason !== undefined ? reason : new Error("AbortError");
        this.signal.dispatchEvent(new g.Event("abort"));
      }
    };
  }

  if (typeof g.structuredClone !== "function") {
    const cloneVal = (val, seen) => {
      if (val === null || typeof val !== "object") return val;
      if (seen.has(val)) return seen.get(val);
      if (val instanceof Date) return new Date(val.getTime());
      if (val instanceof RegExp) return new RegExp(val.source, val.flags);
      if (ArrayBuffer.isView(val)) {
        const copy = new Uint8Array(val.byteLength);
        copy.set(new Uint8Array(val.buffer, val.byteOffset, val.byteLength));
        return new val.constructor(copy.buffer);
      }
      if (val instanceof ArrayBuffer) return val.slice(0);
      if (val instanceof Map) {
        const out = new Map();
        seen.set(val, out);
        for (const [k, v] of val) out.set(cloneVal(k, seen), cloneVal(v, seen));
        return out;
      }
      if (val instanceof Set) {
        const out = new Set();
        seen.set(val, out);
        for (const v of val) out.add(cloneVal(v, seen));
        return out;
      }
      if (Array.isArray(val)) {
        const out = new Array(val.length);
        seen.set(val, out);
        for (let i = 0; i < val.length; i++) out[i] = cloneVal(val[i], seen);
        return out;
      }
      const out = {};
      seen.set(val, out);
      for (const k of Object.keys(val)) out[k] = cloneVal(val[k], seen);
      return out;
    };
    g.structuredClone = (val) => cloneVal(val, new Map());
  }
}

installWebShim();

export function fnv1aHex(str) {
  let h = 0x811c9dc5;
  const s = String(str);
  for (let i = 0; i < s.length; i++) {
    h ^= s.charCodeAt(i);
    h = Math.imul(h, 0x01000193);
  }
  return (h >>> 0).toString(16).padStart(8, "0");
}

export function makePrng(seed = 0x9e3779b9) {
  let s = seed >>> 0;
  return () => {
    s = (s + 0x6d2b79f5) | 0;
    let t = Math.imul(s ^ (s >>> 15), 1 | s);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}
