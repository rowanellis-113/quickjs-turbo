// Talaria TBC v1 (Typed Register Bytecode) Offline Binary Emitter
// Lowers optimized Talaria SSA/DFG IR into architecture-neutral 64-bit register bytecode
// embedded directly inside QuickJS-Turbo .qbc images (zero external C compiler required).

import { TypeKind } from "./core/ir.mjs";

const TBC_SEQ_TYPE = "SeqAny";
const TBC_STR_TYPE = "StrSeq";
const TBC_NULL_TYPE = "NullLit";
const TBC_VOID_UNDEF = "VoidUndef";
const TBC_BOXED_ELEM = "BoxedElem";
const TBC_CMP_FN_TYPE = "CmpFnId";
const TBC_AGG_RET = "AggReturn";

const TBC_TY = Object.freeze({
  VOID: 0,
  I32: 1,
  F64: 2,
  BOOL: 3,
  CMP_FN: 4,
  SEQ: 5,
  STR: 6,
  PLAIN_OBJ: 7,
  BOXED: 8,
  NULL: 9,
  AGG: 10,
});

const TBC_OP = Object.freeze({
  NOP: 0x00,
  LOOP_TICK: 0x01,
  ASSERT_STD_ITER: 0x02,
  DEOPT: 0x03,
  JUMP: 0x04,
  BRANCH: 0x05,
  RETURN: 0x06,
  RETURN_AGG: 0x07,
  MOV_I32: 0x08,
  MOV_F64: 0x09,
  MOV_PTR: 0x0a,
  BOX_VAL: 0x0b,
  CONST_I32: 0x0c,
  CONST_F64: 0x0d,
  CONST_SPECIAL: 0x0e,
  CONST_STR: 0x0f,
  TO_BOOL: 0x10,
  F64_TO_I32: 0x11,
  UNARY_I32: 0x12,
  UNARY_F64: 0x13,
  I32_WRAP: 0x14,
  I32_OVF: 0x15,
  BIT_OP: 0x16,
  F64_BIN: 0x17,
  MATH: 0x18,
  PRED: 0x19,
  CMP_I32: 0x1a,
  CMP_F64: 0x1b,
  CMP_REF: 0x1c,
  GET_LEN: 0x1d,
  SEQ_GET: 0x1e,
  SEQ_SET: 0x1f,
  STR_OP: 0x20,
  GET_PROP: 0x21,
  SET_PROP: 0x22,
  SROA_LOAD: 0x23,
  SROA_STORE: 0x24,
  CALL_WORKER: 0x25,
  CALL_CMP: 0x26,
  OBJ_ALLOC: 0x27,
  ARR_ALLOC: 0x28,
  NEW_TA: 0x29,
  GUARD_PROTO: 0x2a,
  CALL_METHOD_KERNEL: 0x2b,
  COLLECTION_OP: 0x2c,
  DYN_PROP: 0x2d,
  CALL_JS: 0x2e,
});

const MATH_SUB = new Map([
  ["clz32", 0], ["abs", 1], ["sign", 2], ["fround", 3], ["round", 4],
  ["floor", 5], ["ceil", 6], ["trunc", 7], ["sqrt", 8], ["sin", 9],
  ["cos", 10], ["tan", 11], ["asin", 12], ["acos", 13], ["atan", 14],
  ["exp", 15], ["expm1", 16], ["log", 17], ["log2", 18], ["log10", 19],
  ["log1p", 20], ["cbrt", 21], ["sinh", 22], ["cosh", 23], ["tanh", 24],
  ["asinh", 25], ["acosh", 26], ["atanh", 27], ["min", 28], ["max", 29],
  ["pow", 30], ["atan2", 31], ["hypot", 32],
]);

function mapTbcType(ty) {
  if (ty === TBC_VOID_UNDEF) return TBC_TY.VOID;
  if (ty === TypeKind.INT32) return TBC_TY.I32;
  if (ty === TypeKind.FLOAT64) return TBC_TY.F64;
  if (ty === TypeKind.BOOL) return TBC_TY.BOOL;
  if (ty === TBC_CMP_FN_TYPE) return TBC_TY.CMP_FN;
  if (ty === TBC_SEQ_TYPE) return TBC_TY.SEQ;
  if (ty === TBC_STR_TYPE) return TBC_TY.STR;
  if (ty === TypeKind.PLAIN_OBJ) return TBC_TY.PLAIN_OBJ;
  if (ty === TBC_BOXED_ELEM) return TBC_TY.BOXED;
  if (ty === TBC_NULL_TYPE) return TBC_TY.NULL;
  if (ty === TBC_AGG_RET) return TBC_TY.AGG;
  return TBC_TY.BOXED;
}

function bankForTbcType(tbcTy) {
  if (tbcTy === TBC_TY.I32 || tbcTy === TBC_TY.BOOL || tbcTy === TBC_TY.CMP_FN) return 0; // I32
  if (tbcTy === TBC_TY.F64) return 1; // F64
  if (tbcTy === TBC_TY.SEQ) return 2; // SEQ
  if (tbcTy === TBC_TY.STR) return 3; // STR
  return 4; // VAL
}

function tbcUtf8Bytes(str) {
  const bytes = [];
  for (let i = 0; i < str.length; i++) {
    let c = str.charCodeAt(i);
    if (c >= 0xd800 && c <= 0xdbff && i + 1 < str.length) {
      const d = str.charCodeAt(i + 1);
      if (d >= 0xdc00 && d <= 0xdfff) {
        c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00);
        i++;
      } else c = 0xfffd;
    } else if (c >= 0xdc00 && c <= 0xdfff) c = 0xfffd;
    if (c < 0x80) bytes.push(c);
    else if (c < 0x800) bytes.push(0xc0 | (c >> 6), 0x80 | (c & 0x3f));
    else if (c < 0x10000) bytes.push(0xe0 | (c >> 12), 0x80 | ((c >> 6) & 0x3f), 0x80 | (c & 0x3f));
    else bytes.push(0xf0 | (c >> 18), 0x80 | ((c >> 12) & 0x3f), 0x80 | ((c >> 6) & 0x3f), 0x80 | (c & 0x3f));
  }
  return bytes;
}

class BinWriter {
  constructor() {
    this.buf = new Uint8Array(4096);
    this.dv = new DataView(this.buf.buffer);
    this.len = 0;
  }
  ensure(extra) {
    if (this.len + extra <= this.buf.length) return;
    let ncap = this.buf.length * 2;
    while (ncap < this.len + extra) ncap *= 2;
    const nb = new Uint8Array(ncap);
    nb.set(this.buf.subarray(0, this.len));
    this.buf = nb;
    this.dv = new DataView(this.buf.buffer);
  }
  u8(v) {
    this.ensure(1);
    this.buf[this.len++] = v & 0xff;
  }
  u16(v) {
    this.ensure(2);
    this.dv.setUint16(this.len, v & 0xffff, true);
    this.len += 2;
  }
  u32(v) {
    this.ensure(4);
    this.dv.setUint32(this.len, v >>> 0, true);
    this.len += 4;
  }
  i32(v) {
    this.ensure(4);
    this.dv.setInt32(this.len, v | 0, true);
    this.len += 4;
  }
  f64(v) {
    this.ensure(8);
    this.dv.setFloat64(this.len, v, true);
    this.len += 8;
  }
  words64(loHiPairs) {
    this.ensure(loHiPairs.length * 4);
    for (let i = 0; i < loHiPairs.length; i += 2) {
      this.dv.setUint32(this.len, loHiPairs[i] >>> 0, true);
      this.dv.setUint32(this.len + 4, loHiPairs[i + 1] >>> 0, true);
      this.len += 8;
    }
  }
  bytes(arr) {
    this.ensure(arr.length);
    for (let i = 0; i < arr.length; i++) this.buf[this.len + i] = arr[i] & 0xff;
    this.len += arr.length;
  }
  align8() {
    while ((this.len & 7) !== 0) this.u8(0);
  }
  finish() {
    return this.buf.slice(0, this.len);
  }
}


function tbcInstExtWords(op, sub, b) {
  if (op === 0x06) return (b + 3) >> 2;
  if (op === 0x07) return (sub + b + 3) >> 2;
  if (op === 0x19) return sub === 6 || sub === 7 ? 1 : 0;
  if (op === 0x20) return sub >= 6 && sub <= 12 ? 1 : 0;
  if (op === 0x21 || op === 0x22 || op === 0x26) return 1;
  if (op === 0x25) return (b + 3) >> 2;
  if (op === 0x27) return sub === 0 ? ((b * 3 + 3) >> 2) : sub === 1 ? ((b * 2 + 3) >> 2) : ((b * 3 + 2 + 3) >> 2);
  if (op === 0x28) return sub === 0 ? ((b * 2 + 3) >> 2) : sub === 2 ? 1 : 0;
  if (op === 0x2a || op === 0x2c || op === 0x2d) return 1;
  if (op === 0x2b || op === 0x2e) return (2 + 2 * b + 3) >> 2;
  return 0;
}

