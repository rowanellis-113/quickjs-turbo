/*
 * Talaria Typed Register Bytecode (TBC v1) Binary Format & Instruction Set
 *
 * Architecture-independent offline AOT register IR embedded inside QuickJS-Turbo
 * QBC v2/v3/v4 images (`.qbc`), executed directly by stock `libqjs` without any
 * external C compiler invocation:
 *   - Tier-A (Portable / TVM Jitless): Zero-Frame computed-goto typed register VM
 *   - Tier-B (TJIT Native): Microsecond in-process W^X native machine-code lowering
 */
#ifndef QUICKJS_TURBO_TALARIA_TBC_FORMAT_H
#define QUICKJS_TURBO_TALARIA_TBC_FORMAT_H

#include <stdint.h>

#define TBC_MAGIC0 'T'
#define TBC_MAGIC1 'B'
#define TBC_MAGIC2 'C'
#define TBC_VERSION 1u

/* Footer magic appended at the end of a QBC image when QJS_QBC_FLAG_TALARIA_TBC is set */
#define TBC_FOOTER_SIZE 16u

/* Kernel Descriptor Flags (TbcKernel.flags) */
#define TBC_KFLAG_HAS_CMP (1u << 0)
#define TBC_KFLAG_USES_THIS (1u << 1)
#define TBC_KFLAG_HAS_OBJ_ARG (1u << 2)
#define TBC_KFLAG_PASSIVE_C2C                                                                      \
    (1u << 4) /* Stashed C2C leaf callback kernel (0 top-level JS overhead) */

/* Value Type Tags */
enum {
    TBC_TY_VOID = 0,
    TBC_TY_I32 = 1,
    TBC_TY_F64 = 2,
    TBC_TY_BOOL = 3,
    TBC_TY_CMP_FN = 4,
    TBC_TY_SEQ = 5,
    TBC_TY_STR = 6,
    TBC_TY_PLAIN_OBJ = 7,
    TBC_TY_BOXED = 8,
    TBC_TY_NULL = 9,
    TBC_TY_AGG = 10,
};

/* Physical Register Banks */
enum {
    TBC_BANK_I32 = 0, /* int32_t     ri[]  (I32, BOOL, CMP_FN) */
    TBC_BANK_F64 = 1, /* double      rf[]  (F64) */
    TBC_BANK_SEQ = 2, /* TlrSeqDesc* rs[]  (SEQ) */
    TBC_BANK_STR = 3, /* TlrStrDesc* rst[] (STR) */
    TBC_BANK_VAL = 4, /* JSValue     rv[]  (PLAIN_OBJ, BOXED, NULL) */
};

/* Shell Parameter Source Kinds */
enum {
    TBC_PSRC_ARG = 0,
    TBC_PSRC_THIS = 1,
    TBC_PSRC_CAPTURE = 2,
    TBC_PSRC_ARG_PRESENT = 3,
    TBC_PSRC_ARG_NON_NULLISH = 4,
};

/* Shell Parameter Flags */
#define TBC_PFLAG_REQ_MUT_CAP (1u << 0)
#define TBC_PFLAG_DYN_DEFAULT (1u << 1)
#define TBC_PFLAG_CONST_DEFAULT (1u << 2)
#define TBC_PFLAG_TRUTHY_BOOL (1u << 3)
#define TBC_PFLAG_SEQ_RO (1u << 4)
#define TBC_PFLAG_SEQ_REQ_ITER (1u << 5)
#define TBC_PFLAG_SEQ_SNAP (1u << 6)
#define TBC_PFLAG_SEQ_BOXED (1u << 7)

