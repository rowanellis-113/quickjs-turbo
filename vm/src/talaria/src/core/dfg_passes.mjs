import { isUnboxedType, joinTypes, OwnKind, TypeKind } from "./ir.mjs";

function isPureOp(op) {
  return (
    op === "ConstI32" ||
    op === "ConstF64" ||
    op === "ConstBool" ||
    op === "BinOp" ||
    op === "BinOpI32Wrap" ||
    op === "BitOp" ||
    op === "CmpOp" ||
    op === "UnaryOp" ||
    op === "MathIntrinsic" ||
    op === "NumPred" ||
    op === "ConstCmpFn" ||
    op === "GetLen"
  );
}

export function computeRPO(fn) {
  const visited = new Set();
  const post = [];
  function dfs(bid) {
    if (visited.has(bid)) return;
    visited.add(bid);
    const b = fn.blockById(bid);
    if (!b) return;
    for (const sid of b.succs) dfs(sid);
    post.push(b);
  }
  if (fn.blocks.length > 0) dfs(fn.blocks[0].id);
  post.reverse();
  return post;
}

export function replaceValueUsesInFunction(fn, oldId, newId) {
  if (oldId === newId) return;
  for (const b of fn.blocks) {
    for (const phi of b.phis) {
      if (phi.dead) continue;
      phi.args = [];
      for (const [pid, vid] of phi.extra.incomings.entries()) {
        const nv = vid === oldId ? newId : vid;
        phi.extra.incomings.set(pid, nv);
        if (!phi.args.includes(nv)) phi.args.push(nv);
      }
    }
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      for (let i = 0; i < ins.args.length; i++) {
        if (ins.args[i] === oldId) ins.args[i] = newId;
      }
    }
  }
}

// R2: Rewrite constant-index GetElem/SetElem and GetLen on Tuple ObjAlloc / Phi webs into GetProp/SetProp/ConstI32
function normalizeTupleAccesses(fn) {
  const tupleLenById = new Map();
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (!ins.dead && ins.op === "ObjAlloc" && ins.extra.isTuple) {
        tupleLenById.set(ins.id, ins.extra.tupleLen);
      }
    }
  }
  if (tupleLenById.size === 0) return;
  let propChanged = true;
  let guard = 0;
  while (propChanged && guard++ < 16) {
    propChanged = false;
    for (const b of fn.blocks) {
      for (const phi of b.phis) {
        if (phi.dead || tupleLenById.has(phi.id)) continue;
        let commonLen = null;
        let ok = true;
        for (const vid of phi.extra.incomings.values()) {
          if (vid === phi.id) continue;
          const tl = tupleLenById.get(vid);
          if (tl === undefined || (commonLen !== null && tl !== commonLen)) { ok = false; break; }
          commonLen = tl;
        }
        if (ok && commonLen !== null) {
          tupleLenById.set(phi.id, commonLen);
          propChanged = true;
        }
      }
    }
  }
  // Exclude any tuple web that undergoes dynamic / out-of-bounds SetElem (e.g. `const a = [x]; a.push(y);`)
  let exclChanged = true;
  while (exclChanged) {
    exclChanged = false;
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (ins.dead || ins.op !== "SetElem") continue;
        const tlen = tupleLenById.get(ins.args[0]);
        if (tlen === undefined) continue;
        const idxIns = fn.instrById.get(ins.args[1]);
        if (ins.extra?.isPop || !(idxIns?.op === "ConstI32" && idxIns.extra.value >= 0 && idxIns.extra.value < tlen)) {
          tupleLenById.delete(ins.args[0]);
          exclChanged = true;
        }
      }
      for (const phi of b.phis) {
        if (phi.dead || !tupleLenById.has(phi.id)) continue;
        for (const vid of phi.extra.incomings.values()) {
          if (vid !== phi.id && !tupleLenById.has(vid)) {
            tupleLenById.delete(phi.id);
            exclChanged = true;
            break;
          }
        }
      }
    }
  }
  if (tupleLenById.size === 0) return;

  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      const tlen = tupleLenById.get(ins.args[0]);
      if (tlen === undefined) continue;
      if (ins.op === "AssertStdIter") { ins.args = []; } else if (ins.op === "GetLen") {
        ins.op = "ConstI32";
        ins.args = [];
        ins.extra = { value: tlen, initType: TypeKind.INT32, initOwn: OwnKind.UNBOXED };
      } else if (ins.op === "GetElem") {
        const idxIns = fn.instrById.get(ins.args[1]);
        if (idxIns?.op === "ConstI32" && idxIns.extra.value >= 0 && idxIns.extra.value < tlen) {
          ins.op = "GetProp";
          ins.args = [ins.args[0]];
          ins.extra = { prop: `__el${idxIns.extra.value}` };
        }
      } else if (ins.op === "SetElem") {
        const idxIns = fn.instrById.get(ins.args[1]);
        if (idxIns?.op === "ConstI32" && idxIns.extra.value >= 0 && idxIns.extra.value < tlen) {
          ins.op = "SetProp";
          ins.args = [ins.args[0], ins.args[2]];
          ins.extra = { prop: `__el${idxIns.extra.value}` };
        }
      }
    }
  }
}