function optimizeWorkerRegisters(cw, allWorkers) {
  const pairs = cw.instPairs;
  const nWords = pairs.length >> 1;
  if (nWords === 0) return;

  const pcToIdx = new Int32Array(nWords).fill(-1);
  const insList = [];
  for (let wpc = 0; wpc < nWords; ) {
    const lo = pairs[wpc * 2];
    const hi = pairs[wpc * 2 + 1];
    const op = lo & 0xff;
    const sub = (lo >>> 8) & 0xff;
    const dst = (lo >>> 16) & 0xffff;
    const a = hi & 0xffff;
    const b = (hi >>> 16) & 0xffff;
    const extLen = tbcInstExtWords(op, sub, b);
    let extU16 = null;
    if (extLen > 0) {
      extU16 = new Uint16Array(extLen * 4);
      for (let e = 0; e < extLen; e++) {
        const elo = pairs[(wpc + 1 + e) * 2];
        const ehi = pairs[(wpc + 1 + e) * 2 + 1];
        extU16[e * 4] = elo & 0xffff;
        extU16[e * 4 + 1] = (elo >>> 16) & 0xffff;
        extU16[e * 4 + 2] = ehi & 0xffff;
        extU16[e * 4 + 3] = (ehi >>> 16) & 0xffff;
      }
    }
    const idx = insList.length;
    pcToIdx[wpc] = idx;
    const reads = [];
    const writes = [];
    let isCopy = false;
    const rd = (bk, r) => reads.push((bk << 16) | (r & 0xffff));
    const wr = (bk, r) => writes.push((bk << 16) | (r & 0xffff));

    switch (op) {
      case 0x05: // BRANCH
        rd(0, dst);
        break;
      case 0x06: // RETURN
        if (dst === 0 && sub !== TBC_TY.VOID) rd(bankForTbcType(sub), a);
        for (let ci = 0; ci < b; ci++) rd(bankForTbcType(cw.mutCapTys[ci]), extU16[ci]);
        break;
      case 0x07: // RETURN_AGG
        for (let fi = 0; fi < sub; fi++) rd(bankForTbcType(cw.aggDescs[fi].ty), extU16[fi]);
        for (let ci = 0; ci < b; ci++) rd(bankForTbcType(cw.mutCapTys[ci]), extU16[sub + ci]);
        break;
      case 0x08: // MOV_I32
        rd(0, a); wr(0, dst); isCopy = true;
        break;
      case 0x09: // MOV_F64
        if (sub === 0) { rd(1, a); wr(1, dst); isCopy = true; }
        else { rd(0, a); wr(1, dst); }
        break;
      case 0x0a: // MOV_PTR
        rd(sub + 2, a); wr(sub + 2, dst); isCopy = true;
        break;
      case 0x0b: // BOX_VAL
        rd(bankForTbcType(sub), a); wr(4, dst);
        break;
      case 0x0c: // CONST_I32
        wr(0, dst);
        break;
      case 0x0d: // CONST_F64
        wr(1, dst);
        break;
      case 0x0e: // CONST_SPECIAL
        wr((sub === 2 || sub === 6) ? 3 : sub === 3 ? 2 : 4, dst);
        break;
      case 0x0f: // CONST_STR
        wr(3, dst);
        break;
      case 0x10: // TO_BOOL
        rd(sub === 0 ? 0 : sub === 1 ? 1 : sub === 2 ? 3 : sub === 3 ? 2 : 4, a);
        wr(0, dst);
        break;
      case 0x11: // F64_TO_I32
        rd(1, a); wr(0, dst);
        break;
      case 0x12: // UNARY_I32
        rd(0, a); wr(0, dst);
        break;
      case 0x13: // UNARY_F64
        rd(1, a); wr(1, dst);
        break;
      case 0x14: // I32_WRAP
      case 0x15: // I32_OVF
      case 0x1a: // CMP_I32
        rd(0, a); rd(0, b); wr(0, dst);
        break;
      case 0x16: // BIT_OP
        rd(0, a); rd(0, b); wr(sub === 6 ? 1 : 0, dst);
        break;
      case 0x17: // F64_BIN
        rd(1, a); rd(1, b); wr(1, dst);
        break;
      case 0x18: // MATH
        if (sub === 0) { rd(0, a); wr(0, dst); }
        else if (sub >= 28) { rd(1, a); rd(1, b); wr(1, dst); }
        else { rd(1, a); wr(1, dst); }
        break;
      case 0x19: // PRED
        if (sub <= 3) { rd(1, a); wr(0, dst); }
        else if (sub === 4) { rd(2, a); wr(0, dst); }
        else if (sub === 5) { rd(4, a); wr(0, dst); }
        else if (sub === 6) { rd(3, a); wr(3, dst); }
        else { rd(4, a); wr(3, dst); }
        break;
      case 0x1b: // CMP_F64
        rd(1, a); rd(1, b); wr(0, dst);
        break;
      case 0x1c: // CMP_REF
        if (sub <= 5) { rd(3, a); rd(3, b); }
        else if (sub <= 7 || sub >= 22) { rd(3, a); }
        else if (sub <= 9 || sub === 18 || sub === 19) { rd(4, a); rd(4, b); }
        else if (sub <= 11 || sub === 16 || sub === 17 || sub === 20 || sub === 21) { rd(4, a); }
        else if (sub <= 13) { rd(2, a); rd(2, b); }
        else { rd(2, a); }
        wr(0, dst);
        break;
      case 0x1d: // GET_LEN
        rd(sub === 0 ? 2 : 3, a); wr(0, dst);
        break;
      case 0x1e: // SEQ_GET
        rd(2, a); rd(0, b);
        wr(sub === 0 ? 0 : sub === 1 ? 1 : (sub === 2 || sub === 3) ? 4 : (sub === 4 || sub === 21) ? 3 : 2, dst);
        break;
      case 0x1f: { // SEQ_SET
        const vbk = sub === 0 || sub === 5 || sub === 6 ? 0 : sub === 1 ? 1 : sub === 3 ? 3 : sub === 4 ? 2 : 4;
        rd(2, dst); rd(0, a); rd(vbk, b);
        break;
      }
      case 0x20: // STR_OP
        if (sub === 0 || sub === 21) { rd(3, a); rd(0, b); wr(0, dst); }
        else if (sub === 1 || sub === 2) { rd(3, a); rd(1, b); wr(0, dst); }
        else if (sub === 3) { rd(3, a); rd(1, b); wr(3, dst); }
        else if (sub === 4 || sub === 14 || sub === 16) { rd(0, a); wr(3, dst); }
        else if (sub === 15) { rd(1, a); wr(3, dst); }
        else if (sub === 17) { rd(3, a); wr(3, dst); }
        else if (sub === 5) { rd(3, a); rd(3, b); wr(3, dst); }
        else if (sub === 13) { rd(3, a); rd(0, b); wr(3, dst); }
        else if (sub === 18) { rd(0, a); rd(0, b); wr(3, dst); }
        else if (sub === 19) { rd(1, a); rd(0, b); wr(3, dst); }
        else if (sub === 20) { rd(2, a); rd(3, b); wr(3, dst); }
        else if (sub === 6 || sub === 7) {
          rd(3, a); rd(1, b);
          if (extU16[0] !== 0) rd(1, extU16[1]);
          wr(3, dst);
        } else {
          rd(3, a); rd(3, b);
          if (extU16[0] !== 0) rd(1, extU16[1]);
          wr(0, dst);
        }
        break;
      case 0x21: // GET_PROP
        rd(4, a); wr(bankForTbcType(sub), dst);
        break;
      case 0x22: // SET_PROP
        rd(4, dst); rd(bankForTbcType(sub), a);
        break;
      case 0x23: // SROA_LOAD
        wr(bankForTbcType(cw.sroaDescs[a].valTbcTy), dst);
        break;
      case 0x24: // SROA_STORE
        rd(bankForTbcType(cw.sroaDescs[dst].valTbcTy), a);
        break;
      case 0x25: { // CALL_WORKER
        const callee = allWorkers[a];
        for (let ix = 0; ix < b; ix++) rd(bankForTbcType(callee.paramDescs[ix].ty), extU16[ix]);
        if (sub !== 0) wr(bankForTbcType(callee.retTy), dst);
        break;
      }
      case 0x26: // CALL_CMP
        rd(0, a);
        rd(bankForTbcType(extU16[1]), b);
        rd(bankForTbcType(extU16[2]), extU16[0]);
        wr(1, dst);
        break;
      case 0x27: // OBJ_ALLOC
        if (sub === 0) {
          for (let fi = 0; fi < b; fi++) rd(bankForTbcType(extU16[b * 2 + fi]), extU16[b + fi]);
        } else if (sub === 1) {
          for (let fi = 0; fi < b; fi++) rd(bankForTbcType(extU16[b + fi]), extU16[fi]);
        } else {
          rd(4, extU16[0]);
          for (let fi = 0; fi < b; fi++) rd(bankForTbcType(extU16[2 + b * 2 + fi]), extU16[2 + b + fi]);
        }
        wr(4, dst);
        break;
      case 0x28: // ARR_ALLOC
        if (sub === 0) {
          for (let fi = 0; fi < b; fi++) rd(bankForTbcType(extU16[b + fi]), extU16[fi]);
        } else if (sub === 2) {
          rd(4, a);
        } else {
          rd(bankForTbcType(b & 0xff), a);
        }
        wr(2, dst);
        break;
      case 0x29: // NEW_TA
        rd(bankForTbcType(b), a);
        wr(2, dst);
        break;
      case 0x2a: // GUARD_PROTO
        rd(4, dst); rd(4, a);
        break;
      case 0x2b: // CALL_METHOD_KERNEL
      case 0x2e: // CALL_JS
        rd(4, a);
        if (extU16[0] === 0xffff) rd(4, extU16[1]);
        for (let ai = 0; ai < b; ai++) rd(bankForTbcType(extU16[3 + ai * 2]), extU16[2 + ai * 2]);
        if (sub !== 0) wr(bankForTbcType(sub), dst);
        break;
      case 0x2c: // COLLECTION_OP
        rd(4, a);
        rd(bankForTbcType(extU16[0]), b);
        if (sub === 5 || sub === 6) rd(bankForTbcType(extU16[1] & 0xff), extU16[2]);
        if (sub <= 2) wr(0, dst);
        else if (sub === 4 || sub === 6) wr(4, dst);
        else if (sub !== 3 && sub !== 5) wr(bankForTbcType(sub & 0x0f), dst);
        break;
      case 0x2d: // DYN_PROP
        if (sub === 0) {
          rd(4, dst);
          rd(bankForTbcType(extU16[1] & 0xff), a);
          rd(bankForTbcType((extU16[1] >>> 8) & 0xff), b);
        } else {
          rd(4, a);
          rd(bankForTbcType(extU16[1] & 0xff), b);
          wr(bankForTbcType(sub), dst);
        }
        break;
      default:
        break;
    }
    insList.push({ wordPc: wpc, extLen, op, sub, dst, a, b, extU16, reads, writes, isCopy });
    wpc += 1 + extLen;
  }

  const N = insList.length;
  if (N === 0) return;

  // Build Basic Blocks
  const isLeader = new Uint8Array(N + 1);
  isLeader[0] = 1;
  isLeader[N] = 1;
  for (let i = 0; i < N; i++) {
    const ins = insList[i];
    if (ins.op === 0x04) {
      const ti = pcToIdx[ins.dst];
      if (ti >= 0) isLeader[ti] = 1;
      isLeader[i + 1] = 1;
    } else if (ins.op === 0x05) {
      const ta = pcToIdx[ins.a], tb = pcToIdx[ins.b];
      if (ta >= 0) isLeader[ta] = 1;
      if (tb >= 0) isLeader[tb] = 1;
      isLeader[i + 1] = 1;
    } else if (ins.op === 0x06 || ins.op === 0x07 || ins.op === 0x03) {
      isLeader[i + 1] = 1;
    }
  }

  const bbs = [];
  const idxToBb = new Int32Array(N);
  for (let i = 0; i < N; ) {
    let e = i + 1;
    while (e < N && !isLeader[e]) e++;
    const bid = bbs.length;
    for (let k = i; k < e; k++) idxToBb[k] = bid;
    bbs.push({ sIdx: i, eIdx: e - 1, succs: [], preds: [] });
    i = e;
  }
  const nBB = bbs.length;
  for (let bi = 0; bi < nBB; bi++) {
    const last = insList[bbs[bi].eIdx];
    const addEdge = (toBi) => {
      if (toBi >= 0 && toBi < nBB) {
        if (!bbs[bi].succs.includes(toBi)) {
          bbs[bi].succs.push(toBi);
          bbs[toBi].preds.push(bi);
        }
      }
    };
    if (last.op === 0x04) {
      const ti = pcToIdx[last.dst];
      if (ti >= 0) addEdge(idxToBb[ti]);
    } else if (last.op === 0x05) {
      const ta = pcToIdx[last.a], tb = pcToIdx[last.b];
      if (ta >= 0) addEdge(idxToBb[ta]);
      if (tb >= 0) addEdge(idxToBb[tb]);
    } else if (last.op !== 0x06 && last.op !== 0x07 && last.op !== 0x03) {
      if (bi + 1 < nBB) addEdge(bi + 1);
    }
  }

  // Forward reachability + natural loop depth estimation
  const reach = new Uint8Array(nBB);
  const rpo = [];
  const dfsVis = new Uint8Array(nBB);
  const onStack = new Uint8Array(nBB);
  const loopDepth = new Int32Array(nBB);
  const backEdges = [];
  const dfs = (u) => {
    reach[u] = 1;
    dfsVis[u] = 1;
    onStack[u] = 1;
    for (const v of bbs[u].succs) {
      if (!dfsVis[v]) dfs(v);
      else if (onStack[v]) backEdges.push([u, v]);
    }
    onStack[u] = 0;
    rpo.push(u);
  };
  dfs(0);
  for (const [latch, hdr] of backEdges) {
    const body = new Uint8Array(nBB);
    body[hdr] = 1;
    const stk = [];
    if (!body[latch]) { body[latch] = 1; stk.push(latch); }
    while (stk.length > 0) {
      const x = stk.pop();
      for (const p of bbs[x].preds) {
        if (reach[p] && !body[p]) { body[p] = 1; stk.push(p); }
      }
    }
    for (let bi = 0; bi < nBB; bi++) {
      if (body[bi]) loopDepth[bi]++;
    }
  }

  // Per-bank Liveness + LSRA + Copy Coalescing + Hotness Permutation
  const finalMaps = [null, null, null, null, null];
  for (let bk = 0; bk < 5; bk++) {
    const V = cw.bankCounts[bk];
    if (V === 0) {
      finalMaps[bk] = new Int32Array(0);
      continue;
    }
    const W = (V + 31) >> 5;
    const use = Array.from({ length: nBB }, () => new Uint32Array(W));
    const def = Array.from({ length: nBB }, () => new Uint32Array(W));
    const liveIn = Array.from({ length: nBB }, () => new Uint32Array(W));
    const liveOut = Array.from({ length: nBB }, () => new Uint32Array(W));

    for (let bi = 0; bi < nBB; bi++) {
      if (!reach[bi]) continue;
      const uSet = use[bi], dSet = def[bi];
      for (let i = bbs[bi].sIdx; i <= bbs[bi].eIdx; i++) {
        const ins = insList[i];
        for (let k = 0; k < ins.reads.length; k++) {
          const opd = ins.reads[k];
          if ((opd >>> 16) === bk) {
            const r = opd & 0xffff;
            const wi = r >>> 5, m = 1 << (r & 31);
            if ((dSet[wi] & m) === 0) uSet[wi] |= m;
          }
        }
        for (let k = 0; k < ins.writes.length; k++) {
          const opd = ins.writes[k];
          if ((opd >>> 16) === bk) {
            const r = opd & 0xffff;
            dSet[r >>> 5] |= 1 << (r & 31);
          }
        }
      }
    }

    let changed = true;
    while (changed) {
      changed = false;
      for (let ri = 0; ri < rpo.length; ri++) {
        const bi = rpo[ri]; // rpo is post-order (bottom-up!)
        const lo = liveOut[bi], li = liveIn[bi], uSet = use[bi], dSet = def[bi];
        const succs = bbs[bi].succs;
        for (let w = 0; w < W; w++) {
          let outW = 0;
          for (let s = 0; s < succs.length; s++) outW |= liveIn[succs[s]][w];
          lo[w] = outW;
          const inW = (uSet[w] | (outW & ~dSet[w])) >>> 0;
          if (inW !== li[w]) {
            li[w] = inW;
            changed = true;
          }
        }
      }
    }

    const firstPos = new Int32Array(V).fill(0x3fffffff);
    const lastPos = new Int32Array(V).fill(-1);
    const weight = new Float64Array(V);
    const copyHintSrc = new Int32Array(V).fill(-1);

    for (const pd of cw.paramDescs) {
      if (bankForTbcType(pd.ty) === bk) {
        firstPos[pd.dstReg] = 0;
        if (lastPos[pd.dstReg] < 0) lastPos[pd.dstReg] = 0;
        weight[pd.dstReg] += 2;
      }
    }
    if (bk === 4) {
      for (const sd of cw.sroaDescs) {
        firstPos[sd.objReg] = 0;
        lastPos[sd.objReg] = 2 * N + 4;
        weight[sd.objReg] += 16;
      }
    }

    for (let bi = 0; bi < nBB; bi++) {
      if (!reach[bi]) continue;
      const sPos = 2 * bbs[bi].sIdx;
      const eOutPos = 2 * bbs[bi].eIdx + 3;
      const li = liveIn[bi], lo = liveOut[bi];
      for (let w = 0; w < W; w++) {
        let mIn = li[w];
        while (mIn !== 0) {
          const bit = 31 - Math.clz32(mIn & -mIn);
          const r = (w << 5) | bit;
          if (sPos < firstPos[r]) firstPos[r] = sPos;
          if (sPos > lastPos[r]) lastPos[r] = sPos;
          mIn &= mIn - 1;
        }
        let mOut = lo[w];
        while (mOut !== 0) {
          const bit = 31 - Math.clz32(mOut & -mOut);
          const r = (w << 5) | bit;
          if (eOutPos > lastPos[r]) lastPos[r] = eOutPos;
          mOut &= mOut - 1;
        }
      }
      const bw = Math.pow(8, Math.min(5, loopDepth[bi]));
      for (let i = bbs[bi].sIdx; i <= bbs[bi].eIdx; i++) {
        const ins = insList[i];
        const rPos = 2 * i + 1;
        const wPos = 2 * i + 2;
        for (let k = 0; k < ins.reads.length; k++) {
          const opd = ins.reads[k];
          if ((opd >>> 16) === bk) {
            const r = opd & 0xffff;
            if (rPos < firstPos[r]) firstPos[r] = rPos;
            if (rPos > lastPos[r]) lastPos[r] = rPos;
            weight[r] += bw;
          }
        }
        for (let k = 0; k < ins.writes.length; k++) {
          const opd = ins.writes[k];
          if ((opd >>> 16) === bk) {
            const r = opd & 0xffff;
            if (wPos < firstPos[r]) firstPos[r] = wPos;
            if (wPos > lastPos[r]) lastPos[r] = wPos;
            weight[r] += bw;
            if (ins.isCopy && firstPos[r] === wPos) {
              copyHintSrc[r] = ins.reads[0] & 0xffff;
            }
          }
        }
      }
    }

    const activeRegs = [];
    for (let r = 0; r < V; r++) {
      if (lastPos[r] >= 0) activeRegs.push(r);
    }
    activeRegs.sort((r1, r2) => firstPos[r1] - firstPos[r2] || r1 - r2);

    const virtToPhys = new Int32Array(V).fill(0);
    const slotEnd = [];
    for (let ai = 0; ai < activeRegs.length; ai++) {
      const r = activeRegs[ai];
      const st = firstPos[r], en = lastPos[r];
      let chosen = -1;
      const hint = copyHintSrc[r];
      if (hint >= 0 && lastPos[hint] >= 0) {
        const hp = virtToPhys[hint];
        if (hp >= 0 && hp < slotEnd.length && slotEnd[hp] < st) {
          chosen = hp;
        }
      }
      if (chosen < 0) {
        for (let p = 0; p < slotEnd.length; p++) {
          if (slotEnd[p] < st) {
            chosen = p;
            break;
          }
        }
      }
      if (chosen < 0) {
        chosen = slotEnd.length;
        slotEnd.push(en);
      } else {
        slotEnd[chosen] = en;
      }
      virtToPhys[r] = chosen;
    }

    const K = slotEnd.length;
    if (K === 0) {
      cw.bankCounts[bk] = 0;
      finalMaps[bk] = virtToPhys;
      continue;
    }
    const physWeight = new Float64Array(K);
    for (let ai = 0; ai < activeRegs.length; ai++) {
      const r = activeRegs[ai];
      physWeight[virtToPhys[r]] += weight[r];
    }
    const order = Array.from({ length: K }, (_, i) => i);
    order.sort((p1, p2) => physWeight[p2] - physWeight[p1] || p1 - p2);
    const perm = new Int32Array(K);
    for (let rank = 0; rank < K; rank++) perm[order[rank]] = rank;

    const fmap = new Int32Array(V);
    for (let ai = 0; ai < activeRegs.length; ai++) {
      const r = activeRegs[ai];
      fmap[r] = perm[virtToPhys[r]];
    }
    cw.bankCounts[bk] = K;
    finalMaps[bk] = fmap;
  }

  // Rewrite paramDescs & sroaDescs
  for (const pd of cw.paramDescs) {
    pd.dstReg = finalMaps[bankForTbcType(pd.ty)][pd.dstReg];
  }
  for (const sd of cw.sroaDescs) {
    sd.objReg = finalMaps[4][sd.objReg];
  }

  // Rewrite instructions & eliminate coalesced self-copies
  for (let i = 0; i < N; i++) {
    const ins = insList[i];
    if (!reach[idxToBb[i]]) {
      ins.op = 0x00;
      ins.sub = 0; ins.dst = 0; ins.a = 0; ins.b = 0; ins.extLen = 0; ins.extU16 = null;
      continue;
    }
    switch (ins.op) {
      case 0x05: // BRANCH
        ins.dst = finalMaps[0][ins.dst];
        break;
      case 0x06: // RETURN
        if (ins.dst === 0 && ins.sub !== TBC_TY.VOID) ins.a = finalMaps[bankForTbcType(ins.sub)][ins.a];
        for (let ci = 0; ci < ins.b; ci++) ins.extU16[ci] = finalMaps[bankForTbcType(cw.mutCapTys[ci])][ins.extU16[ci]];
        break;
      case 0x07: // RETURN_AGG
        for (let fi = 0; fi < ins.sub; fi++) ins.extU16[fi] = finalMaps[bankForTbcType(cw.aggDescs[fi].ty)][ins.extU16[fi]];
        for (let ci = 0; ci < ins.b; ci++) ins.extU16[ins.sub + ci] = finalMaps[bankForTbcType(cw.mutCapTys[ci])][ins.extU16[ins.sub + ci]];
        break;
      case 0x08: // MOV_I32
        ins.a = finalMaps[0][ins.a]; ins.dst = finalMaps[0][ins.dst];
        if (ins.a === ins.dst) ins.op = 0x00;
        break;
      case 0x09: // MOV_F64
        if (ins.sub === 0) {
          ins.a = finalMaps[1][ins.a]; ins.dst = finalMaps[1][ins.dst];
          if (ins.a === ins.dst) ins.op = 0x00;
        } else {
          ins.a = finalMaps[0][ins.a]; ins.dst = finalMaps[1][ins.dst];
        }
        break;
      case 0x0a: { // MOV_PTR
        const bk = ins.sub + 2;
        ins.a = finalMaps[bk][ins.a]; ins.dst = finalMaps[bk][ins.dst];
        if (ins.a === ins.dst) ins.op = 0x00;
        break;
      }
      case 0x0b: // BOX_VAL
        ins.a = finalMaps[bankForTbcType(ins.sub)][ins.a]; ins.dst = finalMaps[4][ins.dst];
        break;
      case 0x0c: // CONST_I32
        ins.dst = finalMaps[0][ins.dst];
        break;
      case 0x0d: // CONST_F64
        ins.dst = finalMaps[1][ins.dst];
        break;
      case 0x0e: // CONST_SPECIAL
        ins.dst = finalMaps[(ins.sub === 2 || ins.sub === 6) ? 3 : ins.sub === 3 ? 2 : 4][ins.dst];
        break;
      case 0x0f: // CONST_STR
        ins.dst = finalMaps[3][ins.dst];
        break;
      case 0x10: // TO_BOOL
        ins.a = finalMaps[ins.sub === 0 ? 0 : ins.sub === 1 ? 1 : ins.sub === 2 ? 3 : ins.sub === 3 ? 2 : 4][ins.a];
        ins.dst = finalMaps[0][ins.dst];
        break;
      case 0x11: // F64_TO_I32
        ins.a = finalMaps[1][ins.a]; ins.dst = finalMaps[0][ins.dst];
        break;
      case 0x12: // UNARY_I32
        ins.a = finalMaps[0][ins.a]; ins.dst = finalMaps[0][ins.dst];
        break;
      case 0x13: // UNARY_F64
        ins.a = finalMaps[1][ins.a]; ins.dst = finalMaps[1][ins.dst];
        break;
      case 0x14:
      case 0x15:
      case 0x1a:
        ins.a = finalMaps[0][ins.a]; ins.b = finalMaps[0][ins.b]; ins.dst = finalMaps[0][ins.dst];
        break;
      case 0x16: // BIT_OP
        ins.a = finalMaps[0][ins.a]; ins.b = finalMaps[0][ins.b];
        ins.dst = finalMaps[ins.sub === 6 ? 1 : 0][ins.dst];
        break;
      case 0x17: // F64_BIN
        ins.a = finalMaps[1][ins.a]; ins.b = finalMaps[1][ins.b]; ins.dst = finalMaps[1][ins.dst];
        break;
      case 0x18: // MATH
        if (ins.sub === 0) { ins.a = finalMaps[0][ins.a]; ins.dst = finalMaps[0][ins.dst]; }
        else if (ins.sub >= 28) { ins.a = finalMaps[1][ins.a]; ins.b = finalMaps[1][ins.b]; ins.dst = finalMaps[1][ins.dst]; }
        else { ins.a = finalMaps[1][ins.a]; ins.dst = finalMaps[1][ins.dst]; }
        break;
      case 0x19: // PRED
        if (ins.sub <= 3) { ins.a = finalMaps[1][ins.a]; ins.dst = finalMaps[0][ins.dst]; }
        else if (ins.sub === 4) { ins.a = finalMaps[2][ins.a]; ins.dst = finalMaps[0][ins.dst]; }
        else if (ins.sub === 5) { ins.a = finalMaps[4][ins.a]; ins.dst = finalMaps[0][ins.dst]; }
        else if (ins.sub === 6) { ins.a = finalMaps[3][ins.a]; ins.dst = finalMaps[3][ins.dst]; }
        else { ins.a = finalMaps[4][ins.a]; ins.dst = finalMaps[3][ins.dst]; }
        break;
      case 0x1b: // CMP_F64
        ins.a = finalMaps[1][ins.a]; ins.b = finalMaps[1][ins.b]; ins.dst = finalMaps[0][ins.dst];
        break;
      case 0x1c: // CMP_REF
        if (ins.sub <= 5) { ins.a = finalMaps[3][ins.a]; ins.b = finalMaps[3][ins.b]; }
        else if (ins.sub <= 7 || ins.sub >= 22) { ins.a = finalMaps[3][ins.a]; }
        else if (ins.sub <= 9 || ins.sub === 18 || ins.sub === 19) { ins.a = finalMaps[4][ins.a]; ins.b = finalMaps[4][ins.b]; }
        else if (ins.sub <= 11 || ins.sub === 16 || ins.sub === 17 || ins.sub === 20 || ins.sub === 21) { ins.a = finalMaps[4][ins.a]; }
        else if (ins.sub <= 13) { ins.a = finalMaps[2][ins.a]; ins.b = finalMaps[2][ins.b]; }
        else { ins.a = finalMaps[2][ins.a]; }
        ins.dst = finalMaps[0][ins.dst];
        break;
      case 0x1d: // GET_LEN
        ins.a = finalMaps[ins.sub === 0 ? 2 : 3][ins.a]; ins.dst = finalMaps[0][ins.dst];
        break;
      case 0x1e: // SEQ_GET
        ins.a = finalMaps[2][ins.a]; ins.b = finalMaps[0][ins.b];
        ins.dst = finalMaps[ins.sub === 0 ? 0 : ins.sub === 1 ? 1 : (ins.sub === 2 || ins.sub === 3) ? 4 : (ins.sub === 4 || ins.sub === 21) ? 3 : 2][ins.dst];
        break;
      case 0x1f: { // SEQ_SET
        const vbk = ins.sub === 0 || ins.sub === 5 || ins.sub === 6 ? 0 : ins.sub === 1 ? 1 : ins.sub === 3 ? 3 : ins.sub === 4 ? 2 : 4;
        ins.dst = finalMaps[2][ins.dst]; ins.a = finalMaps[0][ins.a];
        ins.b = finalMaps[vbk][ins.b];
        break;
      }
      case 0x20: // STR_OP
        if (ins.sub === 0 || ins.sub === 21) { ins.a = finalMaps[3][ins.a]; ins.b = finalMaps[0][ins.b]; ins.dst = finalMaps[0][ins.dst]; }
        else if (ins.sub === 1 || ins.sub === 2) { ins.a = finalMaps[3][ins.a]; ins.b = finalMaps[1][ins.b]; ins.dst = finalMaps[0][ins.dst]; }
        else if (ins.sub === 3) { ins.a = finalMaps[3][ins.a]; ins.b = finalMaps[1][ins.b]; ins.dst = finalMaps[3][ins.dst]; }
        else if (ins.sub === 4 || ins.sub === 14 || ins.sub === 16) { ins.a = finalMaps[0][ins.a]; ins.dst = finalMaps[3][ins.dst]; }
        else if (ins.sub === 15) { ins.a = finalMaps[1][ins.a]; ins.dst = finalMaps[3][ins.dst]; }
        else if (ins.sub === 17) { ins.a = finalMaps[3][ins.a]; ins.dst = finalMaps[3][ins.dst]; }
        else if (ins.sub === 5) { ins.a = finalMaps[3][ins.a]; ins.b = finalMaps[3][ins.b]; ins.dst = finalMaps[3][ins.dst]; }
        else if (ins.sub === 13) { ins.a = finalMaps[3][ins.a]; ins.b = finalMaps[0][ins.b]; ins.dst = finalMaps[3][ins.dst]; }
        else if (ins.sub === 18) { ins.a = finalMaps[0][ins.a]; ins.b = finalMaps[0][ins.b]; ins.dst = finalMaps[3][ins.dst]; }
        else if (ins.sub === 19) { ins.a = finalMaps[1][ins.a]; ins.b = finalMaps[0][ins.b]; ins.dst = finalMaps[3][ins.dst]; }
        else if (ins.sub === 20) { ins.a = finalMaps[2][ins.a]; ins.b = finalMaps[3][ins.b]; ins.dst = finalMaps[3][ins.dst]; }
        else if (ins.sub === 6 || ins.sub === 7) {
          ins.a = finalMaps[3][ins.a]; ins.b = finalMaps[1][ins.b];
          if (ins.extU16[0] !== 0) ins.extU16[1] = finalMaps[1][ins.extU16[1]];
          ins.dst = finalMaps[3][ins.dst];
        } else {
          ins.a = finalMaps[3][ins.a]; ins.b = finalMaps[3][ins.b];
          if (ins.extU16[0] !== 0) ins.extU16[1] = finalMaps[1][ins.extU16[1]];
          ins.dst = finalMaps[0][ins.dst];
        }
        break;
      case 0x21: // GET_PROP
        ins.a = finalMaps[4][ins.a]; ins.dst = finalMaps[bankForTbcType(ins.sub)][ins.dst];
        break;
      case 0x22: // SET_PROP
        ins.dst = finalMaps[4][ins.dst]; ins.a = finalMaps[bankForTbcType(ins.sub)][ins.a];
        break;
      case 0x23: // SROA_LOAD
        ins.dst = finalMaps[bankForTbcType(cw.sroaDescs[ins.a].valTbcTy)][ins.dst];
        break;
      case 0x24: // SROA_STORE
        ins.a = finalMaps[bankForTbcType(cw.sroaDescs[ins.dst].valTbcTy)][ins.a];
        break;
      case 0x25: { // CALL_WORKER
        const callee = allWorkers[ins.a];
        for (let ix = 0; ix < ins.b; ix++) ins.extU16[ix] = finalMaps[bankForTbcType(callee.paramDescs[ix].ty)][ins.extU16[ix]];
        if (ins.sub !== 0) ins.dst = finalMaps[bankForTbcType(callee.retTy)][ins.dst];
        break;
      }
      case 0x26: // CALL_CMP
        ins.a = finalMaps[0][ins.a];
        ins.b = finalMaps[bankForTbcType(ins.extU16[1])][ins.b];
        ins.extU16[0] = finalMaps[bankForTbcType(ins.extU16[2])][ins.extU16[0]];
        ins.dst = finalMaps[1][ins.dst];
        break;
      case 0x27: // OBJ_ALLOC
        if (ins.sub === 0) {
          for (let fi = 0; fi < ins.b; fi++) {
            ins.extU16[ins.b + fi] = finalMaps[bankForTbcType(ins.extU16[ins.b * 2 + fi])][ins.extU16[ins.b + fi]];
          }
        } else if (ins.sub === 1) {
          for (let fi = 0; fi < ins.b; fi++) {
            ins.extU16[fi] = finalMaps[bankForTbcType(ins.extU16[ins.b + fi])][ins.extU16[fi]];
          }
        } else {
          ins.extU16[0] = finalMaps[4][ins.extU16[0]];
          for (let fi = 0; fi < ins.b; fi++) {
            ins.extU16[2 + ins.b + fi] = finalMaps[bankForTbcType(ins.extU16[2 + ins.b * 2 + fi])][ins.extU16[2 + ins.b + fi]];
          }
        }
        ins.dst = finalMaps[4][ins.dst];
        break;
      case 0x28: // ARR_ALLOC
        if (ins.sub === 0) {
          for (let fi = 0; fi < ins.b; fi++) {
            ins.extU16[fi] = finalMaps[bankForTbcType(ins.extU16[ins.b + fi])][ins.extU16[fi]];
          }
        } else if (ins.sub === 2) {
          ins.a = finalMaps[4][ins.a];
        } else {
          ins.a = finalMaps[bankForTbcType(ins.b & 0xff)][ins.a];
        }
        ins.dst = finalMaps[2][ins.dst];
        break;
      case 0x29: // NEW_TA
        ins.a = finalMaps[bankForTbcType(ins.b)][ins.a];
        ins.dst = finalMaps[2][ins.dst];
        break;
      case 0x2a: // GUARD_PROTO
        ins.dst = finalMaps[4][ins.dst];
        ins.a = finalMaps[4][ins.a];
        break;
      case 0x2b: // CALL_METHOD_KERNEL
      case 0x2e: // CALL_JS
        ins.a = finalMaps[4][ins.a];
        if (ins.extU16[0] === 0xffff) ins.extU16[1] = finalMaps[4][ins.extU16[1]];
        for (let ai = 0; ai < ins.b; ai++) {
          ins.extU16[2 + ai * 2] = finalMaps[bankForTbcType(ins.extU16[3 + ai * 2])][ins.extU16[2 + ai * 2]];
        }
        if (ins.sub !== 0) ins.dst = finalMaps[bankForTbcType(ins.sub)][ins.dst];
        break;
      case 0x2c: // COLLECTION_OP
        ins.a = finalMaps[4][ins.a];
        ins.b = finalMaps[bankForTbcType(ins.extU16[0])][ins.b];
        if (ins.sub === 5 || ins.sub === 6) {
          ins.extU16[2] = finalMaps[bankForTbcType(ins.extU16[1] & 0xff)][ins.extU16[2]];
        }
        if (ins.sub <= 2) ins.dst = finalMaps[0][ins.dst];
        else if (ins.sub === 4 || ins.sub === 6) ins.dst = finalMaps[4][ins.dst];
        else if (ins.sub !== 3 && ins.sub !== 5) ins.dst = finalMaps[bankForTbcType(ins.sub & 0x0f)][ins.dst];
        break;
      case 0x2d: // DYN_PROP
        if (ins.sub === 0) {
          ins.dst = finalMaps[4][ins.dst];
          ins.a = finalMaps[bankForTbcType(ins.extU16[1] & 0xff)][ins.a];
          ins.b = finalMaps[bankForTbcType((ins.extU16[1] >>> 8) & 0xff)][ins.b];
        } else {
          ins.a = finalMaps[4][ins.a];
          ins.b = finalMaps[bankForTbcType(ins.extU16[1] & 0xff)][ins.b];
          ins.dst = finalMaps[bankForTbcType(ins.sub)][ins.dst];
        }
        break;
      default:
        break;
    }
  }

  // Strip NOPs and re-pack instPairs (updating JUMP/BRANCH word PCs)
  const oldToNewPc = new Int32Array(nWords + 1);
  let newCur = 0;
  for (let i = 0; i < N; i++) {
    const ins = insList[i];
    oldToNewPc[ins.wordPc] = newCur;
    if (ins.op !== 0x00) newCur += 1 + ins.extLen;
  }
  oldToNewPc[nWords] = newCur;
  if (newCur === 0) {
    // Keep at least 1 DEOPT if everything was unreachable
    cw.instPairs = [0x03, 0];
    return;
  }
  const outPairs = [];
  for (let i = 0; i < N; i++) {
    const ins = insList[i];
    if (ins.op === 0x00) continue;
    let dst = ins.dst, a = ins.a, b = ins.b;
    if (ins.op === 0x04) {
      dst = oldToNewPc[dst];
      // wordPc targets already include NOP removal
    } else if (ins.op === 0x05) {
      a = oldToNewPc[a];
      b = oldToNewPc[b];
    }
    const lo = ((ins.op & 0xff) | ((ins.sub & 0xff) << 8) | ((dst & 0xffff) << 16)) >>> 0;
    const hi = ((a & 0xffff) | ((b & 0xffff) << 16)) >>> 0;
    outPairs.push(lo, hi);
    if (ins.extLen > 0) {
      for (let e = 0; e < ins.extLen; e++) {
        const w0 = ins.extU16[e * 4], w1 = ins.extU16[e * 4 + 1];
        const w2 = ins.extU16[e * 4 + 2], w3 = ins.extU16[e * 4 + 3];
        outPairs.push(((w0 & 0xffff) | ((w1 & 0xffff) << 16)) >>> 0, ((w2 & 0xffff) | ((w3 & 0xffff) << 16)) >>> 0);
      }
    }
  }
  cw.instPairs = outPairs;
}