/* Shell Parameter Extended Flags (ext_flags) */
#define TBC_PEXT_BIT_I32 (1u << 0)      /* ToInt32-only param: accepts int32, uint32 f64, bool */
#define TBC_PEXT_ALLOW_BOOL (1u << 1)   /* BoolOrNumber param: accepts JS_TAG_BOOL as 0/1 */
#define TBC_PEXT_NULLABLE_OPT (1u << 2) /* Optional object/str/seq param: undefined -> null */
#define TBC_PEXT_COERCE_STR (1u << 3)   /* String-concat param: coerces number/boolean -> str */
#define TBC_PEXT_NULLISH_DEF                                                                       \
    (1u << 4) /* Nullish-guarded optional param: null or undefined -> 0/null */

/* GET_PROP / DYN_PROP Extended Flags in seq_fl / dfl */
#define TBC_PROP_COERCE_STR 0x2000u /* String-concat read: coerces primitive/undef -> str */
#define TBC_PROP_OWN_ONLY                                                                          \
    0x4000u /* ES2022 #private field/brand: own property only, deopt if absent */
#define TBC_PROP_MUST_EXIST 0x8000u /* Global/private read: deopt if property does not exist */

/* Shell Parameter Default Value Kinds */
enum {
    TBC_PDEF_ZERO = 0,
    TBC_PDEF_I32 = 1,
    TBC_PDEF_F64 = 2,
    TBC_PDEF_CSTR = 3,
};

/* 64-bit Fixed Instruction Word Helpers:
 * [0..7]=op, [8..15]=sub, [16..31]=dst, [32..47]=a, [48..63]=b */
#define TBC_PACK_INST(op, sub, dst, a, b)                                                          \
    ((uint64_t)((uint8_t)(op)) | ((uint64_t)((uint8_t)(sub)) << 8) |                               \
     ((uint64_t)((uint16_t)(dst)) << 16) | ((uint64_t)((uint16_t)(a)) << 32) |                     \
     ((uint64_t)((uint16_t)(b)) << 48))

#define TBC_PACK_EXT4(w0, w1, w2, w3)                                                              \
    ((uint64_t)((uint16_t)(w0)) | ((uint64_t)((uint16_t)(w1)) << 16) |                             \
     ((uint64_t)((uint16_t)(w2)) << 32) | ((uint64_t)((uint16_t)(w3)) << 48))

#define TBC_INST_OP(w) ((uint8_t)((w) & 0xFFu))
#define TBC_INST_SUB(w) ((uint8_t)(((w) >> 8) & 0xFFu))
#define TBC_INST_DST(w) ((uint16_t)(((w) >> 16) & 0xFFFFu))
#define TBC_INST_A(w) ((uint16_t)(((w) >> 32) & 0xFFFFu))
#define TBC_INST_B(w) ((uint16_t)(((w) >> 48) & 0xFFFFu))

/* TBC v1 Instruction Opcodes */
enum {
    TBC_OP_NOP = 0x00,
    TBC_OP_LOOP_TICK = 0x01,       /* poll interrupt every 64 loop iterations */
    TBC_OP_ASSERT_STD_ITER = 0x02, /* JS_TalariaDefaultArrayIterOk(ctx) */
    TBC_OP_DEOPT = 0x03,           /* immediate side-exit deopt (-1) */
    TBC_OP_JUMP = 0x04,            /* pc = dst */
    TBC_OP_BRANCH = 0x05,          /* ri[dst] != 0 ? pc = a : pc = b */
    TBC_OP_RETURN = 0x06,          /* sub=retTy, dst=implicitUndef, a=retReg, b=mutCapCnt (+ext) */
    TBC_OP_RETURN_AGG = 0x07,      /* sub=fieldCnt, b=mutCapCnt (+ext fieldRegs & mutCapRegs) */