// R2: Cross-Loop Non-Escaping Object & Fixed-Tuple Scalarization (Case A: Single-Alloc Mutable + ReturnAgg; Case B: Multi-Alloc Phi Congruence Web + ReturnAgg)
export function scalarizeNonEscapingObjects(fn) {
  if (fn.fallbackOnly) return;
  normalizeTupleAccesses(fn);

  let changed = true;
  let outerGuard = 0;
  while (changed && outerGuard++ < 32) {
    changed = false;
    normalizeTupleAccesses(fn);

    const allocs = new Map();
    const livePhis = [];
    const livePhiIds = new Set();
    for (const b of fn.blocks) {
      for (const p of b.phis) {
        if (!p.dead) { livePhis.push(p); livePhiIds.add(p.id); }
      }
      for (const ins of b.instrs) {
        if (!ins.dead && ins.op === "ObjAlloc") allocs.set(ins.id, ins);
      }
    }
    if (allocs.size === 0) return;

    // Optimistic fixed-point constructor provenance lattice across ObjAlloc + Phi SCCs
    const ctorOf = new Map();
    for (const [id, ins] of allocs.entries()) ctorOf.set(id, ins.extra.ctorName || "");
    let ctorIter = true;
    while (ctorIter) {
      ctorIter = false;
      for (const p of livePhis) {
        let meet = undefined;
        for (const srcId of p.extra.incomings.values()) {
          if (srcId === p.id) continue;
          const sc = allocs.has(srcId) ? ctorOf.get(srcId) : (livePhiIds.has(srcId) ? ctorOf.get(srcId) : "");
          if (sc === "") { meet = ""; break; }
          if (sc === undefined) continue;
          if (meet === undefined) meet = sc;
          else if (meet !== sc) { meet = ""; break; }
        }
        if (ctorOf.get(p.id) !== meet) {
          ctorOf.set(p.id, meet);
          ctorIter = true;
        }
      }
    }
    for (const b of fn.blocks) {
      for (const ins of b.instrs) {
        if (!ins.dead && (ins.op === "GuardProto" || (ins.op === "GetProp" && ins.extra?.isBrandGuard))) {
          const kc = ctorOf.get(ins.args[0]);
          if (kc && kc === ins.extra.ctorName) {
            ins.dead = true;
            ins.args = [];
          }
        }
      }
    }

    let canReturnAgg = !fn.hasCallSelf;
    if (canReturnAgg) {
      const phiMap0 = new Map();
      for (const b of fn.blocks) for (const p of b.phis) if (!p.dead) phiMap0.set(p.id, p);
      const isAllocOrPhiOfAllocs = (vid, seen = new Set()) => {
        if (seen.has(vid)) return true;
        seen.add(vid);
        if (allocs.has(vid)) return !allocs.get(vid).extra?.hasCtorArg;
        const p = phiMap0.get(vid);
        if (!p) return false;
        for (const iv of p.extra.incomings.values()) if (!isAllocOrPhiOfAllocs(iv, seen)) return false;
        return true;
      };
      for (const b of fn.blocks) {
        for (const ins of b.instrs) {
          if (ins.dead || ins.op !== "Return") continue;
          if (ins.extra.implicitUndef || ins.args[0] === undefined || !isAllocOrPhiOfAllocs(ins.args[0])) {
            canReturnAgg = false;
            break;
          }
        }
        if (!canReturnAgg) break;
      }
    }

    // 1. Pass A: Single-allocation mutable or immutable aggregate (supports cross-loop field Phis + ReturnAgg exit!)
    const escapingA = new Set();
    for (const b of fn.blocks) {
      for (const phi of b.phis) {
        if (phi.dead) continue;
        for (const vid of phi.extra.incomings.values()) if (allocs.has(vid)) escapingA.add(vid);
      }
      for (const ins of b.instrs) {
        if (ins.dead) continue;
        if (ins.op === "GetProp") continue;
        if (ins.op === "SetProp") {
          if (allocs.has(ins.args[1])) escapingA.add(ins.args[1]);
          continue;
        }
        if (canReturnAgg && ins.op === "Return" && !ins.extra.implicitUndef && ins.args[0] !== undefined) {
          // args[0] of Return is allowed to be a non-aliased single-alloc aggregate (rewritten to ReturnAgg!),
          // provided it doesn't also appear in args[1..] (mutated closure captures)
          for (let ai = 1; ai < ins.args.length; ai++) if (allocs.has(ins.args[ai])) escapingA.add(ins.args[ai]);
          continue;
        }
        for (const a of ins.args) if (allocs.has(a)) escapingA.add(a);
      }
    }

    const rpo = computeRPO(fn);
    for (const [allocId, allocIns] of allocs.entries()) {
      if (escapingA.has(allocId)) continue;

      // Collect all canonical keys touched on allocId (initial keys + any SetProp keys)
      const keyOrder = [...allocIns.extra.keys];
      const isTuple = Boolean(allocIns.extra.isTuple);
      let unknownKeyTouch = false;
      const liveBlocks = new Set([allocIns.blockId]);
      const work = [];
      for (const b of rpo) {
        for (const ins of b.instrs) {
          if (ins.dead) continue;
          if ((ins.op === "GetProp" || ins.op === "SetProp") && ins.args[0] === allocId) {
            if (!keyOrder.includes(ins.extra.prop)) {
              if (isTuple || ins.op === "GetProp") { unknownKeyTouch = true; break; }
              keyOrder.push(ins.extra.prop);
            }
            if (!liveBlocks.has(b.id)) { liveBlocks.add(b.id); work.push(b.id); }
          } else if (ins.op === "Return" && !ins.extra.implicitUndef && ins.args[0] === allocId) {
            if (!liveBlocks.has(b.id)) { liveBlocks.add(b.id); work.push(b.id); }
          }
        }
      }
      if (unknownKeyTouch) continue;
      // Do not scalarize an aggregate if any field mixes ConstNull(null) with unboxed numeric/boolean scalars
      // (e.g. IntersectionInfo.distance = null overwritten conditionally by float64 distance)
      const fieldHasNull = new Set();
      const fieldHasScalar = new Set();
      const markFieldVal = (fk, vid) => {
        const vi = fn.instrById.get(vid);
        if (!vi) return;
        if (vi.op === "ConstNull" && !vi.extra?.isUndef) fieldHasNull.add(fk);
        else if (["ConstI32", "ConstF64", "ConstBool", "BinOp", "BinOpI32Wrap", "BitOp", "UnaryOp", "MathIntrinsic", "CmpOp"].includes(vi.op)) fieldHasScalar.add(fk);
      };
      allocIns.extra.keys.forEach((fk, idx) => markFieldVal(fk, allocIns.args[idx]));
      for (const b of rpo) {
        for (const ins of b.instrs) {
          if (!ins.dead && ins.op === "SetProp" && ins.args[0] === allocId) markFieldVal(ins.extra.prop, ins.args[1]);
        }
      }
      if ([...fieldHasNull].some((fk) => fieldHasScalar.has(fk))) continue;
      while (work.length > 0) {
        const bid = work.pop();
        if (bid === allocIns.blockId) continue;
        const blk = fn.blockById(bid);
        if (!blk) continue;
        for (const pid of blk.preds) {
          if (!liveBlocks.has(pid)) { liveBlocks.add(pid); work.push(pid); }
        }
      }

      // Compute iterative fixed-point per-block field states (handles back-edges in arbitrary loops!)
      const createdPhis = [];
      const blockInState = new Map();
      const blockOutState = new Map();
      let canScalarize = true;

      // Verify allocIns dominates all liveBlocks
      if (liveBlocks.has(fn.blocks[0].id) && allocIns.blockId !== fn.blocks[0].id) continue;
      for (const bid of liveBlocks) {
        if (bid === allocIns.blockId) continue;
        const blk = fn.blockById(bid);
        if (!blk || blk.preds.length === 0 || blk.preds.some((pid) => !liveBlocks.has(pid))) {
          canScalarize = false;
          break;
        }
      }
      if (!canScalarize) continue;

      // Create field Phis at multi-predecessor live join blocks (other than allocIns.blockId unless it is itself a loop header? Note ObjAlloc inside loop header starts fresh on each iter after header Phis!)
      for (const b of rpo) {
        if (!liveBlocks.has(b.id)) continue;
        if (b.id !== allocIns.blockId && b.preds.length > 1) {
          const inMap = new Map();
          for (const k of keyOrder) {
            const p = fn.emitPhi(b, `sro_${allocId}_${k}`);
            createdPhis.push(p);
            inMap.set(k, p);
          }
          blockInState.set(b.id, inMap);
        }
      }

      // Simulate block execution in RPO
      for (const b of rpo) {
        if (!liveBlocks.has(b.id)) continue;
        const cur = new Map();
        if (b.id !== allocIns.blockId) {
          if (b.preds.length === 1) {
            const pOut = blockOutState.get(b.preds[0]);
            if (!pOut) { canScalarize = false; break; }
            for (const [k, v] of pOut.entries()) cur.set(k, v);
          } else {
            for (const [k, p] of blockInState.get(b.id).entries()) cur.set(k, p.id);
          }
        }
        for (const ins of b.instrs) {
          if (ins.dead) continue;
          if (ins.id === allocId) {
            cur.clear();
            allocIns.extra.keys.forEach((k, idx) => cur.set(k, allocIns.args[idx]));
          } else if (ins.op === "SetProp" && ins.args[0] === allocId) {
            cur.set(ins.extra.prop, ins.args[1]);
          } else if (ins.op === "GetProp" && ins.args[0] === allocId) {
            if (!cur.has(ins.extra.prop)) { canScalarize = false; break; }
          } else if (ins.op === "Return" && !ins.extra.implicitUndef && ins.args[0] === allocId) {
            if (keyOrder.some((k) => !cur.has(k))) { canScalarize = false; break; }
          }
        }
        if (!canScalarize) break;
        blockOutState.set(b.id, cur);
      }

      // Wire Phi incoming edges and check every field is defined along all predecessor edges
      if (canScalarize) {
        for (const [bid, inMap] of blockInState.entries()) {
          const blk = fn.blockById(bid);
          for (const [k, phi] of inMap.entries()) {
            for (const pid of blk.preds) {
              const pOut = blockOutState.get(pid);
              const pv = pOut?.get(k);
              if (pv === undefined) { canScalarize = false; break; }
              phi.extra.incomings.set(pid, pv);
              if (!phi.args.includes(pv)) phi.args.push(pv);
            }
            if (!canScalarize) break;
          }
          if (!canScalarize) break;
        }
      }

      if (!canScalarize) {
        for (const p of createdPhis) p.dead = true;
        continue;
      }

      // Apply scalar replacement & ReturnAgg rewrite with transitive alias resolution!
      const replacedA = new Map();
      const resolveA = (v) => { while (replacedA.has(v)) v = replacedA.get(v); return v; };
      for (const b of rpo) {
        if (!liveBlocks.has(b.id)) continue;
        const cur = new Map();
        if (b.id !== allocIns.blockId) {
          if (b.preds.length === 1) {
            for (const [k, v] of blockOutState.get(b.preds[0]).entries()) cur.set(k, resolveA(v));
          } else {
            for (const [k, p] of blockInState.get(b.id).entries()) cur.set(k, p.id);
          }
        }
        for (const ins of b.instrs) {
          if (ins.dead) continue;
          if (ins.id === allocId) {
            cur.clear();
            allocIns.extra.keys.forEach((k, idx) => cur.set(k, resolveA(allocIns.args[idx])));
            ins.dead = true;
          } else if (ins.op === "SetProp" && ins.args[0] === allocId) {
            cur.set(ins.extra.prop, resolveA(ins.args[1]));
            ins.dead = true;
          } else if (ins.op === "GetProp" && ins.args[0] === allocId) {
            const tgt = resolveA(cur.get(ins.extra.prop));
            replacedA.set(ins.id, tgt);
            replaceValueUsesInFunction(fn, ins.id, tgt);
            ins.dead = true;
          } else if (ins.op === "Return" && !ins.extra.implicitUndef && ins.args[0] === allocId) {
            const fieldVals = keyOrder.map((k) => resolveA(cur.get(k)));
            const capTail = ins.args.slice(1);
            ins.op = "ReturnAgg";
            ins.args = [...fieldVals, ...capTail];
            ins.extra = { ...ins.extra, isTuple, keys: [...keyOrder], fieldCount: fieldVals.length };
          }
        }
        blockOutState.set(b.id, cur);
      }
      changed = true;
      break;
    }
    if (changed) continue;

    // 2. Pass B: Multi-ObjAlloc + Phi Immutable Congruence Web Scalarization across branches & loops!
    const phiById = new Map();
    for (const b of fn.blocks) for (const p of b.phis) if (!p.dead) phiById.set(p.id, p);

    const shapeSig = (ins) => `${ins.extra.isTuple ? "T" : "O"}:${ins.extra.ctorName || ""}:${ins.extra.keys.join(",")}`;
    const visitedWeb = new Set();

    for (const [seedId, seedAlloc] of allocs.entries()) {
      if (visitedWeb.has(seedId)) continue;
      const sig = shapeSig(seedAlloc);
      const keys = seedAlloc.extra.keys;
      const isTuple = Boolean(seedAlloc.extra.isTuple);

      // Grow maximal upward+downward Phi-connected web starting from all ObjAllocs with shape `sig`
      // Actually find each connected component among (ObjAllocs of shape `sig` U Phis)
      const web = new Set([seedId]);
      const q = [seedId];
      let validWeb = true;
      while (q.length > 0 && validWeb) {
        const curId = q.pop();
        // Check all uses of curId
        for (const b of fn.blocks) {
          for (const p of b.phis) {
            if (p.dead) continue;
            let usesCur = false;
            for (const vid of p.extra.incomings.values()) if (vid === curId) usesCur = true;
            if (usesCur && !web.has(p.id)) {
              web.add(p.id);
              q.push(p.id);
            }
          }
        }
        // If curId is a Phi, pull in all its incoming values!
        const pNode = phiById.get(curId);
        if (pNode) {
          for (const vid of pNode.extra.incomings.values()) {
            if (web.has(vid)) continue;
            const aNode = allocs.get(vid);
            if (aNode && shapeSig(aNode) === sig) {
              web.add(vid);
              q.push(vid);
            } else if (phiById.has(vid)) {
              web.add(vid);
              q.push(vid);
            } else {
              validWeb = false;
              break;
            }
          }
        }
      }
      for (const id of web) if (allocs.has(id)) visitedWeb.add(id);
      if (!validWeb || web.size <= 1) continue;

      // Verify every use of every u in `web` is strictly GetProp(u, k in keys), Phi in `web`, or Return(u) (NO SetProp, NO ===, NO escaping call!)
      for (const b of fn.blocks) {
        for (const ins of b.instrs) {
          if (ins.dead) continue;
          const touches = ins.args.some((a) => web.has(a));
          if (!touches) continue;
          if (ins.op === "GetProp" && web.has(ins.args[0]) && keys.includes(ins.extra.prop)) continue;
          if (canReturnAgg && ins.op === "Return" && !ins.extra.implicitUndef && web.has(ins.args[0]) && !ins.args.slice(1).some((a) => web.has(a))) continue;
          validWeb = false;
          break;
        }
        if (!validWeb) break;
      }
      if (!validWeb) continue;

      // Decompose every Phi in `web` into `keys.length` component Phis!
      const compMap = new Map(); // id -> Array<valId> of length keys.length
      for (const id of web) {
        const aNode = allocs.get(id);
        if (aNode) {
          // Order args according to `keys` (all ObjAllocs in web share exact `keys` order from shapeSig!)
          compMap.set(id, aNode.args.slice(0, keys.length));
        } else {
          const pNode = phiById.get(id);
          const blk = fn.blockById(pNode.blockId);
          const cPhis = keys.map((k) => fn.emitPhi(blk, `wsro_${id}_${k}`).id);
          compMap.set(id, cPhis);
        }
      }
      for (const id of web) {
        const pNode = phiById.get(id);
        if (!pNode) continue;
        const cPhis = compMap.get(id).map((pid) => phiById.get(pid) || fn.instrById.get(pid));
        const blk = fn.blockById(pNode.blockId);
        keys.forEach((_, kIdx) => {
          const cp = blk.phis.find((x) => x.id === compMap.get(id)[kIdx]);
          for (const [predId, srcId] of pNode.extra.incomings.entries()) {
            const sv = compMap.get(srcId)[kIdx];
            cp.extra.incomings.set(predId, sv);
            if (!cp.args.includes(sv)) cp.args.push(sv);
          }
        });
      }
      // Rewrite all GetProp & Return uses and kill web nodes!
      const replacedB = new Map();
      const resolveB = (v) => { while (replacedB.has(v)) v = replacedB.get(v); return v; };
      for (const b of fn.blocks) {
        for (const ins of b.instrs) {
          if (ins.dead) continue;
          if (ins.op === "GetProp" && web.has(ins.args[0])) {
            const kIdx = keys.indexOf(ins.extra.prop);
            const tgt = resolveB(compMap.get(ins.args[0])[kIdx]);
            replacedB.set(ins.id, tgt);
            replaceValueUsesInFunction(fn, ins.id, tgt);
            ins.dead = true;
          } else if (ins.op === "Return" && !ins.extra.implicitUndef && web.has(ins.args[0])) {
            const fieldVals = compMap.get(ins.args[0]).map(resolveB);
            const capTail = ins.args.slice(1);
            ins.op = "ReturnAgg";
            ins.args = [...fieldVals, ...capTail];
            ins.extra = { ...ins.extra, isTuple, keys: [...keys], fieldCount: fieldVals.length };
          }
        }
      }
      for (const id of web) {
        const aNode = allocs.get(id);
        if (aNode) aNode.dead = true;
        const pNode = phiById.get(id);
        if (pNode) pNode.dead = true;
      }
      changed = true;
      break;
    }
  }
}