export function generateTbcBinary(allKernels, atomSet, allRawWorkers, globalStrPool, allCmpEntries, helpers) {
  if (!allKernels || allKernels.length === 0) return null;
  const { selectSroaProperties, computeLoopBodyWeight, computeStraightLineWork, computeNonLoopWork, hasAnyLoopHeader } = helpers;

  // 1. Pre-scan workers & kernels to collect all referenced atoms and float64 constants
  const f64Map = new Map(); // Object.is-safe key -> index
  const f64List = [];
  const internF64 = (val) => {
    const key = Object.is(val, -0) ? "-0" : Number.isNaN(val) ? "NaN" : String(val);
    let idx = f64Map.get(key);
    if (idx === undefined) {
      idx = f64List.length;
      f64Map.set(key, idx);
      f64List.push(val);
    }
    return idx;
  };
  internF64(0.0);

  const workerMetaList = [];
  const uidToWorkerIdx = new Map();
  for (let wi = 0; wi < allRawWorkers.length; wi++) {
    const rw = allRawWorkers[wi];
    uidToWorkerIdx.set(rw.uid, wi);
    const sroaMap = selectSroaProperties(rw.bld.fn, rw.c2cTargetMap.sigs);
    for (const sr of sroaMap.values()) atomSet.add(sr.prop);
    for (const b of rw.bld.fn.blocks) {
      for (const ins of b.instrs) {
        if (ins.dead) continue;
        if ((ins.op === "GetProp" || ins.op === "SetProp") && !sroaMap.has(`${ins.args[0]}:${ins.extra.prop}`)) {
          atomSet.add(ins.extra.prop);
        }
        if (ins.op === "ReturnAgg" && !rw.sig.aggMeta.isTuple) {
          for (const k of rw.sig.aggMeta.keys) atomSet.add(k);
        }
        if (ins.op === "ObjAlloc" && !ins.extra.isTuple) {
          for (const k of ins.extra.keys) atomSet.add(k);
        }
        if (ins.op === "GuardProto" && ins.extra.method) {
          atomSet.add(ins.extra.method);
        }
        if (ins.op === "CallMethodKernel" && !ins.extra.isPrivateFn && ins.extra.prop) {
          atomSet.add(ins.extra.prop);
        }
        if (ins.op === "CallJS" && ins.extra.isPropCall && ins.extra.prop) {
          atomSet.add(ins.extra.prop);
        }
      }
    }
    workerMetaList.push({ rw, sroaMap });
  }

  // Compact static string pool strictly to strings referenced by surviving workers/kernels
  const oldIdToStr = new Map();
  for (const [sVal, sId] of globalStrPool.entries()) oldIdToStr.set(sId, sVal);
  const liveStrPool = new Map();
  const internLiveStr = (sVal) => {
    let id = liveStrPool.get(sVal);
    if (id === undefined) {
      id = liveStrPool.size;
      liveStrPool.set(sVal, id);
    }
    return id;
  };
  const internOldStrId = (oldId) => internLiveStr(oldIdToStr.get(oldId) ?? "");

  const atomList = ["length", ...[...atomSet].filter((a) => a !== "length").sort()];
  const atomToIdx = new Map();
  atomList.forEach((a, i) => atomToIdx.set(a, i));

  // 2. Compile each worker into flat 64-bit register bytecode
  const compiledWorkers = [];
  for (let wi = 0; wi < workerMetaList.length; wi++) {
    const { rw, sroaMap } = workerMetaList[wi];
    const bld = rw.bld;
    const fn = bld.fn;
    const sig = rw.sig;
    const mutCapTypes = rw.mutCapTypes || [];
    const c2cTargetMap = rw.c2cTargetMap;

    const bankCounts = [0, 0, 0, 0, 0];
    const valSlot = new Map(); // SSA instr id -> slot in its bank
    const valTbcTy = new Map(); // SSA instr id -> TBC_TY_*

    const allocSlot = (tbcTy) => {
      const bk = bankForTbcType(tbcTy);
      return bankCounts[bk]++;
    };
    const assignInstrSlot = (ins) => {
      const tbcTy = mapTbcType(ins.type);
      valTbcTy.set(ins.id, tbcTy);
      const sl = allocSlot(tbcTy);
      valSlot.set(ins.id, sl);
      return sl;
    };

    // Pre-allocate Param slots first
    const paramDescs = sig.paramTypes.map((pt) => ({ ty: mapTbcType(pt), dstReg: 0 }));
    const seenParams = new Set();
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (!ins.dead && ins.op === "Param") {
          const sl = assignInstrSlot(ins);
          paramDescs[ins.extra.index] = { ty: mapTbcType(ins.type), dstReg: sl };
          seenParams.add(ins.extra.index);
        }
      }
    }
    for (let pi = 0; pi < paramDescs.length; pi++) {
      if (!seenParams.has(pi)) {
        paramDescs[pi].dstReg = allocSlot(paramDescs[pi].ty);
      }
    }

    // Allocate slots for Phis and value-producing instructions
    let picCounter = 0;
    let shapeIcCounter = 0;
    const sroaList = [];
    const sroaKeyToIdx = new Map();
    for (const [key, sr] of sroaMap.entries()) {
      const sIdx = sroaList.length;
      const picIdx = picCounter++;
      sroaKeyToIdx.set(key, { sIdx, picIdx, sr });
      sroaList.push({
        objId: sr.objId,
        atomIdx: atomToIdx.get(sr.prop),
        valTbcTy: mapTbcType(sr.valType),
        picIdx,
      });
    }

    for (const b of fn.blocks) {
      for (const phi of b.phis) {
        if (!phi.dead) assignInstrSlot(phi);
      }
      for (const ins of b.instrs) {
        if (ins.dead) continue;
        if (
          ins.op === "Param" ||
          ins.op === "Jump" ||
          ins.op === "Branch" ||
          ins.op === "Return" ||
          ins.op === "ReturnAgg" ||
          ins.op === "Deopt" ||
          ins.op === "SetElem" ||
          ins.op === "SetProp" ||
          ins.op === "SetDynProp" ||
          ins.op === "AssertStdIter" ||
          ins.op === "GuardProto" ||
          (ins.op === "CallMethodKernel" && ins.type === TBC_VOID_UNDEF) ||
          (ins.op === "CallJS" && ins.type === TBC_VOID_UNDEF) ||
          ((ins.op === "CollectionAdd" || ins.op === "CollectionSet") && ins.type === TBC_VOID_UNDEF) ||
          (ins.op === "CallSelf" && sig.retType === TBC_VOID_UNDEF) ||
          (ins.op === "CallDirect" && c2cTargetMap.sigs.get(ins.extra.callee)?.retType === TBC_VOID_UNDEF)
        ) {
          continue;
        }
        assignInstrSlot(ins);
      }
    }

    // Encode instructions as pairs of 32-bit unsigned ints [lo32, hi32]
    const instPairs = []; // length = 2 * word_pc
    const jumpPatches = []; // { wordPc, blockId }
    const branchPatches = []; // { wordPc, trueTarget, falseTarget } (target is { kind:'block', id } or { kind:'pc', pc })
    const blockStartPc = new Map();

    const curPc = () => instPairs.length >> 1;
    const emitInst = (op, sub, dst, a, b) => {
      const lo = ((op & 0xff) | ((sub & 0xff) << 8) | ((dst & 0xffff) << 16)) >>> 0;
      const hi = ((a & 0xffff) | ((b & 0xffff) << 16)) >>> 0;
      instPairs.push(lo, hi);
    };
    const emitExt4 = (w0, w1, w2, w3) => {
      const lo = ((w0 & 0xffff) | ((w1 & 0xffff) << 16)) >>> 0;
      const hi = ((w2 & 0xffff) | ((w3 & 0xffff) << 16)) >>> 0;
      instPairs.push(lo, hi);
    };
    const emitExtU16List = (list) => {
      for (let i = 0; i < list.length; i += 4) {
        emitExt4(list[i] || 0, list[i + 1] || 0, list[i + 2] || 0, list[i + 3] || 0);
      }
    };

    const emitConstI32To = (dstSlot, val, isCmpId = false) => {
      const u = val >>> 0;
      emitInst(TBC_OP.CONST_I32, isCmpId ? 1 : 0, dstSlot, u & 0xffff, (u >>> 16) & 0xffff);
    };

    const ensureI32 = (vid) => {
      const ins = fn.instrById.get(vid);
      const ty = ins?.type;
      if (!ins || ty === TypeKind.INT32 || ty === TypeKind.BOOL || ty === TBC_CMP_FN_TYPE) {
        return valSlot.get(vid) ?? 0;
      }
      const tmp = allocSlot(TBC_TY.I32);
      emitInst(TBC_OP.F64_TO_I32, 0, tmp, valSlot.get(vid), 0);
      return tmp;
    };

    const ensureExactIdxI32 = (vid) => {
      const ins = fn.instrById.get(vid);
      if (!ins || ins.type === TypeKind.INT32) return valSlot.get(vid) ?? 0;
      const tmp = allocSlot(TBC_TY.I32);
      emitInst(TBC_OP.F64_TO_I32, 1, tmp, valSlot.get(vid), 0);
      return tmp;
    };

    const ensureF64 = (vid) => {
      const ins = fn.instrById.get(vid);
      const ty = ins?.type;
      if (!ins || ty === TypeKind.FLOAT64) return valSlot.get(vid) ?? 0;
      const tmp = allocSlot(TBC_TY.F64);
      if (ty === TypeKind.INT32 || ty === TypeKind.BOOL) {
        emitInst(TBC_OP.MOV_F64, 1, tmp, valSlot.get(vid), 0);
      } else {
        emitInst(TBC_OP.CONST_F64, 0, tmp, internF64(0.0), 0);
      }
      return tmp;
    };

    const ensureNonNullStr = (vid, dstHint = -1) => {
      const ins = fn.instrById.get(vid);
      const ty = ins?.type;
      const outReg = dstHint >= 0 ? dstHint : allocSlot(TBC_TY.STR);
      if (ty === TBC_STR_TYPE) {
        if (ins?.op === "ConstStr" || ins?.op === "ToStr" || ins?.op === "StrFromCharCode" || ins?.op === "StrSlice" || ins?.op === "StrSubstring") {
          if (dstHint >= 0) emitMoveSlot(TBC_TY.STR, dstHint, valSlot.get(vid));
          else return valSlot.get(vid);
          return dstHint;
        }
        emitInst(TBC_OP.STR_OP, 17, outReg, valSlot.get(vid), 0);
        return outReg;
      }
      if (ty === TBC_NULL_TYPE) {
        const zTmp = allocSlot(TBC_TY.STR);
        emitInst(TBC_OP.CONST_SPECIAL, ins?.extra?.isUndef ? 6 : 2, zTmp, 0, 0);
        emitInst(TBC_OP.STR_OP, 17, outReg, zTmp, 0);
        return outReg;
      }
      if (ty === TypeKind.BOOL) {
        emitInst(TBC_OP.STR_OP, 16, outReg, ensureI32(vid), 0);
        return outReg;
      }
      if (ty === TypeKind.INT32) {
        emitInst(TBC_OP.STR_OP, 14, outReg, ensureI32(vid), 0);
        return outReg;
      }
      emitInst(TBC_OP.STR_OP, 15, outReg, ensureF64(vid), 0);
      return outReg;
    };

    const ensureBoolI32 = (vid) => {
      const ins = fn.instrById.get(vid);
      const ty = ins?.type;
      const src = valSlot.get(vid) ?? 0;
      if (!ins || ty === TypeKind.BOOL) return src;
      const tmp = allocSlot(TBC_TY.I32);
      if (ty === TypeKind.INT32 || ty === TBC_CMP_FN_TYPE) emitInst(TBC_OP.TO_BOOL, 0, tmp, src, 0);
      else if (ty === TypeKind.FLOAT64) emitInst(TBC_OP.TO_BOOL, 1, tmp, src, 0);
      else if (ty === TBC_STR_TYPE) emitInst(TBC_OP.TO_BOOL, 2, tmp, src, 0);
      else if (ty === TBC_SEQ_TYPE) emitInst(TBC_OP.TO_BOOL, 3, tmp, src, 0);
      else if (ty === TypeKind.PLAIN_OBJ) emitInst(TBC_OP.TO_BOOL, 4, tmp, src, 0);
      else if (ty === TBC_BOXED_ELEM) emitInst(TBC_OP.TO_BOOL, 5, tmp, src, 0);
      else emitConstI32To(tmp, 0, false);
      return tmp;
    };

    const emitMoveSlot = (tbcTy, dstReg, srcReg) => {
      if (dstReg === srcReg) return;
      const bk = bankForTbcType(tbcTy);
      if (bk === 0) emitInst(TBC_OP.MOV_I32, 0, dstReg, srcReg, 0);
      else if (bk === 1) emitInst(TBC_OP.MOV_F64, 0, dstReg, srcReg, 0);
      else if (bk === 2) emitInst(TBC_OP.MOV_PTR, 0, dstReg, srcReg, 0);
      else if (bk === 3) emitInst(TBC_OP.MOV_PTR, 1, dstReg, srcReg, 0);
      else emitInst(TBC_OP.MOV_PTR, 2, dstReg, srcReg, 0);
    };

    const emitCoerceVidToReg = (srcVid, sTy, dstReg, dTy) => {
      const srcReg = valSlot.get(srcVid) ?? 0;
      const sTbc = mapTbcType(sTy);
      const dTbc = mapTbcType(dTy);
      if (dTy === TypeKind.FLOAT64 && (sTy === TypeKind.INT32 || sTy === TypeKind.BOOL)) {
        emitInst(TBC_OP.MOV_F64, 1, dstReg, srcReg, 0);
        return;
      }
      if (dTy === TypeKind.INT32 && sTy === TypeKind.FLOAT64) {
        emitInst(TBC_OP.F64_TO_I32, 0, dstReg, srcReg, 0);
        return;
      }
      if (dTy === TypeKind.PLAIN_OBJ && sTy === TBC_NULL_TYPE) {
        emitInst(TBC_OP.CONST_SPECIAL, fn.instrById.get(srcVid)?.extra?.isUndef ? 1 : 0, dstReg, 0, 0);
        return;
      }
      if (dTy === TBC_STR_TYPE && sTy === TBC_NULL_TYPE) {
        emitInst(TBC_OP.CONST_SPECIAL, fn.instrById.get(srcVid)?.extra?.isUndef ? 6 : 2, dstReg, 0, 0);
        return;
      }
      if (dTy === TBC_SEQ_TYPE && sTy === TBC_NULL_TYPE) {
        emitInst(TBC_OP.CONST_SPECIAL, 3, dstReg, 0, 0);
        return;
      }
      if (dTy === TBC_BOXED_ELEM && sTy === TBC_NULL_TYPE) {
        emitInst(TBC_OP.CONST_SPECIAL, fn.instrById.get(srcVid)?.extra?.isUndef ? 1 : 0, dstReg, 0, 0);
        return;
      }
      if (dTy === TBC_BOXED_ELEM && sTy !== TBC_BOXED_ELEM && sTy !== TypeKind.PLAIN_OBJ && sTy !== TBC_NULL_TYPE) {
        emitInst(TBC_OP.BOX_VAL, sTbc, dstReg, srcReg, 0);
        return;
      }
      emitMoveSlot(dTbc, dstReg, srcReg);
    };

    const coerceVidAsNewOrExistingReg = (srcVid, sTy, dTy) => {
      const dTbc = mapTbcType(dTy);
      const sTbc = mapTbcType(sTy);
      if (
        sTy === dTy ||
        (bankForTbcType(sTbc) === bankForTbcType(dTbc) &&
          !(dTy === TBC_STR_TYPE && sTy === TBC_NULL_TYPE) &&
          !(dTy === TBC_SEQ_TYPE && sTy === TBC_NULL_TYPE) &&
          !(dTy === TBC_BOXED_ELEM && sTy === TBC_NULL_TYPE))
      ) {
        return valSlot.get(srcVid) ?? 0;
      }
      const tmp = allocSlot(dTbc);
      emitCoerceVidToReg(srcVid, sTy, tmp, dTy);
      return tmp;
    };

    const collectPhiCopies = (fromId, toBlk) => {
      const cps = [];
      for (const p of toBlk.phis) {
        if (p.dead) continue;
        const s = p.extra.incomings.get(fromId);
        if (s === undefined || s === p.id) continue;
        cps.push({
          dstVid: p.id,
          srcVid: s,
          dstReg: valSlot.get(p.id),
          srcReg: valSlot.get(s),
          dTy: p.type,
          sTy: fn.instrById.get(s)?.type || p.type,
          dTbc: mapTbcType(p.type),
        });
      }
      return cps;
    };

    const emitPhiCopies = (cps) => {
      if (cps.length === 0) return;
      // Parallel copy safe lowering: stage any destination read by a later copy into a fresh temp
      const staged = [];
      for (let i = 0; i < cps.length; i++) {
        const c = cps[i];
        const dBank = bankForTbcType(c.dTbc);
        let readLater = false;
        for (let j = i + 1; j < cps.length; j++) {
          const sBankJ = bankForTbcType(mapTbcType(cps[j].sTy));
          if (sBankJ === dBank && cps[j].srcReg === c.dstReg) {
            readLater = true;
            break;
          }
        }
        if (readLater) {
          const tmp = allocSlot(c.dTbc);
          emitCoerceVidToReg(c.srcVid, c.sTy, tmp, c.dTy);
          staged.push({ tbcTy: c.dTbc, dstReg: c.dstReg, tmpReg: tmp });
        } else {
          emitCoerceVidToReg(c.srcVid, c.sTy, c.dstReg, c.dTy);
        }
      }
      for (const st of staged) {
        emitMoveSlot(st.tbcTy, st.dstReg, st.tmpReg);
      }
    };

    const trampolines = []; // { cps, targetBlockId, startPc }

    for (const b of fn.blocks) {
      blockStartPc.set(b.id, curPc());
      if (b.isLoopHeader) emitInst(TBC_OP.LOOP_TICK, 0, 0, 0, 0);
      for (const ins of b.instrs) {
        if (ins.dead) continue;
        const dst = valSlot.get(ins.id) ?? 0;
        switch (ins.op) {
          case "Param":
            break;
          case "AssertStdIter":
            if (ins.args.length === 0) emitInst(TBC_OP.ASSERT_STD_ITER, 0, 0, 0, 0);
            break;
          case "Deopt":
            emitInst(TBC_OP.DEOPT, 0, 0, 0, 0);
            break;
          case "ConstNull": {
            const tbcTy = valTbcTy.get(ins.id);
            const sub = tbcTy === TBC_TY.STR ? (ins.extra.isUndef ? 6 : 2) : tbcTy === TBC_TY.SEQ ? 3 : ins.extra.isUndef ? 1 : 0;
            emitInst(TBC_OP.CONST_SPECIAL, sub, dst, 0, 0);
            break;
          }
          case "ConstGlobalObj": {
            emitInst(TBC_OP.CONST_SPECIAL, 4, dst, 0, 0);
            break;
          }
          case "ConstGlobalLexObj": {
            emitInst(TBC_OP.CONST_SPECIAL, 5, dst, 0, 0);
            break;
          }
          case "ConstCmpFn":
            emitConstI32To(dst, ins.extra.cid | 0, true);
            break;
          case "ConstStr":
            emitInst(TBC_OP.CONST_STR, 0, dst, internOldStrId(ins.extra.strId), 0);
            break;
          case "TypeOf": {
            const aTy = fn.instrById.get(ins.args[0])?.type;
            const tIds = c2cTargetMap.typeofStrIds;
            if (aTy === TypeKind.INT32 || aTy === TypeKind.FLOAT64) emitInst(TBC_OP.CONST_STR, 0, dst, internOldStrId(tIds.number), 0);
            else if (aTy === TypeKind.BOOL) emitInst(TBC_OP.CONST_STR, 0, dst, internOldStrId(tIds.boolean), 0);
            else if (aTy === TBC_NULL_TYPE) emitInst(TBC_OP.CONST_STR, 0, dst, internOldStrId(tIds.object), 0);
            else if (aTy === TBC_STR_TYPE) {
              emitInst(TBC_OP.PRED, 6, dst, valSlot.get(ins.args[0]), internOldStrId(tIds.string));
              emitExt4(internOldStrId(tIds.object), 0, 0, 0);
            } else {
              emitInst(TBC_OP.PRED, 7, dst, valSlot.get(ins.args[0]), internOldStrId(tIds.function));
              emitExt4(internOldStrId(tIds.object), internOldStrId(tIds.undefined), 0, 0);
            }
            break;
          }
          case "ConstI32":
            emitConstI32To(dst, ins.extra.value | 0, false);
            break;
          case "ConstF64":
            emitInst(TBC_OP.CONST_F64, 0, dst, internF64(ins.extra.value), 0);
            break;
          case "ConstBool":
            emitConstI32To(dst, ins.extra.value ? 1 : 0, false);
            break;
          case "UnaryOp": {
            const a = ins.args[0];
            if (ins.extra.op === "!") {
              const bReg = ensureBoolI32(a);
              emitInst(TBC_OP.UNARY_I32, 0, dst, bReg, 0);
            } else if (ins.extra.op === "~") {
              const iReg = ensureI32(a);
              emitInst(TBC_OP.UNARY_I32, 1, dst, iReg, 0);
            } else if (ins.extra.op === "-") {
              if (ins.type === TypeKind.INT32) {
                emitInst(TBC_OP.UNARY_I32, ins.extra._bitNegWrap ? 3 : 2, dst, ensureI32(a), 0);
              } else {
                const fReg = ensureF64(a);
                emitInst(TBC_OP.UNARY_F64, 0, dst, fReg, 0);
              }
            } else if (ins.extra.op === "+") {
              if (ins.type === TypeKind.INT32) {
                const iReg = ensureI32(a);
                emitMoveSlot(TBC_TY.I32, dst, iReg);
              } else {
                const fReg = ensureF64(a);
                emitMoveSlot(TBC_TY.F64, dst, fReg);
              }
            }
            break;
          }
          case "BinOpI32Wrap": {
            const l = ensureI32(ins.args[0]), r = ensureI32(ins.args[1]);
            const sub = ins.extra.op === "+" ? 0 : ins.extra.op === "-" ? 1 : 2;
            emitInst(TBC_OP.I32_WRAP, sub, dst, l, r);
            break;
          }
          case "BitOp": {
            const l = ensureI32(ins.args[0]), r = ensureI32(ins.args[1]);
            const op = ins.extra.op;
            let sub = 0;
            if (op === "<<") sub = 0;
            else if (op === ">>") sub = 1;
            else if (op === ">>>") sub = ins.type === TypeKind.INT32 ? 2 : 6;
            else if (op === "|") sub = 3;
            else if (op === "&") sub = 4;
            else sub = 5;
            emitInst(TBC_OP.BIT_OP, sub, dst, l, r);
            break;
          }
          case "ToStr": {
            ensureNonNullStr(ins.args[0], dst);
            break;
          }
          case "ObjAlloc": {
            if (ins.extra.hasCtorArg) {
              const cnt = ins.args.length - 1;
              const ctorVid = ins.args[cnt];
              const sic = shapeIcCounter++;
              const protoPic = picCounter++;
              const extList = [valSlot.get(ctorVid) ?? 0, protoPic];
              for (let fi = 0; fi < cnt; fi++) extList.push(atomToIdx.get(ins.extra.keys[fi]));
              for (let fi = 0; fi < cnt; fi++) extList.push(valSlot.get(ins.args[fi]) ?? 0);
              for (let fi = 0; fi < cnt; fi++) extList.push(mapTbcType(fn.instrById.get(ins.args[fi])?.type));
              emitInst(TBC_OP.OBJ_ALLOC, 2, dst, sic, cnt);
              emitExtU16List(extList);
              break;
            }
            const cnt = ins.args.length;
            const sic = shapeIcCounter++;
            const extList = [];
            for (let fi = 0; fi < cnt; fi++) extList.push(atomToIdx.get(ins.extra.keys[fi]));
            for (let fi = 0; fi < cnt; fi++) extList.push(valSlot.get(ins.args[fi]) ?? 0);
            for (let fi = 0; fi < cnt; fi++) extList.push(mapTbcType(fn.instrById.get(ins.args[fi])?.type));
            emitInst(TBC_OP.OBJ_ALLOC, 0, dst, sic, cnt);
            if (extList.length > 0) emitExtU16List(extList);
            break;
          }
          case "ArrAlloc": {
            if (ins.extra.isSubArray) {
              const ctorVid = ins.args[0];
              const sic = shapeIcCounter++;
              const protoPic = picCounter++;
              emitInst(TBC_OP.ARR_ALLOC, 2, dst, valSlot.get(ctorVid) ?? 0, sic);
              emitExt4(protoPic, 0, 0, 0);
              break;
            }
            if (ins.extra.preSized) {
              const lenVid = ins.args[0];
              const lenTbc = mapTbcType(fn.instrById.get(lenVid)?.type);
              const isBox = fn.boxedElemSeqs?.has(ins.id) ? 1 : 0;
              emitInst(TBC_OP.ARR_ALLOC, 1, dst, valSlot.get(lenVid) ?? 0, lenTbc | (isBox << 8));
              break;
            }
            const cnt = ins.args.length;
            const extList = [];
            for (let fi = 0; fi < cnt; fi++) extList.push(valSlot.get(ins.args[fi]) ?? 0);
            for (let fi = 0; fi < cnt; fi++) extList.push(mapTbcType(fn.instrById.get(ins.args[fi])?.type));
            emitInst(TBC_OP.ARR_ALLOC, 0, dst, 0, cnt);
            if (extList.length > 0) emitExtU16List(extList);
            break;
          }
          case "NewTypedArray": {
            const argId = ins.args[0];
            const argTbc = mapTbcType(fn.instrById.get(argId)?.type);
            emitInst(TBC_OP.NEW_TA, ins.extra.taKind, dst, valSlot.get(argId) ?? 0, argTbc);
            break;
          }
          case "BinOp": {
            const op = ins.extra.op;
            if (ins.type === TBC_STR_TYPE) {
              const lStr = ensureNonNullStr(ins.args[0]);
              const rStr = ensureNonNullStr(ins.args[1]);
              emitInst(TBC_OP.STR_OP, 5, dst, lStr, rStr);
              break;
            }
            if (ins.type === TypeKind.INT32) {
              const l = ensureI32(ins.args[0]), r = ensureI32(ins.args[1]);
              const sub = op === "+" ? 0 : op === "-" ? 1 : op === "*" ? 2 : 3;
              emitInst(TBC_OP.I32_OVF, sub, dst, l, r);
            } else {
              const l = ensureF64(ins.args[0]), r = ensureF64(ins.args[1]);
              const sub = op === "+" ? 0 : op === "-" ? 1 : op === "*" ? 2 : op === "/" ? 3 : 4;
              emitInst(TBC_OP.F64_BIN, sub, dst, l, r);
            }
            break;
          }
          case "MathIntrinsic": {
            const m = ins.extra.intrinsic;
            if (m === "imul") {
              const l = ensureI32(ins.args[0]), r = ensureI32(ins.args[1]);
              emitInst(TBC_OP.I32_WRAP, 2, dst, l, r);
            } else if (m === "clz32") {
              const a = ensureI32(ins.args[0]);
              emitInst(TBC_OP.MATH, 0, dst, a, 0);
            } else {
              const sub = MATH_SUB.get(m);
              const a = ensureF64(ins.args[0]);
              const bReg = ins.args.length >= 2 ? ensureF64(ins.args[1]) : 0;
              emitInst(TBC_OP.MATH, sub, dst, a, bReg);
            }
            break;
          }
          case "NumPred": {
            const aIns = fn.instrById.get(ins.args[0]);
            const p = ins.extra.pred;
            if (aIns?.type === TypeKind.INT32) {
              emitConstI32To(dst, p === "isNaN" ? 0 : 1, false);
            } else {
              const sub = p === "isNaN" ? 0 : p === "isFinite" ? 1 : p === "isInteger" ? 2 : 3;
              emitInst(TBC_OP.PRED, sub, dst, ensureF64(ins.args[0]), 0);
            }
            break;
          }
          case "ArrayIsArray": {
            const aTy = fn.instrById.get(ins.args[0])?.type;
            if (aTy === TBC_SEQ_TYPE) emitInst(TBC_OP.PRED, 4, dst, valSlot.get(ins.args[0]), 0);
            else if (aTy === TypeKind.PLAIN_OBJ || aTy === TBC_BOXED_ELEM) emitInst(TBC_OP.PRED, 5, dst, valSlot.get(ins.args[0]), 0);
            else emitConstI32To(dst, 0, false);
            break;
          }
          case "CmpOp": {
            const lIns = fn.instrById.get(ins.args[0]), rIns = fn.instrById.get(ins.args[1]);
            const lTy = lIns?.type, rTy = rIns?.type;
            const isEq = ins.extra.op === "===" || ins.extra.op === "==";
            const isNeq = ins.extra.op === "!==" || ins.extra.op === "!=";
            const cmpSub = isEq ? 0 : isNeq ? 1 : ins.extra.op === "<" ? 2 : ins.extra.op === "<=" ? 3 : ins.extra.op === ">" ? 4 : 5;
            if ((lTy === TBC_STR_TYPE || lTy === TBC_NULL_TYPE) && (rTy === TBC_STR_TYPE || rTy === TBC_NULL_TYPE) && (lTy === TBC_STR_TYPE || rTy === TBC_STR_TYPE)) {
              if (lTy === TBC_NULL_TYPE || rTy === TBC_NULL_TYPE) {
                if (isEq || isNeq) {
                  const isStrict = ins.extra.op === "===" || ins.extra.op === "!==";
                  const nIns = lTy === TBC_NULL_TYPE ? lIns : rIns;
                  const sReg = lTy === TBC_STR_TYPE ? valSlot.get(ins.args[0]) : valSlot.get(ins.args[1]);
                  const sub = !isStrict ? (isEq ? 24 : 25) : nIns?.extra?.isUndef ? (isEq ? 22 : 23) : (isEq ? 6 : 7);
                  emitInst(TBC_OP.CMP_REF, sub, dst, sReg, 0);
                } else {
                  emitInst(TBC_OP.DEOPT, 0, 0, 0, 0);
                }
              } else {
                emitInst(TBC_OP.CMP_REF, cmpSub, dst, valSlot.get(ins.args[0]), valSlot.get(ins.args[1]));
              }
            } else if ((lTy === TypeKind.PLAIN_OBJ || lTy === TBC_NULL_TYPE) && (rTy === TypeKind.PLAIN_OBJ || rTy === TBC_NULL_TYPE)) {
              const isStrict = ins.extra.op === "===" || ins.extra.op === "!==";
              if (lTy === TBC_NULL_TYPE && rTy === TBC_NULL_TYPE) {
                const lUndef = Boolean(lIns?.extra?.isUndef), rUndef = Boolean(rIns?.extra?.isUndef);
                const same = isStrict ? (lUndef === rUndef) : true;
                emitConstI32To(dst, (isEq ? same : !same) ? 1 : 0, false);
              } else if (lTy === TBC_NULL_TYPE || rTy === TBC_NULL_TYPE) {
                const nIns = lTy === TBC_NULL_TYPE ? lIns : rIns;
                const oReg = lTy === TypeKind.PLAIN_OBJ ? valSlot.get(ins.args[0]) : valSlot.get(ins.args[1]);
                if (!isStrict) {
                  emitInst(TBC_OP.CMP_REF, isEq ? 16 : 17, dst, oReg, 0);
                } else if (nIns?.extra?.isUndef) {
                  emitInst(TBC_OP.CMP_REF, isEq ? 20 : 21, dst, oReg, 0);
                } else {
                  emitInst(TBC_OP.CMP_REF, isEq ? 10 : 11, dst, oReg, 0);
                }
              } else {
                emitInst(TBC_OP.CMP_REF, isStrict ? (isEq ? 18 : 19) : (isEq ? 8 : 9), dst, valSlot.get(ins.args[0]), valSlot.get(ins.args[1]));
              }
            } else if ((lTy === TBC_SEQ_TYPE || lTy === TBC_NULL_TYPE) && (rTy === TBC_SEQ_TYPE || rTy === TBC_NULL_TYPE)) {
              if (lTy === TBC_NULL_TYPE && rTy === TBC_NULL_TYPE) emitConstI32To(dst, isEq ? 1 : 0, false);
              else if (lTy === TBC_NULL_TYPE || rTy === TBC_NULL_TYPE) {
                const qReg = lTy === TBC_SEQ_TYPE ? valSlot.get(ins.args[0]) : valSlot.get(ins.args[1]);
                emitInst(TBC_OP.CMP_REF, isEq ? 14 : 15, dst, qReg, 0);
              } else {
                emitInst(TBC_OP.CMP_REF, isEq ? 12 : 13, dst, valSlot.get(ins.args[0]), valSlot.get(ins.args[1]));
              }
            } else if (lTy === TBC_BOXED_ELEM && rTy === TBC_BOXED_ELEM && (ins.extra.op === "===" || ins.extra.op === "!==")) {
              emitInst(TBC_OP.CMP_REF, isEq ? 18 : 19, dst, valSlot.get(ins.args[0]), valSlot.get(ins.args[1]));
            } else if ((lTy === TBC_BOXED_ELEM && rTy === TBC_NULL_TYPE) || (rTy === TBC_BOXED_ELEM && lTy === TBC_NULL_TYPE)) {
              const isStrict = ins.extra.op === "===" || ins.extra.op === "!==";
              const nIns = lTy === TBC_NULL_TYPE ? lIns : rIns;
              const bReg = lTy === TBC_BOXED_ELEM ? valSlot.get(ins.args[0]) : valSlot.get(ins.args[1]);
              if (!isStrict) {
                emitInst(TBC_OP.CMP_REF, isEq ? 16 : 17, dst, bReg, 0);
              } else if (nIns?.extra?.isUndef) {
                emitInst(TBC_OP.CMP_REF, isEq ? 20 : 21, dst, bReg, 0);
              } else {
                emitInst(TBC_OP.CMP_REF, isEq ? 10 : 11, dst, bReg, 0);
              }
            } else if (lTy === TBC_NULL_TYPE || rTy === TBC_NULL_TYPE) {
              emitConstI32To(dst, isEq ? 0 : 1, false);
            } else if ((lTy === TypeKind.INT32 && rTy === TypeKind.INT32) || (lTy === TypeKind.BOOL && rTy === TypeKind.BOOL) || (lTy === TBC_CMP_FN_TYPE && rTy === TBC_CMP_FN_TYPE)) {
              emitInst(TBC_OP.CMP_I32, cmpSub, dst, valSlot.get(ins.args[0]), valSlot.get(ins.args[1]));
            } else {
              emitInst(TBC_OP.CMP_F64, cmpSub, dst, ensureF64(ins.args[0]), ensureF64(ins.args[1]));
            }
            break;
          }
          case "GetLen": {
            const tIns = fn.instrById.get(ins.args[0]);
            const sub = tIns?.type === TBC_STR_TYPE ? 1 : 0;
            emitInst(TBC_OP.GET_LEN, sub, dst, valSlot.get(ins.args[0]), 0);
            break;
          }
          case "CharCodeAt": {
            const strReg = valSlot.get(ins.args[0]);
            const idxIns = fn.instrById.get(ins.args[1]);
            if (idxIns?.type === TypeKind.INT32) {
              emitInst(TBC_OP.STR_OP, ins.extra._oobNeg1 ? 21 : 0, dst, strReg, valSlot.get(ins.args[1]));
            } else {
              emitInst(TBC_OP.STR_OP, 1, dst, strReg, ensureF64(ins.args[1]));
            }
            break;
          }
          case "StrCodePointAt":
            emitInst(TBC_OP.STR_OP, 2, dst, valSlot.get(ins.args[0]), ensureF64(ins.args[1]));
            break;
          case "StrCharAt":
            emitInst(TBC_OP.STR_OP, 3, dst, valSlot.get(ins.args[0]), ensureF64(ins.args[1]));
            break;
          case "StrElemAt":
            emitInst(TBC_OP.STR_OP, 13, dst, valSlot.get(ins.args[0]), ensureExactIdxI32(ins.args[1]));
            break;
          case "StrFromCharCode":
            emitInst(TBC_OP.STR_OP, 4, dst, ensureI32(ins.args[0]), 0);
            break;
          case "StrRadix": {
            const nIns = fn.instrById.get(ins.args[0]);
            const radReg = ensureExactIdxI32(ins.args[1]);
            if (nIns?.type === TypeKind.INT32) {
              emitInst(TBC_OP.STR_OP, 18, dst, valSlot.get(ins.args[0]), radReg);
            } else {
              emitInst(TBC_OP.STR_OP, 19, dst, ensureF64(ins.args[0]), radReg);
            }
            break;
          }
          case "StrJoin": {
            emitInst(TBC_OP.STR_OP, 20, dst, valSlot.get(ins.args[0]) ?? 0, valSlot.get(ins.args[1]) ?? 0);
            break;
          }
          case "StrSlice":
          case "StrSubstring": {
            const sub = ins.op === "StrSlice" ? 6 : 7;
            const hasEnd = ins.args.length === 3 ? 1 : 0;
            const endReg = hasEnd ? ensureF64(ins.args[2]) : 0;
            emitInst(TBC_OP.STR_OP, sub, dst, valSlot.get(ins.args[0]), ensureF64(ins.args[1]));
            emitExt4(hasEnd, endReg, 0, 0);
            break;
          }
          case "StrIndexOf":
          case "StrLastIndexOf": {
            const sub = ins.op === "StrIndexOf" ? 8 : 9;
            const hasPos = ins.args.length === 3 ? 1 : 0;
            const posReg = hasPos ? ensureF64(ins.args[2]) : 0;
            emitInst(TBC_OP.STR_OP, sub, dst, valSlot.get(ins.args[0]), valSlot.get(ins.args[1]));
            emitExt4(hasPos, posReg, 0, 0);
            break;
          }
          case "StrStartsEnds": {
            const sub = ins.extra.mode === "startsWith" ? 10 : ins.extra.mode === "endsWith" ? 11 : 12;
            const hasPos = ins.args.length === 3 ? 1 : 0;
            const posReg = hasPos ? ensureF64(ins.args[2]) : 0;
            emitInst(TBC_OP.STR_OP, sub, dst, valSlot.get(ins.args[0]), valSlot.get(ins.args[1]));
            emitExt4(hasPos, posReg, 0, 0);
            break;
          }
          case "GetElem": {
            const seqReg = valSlot.get(ins.args[0]);
            const idxReg = ensureExactIdxI32(ins.args[1]);
            let sub = 1; // f64
            if (ins.type === TBC_BOXED_ELEM) sub = 3;
            else if (ins.type === TypeKind.PLAIN_OBJ) sub = 2;
            else if (ins.type === TBC_STR_TYPE) sub = ins.extra._coercePrimStr ? 21 : 4;
            else if (ins.type === TBC_SEQ_TYPE) {
              const isRo = fn.writtenSeqs.has(ins.id) ? 0 : 1;
              const reqIter = fn.stdIterSeqs.has(ins.id) ? 1 : 0;
              const snap = !isRo && fn.hasDeopt ? 1 : 0;
              const isBox = fn.boxedElemSeqs?.has(ins.id) ? 1 : 0;
              sub = 5 + (isRo | (reqIter << 1) | (snap << 2) | (isBox << 3));
            } else if (ins.extra._bitI32Elem) sub = 0;
            emitInst(TBC_OP.SEQ_GET, sub, dst, seqReg, idxReg);
            break;
          }
          case "SetElem": {
            const seqReg = valSlot.get(ins.args[0]);
            const idxReg = ensureExactIdxI32(ins.args[1]);
            if (ins.extra.isPop) {
              emitInst(TBC_OP.SEQ_SET, 6, seqReg, idxReg, idxReg);
              break;
            }
            const valIns = fn.instrById.get(ins.args[2]);
            const vTy = valIns?.type;
            if (vTy === TBC_BOXED_ELEM || vTy === TypeKind.PLAIN_OBJ || vTy === TBC_NULL_TYPE) {
              emitInst(TBC_OP.SEQ_SET, 2, seqReg, idxReg, valSlot.get(ins.args[2]));
            } else if (vTy === TBC_STR_TYPE) {
              emitInst(TBC_OP.SEQ_SET, 3, seqReg, idxReg, valSlot.get(ins.args[2]));
            } else if (vTy === TBC_SEQ_TYPE) {
              emitInst(TBC_OP.SEQ_SET, 4, seqReg, idxReg, valSlot.get(ins.args[2]));
            } else if (vTy === TypeKind.BOOL) {
              emitInst(TBC_OP.SEQ_SET, 5, seqReg, idxReg, ensureI32(ins.args[2]));
            } else if (vTy === TypeKind.INT32) {
              emitInst(TBC_OP.SEQ_SET, 0, seqReg, idxReg, ensureI32(ins.args[2]));
            } else {
              emitInst(TBC_OP.SEQ_SET, 1, seqReg, idxReg, ensureF64(ins.args[2]));
            }
            break;
          }
          case "GetProp": {
            const objId = ins.args[0], prop = ins.extra.prop;
            const sInfo = sroaKeyToIdx.get(`${objId}:${prop}`);
            if (sInfo) {
              emitInst(TBC_OP.SROA_LOAD, 0, dst, sInfo.sIdx, sInfo.picIdx);
              break;
            }
            const picIdx = picCounter++;
            const atomIdx = atomToIdx.get(prop);
            const dstTbc = valTbcTy.get(ins.id);
            let seqFlags = 0;
            if (ins.type === TBC_SEQ_TYPE) {
              const isRo = fn.writtenSeqs.has(ins.id) ? 0 : 1;
              const reqIter = fn.stdIterSeqs.has(ins.id) ? 1 : 0;
              const snap = !isRo && fn.hasDeopt ? 1 : 0;
              const isBox = fn.boxedElemSeqs?.has(ins.id) ? 1 : 0;
              seqFlags = isRo | (reqIter << 1) | (snap << 2) | (isBox << 3);
            }
            if (ins.extra.mustExist) seqFlags |= 0x8000;
            if (ins.extra.ownOnly) seqFlags |= 0x4000;
            if (ins.extra._coercePrimStr) seqFlags |= 0x2000;
            emitInst(TBC_OP.GET_PROP, dstTbc, dst, valSlot.get(objId), atomIdx);
            emitExt4(picIdx, seqFlags, 0, 0);
            break;
          }
          case "SetProp": {
            const objId = ins.args[0], prop = ins.extra.prop;
            const vIns = fn.instrById.get(ins.args[1]);
            const sInfo = sroaKeyToIdx.get(`${objId}:${prop}`);
            if (sInfo) {
              const coercedReg = coerceVidAsNewOrExistingReg(ins.args[1], vIns?.type, sInfo.sr.valType);
              emitInst(TBC_OP.SROA_STORE, 0, sInfo.sIdx, coercedReg, sInfo.picIdx);
              break;
            }
            const picIdx = picCounter++;
            const atomIdx = atomToIdx.get(prop);
            const valTbc = mapTbcType(vIns?.type);
            const setFlags = ins.extra.ownOnly ? 1 : 0;
            emitInst(TBC_OP.SET_PROP, valTbc, valSlot.get(objId), valSlot.get(ins.args[1]) ?? 0, atomIdx);
            emitExt4(picIdx, setFlags, 0, 0);
            break;
          }
          case "CallDirect":
          case "CallSelf": {
            const isSelf = ins.op === "CallSelf";
            const calleeUid = isSelf ? rw.uid : c2cTargetMap.uids.get(ins.extra.callee);
            const cs = isSelf ? sig : c2cTargetMap.sigs.get(ins.extra.callee);
            const calleeWIdx = uidToWorkerIdx.get(calleeUid);
            const argRegs = cs.paramTypes.map((pt, ix) => {
              const aIns = fn.instrById.get(ins.args[ix]);
              return coerceVidAsNewOrExistingReg(ins.args[ix], aIns?.type, pt);
            });
            const hasRet = cs.retType !== TBC_VOID_UNDEF ? 1 : 0;
            emitInst(TBC_OP.CALL_WORKER, hasRet, hasRet ? dst : 0, calleeWIdx, argRegs.length);
            if (argRegs.length > 0) emitExtU16List(argRegs);
            break;
          }
          case "CallComparator": {
            const cidReg = valSlot.get(ins.args[0]);
            const a1Ty = mapTbcType(fn.instrById.get(ins.args[1])?.type);
            const a2Ty = mapTbcType(fn.instrById.get(ins.args[2])?.type);
            const a1Reg = valSlot.get(ins.args[1]) ?? 0;
            const a2Reg = valSlot.get(ins.args[2]) ?? 0;
            emitInst(TBC_OP.CALL_CMP, 0, dst, cidReg, a1Reg);
            emitExt4(a2Reg, a1Ty, a2Ty, 0);
            break;
          }
          case "GuardProto": {
            const recvReg = valSlot.get(ins.args[0]) ?? 0;
            const ctorReg = valSlot.get(ins.args[1]) ?? 0;
            const mAtomIdx = ins.extra.method ? atomToIdx.get(ins.extra.method) : 0xffff;
            const pic1 = picCounter++;
            const pic2 = picCounter++;
            emitInst(TBC_OP.GUARD_PROTO, ins.extra.isProtoGetter ? 1 : 0, recvReg, ctorReg, mAtomIdx);
            emitExt4(pic1, pic2, 0, 0);
            break;
          }
          case "CallMethodKernel": {
            const recvReg = valSlot.get(ins.args[0]) ?? 0;
            const isPrivFn = Boolean(ins.extra.isPrivateFn);
            const argc = isPrivFn ? (ins.args.length - 2) : (ins.args.length - 1);
            const retTbc = ins.type === TBC_VOID_UNDEF ? TBC_TY.VOID : mapTbcType(ins.type);
            const atomIdx = isPrivFn ? 0xffff : atomToIdx.get(ins.extra.prop);
            const picOrFnReg = isPrivFn ? (valSlot.get(ins.args[ins.args.length - 1]) ?? 0) : picCounter++;
            const extList = [atomIdx, picOrFnReg];
            for (let ai = 0; ai < argc; ai++) {
              const aid = ins.args[1 + ai];
              extList.push(valSlot.get(aid) ?? 0);
              extList.push(mapTbcType(fn.instrById.get(aid)?.type));
            }
            emitInst(TBC_OP.CALL_METHOD_KERNEL, retTbc, retTbc !== TBC_TY.VOID ? dst : 0, recvReg, argc);
            emitExtU16List(extList);
            break;
          }
          case "CollectionHas": {
            const recvReg = valSlot.get(ins.args[0]) ?? 0;
            const keyId = ins.args[1];
            const keyTbc = mapTbcType(fn.instrById.get(keyId)?.type);
            emitInst(TBC_OP.COLLECTION_OP, ins.extra.mode ?? 2, dst, recvReg, valSlot.get(keyId) ?? 0);
            emitExt4(keyTbc, 0, 0, 0);
            break;
          }
          case "CollectionGet": {
            const recvReg = valSlot.get(ins.args[0]) ?? 0;
            const keyId = ins.args[1];
            const keyTbc = mapTbcType(fn.instrById.get(keyId)?.type);
            const dstTbc = valTbcTy.get(ins.id);
            let colFlags = 0;
            if (ins.type === TBC_SEQ_TYPE) {
              const isRo = fn.writtenSeqs.has(ins.id) ? 0 : 1;
              const reqIter = fn.stdIterSeqs.has(ins.id) ? 1 : 0;
              const snap = !isRo && fn.hasDeopt ? 1 : 0;
              const isBox = fn.boxedElemSeqs?.has(ins.id) ? 1 : 0;
              colFlags = isRo | (reqIter << 1) | (snap << 2) | (isBox << 3);
            } else if (ins.type === TBC_STR_TYPE) {
              colFlags = 1 | (ins.extra._coercePrimStr ? 4 : 0);
            }
            emitInst(TBC_OP.COLLECTION_OP, 0x10 | dstTbc, dst, recvReg, valSlot.get(keyId) ?? 0);
            emitExt4(keyTbc, colFlags, 0, 0);
            break;
          }
          case "CollectionAdd": {
            const recvReg = valSlot.get(ins.args[0]) ?? 0;
            const keyId = ins.args[1];
            const keyTbc = mapTbcType(fn.instrById.get(keyId)?.type);
            const isVoid = ins.type === TBC_VOID_UNDEF;
            emitInst(TBC_OP.COLLECTION_OP, isVoid ? 3 : 4, isVoid ? 0 : dst, recvReg, valSlot.get(keyId) ?? 0);
            emitExt4(keyTbc, 0, 0, 0);
            break;
          }
          case "CollectionSet": {
            const recvReg = valSlot.get(ins.args[0]) ?? 0;
            const keyId = ins.args[1];
            const valId = ins.args[2];
            const keyTbc = mapTbcType(fn.instrById.get(keyId)?.type);
            const valTbc = mapTbcType(fn.instrById.get(valId)?.type);
            const isVoid = ins.type === TBC_VOID_UNDEF;
            emitInst(TBC_OP.COLLECTION_OP, isVoid ? 5 : 6, isVoid ? 0 : dst, recvReg, valSlot.get(keyId) ?? 0);
            emitExt4(keyTbc, valTbc, valSlot.get(valId) ?? 0, 0);
            break;
          }
          case "GetDynProp": {
            const objId = ins.args[0], keyId = ins.args[1];
            const picIdx = picCounter++;
            const dstTbc = valTbcTy.get(ins.id);
            const keyTbc = mapTbcType(fn.instrById.get(keyId)?.type);
            let dfl = 0;
            if (ins.type === TBC_SEQ_TYPE) {
              const isRo = fn.writtenSeqs.has(ins.id) ? 0 : 1;
              const reqIter = fn.stdIterSeqs.has(ins.id) ? 1 : 0;
              const snap = !isRo && fn.hasDeopt ? 1 : 0;
              const isBox = fn.boxedElemSeqs?.has(ins.id) ? 1 : 0;
              dfl = isRo | (reqIter << 1) | (snap << 2) | (isBox << 3);
            }
            if (ins.extra._coercePrimStr) dfl |= 0x2000;
            emitInst(TBC_OP.DYN_PROP, dstTbc, dst, valSlot.get(objId) ?? 0, valSlot.get(keyId) ?? 0);
            emitExt4(picIdx, keyTbc, dfl, 0);
            break;
          }
          case "SetDynProp": {
            const objId = ins.args[0], keyId = ins.args[1], valId = ins.args[2];
            const picIdx = picCounter++;
            const valTbc = mapTbcType(fn.instrById.get(valId)?.type);
            const keyTbc = mapTbcType(fn.instrById.get(keyId)?.type);
            emitInst(TBC_OP.DYN_PROP, 0, valSlot.get(objId) ?? 0, valSlot.get(valId) ?? 0, valSlot.get(keyId) ?? 0);
            emitExt4(picIdx, valTbc | (keyTbc << 8), 0, 0);
            break;
          }
          case "CallJS": {
            const recvReg = valSlot.get(ins.args[0]) ?? 0;
            const isProp = Boolean(ins.extra.isPropCall);
            const argc = isProp ? (ins.args.length - 1) : (ins.args.length - 2);
            const retTbc = ins.type === TBC_VOID_UNDEF ? TBC_TY.VOID : mapTbcType(ins.type);
            const atomIdx = isProp ? atomToIdx.get(ins.extra.prop) : 0xffff;
            const picOrFnReg = isProp ? picCounter++ : (valSlot.get(ins.args[ins.args.length - 1]) ?? 0);
            const extList = [atomIdx, picOrFnReg];
            for (let ai = 0; ai < argc; ai++) {
              const aid = ins.args[1 + ai];
              extList.push(valSlot.get(aid) ?? 0);
              extList.push(mapTbcType(fn.instrById.get(aid)?.type));
            }
            emitInst(TBC_OP.CALL_JS, retTbc, retTbc !== TBC_TY.VOID ? dst : 0, recvReg, argc);
            emitExtU16List(extList);
            break;
          }
          case "Jump": {
            const tgt = fn.blockById(ins.extra.target);
            const cps = collectPhiCopies(b.id, tgt);
            emitPhiCopies(cps);
            const jPc = curPc();
            emitInst(TBC_OP.JUMP, 0, 0, 0, 0);
            jumpPatches.push({ wordPc: jPc, blockId: tgt.id });
            break;
          }
          case "Branch": {
            const condReg = ensureBoolI32(ins.args[0]);
            const tB = fn.blockById(ins.extra.ifTrue), fB = fn.blockById(ins.extra.ifFalse);
            const tcp = collectPhiCopies(b.id, tB), fcp = collectPhiCopies(b.id, fB);
            let tTarget = { kind: "block", id: tB.id };
            let fTarget = { kind: "block", id: fB.id };
            if (tcp.length > 0) {
              const tr = { cps: tcp, targetBlockId: tB.id, startPc: -1 };
              trampolines.push(tr);
              tTarget = { kind: "tramp", tr };
            }
            if (fcp.length > 0) {
              const tr = { cps: fcp, targetBlockId: fB.id, startPc: -1 };
              trampolines.push(tr);
              fTarget = { kind: "tramp", tr };
            }
            const brPc = curPc();
            emitInst(TBC_OP.BRANCH, 0, condReg, 0, 0);
            branchPatches.push({ wordPc: brPc, trueTarget: tTarget, falseTarget: fTarget });
            break;
          }
          case "Return":
          case "ReturnAgg": {
            if (ins.op === "ReturnAgg") {
              const fCnt = sig.aggMeta.fieldTypes.length;
              const regs = [];
              sig.aggMeta.fieldTypes.forEach((ft, fi) => {
                const fIns = fn.instrById.get(ins.args[fi]);
                regs.push(coerceVidAsNewOrExistingReg(ins.args[fi], fIns?.type, ft));
              });
              for (let ci = 0; ci < mutCapTypes.length; ci++) {
                const cIns = fn.instrById.get(ins.args[ins.extra.fieldCount + ci]);
                regs.push(coerceVidAsNewOrExistingReg(ins.args[ins.extra.fieldCount + ci], cIns?.type, mutCapTypes[ci]));
              }
              emitInst(TBC_OP.RETURN_AGG, fCnt, 0, 0, mutCapTypes.length);
              if (regs.length > 0) emitExtU16List(regs);
            } else {
              const implicitUndef = sig.retType === TBC_VOID_UNDEF || Boolean(ins.extra.implicitUndef);
              let retReg = 0;
              const retTbc = mapTbcType(sig.retType);
              if (!implicitUndef) {
                const rIns = fn.instrById.get(ins.args[0]);
                retReg = coerceVidAsNewOrExistingReg(ins.args[0], rIns?.type, sig.retType);
              }
              const capRegs = [];
              for (let ci = 0; ci < mutCapTypes.length; ci++) {
                const cIns = fn.instrById.get(ins.args[1 + ci]);
                capRegs.push(coerceVidAsNewOrExistingReg(ins.args[1 + ci], cIns?.type, mutCapTypes[ci]));
              }
              emitInst(TBC_OP.RETURN, retTbc, implicitUndef ? 1 : 0, retReg, capRegs.length);
              if (capRegs.length > 0) emitExtU16List(capRegs);
            }
            break;
          }
          default:
            break;
        }
      }
    }

    // Emit edge trampolines for Branch edges that carry Phi moves
    for (const tr of trampolines) {
      tr.startPc = curPc();
      emitPhiCopies(tr.cps);
      const jPc = curPc();
      emitInst(TBC_OP.JUMP, 0, 0, 0, 0);
      jumpPatches.push({ wordPc: jPc, blockId: tr.targetBlockId });
    }

    // Resolve Jump & Branch PC targets
    const resolveTarget = (t) => {
      if (t.kind === "pc") return t.pc;
      if (t.kind === "tramp") return t.tr.startPc;
      return blockStartPc.get(t.id);
    };
    for (const jp of jumpPatches) {
      const tPc = blockStartPc.get(jp.blockId);
      const idx = jp.wordPc * 2;
      instPairs[idx] = ((instPairs[idx] & 0xffff) | ((tPc & 0xffff) << 16)) >>> 0;
    }
    for (const bp of branchPatches) {
      const tPc = resolveTarget(bp.trueTarget);
      const fPc = resolveTarget(bp.falseTarget);
      const idx = bp.wordPc * 2 + 1;
      instPairs[idx] = ((tPc & 0xffff) | ((fPc & 0xffff) << 16)) >>> 0;
    }

    const sroaDescs = sroaList.map((sr) => ({
      objReg: valSlot.get(sr.objId) ?? 0,
      atomIdx: sr.atomIdx,
      valTbcTy: sr.valTbcTy,
      picIdx: sr.picIdx,
    }));

    const aggDescs =
      sig.retType === TBC_AGG_RET
        ? sig.aggMeta.fieldTypes.map((ft, fi) => ({
            ty: mapTbcType(ft),
            atomIdx: sig.aggMeta.isTuple ? 0xffff : atomToIdx.get(sig.aggMeta.keys[fi]),
          }))
        : [];

    compiledWorkers.push({
      flags: fn.hasCallSelf ? 1 : 0,
      retTy: mapTbcType(sig.retType),
      paramDescs,
      mutCapTys: mutCapTypes.map(mapTbcType),
      aggIsTuple: sig.retType === TBC_AGG_RET && sig.aggMeta.isTuple ? 1 : 0,
      aggDescs,
      bankCounts,
      nPic: picCounter,
      sroaDescs,
      instPairs,
    });
  }

  // 2b. Compact virtual register banks via exact liveness + LSRA + hotness pinning
  for (let wi = 0; wi < compiledWorkers.length; wi++) {
    optimizeWorkerRegisters(compiledWorkers[wi], compiledWorkers);
  }

  // 3. Build Zero-Frame Kernel Shell Descriptors
  const compiledKernels = [];
  for (const k of allKernels) {
    const bld = k.bld;
    const fn = bld.fn;
    const sig = k.sig;
    const mutCapTypes = k.mutCapTypes || [];
    const bodyWeight = (!hasAnyLoopHeader(fn) && fn.hasCallSelf)
      ? Math.max(4, Math.min(128, computeStraightLineWork(fn)))
      : computeLoopBodyWeight(fn);
    const nonLoopW = computeNonLoopWork ? computeNonLoopWork(fn) : 0;
    const entryWeight = (hasAnyLoopHeader(fn) || fn.hasCallSelf) ? Math.min(512, (fn.hasCallComparator ? 24 : 0) + nonLoopW) : Math.min(512, computeStraightLineWork(fn));

    const paramInstrs = [];
    if (fn.blocks.length > 0) {
      for (const ins of fn.blocks[0].instrs) {
        if (!ins.dead && ins.op === "Param") paramInstrs[ins.extra.index] = ins;
      }
    }

    const shellParams = sig.paramTypes.map((pt, ix) => {
      const pIns = paramInstrs[ix];
      const unboxTy = mapTbcType(pt);
      let srcKind = 0; // ARG
      let pFlags = 0;
      let defKind = 0;
      let defVal = 0;
      let srcIdx = 0;

      if (pIns?.extra.isArgPresentFlag) {
        srcKind = pIns.extra.isNullishPresentFlag ? 4 : 3; // ARG_NON_NULLISH : ARG_PRESENT
        srcIdx = pIns.extra.argPos;
        return { srcKind, unboxTy, pFlags, defKind, srcIdx, defVal, extFlags: 0 };
      }
      if (pIns?.extra.isThis) {
        srcKind = 1; // THIS
      } else if (pIns?.extra.isCapture) {
        srcKind = 2; // CAPTURE
        srcIdx = bld.capturedList.indexOf(pIns.extra.capName);
        if (bld.mutatedCaptureSet.has(pIns.extra.capName)) pFlags |= 1; // REQ_MUT_CAP
      } else {
        srcKind = 0; // ARG
        srcIdx = pIns?.extra.argPos !== undefined ? pIns.extra.argPos : bld.usesThis ? ix - 1 : ix;
        if (pIns?.extra.hasDynDefault) {
          pFlags |= 2; // DYN_DEFAULT
        } else if (pIns?.extra.hasConstDefault) {
          pFlags |= 4; // CONST_DEFAULT
          const dc = pIns.extra.defaultConst;
          if (typeof dc === "boolean") {
            defKind = 1;
            defVal = dc ? 1 : 0;
          } else if (typeof dc === "number") {
            if (pt === TypeKind.INT32 || pt === TBC_CMP_FN_TYPE) {
              defKind = 1;
              defVal = dc | 0;
            } else {
              defKind = 2;
              defVal = internF64(dc);
            }
          } else if (typeof dc === "string") {
            defKind = 3;
            defVal = internLiveStr(dc);
          }
        }
      }
      if (pt === TypeKind.BOOL && pIns?.extra._truthyParam) pFlags |= 8; // TRUTHY_BOOL
      if (pt === TBC_SEQ_TYPE) {
        const isRo = pIns && fn.writtenSeqs.has(pIns.id) ? 0 : 1;
        const reqIter = pIns && fn.stdIterSeqs.has(pIns.id) ? 1 : 0;
        const snap = !isRo && fn.hasDeopt ? 1 : 0;
        const isBox = pIns && fn.boxedElemSeqs?.has(pIns.id) ? 1 : 0;
        if (isRo) pFlags |= 16;
        if (reqIter) pFlags |= 32;
        if (snap) pFlags |= 64;
        if (isBox) pFlags |= 128;
      }
      let extFlags = 0;
      if (pt === TypeKind.INT32 && pIns?.extra._bitOnlyParam) extFlags |= 1; // TBC_PEXT_BIT_I32
      else if ((pt === TypeKind.INT32 || pt === TypeKind.FLOAT64) && pIns?.extra._allowBoolNum) extFlags |= 2; // TBC_PEXT_ALLOW_BOOL
      if (pIns?.extra._nullableOptParam) extFlags |= 4; // TBC_PEXT_NULLABLE_OPT
      if (pt === TBC_STR_TYPE && pIns?.extra._coerceStrParam) extFlags |= 8; // TBC_PEXT_COERCE_STR
      if (pIns?.extra._nullishDef) extFlags |= 16; // TBC_PEXT_NULLISH_DEF
      return { srcKind, unboxTy, pFlags, defKind, srcIdx, defVal, extFlags };
    });

    const mutCapSlots = bld.mutatedCaptureList.map((cn) => bld.capturedList.indexOf(cn));
    compiledKernels.push({
      workerIdx: uidToWorkerIdx.get(k.uid),
      bodyWeight,
      entryWeight,
      flags: (fn.hasCallComparator ? 1 : 0) | (bld.usesThis ? 2 : 0) | (shellParams.some((sp) => sp.srcKind === 0 && (sp.unboxTy === 7 || sp.unboxTy === 8)) ? 4 : 0) | (k.isPassiveC2C ? 16 : 0),
      captures: k.captures || [],
      mutCapCount: mutCapTypes.length,
      mutCapSlots,
      shellParams,
    });
  }

  // 4. Comparator table (1..maxCid)
  let maxCid = 0;
  for (const ce of allCmpEntries) {
    if (ce.cid > maxCid) maxCid = ce.cid;
  }
  const cmpTable = Array.from({ length: maxCid }, () => ({ workerIdx: -1, arity: 0, p0Ty: 0, p1Ty: 0, retTy: 0 }));
  for (const ce of allCmpEntries) {
    const wIdx = uidToWorkerIdx.get(ce.uid);
    if (wIdx !== undefined) {
      cmpTable[ce.cid - 1] = {
        workerIdx: wIdx,
        arity: ce.sig.paramTypes.length,
        p0Ty: ce.sig.paramTypes.length >= 1 ? mapTbcType(ce.sig.paramTypes[0]) : 0,
        p1Ty: ce.sig.paramTypes.length >= 2 ? mapTbcType(ce.sig.paramTypes[1]) : 0,
        retTy: mapTbcType(ce.sig.retType),
      };
    }
  }

  // 5. Serialize entire TBC v1 binary blob
  const sortedStrs = [...liveStrPool.entries()].sort((a, b) => a[1] - b[1]);
  const w = new BinWriter();

  // Header (32B)
  w.u8(0x54); // 'T'
  w.u8(0x42); // 'B'
  w.u8(0x43); // 'C'
  w.u8(0x01); // version 1
  w.u32(0);   // flags
  w.u32(atomList.length);
  w.u32(sortedStrs.length);
  w.u32(f64List.length);
  w.u32(compiledWorkers.length);
  w.u32(compiledKernels.length);
  w.u32(maxCid);

  // Section 1: Atoms
  for (const aName of atomList) {
    const bytes = tbcUtf8Bytes(aName);
    w.u16(bytes.length);
    w.bytes(bytes);
  }

  // Section 2: Static String Pool
  for (const [sVal] of sortedStrs) {
    let allAscii = true, isWide = false;
    for (let i = 0; i < sVal.length; i++) {
      const u = sVal.charCodeAt(i);
      if (u >= 128) allAscii = false;
      if (u >= 256) isWide = true;
    }
    if (allAscii) {
      w.u8(0);
      w.u32(sVal.length);
      const b = new Uint8Array(sVal.length);
      for (let i = 0; i < sVal.length; i++) b[i] = sVal.charCodeAt(i);
      w.bytes(b);
    } else if (!isWide) {
      w.u8(1);
      w.u32(sVal.length);
      const b = new Uint8Array(sVal.length);
      for (let i = 0; i < sVal.length; i++) b[i] = sVal.charCodeAt(i);
      w.bytes(b);
    } else {
      w.u8(2);
      w.u32(sVal.length);
      for (let i = 0; i < sVal.length; i++) w.u16(sVal.charCodeAt(i));
    }
  }

  // Section 3: Float64 Pool (8B aligned)
  w.align8();
  for (const fv of f64List) w.f64(fv);

  // Section 4: Comparator Table
  for (const ce of cmpTable) {
    w.i32(ce.workerIdx);
    w.u8(ce.arity);
    w.u8(ce.p0Ty);
    w.u8(ce.p1Ty);
    w.u8(ce.retTy);
  }

  // Section 5: Workers
  for (const cw of compiledWorkers) {
    w.u8(cw.flags);
    w.u8(cw.retTy);
    w.u8(cw.paramDescs.length);
    w.u8(cw.mutCapTys.length);
    w.u8(cw.aggDescs.length);
    w.u8(cw.aggIsTuple);
    w.u16(cw.bankCounts[0]);
    w.u16(cw.bankCounts[1]);
    w.u16(cw.bankCounts[2]);
    w.u16(cw.bankCounts[3]);
    w.u16(cw.bankCounts[4]);
    w.u16(cw.nPic);
    w.u16(cw.sroaDescs.length);
    w.u32(cw.instPairs.length >> 1);
    for (const pd of cw.paramDescs) {
      w.u8(pd.ty);
      w.u8(0);
      w.u16(pd.dstReg);
    }
    for (const mt of cw.mutCapTys) w.u8(mt);
    for (const ad of cw.aggDescs) {
      w.u8(ad.ty);
      w.u8(0);
      w.u16(ad.atomIdx);
    }
    for (const sd of cw.sroaDescs) {
      w.u16(sd.objReg);
      w.u16(sd.atomIdx);
      w.u8(sd.valTbcTy);
      w.u8(0);
      w.u16(sd.picIdx);
    }
    w.align8();
    w.words64(cw.instPairs);
  }

  // Section 6: Zero-Frame Kernels
  for (const ck of compiledKernels) {
    w.u32(ck.workerIdx);
    w.u16(ck.bodyWeight);
    w.u16(ck.entryWeight);
    w.u8(ck.flags);
    w.u8(ck.shellParams.length);
    w.u8(ck.captures.length);
    w.u8(ck.mutCapCount);
    for (const cn of ck.captures) {
      const cb = tbcUtf8Bytes(cn);
      w.u16(cb.length);
      w.bytes(cb);
    }
    for (const cs of ck.mutCapSlots) w.u16(cs);
    for (const sp of ck.shellParams) {
      w.u8(sp.srcKind);
      w.u8(sp.unboxTy);
      w.u8(sp.pFlags);
      w.u8(sp.defKind);
      w.u16(sp.srcIdx);
      w.u16(sp.extFlags || 0);
      w.i32(sp.defVal);
      w.u32(0);
    }
  }

  return w.finish();
}