    /* Moves, Conversions & Constants */
    TBC_OP_MOV_I32 = 0x08,   /* ri[dst] = ri[a] */
    TBC_OP_MOV_F64 = 0x09,   /* sub=0: rf[dst]=rf[a]; sub=1: rf[dst]=(double)ri[a] */
    TBC_OP_MOV_PTR = 0x0A,   /* sub=0:SEQ, 1:STR, 2:VAL */
    TBC_OP_BOX_VAL = 0x0B,   /* sub=srcTy, rv[dst] = box(a) kept in fsp */
    TBC_OP_CONST_I32 = 0x0C, /* sub=0:imm32(a|b<<16), sub=1:cmp_id(a + cid_base) */
    TBC_OP_CONST_F64 = 0x0D, /* rf[dst] = f64_pool[a] */
    TBC_OP_CONST_SPECIAL =
        0x0E, /* sub=0:rv=NULL, 1:rv=UNDEF, 2:rst=NULL, 3:rs=NULL, 4:rv=globalThis, 5:rv=globalVarObj */
    TBC_OP_CONST_STR = 0x0F,  /* rst[dst] = &cstrs[a] */
    TBC_OP_TO_BOOL = 0x10,    /* sub=0:i32, 1:f64, 2:str, 3:seq, 4:plain_obj, 5:boxed -> ri[dst] */
    TBC_OP_F64_TO_I32 = 0x11, /* sub=0:ToInt32(rf[a]), sub=1:exact >=0 index guard -> ri[dst] */

    /* Scalar Arithmetic, Bitwise, Math & Predicates */
    TBC_OP_UNARY_I32 = 0x12, /* sub=0:!, 1:~, 2:neg_ovf (guard 0/INT32_MIN), 3:neg_wrap */
    TBC_OP_UNARY_F64 = 0x13, /* rf[dst] = -rf[a] */
    TBC_OP_I32_WRAP = 0x14,  /* sub=0:+, 1:-, 2:imul -> ri[dst] */
    TBC_OP_I32_OVF = 0x15,   /* sub=0:+ovf, 1:-ovf, 2:*ovf(-0 guard), 3:%pos -> ri[dst] */
    TBC_OP_BIT_OP = 0x16,    /* sub=0:<<, 1:>>, 2:>>>i32, 3:|, 4:&, 5:^, 6:>>>f64 */
    TBC_OP_F64_BIN = 0x17,   /* sub=0:+, 1:-, 2:*, 3:/, 4:fmod -> rf[dst] */
    TBC_OP_MATH = 0x18,      /* sub=math intrinsic id (0..32) */
    TBC_OP_PRED = 0x19,      /* sub=0..3:NumPred, 4:ArrIsArr(SEQ), 5:ArrIsArr(VAL), 6..7:TypeOf */

    /* Comparisons -> ri[dst] (0 or 1) */
    TBC_OP_CMP_I32 = 0x1A, /* sub=0:==, 1:!=, 2:<, 3:<=, 4:>, 5:>= */
    TBC_OP_CMP_F64 = 0x1B, /* sub=0:==, 1:!=, 2:<, 3:<=, 4:>, 5:>= */
    TBC_OP_CMP_REF =
        0x1C, /* sub=0..5:str_cmp, 6..7:str_null, 8..11:obj, 12..15:seq, 16..21:obj_strict/nullish */

    /* Sequences, Strings & Object Properties */
    TBC_OP_GET_LEN = 0x1D, /* sub=0:rs[a]->cur_len, sub=1:rst[a]->len -> ri[dst] */
    TBC_OP_SEQ_GET = 0x1E, /* a=seqReg, b=i32IdxReg, dst=dstReg, sub=mode */
    TBC_OP_SEQ_SET =
        0x1F, /* dst=seqReg, a=i32IdxReg, b=valReg, sub=0:i32,1:f64,2:val,3:str,4:seq,5:bool,6:pop */
    TBC_OP_STR_OP = 0x20, /* sub=mode (+1 ext word for sub 6..12) */
    TBC_OP_GET_PROP =
        0x21, /* dst=dstReg, a=objReg, b=atomIdx, sub=valTy (+1 ext: picIdx, seqFlags) */
    TBC_OP_SET_PROP = 0x22,   /* dst=objReg, a=valReg, b=atomIdx, sub=valTy (+1 ext: picIdx) */
    TBC_OP_SROA_LOAD = 0x23,  /* dst=dstReg, a=sroaSlot */
    TBC_OP_SROA_STORE = 0x24, /* dst=sroaSlot, a=valReg */