export function optimizeCFG(fn) {
  if (fn.fallbackOnly) return;

  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "BinOp" || ins.op === "BinOpI32Wrap" || ins.op === "BitOp") {
        const l = fn.instrById.get(ins.args[0]);
        const r = fn.instrById.get(ins.args[1]);
        if (
          l &&
          r &&
          (l.op === "ConstI32" || l.op === "ConstF64") &&
          (r.op === "ConstI32" || r.op === "ConstF64")
        ) {
          const lv = l.extra.value;
          const rv = r.extra.value;
          let folded;
          switch (ins.extra.op) {
            case "+": folded = ins.op === "BinOpI32Wrap" ? (lv + rv) | 0 : lv + rv; break;
            case "-": folded = ins.op === "BinOpI32Wrap" ? (lv - rv) | 0 : lv - rv; break;
            case "*": folded = ins.op === "BinOpI32Wrap" ? Math.imul(lv, rv) : lv * rv; break;
            case "/": folded = lv / rv; break;
            case "|": folded = lv | rv; break;
            case "&": folded = lv | rv; break;
            case "^": folded = lv ^ rv; break;
            case "<<": folded = lv << rv; break;
            case ">>": folded = lv >> rv; break;
            case ">>>": folded = lv >>> rv; break;
            default: break;
          }
          if (ins.extra.op === "&") folded = lv & rv;
          if (folded !== undefined && Number.isFinite(folded)) {
            if (Number.isInteger(folded) && !Object.is(folded, -0) && folded >= -2147483648 && folded <= 2147483647) {
              ins.op = "ConstI32";
              ins.args = [];
              ins.extra = { value: folded | 0 };
              ins.type = TypeKind.INT32;
              ins.own = OwnKind.UNBOXED;
            } else {
              ins.op = "ConstF64";
              ins.args = [];
              ins.extra = { value: folded };
              ins.type = TypeKind.FLOAT64;
              ins.own = OwnKind.UNBOXED;
            }
          }
        }
      }
    }
  }

  const mutatedSeqIds = new Set();
  let hasMutatingCall = false;
  for (const b of fn.blocks) {
    for (const ins of b.instrs) {
      if (ins.dead) continue;
      if (ins.op === "SetElem") mutatedSeqIds.add(ins.args[0]);
      if (ins.op === "CallMethodKernel" || ins.op === "CallJS" || ins.op === "CallDirect" || ins.op === "CallSelf" || ins.op === "CallComparator") hasMutatingCall = true;
    }
  }

  // Loop-Invariant Code Motion (LICM) to Natural Loop Preheaders
  for (const hdr of fn.blocks) {
    if (!hdr.isLoopHeader) continue;
    const fwd = new Set([hdr.id]);
    for (const fq = [hdr]; fq.length > 0; ) {
      for (const sid of fq.pop().succs) {
        const sb = fn.blockById(sid);
        if (sb && sb.loopDepth >= hdr.loopDepth && !fwd.has(sid)) { fwd.add(sid); fq.push(sb); }
      }
    }
    const loopBlockIds = new Set([hdr.id]);
    const bq = hdr.preds.filter((pid) => pid !== hdr.id && fwd.has(pid));
    if (bq.length === 0 && !hdr.preds.includes(hdr.id)) continue;
    while (bq.length > 0) {
      const bid = bq.pop();
      if (loopBlockIds.has(bid) || !fwd.has(bid)) continue;
      loopBlockIds.add(bid);
      for (const pid of fn.blockById(bid)?.preds || []) if (!loopBlockIds.has(pid)) bq.push(pid);
    }
    const prePreds = hdr.preds.filter((pid) => !loopBlockIds.has(pid));
    if (prePreds.length !== 1) continue;
    const preheader = fn.blockById(prePreds[0]);
    const loopBlocks = fn.blocks.filter((b) => loopBlockIds.has(b.id));
    if (!preheader || loopBlocks.some((b) => b.id !== hdr.id && b.preds.some((pid) => !loopBlockIds.has(pid)))) continue;

    let hoistedInLoop = true;
    while (hoistedInLoop) {
      hoistedInLoop = false;
      for (const lb of loopBlocks) {
        for (let i = 0; i < lb.instrs.length; i++) {
          const ins = lb.instrs[i];
          const isHoistableProtoGuard = ins.op === "GuardProto";
          if (ins.dead || (!isPureOp(ins.op) && !isHoistableProtoGuard) || (ins.op === "GetLen" && (mutatedSeqIds.size > 0 || hasMutatingCall) && fn.instrById.get(ins.args[0])?.type !== "StrSeq")) continue;
          if (ins.op === "ConstI32" || ins.op === "ConstF64" || ins.op === "ConstBool") continue;
          const allArgsOutside = ins.args.every((aid) => {
            const def = fn.instrById.get(aid);
            return def && !loopBlockIds.has(def.blockId);
          });
          if (allArgsOutside) {
            lb.instrs.splice(i, 1);
            i--;
            if (isHoistableProtoGuard) {
              const dupGuard = preheader.instrs.some((pi) =>
                !pi.dead && pi.op === "GuardProto" &&
                pi.args[0] === ins.args[0] && pi.args[1] === ins.args[1] &&
                pi.extra.method === ins.extra.method);
              if (dupGuard) {
                ins.dead = true;
                hoistedInLoop = true;
                continue;
              }
            }
            const termIdx = Math.max(0, preheader.instrs.length - 1);
            ins.blockId = preheader.id;
            preheader.instrs.splice(termIdx, 0, ins);
            fn.stats.licmHoisted++;
            hoistedInLoop = true;
          }
        }
      }
    }
  }

  // Intra-Block & Entry-Dominated Global Value Numbering (CSE)
  const entryBlock = fn.blocks[0];
  const entryTable = new Map();
  for (const b of fn.blocks) {
    const table = b === entryBlock ? entryTable : new Map(entryTable);
    for (const ins of b.instrs) {
      if (ins.dead) { if (ins.op === "SetElem") continue; continue; }
      if (ins.op === "SetElem" || !isPureOp(ins.op) || (ins.op === "GetLen" && (mutatedSeqIds.size > 0 || hasMutatingCall) && fn.instrById.get(ins.args[0])?.type !== "StrSeq")) continue;
      const vTag = Object.is(ins.extra.value, -0) ? "-0" : `${ins.extra.value ?? ""}`;
      const key = `${ins.op}|${ins.type}|${ins.extra.op ?? ""}|${ins.extra._bitNegWrap ? "W" : ""}|${vTag}|${ins.extra.intrinsic ?? ""}|${ins.extra.pred ?? ""}|${ins.extra.cid ?? ""}|${ins.extra.mode ?? ""}|${ins.extra.strId ?? ""}|${ins.args.join(",")}`;
      if (table.has(key)) {
        const existingId = table.get(key);
        replaceValueUsesInFunction(fn, ins.id, existingId);
        ins.dead = true;
        fn.stats.cseEliminated++;
      } else {
        table.set(key, ins.id);
      }
    }
  }

  // Iterative Dead Code Elimination (DCE)
  let dceChanged = true;
  while (dceChanged) {
    dceChanged = false;
    const used = new Set();
    for (const b of fn.blocks) {
      for (const phi of b.phis) {
        if (phi.dead) continue;
        for (const vid of phi.extra.incomings.values()) {
          if (vid !== phi.id) used.add(vid);
        }
      }
      for (const ins of b.instrs) {
        if (ins.dead) continue;
        for (const a of ins.args) used.add(a);
      }
    }
    for (const b of fn.blocks) {
      for (const phi of b.phis) {
        if (!phi.dead && !used.has(phi.id)) {
          phi.dead = true;
          dceChanged = true;
        }
      }
      for (const ins of b.instrs) {
        if (ins.dead) continue;
        const hasSideEffect =
          ins.op === "Return" ||
          ins.op === "ReturnAgg" ||
          ins.op === "Jump" ||
          ins.op === "Branch" ||
          ins.op === "Deopt" ||
          ins.op === "AssertStdIter" ||
          ins.op === "SetProp" ||
          ins.op === "SetDynProp" ||
          ins.op === "CollectionAdd" ||
          ins.op === "CollectionSet" ||
          ins.op === "SetElem" ||
          ins.op === "CallDirect" ||
          ins.op === "CallSelf" ||
          ins.op === "CallComparator" ||
          ins.op === "CallMethodKernel" ||
          ins.op === "CallJS" ||
          ins.op === "GuardProto" ||
          (ins.op === "GetProp" && Boolean(ins.extra?.isBrandGuard)) ||
          ins.op === "NewTypedArray" ||
          ins.op === "Param";
        if (!hasSideEffect && !used.has(ins.id)) {
          ins.dead = true;
          dceChanged = true;
        }
      }
    }
  }
}