    /* Inter-Worker C2C Calls & Monomorphic Comparator Calls */
    TBC_OP_CALL_WORKER =
        0x25,               /* dst=dstReg, a=calleeWorkerIdx, b=argc, sub=hasRet (+ext argRegs) */
    TBC_OP_CALL_CMP = 0x26, /* dst=f64DstReg, a=cidI32Reg, b=argAReg (+1 ext: argBReg, tyA, tyB) */

    /* P3/P8: Shaped Object / Prototype Instance / Fixed-Tuple / Pre-sized Array / TypedArray Allocation */
    TBC_OP_OBJ_ALLOC =
        0x27, /* sub=0:obj, sub=1:tuple, sub=2:proto_obj (+ext: ctorReg, protoPic, atoms, regs, tys) */
    TBC_OP_ARR_ALLOC =
        0x28, /* sub=0:lit(b=cnt,+ext); sub=1:new_array_len(a=lenReg,b=lenTy|(isBoxed<<8)) -> rs[dst] */
    TBC_OP_NEW_TA = 0x29, /* sub=taEnum(0..11), dst=seqReg, a=argReg, b=argTy -> rs[dst] */

    /* P8: Guarded Prototype Receiver Check & Transactional Polymorphic Method-to-Kernel Dispatch */
    TBC_OP_GUARD_PROTO =
        0x2A, /* dst=recvValReg, a=ctorValReg, b=methodAtomIdx (+1 ext: picIdx, protoPicIdx) */
    TBC_OP_CALL_METHOD_KERNEL =
        0x2B, /* sub=retTbcTy, dst=dstReg, a=recvValReg, b=argc (+ext: atomIdx, picIdx, [reg,ty]...) */

    /* P9/P10: Builtin Map/Set Fastpaths, Symbol/Dynamic Keyed Properties & Direct C2C / State-Syncing JS Call-Out */
    TBC_OP_COLLECTION_OP =
        0x2C, /* sub=0..2:has, 3..4:Set.add(void/ret), 5..6:Map.set(void/ret), (0x10|retTy):Map.get (+1 ext: keyTy, flags/valTy, valReg) */
    TBC_OP_DYN_PROP =
        0x2D, /* sub=0:Set(dst=objReg,a=valReg,b=keyReg); sub!=0:Get(sub=valTy,dst=dstReg,a=objReg,b=keyReg) (+1 ext: picIdx, tys) */
    TBC_OP_CALL_JS =
        0x2E, /* sub=retTbcTy, dst=dstReg, a=baseOrFnValReg, b=argc (+ext: atomIdx, picIdx, [reg,ty]...) */
};

/* Math Intrinsic Sub-Opcodes for TBC_OP_MATH */
enum {
    TBC_MATH_CLZ32 = 0,
    TBC_MATH_ABS = 1,
    TBC_MATH_SIGN = 2,
    TBC_MATH_FROUND = 3,
    TBC_MATH_ROUND = 4,
    TBC_MATH_FLOOR = 5,
    TBC_MATH_CEIL = 6,
    TBC_MATH_TRUNC = 7,
    TBC_MATH_SQRT = 8,
    TBC_MATH_SIN = 9,
    TBC_MATH_COS = 10,
    TBC_MATH_TAN = 11,
    TBC_MATH_ASIN = 12,
    TBC_MATH_ACOS = 13,
    TBC_MATH_ATAN = 14,
    TBC_MATH_EXP = 15,
    TBC_MATH_EXPM1 = 16,
    TBC_MATH_LOG = 17,
    TBC_MATH_LOG2 = 18,
    TBC_MATH_LOG10 = 19,
    TBC_MATH_LOG1P = 20,
    TBC_MATH_CBRT = 21,
    TBC_MATH_SINH = 22,
    TBC_MATH_COSH = 23,
    TBC_MATH_TANH = 24,
    TBC_MATH_ASINH = 25,
    TBC_MATH_ACOSH = 26,
    TBC_MATH_ATANH = 27,
    TBC_MATH_MIN = 28,
    TBC_MATH_MAX = 29,
    TBC_MATH_POW = 30,
    TBC_MATH_ATAN2 = 31,
    TBC_MATH_HYPOT = 32,
};

/* String Sub-Opcodes for TBC_OP_STR_OP */
enum {
    TBC_STR_CHAR_CODE_I32 = 0,  /* ri[dst] = charCodeAt(rst[a], ri[b]) */
    TBC_STR_CHAR_CODE_F64 = 1,  /* ri[dst] = charCodeAt_fidx(rst[a], rf[b]) */
    TBC_STR_CODE_POINT_AT = 2,  /* ri[dst] = codePointAt(rst[a], rf[b]) */
    TBC_STR_CHAR_AT = 3,        /* rst[dst] = charAt(rst[a], rf[b]) */
    TBC_STR_FROM_CHAR_CODE = 4, /* rst[dst] = fromCharCode(ri[a]) */
    TBC_STR_CONCAT = 5,         /* rst[dst] = concat(rst[a], rst[b]) */
    TBC_STR_SLICE = 6,          /* rst[dst] = slice(rst[a], rf[b], ext.w0=hasEnd, rf[ext.w1]) */
    TBC_STR_SUBSTRING = 7,      /* rst[dst] = substring(rst[a], rf[b], ext.w0=hasEnd, rf[ext.w1]) */
    TBC_STR_INDEX_OF = 8,       /* ri[dst] = find(rst[a], rst[b], ext.w0=hasPos, rf[ext.w1], 0) */
    TBC_STR_LAST_INDEX_OF = 9,  /* ri[dst] = find(rst[a], rst[b], ext.w0=hasPos, rf[ext.w1], 1) */
    TBC_STR_STARTS_WITH = 10, /* ri[dst] = matchSub(rst[a], rst[b], ext.w0=hasPos, rf[ext.w1], 0) */
    TBC_STR_ENDS_WITH = 11,   /* ri[dst] = matchSub(rst[a], rst[b], ext.w0=hasPos, rf[ext.w1], 1) */
    TBC_STR_INCLUDES = 12,    /* ri[dst] = matchSub(rst[a], rst[b], ext.w0=hasPos, rf[ext.w1], 2) */
    TBC_STR_ELEM_AT = 13,     /* rst[dst] = elemAt(rst[a], ri[b]) (OOB -> deopt) */
    TBC_STR_FROM_I32 = 14,    /* rst[dst] = ToString(ri[a]) */
    TBC_STR_FROM_F64 = 15,    /* rst[dst] = ToString(rf[a]) */
    TBC_STR_FROM_BOOL = 16,   /* rst[dst] = ri[a] ? "true" : "false" */
    TBC_STR_NONNULL = 17, /* rst[dst] = !rst[a] ? "null" : (rst[a]==undef ? "undefined" : rst[a]) */
    TBC_STR_RADIX_I32 = 18,          /* rst[dst] = ri[a].toString(ri[b]) */
    TBC_STR_RADIX_F64 = 19,          /* rst[dst] = rf[a].toString(ri[b]) */
    TBC_STR_JOIN = 20,               /* rst[dst] = join(rs[a], rst[b]) */
    TBC_STR_CHAR_CODE_OOB_NEG1 = 21, /* ri[dst] = u < rst[a]->len ? charCodeAt : -1 */
};

static inline uint32_t tbc_fnv1a32(const uint8_t *data, size_t len)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint32_t)data[i];
        h *= 16777619u;
    }
    return h ? h : 1u;
}

#endif /* QUICKJS_TURBO_TALARIA_TBC_FORMAT_H */
