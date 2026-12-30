"""Native current-own-data slot hints for all value tags; exact live validation."""

# Shared source/tool/artifact addressing for the x86 backend package.
import sys as _frame_sys
from pathlib import Path as _FramePath

_frame_tools_root = str(_FramePath(__file__).resolve().parents[3])
if _frame_tools_root not in _frame_sys.path:
    _frame_sys.path.insert(0, _frame_tools_root)
from x86.common.paths_x86 import (
    activate_tools as _frame_activate_tools,
    tool_path as _frame_tool_path,
    source_file as _frame_source_file,
    source_text as _frame_source_text,
    generated_file as _frame_generated_file,
    project_root as _frame_project_root,
    build_file as _frame_build_file,
)

_frame_activate_tools()
from native_abi import current as current_abi, current_or_load as load_layout, source_abi
from abi_layout import constants as abi_constants
from x86.common.build_tools import find_objdump
from pathlib import Path
import hashlib, importlib.util, json, os, re, struct, subprocess

sha = lambda p: hashlib.sha256(Path(p).read_bytes()).hexdigest()
CODE = ".qjzzoc"
RW = ".qjzzom$C"
CFI = ".qjzzof"
MAGIC = b"QJSBC_UNWIND_v1!"
FOOTER = b"QJSBC_END_v1!!!!"
assert len(MAGIC) == len(FOOTER) == 16


def module(source, name):
    spec = importlib.util.spec_from_file_location(
        "own_bytecode_" + name.replace("-", "_"), _frame_tool_path(name + ".py")
    )
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


BODY = r"""
#include <stdatomic.h>
#include <immintrin.h>
#include "src/common/internal/interpreter-env.h"
#include "src/common/internal/turbo-config.h"
typedef struct JSFrameOwnBytecodeControl {
 _Atomic(unsigned char) mode;
 unsigned char diagnostic,reserved[6]; /* reserved[2]: MSVC method IC learning policy */
 _Atomic(uint64_t) reads,methods,fills,misses,abi;
 _Atomic(uint64_t) allocations,base_bytes,reserved_bytes,fallbacks;
} JSFrameOwnBytecodeControl;
_Static_assert(sizeof(JSFrameOwnBytecodeControl)==80 && offsetof(JSFrameOwnBytecodeControl,reads)==8 &&
 offsetof(JSFrameOwnBytecodeControl,reserved)+1==3 &&
 offsetof(JSFrameOwnBytecodeControl,reserved)+2==4 &&
 offsetof(JSFrameOwnBytecodeControl,methods)==16 && offsetof(JSFrameOwnBytecodeControl,fills)==24 &&
 offsetof(JSFrameOwnBytecodeControl,misses)==32 && offsetof(JSFrameOwnBytecodeControl,abi)==40 &&
 offsetof(JSFrameOwnBytecodeControl,allocations)==48 && offsetof(JSFrameOwnBytecodeControl,reserved_bytes)==64,
 "bytecode-lifetime own hint control ABI");
_Static_assert(sizeof(JSValue)%4==0 && sizeof(JSVarDef)%4==0 && sizeof(JSClosureVar)%4==0 && _Alignof(JSValue)%4==0,
 "Both creator code offsets follow an8-aligned cpool and4-divisible elements; code buffers are4-aligned");
_Static_assert(FRAME_MAX_CODE==2048 && sizeof(JSValue)==16 && sizeof(JSStackFrame)==QJS_ABI_SIZE_JSStackFrame && sizeof(JSShapeProperty)==8 &&
 offsetof(JSFrame,bytecode)==80 && offsetof(JSFunctionBytecode,byte_code_buf)==QJS_ABI_OFF_JSFunctionBytecode_byte_code_buf &&
 offsetof(JSFunctionBytecode,byte_code_len)==QJS_ABI_OFF_JSFunctionBytecode_byte_code_len &&
 offsetof(JSShapeProperty,atom)==4 && offsetof(JSObject,shape)==QJS_ABI_OFF_JSObject_shape && offsetof(JSObject,prop)==QJS_ABI_OFF_JSObject_prop &&
 offsetof(JSShape,prop_count)==QJS_ABI_OFF_JSShape_prop_count && offsetof(JSShape,prop_hash_mask)==QJS_ABI_OFF_JSShape_prop_hash_mask &&
 JS_TAG_OBJECT==-1 && JS_TAG_SYMBOL==-8 && JS_PROP_TMASK==48,
 "bytecode own hint uses pinned live descriptor/refcount and unchanged frame ABI");
#if QJS_ABI_HAS_PREFIX_RC
_Static_assert(JS_ARENA_ALIGN%4==0 && offsetof(JSShape,hash_table)==QJS_ABI_OFF_JSShape_hash_table &&
 offsetof(JSMallocBlockHeader,user_data)-offsetof(JSMallocBlockHeader,ref_count)==-QJS_ABI_REF_COUNT_OFFSET,
 "prefix allocator alignment and shape properties");
#else
_Static_assert(offsetof(JSShape,prop)==QJS_ABI_OFF_JSShape_prop && QJS_ABI_REF_COUNT_OFFSET==0,
 "inline allocator ownership and shape properties");
#endif
#ifdef QJS_INTERP_FRAME_DIAGNOSTICS
#define OWN_BYTECODE_DIAG 1
#else
#define OWN_BYTECODE_DIAG 0
#endif
#ifdef _MSC_VER
extern void JS_FrameLengthConfigure(void);
#pragma section(".qjzzom$C",read,write)
__declspec(allocate(".qjzzom$C"))
#else
extern void JS_FrameProtoDirectConfigure(void);
__attribute__((section(".qjzzom$C"),used,aligned(8)))
#endif
JSFrameOwnBytecodeControl JS_FrameOwnBytecodeData={0,OWN_BYTECODE_DIAG,{3}};

extern const uintptr_t interp_table[258];

/* All referenced symbols are private and defined in this same engine image.
   GNU PE auto-import refptr literals would introduce late absolute fixups.
   Ask for the same RIP-relative LEA used by the native backend, on this new
   cold C module only. No compiler flags, image base or core layout changes. */
#ifdef _MSC_VER
#define OWN_PRIVATE_ADDRESS(symbol) ((uintptr_t)(symbol))
#else
#define OWN_PRIVATE_ADDRESS_RAW(symbol) ({ uintptr_t own_private_address; \
 __asm__("lea " #symbol "(%%rip), %0" : "=r"(own_private_address)); own_private_address; })
#define OWN_PRIVATE_ADDRESS(symbol) OWN_PRIVATE_ADDRESS_RAW(symbol)
#endif

extern void interp_get_field(void),interp_get_field2(void);
extern void JS_FrameOwnBytecodeM1(void),JS_FrameOwnBytecodeM2(void);
#ifdef QJS_PROPERTY_IC
extern void JS_FrameOwnBytecodeM3(void),JS_FrameOwnBytecodeP3(void);
extern void interp_put_field(void),dirty_interp_put_field(void);
#endif
#if OWN_BYTECODE_DIRTY_P
extern void dirty_interp_get_field(void),dirty_interp_get_field2(void);
extern void JS_FrameOwnBytecodeP1(void),JS_FrameOwnBytecodeP2(void);
extern _Atomic(unsigned char) JS_FramePublishControl;
extern _Atomic(uintptr_t) JS_FramePublishTable[258],JS_FramePublishDirtyTable[258];
#define OWN_ORIGINAL_P1 dirty_interp_get_field
#define OWN_ORIGINAL_P2 dirty_interp_get_field2
#else
#define OWN_ORIGINAL_P1 interp_get_field
#define OWN_ORIGINAL_P2 interp_get_field2
#endif
#if OWN_BYTECODE_SHARED_DIAG
extern _Atomic(unsigned char) JS_FrameGlobalBindingControl;
extern _Atomic(uintptr_t) JS_FrameGlobalBindingDiagnosticTable[258];
#endif
typedef struct JSFrameOwnBytecodeDispatchData {
 _Atomic(unsigned char) lock;
 unsigned char reserved[7];
 _Atomic(uintptr_t) selected;
 _Atomic(uintptr_t) dirty[2];
 _Atomic(uintptr_t) base[258];
#ifdef QJS_PROPERTY_IC
 _Atomic(uintptr_t) put_dirty;
#endif
} JSFrameOwnBytecodeDispatchData;
_Static_assert(sizeof(uintptr_t)==8 && ATOMIC_LLONG_LOCK_FREE>=1 && _Alignof(_Atomic(uintptr_t))>=8 &&
 sizeof(_Atomic(uintptr_t))==8 && sizeof(JSFrameOwnBytecodeDispatchData)==2096
#ifdef QJS_PROPERTY_IC
 +8
#endif
 &&
 offsetof(JSFrameOwnBytecodeDispatchData,selected)==8 &&
 offsetof(JSFrameOwnBytecodeDispatchData,dirty)==16 &&
 offsetof(JSFrameOwnBytecodeDispatchData,base)==32 &&
 OP_get_field==OWN_BYTECODE_FIELD1 && OP_get_field2==OWN_BYTECODE_FIELD2,
 "aligned lock-free Win64 dispatch pointer cells and actual opcode IDs");
#ifdef _MSC_VER
__declspec(allocate(".qjzzom$C"))
#else
__attribute__((section(".qjzzom$C"),used,aligned(8)))
#endif
/* Before CRT the selected pointer is0. Every bytecode producer reaches
    Disable from mode0 before it may expose original-size storage; Configure
    also initializes pointers before publishing1/2. No native JS dispatch can
    precede those producer/configuration barriers. No absolute initializer. */
JSFrameOwnBytecodeDispatchData JS_FrameOwnBytecodeDispatch={0};
static FRAME_INLINE void own_bytecode_lock(void) {
 while(atomic_exchange_explicit(&JS_FrameOwnBytecodeDispatch.lock,1,memory_order_acquire)) _mm_pause();
}
static FRAME_INLINE void own_bytecode_unlock(void) {
 atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.lock,0,memory_order_release);
}
FRAME_CODE void JS_FrameOwnBytecodeDisable(void) {
 own_bytecode_lock();
 if(atomic_load_explicit(&JS_FrameOwnBytecodeData.mode,memory_order_relaxed)!=2) {
  /* BUSY is not stable OFF: another runtime must join this lock before it
     may return original-size storage. Existing Own opcodes hold older tails. */
  atomic_store_explicit(&JS_FrameOwnBytecodeData.mode,3,memory_order_release);
  atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.dirty[0],OWN_PRIVATE_ADDRESS(OWN_ORIGINAL_P1),memory_order_release);
  atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.dirty[1],OWN_PRIVATE_ADDRESS(OWN_ORIGINAL_P2),memory_order_release);
  atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.selected,OWN_PRIVATE_ADDRESS(interp_table),memory_order_release);
  /* Retained RDI addresses require restoring the old writable table itself. */
  atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.base[OWN_BYTECODE_FIELD1],OWN_PRIVATE_ADDRESS(interp_get_field),memory_order_release);
  atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.base[OWN_BYTECODE_FIELD2],OWN_PRIVATE_ADDRESS(interp_get_field2),memory_order_release);
#ifdef QJS_PROPERTY_IC
  atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.base[OWN_BYTECODE_FIELD3],OWN_PRIVATE_ADDRESS(interp_put_field),memory_order_release);
#if OWN_BYTECODE_DIRTY_P
  atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.put_dirty,OWN_PRIVATE_ADDRESS(dirty_interp_put_field),memory_order_release);
#endif
#endif
#if OWN_BYTECODE_DIRTY_P || OWN_BYTECODE_SHARED_DIAG
  /* The following owner load may otherwise bypass our buffered pointer/table
     stores. An initializer that claims0 after that load must see originals;
     one that already read Own pointers must be visible as busy/ready here.
     r6134 has a concrete FIFO-store-buffer counterexample without this fence.
     This x64 backend uses MFENCE only on the cold restoration path. */
  _mm_mfence();
#endif
#if OWN_BYTECODE_DIRTY_P
  while(atomic_load_explicit((_Atomic(unsigned char)*)OWN_PRIVATE_ADDRESS(JS_FramePublishControl),memory_order_acquire)==3) _mm_pause();
  atomic_store_explicit(&((_Atomic(uintptr_t)*)OWN_PRIVATE_ADDRESS(JS_FramePublishTable))[OWN_BYTECODE_FIELD1],OWN_PRIVATE_ADDRESS(interp_get_field),memory_order_release);
  atomic_store_explicit(&((_Atomic(uintptr_t)*)OWN_PRIVATE_ADDRESS(JS_FramePublishTable))[OWN_BYTECODE_FIELD2],OWN_PRIVATE_ADDRESS(interp_get_field2),memory_order_release);
  atomic_store_explicit(&((_Atomic(uintptr_t)*)OWN_PRIVATE_ADDRESS(JS_FramePublishDirtyTable))[OWN_BYTECODE_FIELD1],OWN_PRIVATE_ADDRESS(dirty_interp_get_field),memory_order_release);
  atomic_store_explicit(&((_Atomic(uintptr_t)*)OWN_PRIVATE_ADDRESS(JS_FramePublishDirtyTable))[OWN_BYTECODE_FIELD2],OWN_PRIVATE_ADDRESS(dirty_interp_get_field2),memory_order_release);
#ifdef QJS_PROPERTY_IC
  atomic_store_explicit(&((_Atomic(uintptr_t)*)OWN_PRIVATE_ADDRESS(JS_FramePublishTable))[OWN_BYTECODE_FIELD3],OWN_PRIVATE_ADDRESS(interp_put_field),memory_order_release);
  atomic_store_explicit(&((_Atomic(uintptr_t)*)OWN_PRIVATE_ADDRESS(JS_FramePublishDirtyTable))[OWN_BYTECODE_FIELD3],OWN_PRIVATE_ADDRESS(dirty_interp_put_field),memory_order_release);
#endif
#endif
#if OWN_BYTECODE_SHARED_DIAG
  while(atomic_load_explicit((_Atomic(unsigned char)*)OWN_PRIVATE_ADDRESS(JS_FrameGlobalBindingControl),memory_order_acquire)==3) _mm_pause();
  atomic_store_explicit(&((_Atomic(uintptr_t)*)OWN_PRIVATE_ADDRESS(JS_FrameGlobalBindingDiagnosticTable))[OWN_BYTECODE_FIELD1],OWN_PRIVATE_ADDRESS(interp_get_field),memory_order_release);
  atomic_store_explicit(&((_Atomic(uintptr_t)*)OWN_PRIVATE_ADDRESS(JS_FrameGlobalBindingDiagnosticTable))[OWN_BYTECODE_FIELD2],OWN_PRIVATE_ADDRESS(interp_get_field2),memory_order_release);
#endif
  JS_FrameOwnBytecodeData.reserved[3]=2;
  atomic_store_explicit(&JS_FrameOwnBytecodeData.mode,2,memory_order_release);
 }
 own_bytecode_unlock();
}
FRAME_CODE void JS_FrameOwnBytecodeSetTailMode(int tail_enabled) {
 own_bytecode_lock();
 unsigned char cur=atomic_load_explicit(&JS_FrameOwnBytecodeData.mode,memory_order_relaxed);
 if(!tail_enabled && cur==1) {
  atomic_store_explicit(&JS_FrameOwnBytecodeData.mode,3,memory_order_release);
  _mm_mfence();
#ifdef QJS_PROPERTY_IC
  atomic_store_explicit(&JS_FrameOwnBytecodeData.mode,4,memory_order_release);
#else
  JS_FrameOwnBytecodeData.reserved[3]=2;
  atomic_store_explicit(&JS_FrameOwnBytecodeData.mode,2,memory_order_release);
#endif
 }
 own_bytecode_unlock();
}
FRAME_CODE int JS_FrameOwnBytecodeTailActive(void) {
 return atomic_load_explicit(&JS_FrameOwnBytecodeData.mode,memory_order_acquire)==1?1:0;
}

static FRAME_INLINE size_t own_bytecode_extra(size_t n) {
 return 6+(n<FRAME_MAX_CODE?n:FRAME_MAX_CODE);
}
#include "src/common/call/reference-config.inc"
FRAME_CODE void JS_FrameOwnBytecodeConfigure(void) {
 frame_reference_configure();
#ifdef _MSC_VER
 JS_FrameLengthConfigure();
#else
 JS_FrameProtoDirectConfigure();
#endif
 JSShapeProperty prop={0};uint32_t flags;prop.flags=JS_PROP_TMASK;memcpy(&flags,&prop,4);
 unsigned valid=flags==0xc0000000u &&
  atomic_is_lock_free(&JS_FrameOwnBytecodeDispatch.selected) &&
  atomic_is_lock_free(&JS_FrameOwnBytecodeDispatch.dirty[0]) &&
  atomic_is_lock_free(&JS_FrameOwnBytecodeDispatch.base[0]);
 /* Keep all environment/parent calls outside the new cold-only lock. */
 unsigned char base_ok=valid && !getenv("QJS_DISABLE_NATIVE_OWN_BYTECODE") &&
  !qjs_internal_interp_frame_disabled() && !qjs_internal_interp_register_disabled()?1:0;
 unsigned char tail_off=qjs_turbo_own_bytecode_tail_disabled()?1:0;
#ifdef QJS_PROPERTY_IC
 unsigned char desired=base_ok ? (tail_off ? 4 : 1) : 2;
#else
 unsigned char desired=(base_ok && !tail_off) ? 1 : 2;
#endif
 unsigned char pic_active=(desired==1 || desired==4)?1:2;
#ifndef _MSC_VER
 unsigned char local_field=pic_active==1 && !getenv("QJS_DISABLE_FRAME_LOCAL_FIELD")?1:2;
#endif
 unsigned char symbol_case=pic_active==1 && !getenv("QJS_DISABLE_SYMBOL_CASE")?1:2;
#if defined(_MSC_VER) && defined(QJS_PROPERTY_IC) && !defined(QJS_INTERP_FRAME_DIAGNOSTICS)
 unsigned char method_learning=pic_active==1 && !getenv("QJS_DISABLE_METHOD_IC_LEARNING")?1:2;
#endif
 atomic_store_explicit(&JS_FrameOwnBytecodeData.abi,valid,memory_order_relaxed);
 own_bytecode_lock();
 if(atomic_load_explicit(&JS_FrameOwnBytecodeData.mode,memory_order_relaxed)==0) {
#ifndef _MSC_VER
  JS_FrameOwnBytecodeData.reserved[1]=local_field;
#endif
  JS_FrameOwnBytecodeData.reserved[3]=pic_active;
  JS_FrameOwnBytecodeData.reserved[4]=symbol_case;
#if defined(_MSC_VER) && defined(QJS_PROPERTY_IC) && !defined(QJS_INTERP_FRAME_DIAGNOSTICS)
  JS_FrameOwnBytecodeData.reserved[2]=method_learning;
#endif
  atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.selected,OWN_PRIVATE_ADDRESS(interp_table),memory_order_relaxed);
  atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.dirty[0],OWN_PRIVATE_ADDRESS(OWN_ORIGINAL_P1),memory_order_relaxed);
  atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.dirty[1],OWN_PRIVATE_ADDRESS(OWN_ORIGINAL_P2),memory_order_relaxed);
  if(pic_active==1) {
   for(unsigned i=0;i<258;i++)
    atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.base[i],((const uintptr_t*)OWN_PRIVATE_ADDRESS(interp_table))[i],memory_order_relaxed);
   atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.base[OWN_BYTECODE_FIELD1],OWN_PRIVATE_ADDRESS(JS_FrameOwnBytecodeM1),memory_order_relaxed);
   atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.base[OWN_BYTECODE_FIELD2],OWN_PRIVATE_ADDRESS(JS_FrameOwnBytecodeM2),memory_order_relaxed);
#ifdef QJS_PROPERTY_IC
   atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.base[OWN_BYTECODE_FIELD3],OWN_PRIVATE_ADDRESS(JS_FrameOwnBytecodeM3),memory_order_relaxed);
#endif
#if OWN_BYTECODE_DIRTY_P
   atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.dirty[0],OWN_PRIVATE_ADDRESS(JS_FrameOwnBytecodeP1),memory_order_relaxed);
   atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.dirty[1],OWN_PRIVATE_ADDRESS(JS_FrameOwnBytecodeP2),memory_order_relaxed);
#endif
   atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.selected,(uintptr_t)JS_FrameOwnBytecodeDispatch.base,memory_order_release);
  }
#if defined(QJS_PROPERTY_IC) && OWN_BYTECODE_DIRTY_P
  atomic_store_explicit(&JS_FrameOwnBytecodeDispatch.put_dirty,
   pic_active==1 ? OWN_PRIVATE_ADDRESS(JS_FrameOwnBytecodeP3) : OWN_PRIVATE_ADDRESS(dirty_interp_put_field),memory_order_release);
#endif
  atomic_store_explicit(&JS_FrameOwnBytecodeData.mode,desired,memory_order_release);
 }
 own_bytecode_unlock();
 qjs_turbo_register_own_bytecode_hooks(JS_FrameOwnBytecodeSetTailMode,JS_FrameOwnBytecodeTailActive);
}
FRAME_CODE void *JS_FrameOwnBytecodeAllocateRT(JSRuntime *rt,size_t count,size_t size) {
 unsigned char mode=atomic_load_explicit(&JS_FrameOwnBytecodeData.mode,memory_order_acquire);
 if(mode!=1) {
  if(mode!=2 && mode!=4) JS_FrameOwnBytecodeDisable();
  return js_calloc_rt(rt,count,size);
 }
 if(size && count>SIZE_MAX/size) {
  JS_FrameOwnBytecodeDisable();return js_calloc_rt(rt,count,size);
 }
 size_t n=count*size,extra=own_bytecode_extra(n);void *p=NULL;
 if(OWN_BYTECODE_DIAG) {
  atomic_fetch_add_explicit(&JS_FrameOwnBytecodeData.allocations,1,memory_order_relaxed);
  atomic_fetch_add_explicit(&JS_FrameOwnBytecodeData.base_bytes,n,memory_order_relaxed);
 }
 if(n<=SIZE_MAX-extra) p=js_calloc_rt(rt,1,n+extra);
 if(p) {
  if(OWN_BYTECODE_DIAG) atomic_fetch_add_explicit(&JS_FrameOwnBytecodeData.reserved_bytes,extra,memory_order_relaxed);
  return p;
 }
 /* Optional reservation failure preserves the original allocation/error ABI.
    Complete cold dispatch restoration and stable OFF are required before exposing an unextended b.
    A concurrent already-entered opcode can only hold an older extended b;
    a QuickJS runtime itself is never executed concurrently by multiple hosts. */
 JS_FrameOwnBytecodeDisable();
 if(OWN_BYTECODE_DIAG) atomic_fetch_add_explicit(&JS_FrameOwnBytecodeData.fallbacks,1,memory_order_relaxed);
 return js_calloc_rt(rt,count,size);
}
FRAME_CODE void *JS_FrameOwnBytecodeAllocateContext(JSContext *ctx,size_t n) {
 /* js_mallocz(ctx,n) is exactly js_calloc_rt(ctx->rt,1,n), plus the original
    context OOM exception. Share the runtime helper's monotonic OFF/fallback
    instead of a second shrink-wrapped reservation implementation. */
 void *p=JS_FrameOwnBytecodeAllocateRT(ctx->rt,1,n);
 if(!p) JS_ThrowOutOfMemory(ctx);
 return p;
}
"""


def generate(source, build, path):
    parent = (_frame_generated_file(build, "quickjs-interpreter-varargs.c")).read_text(
        encoding="utf-8"
    )
    include = next(line for line in parent.splitlines() if line.startswith("#include "))
    start = parent.index("#ifndef QJS_FRAME_CONTEXT_TYPES\n#define QJS_FRAME_CONTEXT_TYPES\n")
    end = parent.index(
        "/* A supported opcode is declared once, for validation and dispatch. */", start
    )
    g = json.loads(
        (_frame_generated_file(build, "quickjs-call-link-vm-generation.json")).read_text(
            encoding="utf-8-sig"
        )
    )
    names = re.findall(
        r"^\s*DEF\(\s*(\w+)",
        _frame_source_file(source, "quickjs-opcode.h").read_text(encoding="utf-8"),
        re.M,
    )
    # The compiler family comes from its recorded command, not an output path.
    cc = Path(
        json.loads(
            (
                _frame_generated_file(build, "quickjs-interpreter-dense-array-pop.compile.json")
            ).read_text(encoding="utf-8-sig")
        )["compiler_command"][0]
    )
    defines = (
        "#define OWN_BYTECODE_DIRTY_P "
        + str(int("P" in g["aliases"]))
        + "\n#define OWN_BYTECODE_SHARED_DIAG "
        + str(int(g["diagnostics"] and cc.name.lower() != "cl.exe"))
        + "\n"
    )
    defines += (
        "#define OWN_BYTECODE_FIELD1 "
        + str(names.index("get_field"))
        + "\n#define OWN_BYTECODE_FIELD2 "
        + str(names.index("get_field2"))
        + "\n"
    )
    defines += "#define OWN_BYTECODE_FIELD3 " + str(names.index("put_field")) + "\n"
    path.write_text(include + "\n" + parent[start:end] + "\n" + defines + BODY, encoding="utf-8")


def source_blocks(build, msvc):
    abi = current_abi()
    fields = abi["offsets"]
    shape_load = f"mov r10, QWORD PTR [r8+{fields['JSObject.shape']}]"
    properties = (
        [f"lea rax, [r10+{fields['JSShape.prop']}]"]
        if abi["reference_count_model"] == "inline-header"
        else [
            f"mov eax, DWORD PTR [r10+{fields['JSShape.prop_hash_mask']}]",
            f"lea rax, [r10+rax*4+{fields['JSShape.hash_table'] + 4}]",
        ]
    )
    g = json.loads(
        (_frame_generated_file(build, "quickjs-call-link-vm-generation.json")).read_text(
            encoding="utf-8-sig"
        )
    )
    from property_ic_native import enabled, blocks as property_blocks

    property_ic_enabled = enabled(build)
    blocks = []
    external = {"JS_FrameOwnBytecodeData", "JS_FrameInterpPropertyCold_unwind"}
    contracts = []
    for tag in g["aliases"]:
        assert tag in ("M", "P")
        filename = (
            "quickjs-interpreter-register-win64.S"
            if tag == "M"
            else "quickjs-interpreter-publish-win64.S"
        )
        text = (_frame_build_file(build, filename)).read_text(encoding="ascii")
        for kind in (1, 2):
            op = "get_field" + ("2" if kind == 2 else "")
            old = ("" if tag == "M" else "dirty_") + "interp_" + op
            following = (
                ("" if tag == "M" else "dirty_")
                + "interp_"
                + ("get_field2" if kind == 1 else "put_field")
            )
            original = text.split(old + ":\n", 1)[1].split(following + ":\n", 1)[0].splitlines()
            assert original and all(x and not x.startswith(".") for x in original)
            p = "own_bytecode_" + tag + str(kind)
            name = "JS_FrameOwnBytecode" + tag + str(kind)
            labelmap = {x[:-1]: p + "_" + x[:-1] for x in original if x.endswith(":")}
            stream = [
                re.sub(r"\b[A-Za-z_]\w*\b", lambda m: labelmap.get(m[0], m[0]), x) for x in original
            ]
            slow = next(
                x.split(" ", 1)[1]
                for x in original
                if x.startswith("jne ") and "property_slow" in x
            )
            assert stream.count(shape_load) == 1
            cut = stream.index(shape_load) + 1
            prefix = stream[:cut]
            rest = stream[cut:]
            found = rest.index("dec ecx")
            assert (
                rest[found - 2 : found] == ["test DWORD PTR [rax], 3221225472", "jnz " + slow]
                and rest[found + 1] == "shl rcx, 4"
            )
            miss = p + "_hash"
            data = p + "_data"
            probe = [
                "mov r11, QWORD PTR [rbp+80]",
                f"mov eax, DWORD PTR [r11+{fields['JSFunctionBytecode.byte_code_len']}]",
                "add eax, 3",
                "and eax, -4",
                "lea r11, [r12+rax]",
                "and r11, -4",
                "movq xmm2, r11",
                "mov ecx, DWORD PTR [r11]",
                "dec ecx",
                f"cmp ecx, DWORD PTR [r10+{fields['JSShape.prop_count']}]",
                "jae " + miss,
                *properties,
                "lea rax, [rax+rcx*8]",
                "cmp DWORD PTR [rax+4], r9d",
                "jne " + miss,
                "test DWORD PTR [rax], 3221225472",
                "jnz " + slow,
            ]
            if g["diagnostics"]:
                probe += ["lock inc QWORD PTR [rip+JS_FrameOwnBytecodeData+" + str(8 * kind) + "]"]
            probe += ["jmp " + data, miss + ":"]
            if g["diagnostics"]:
                probe += ["lock inc QWORD PTR [rip+JS_FrameOwnBytecodeData+32]"]
            fill = ["movq r11, xmm2", "lea eax, [rcx+1]", "mov DWORD PTR [r11], eax"]
            if g["diagnostics"]:
                fill += ["lock inc QWORD PTR [rip+JS_FrameOwnBytecodeData+24]"]
            fill += [data + ":"]
            # The tail reservation still caps at2048. Long-code admission may
            # use IC metadata, but must never index this legacy hint plane.
            long_fallback = p + "_long_original"
            external.add(old)
            length_guard = [
                "mov r11, QWORD PTR [rbp+80]",
                f"cmp DWORD PTR [r11+{fields['JSFunctionBytecode.byte_code_len']}], 2048",
                "ja " + long_fallback,
            ]
            body = [
                *length_guard,
                *prefix,
                *probe,
                *rest[: found + 1],
                *fill,
                *rest[found + 1 :],
                long_fallback + ":",
                "jmp " + old,
            ]
            labels = {x[:-1] for x in body if x.endswith(":")}
            for x in body:
                m = re.fullmatch(r"j\w+ (\w+)", x)
                if m and m[1] not in labels:
                    external.add(m[1])
                assert not re.match(r"^(?:call|ret|push|pop)\b", x) and not re.search(
                    r"\b(?:rsp|esp)\b", x
                ), x
            blocks.append((name, body))
            contracts.append(
                dict(
                    family=tag,
                    kind=kind,
                    entry=name,
                    original_entry=old,
                    original_slow=slow,
                    original_source=filename,
                    original_source_sha256=hashlib.sha256(text.encode("ascii")).hexdigest(),
                    original_handler=original,
                    original_prefix=prefix,
                    cloned_hash_and_probe=rest[: found + 1],
                    cloned_value_rc_dispatch=rest[found + 1 :],
                    cache="Live bytecode allocation tail, align4(code_buf+len)+((PC-code_buf)&~3),uint32 slot+1,zero unknown. Current bounds/atom/data/value proof. No shared cells, cache key, shape/object/value retention or weak owner.",
                    ABI="Original receiver/refcount/PC/SP/RDI contract. Volatile GPR/XMM2 only, no CALL/RSP/allocation/poll/GC in opcode. Existing root VM CFI; bytecode roots own the tail lifetime.",
                    status="unqualified prototype; no performance claim",
                )
            )
    if property_ic_enabled:
        fallbacks = []
        live_names = {}
        for contract, (name, body) in zip(contracts, blocks):
            fallback = name.replace("JS_FrameOwnBytecode", "JS_FrameOwnBytecodeFallback")
            live = fallback + "_live"
            atom = "mov r9d, DWORD PTR [r12+1]"
            assert body.count(atom) == 1
            at = body.index(atom)
            body = body[:at] + [live + ":"] + body[at:]
            live_names[contract["original_entry"]] = live
            contract = dict(
                contract,
                entry=fallback,
                role="Retained R9 slot-hint fallback for dictionary/mega/OFF paths",
            )
            fallbacks.append((fallback, body, contract))
        method_learning = (
            msvc and not g["diagnostics"] and abi["reference_count_model"] == "inline-header"
        )
        if method_learning:
            main = (_frame_build_file(build, "quickjs-interpreter-register-win64.S")).read_text(
                encoding="ascii"
            )
            publication = main.split("interp_property_slow_get_field2:\n", 1)[1].splitlines()[:4]
            assert publication == [
                "mov QWORD PTR [rbx], rbp",
                "mov QWORD PTR [rbx+16], r12",
                "mov QWORD PTR [rbx+24], r13",
                "mov rcx, rbx",
            ]
        primary, new_external, g, new_contracts = property_blocks(
            build, abi, g, fallbacks=live_names, method_learning=method_learning
        )
        blocks = primary + [(name, body) for name, body, _ in fallbacks]
        contracts = new_contracts + [contract for _, _, contract in fallbacks]
        definitions = {name for name, _ in blocks} | {
            line[:-1] for _, body in blocks for line in body if line.endswith(":")
        }
        external = (external | new_external) - definitions
    if not g["diagnostics"] and module(_frame_project_root(), "property_ic_native").enabled(build):
        if msvc:
            # The MSVC VM retains distinct get_var/get_var_undef ready labels.
            # Keep separate stackless entries so every failed guard resumes
            # its exact original opcode without a new dispatch or saved state.
            for kind in ("GetVar", "GetVarUndef"):
                extra, symbols, proof = symbol_global_blocks(
                    abi,
                    source=_frame_project_root(),
                    name="JS_FrameSymbolGlobal" + kind + "Condition",
                    old="JS_FrameSymbolGlobal" + kind + "OriginalReady",
                    prefix="symbol_global_" + kind,
                )
                blocks += extra
                external |= symbols
                contracts += proof
        else:
            extra, symbols, proof = symbol_global_blocks(abi, source=_frame_project_root())
            blocks += extra
            external |= symbols
            contracts += proof
    return blocks, external, g, contracts


def symbol_global_blocks(
    abi,
    source,
    name="JS_FrameSymbolGlobalCondition",
    old="JS_FrameSymbolGlobalOriginalReady",
    prefix="symbol_global",
):
    # Enter only from the existing resolved-cell hit after RAX/RDX are loaded.
    # Avoid a guard on every DUP. Missing cell/accessor/TDZ keeps all old paths.
    names = re.findall(
        r"^\s*DEF\(\s*(\w+)", _frame_source_file(source, "quickjs-opcode.h").read_text(), re.M
    )
    assert abi["reference_count_model"] in ("inline-header", "allocator-prefix")
    ids = {n: i for i, n in enumerate(names)}
    f = abi["offsets"]
    rc = abi_constants(abi)["QJS_ABI_REF_COUNT_OFFSET"]
    p = prefix
    body = [
        "cmp edx, -8",
        "jne " + old,
        "cmp BYTE PTR [rip+JS_FrameOwnBytecodeData+6], 1",
        "jne " + old,
        "cmp QWORD PTR [r13-8], -8",
        "jne " + old,
        "mov r10, QWORD PTR [r13-16]",
        # An arbitrary existing operand need not be a DUP. Last ownership
        # preserves original finalization/C semantics instead of committing.
        f"cmp DWORD PTR [r10{rc:+d}], 1",
        "jle " + old,
        f"cmp DWORD PTR [rsi+{f['JSContext.interrupt_counter']}], 1",
        "jle " + old,
        "mov r8, QWORD PTR [rbp+80]",
        f"mov r9d, DWORD PTR [r8+{f['JSFunctionBytecode.byte_code_len']}]",
        f"mov r11, QWORD PTR [r8+{f['JSFunctionBytecode.byte_code_buf']}]",
        "add r9, r11",
        "lea r8, [r9-11]",
        "cmp r12, r8",
        "ja " + old,
        "cmp r12, r11",
        "jb " + old,
        f"cmp BYTE PTR [r12+5], {ids['strict_eq']}",
        "jne " + old,
        "lea r8, [r12+6]",
        "movzx ecx, BYTE PTR [r8]",
        f"cmp ecx, {ids['if_true8']}",
        "je " + p + "_true8",
        f"cmp ecx, {ids['if_false8']}",
        "je " + p + "_false8",
        f"cmp ecx, {ids['if_true']}",
        "je " + p + "_true32",
        f"cmp ecx, {ids['if_false']}",
        "jne " + old,
        "cmp rax, r10",
        "je " + p + "_fall32",
        "jmp " + p + "_take32",
        p + "_true32:",
        "cmp rax, r10",
        "jne " + p + "_fall32",
        p + "_take32:",
        "movsxd rcx, DWORD PTR [r8+1]",
        "lea r8, [r8+rcx+1]",
        "jmp " + p + "_commit",
        p + "_fall32:",
        "add r8, 5",
        "jmp " + p + "_commit",
        p + "_true8:",
        "cmp rax, r10",
        "jne " + p + "_fall8",
        "jmp " + p + "_take8",
        p + "_false8:",
        "cmp rax, r10",
        "je " + p + "_fall8",
        p + "_take8:",
        "movsx rcx, BYTE PTR [r8+1]",
        "lea r8, [r8+rcx+1]",
        "jmp " + p + "_commit",
        p + "_fall8:",
        "add r8, 2",
        p + "_commit:",
        "cmp r8, r11",
        "jb " + old,
        "cmp r8, r9",
        "jae " + old,
        f"sub DWORD PTR [r10{rc:+d}], 1",
        "sub r13, 16",
        f"dec DWORD PTR [rsi+{f['JSContext.interrupt_counter']}]",
        "mov r12, r8",
        "movzx ecx, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rcx*8]",
    ]
    return (
        [(name, body)],
        {"JS_FrameOwnBytecodeData", old},
        [
            dict(
                name=name,
                scope="Exact existing global/lexical resolved-cell hit only. RAX/RDX retained on every failure. Symbol global already owned by binding; consume existing lhs only when it retains another owner. One original conditional poll. No CALL/RSP/allocation/new cache/new owner. Original code/stack/dispatch and ready label on failure.",
            )
        ],
    )


def has_tables(co):
    return any(
        s["name"] in ("interp_table", "JS_FramePublishDirtyTable") for s in co.all_symbols.values()
    )


def packet(image):
    raw = bytearray(image.read_bytes())
    pe = struct.unpack_from("<I", raw, 60)[0]
    opt = pe + 24
    at = opt + struct.unpack_from("<H", raw, pe + 20)[0]
    sections = []
    for i in range(struct.unpack_from("<H", raw, pe + 6)[0]):
        pos = at + 40 * i
        name = raw[pos : pos + 8].rstrip(b"\0").decode("ascii")
        size, rva, physical_size, physical = struct.unpack_from("<IIII", raw, pos + 8)
        sections.append(
            dict(
                name=name,
                size=size,
                rva=rva,
                physical_size=physical_size,
                physical=physical,
                flags=struct.unpack_from("<I", raw, pos + 36)[0],
            )
        )
    found = [
        s
        for s in sections
        if s["name"] == CFI
        or (s["name"] == ".qjzzlf" and MAGIC in raw[s["physical"] : s["physical"] + s["size"]])
    ]
    if not found:
        return None
    assert len(found) == 1
    s = found[0]
    assert s["flags"] & 0xE0000000 == 0x40000000
    data = raw[s["physical"] : s["physical"] + s["size"]]
    starts = [i for i in range(len(data)) if data.startswith(MAGIC, i)]
    assert len(starts) == 1
    start = starts[0]
    ends = [i for i in range(len(data)) if data.startswith(FOOTER, i)]
    assert len(ends) == 1
    end = ends[0]
    assert end > start + 32 and (end - start - 32) % 12 == 0
    native = [bytes(data[i : i + 12]) for i in range(start + 32, end, 12)]
    capacity, version = struct.unpack_from("<II", data, end + 16)
    assert version == 1 and end + 24 + capacity <= s["size"]
    return raw, opt, sections, s, native, end + 24, capacity


def strip_native_before_parent(image):
    """Parent's fixed RO packet never receives this independent contribution."""
    p = packet(image)
    if not p:
        return
    raw, opt, sections, s, native, relative, capacity = p
    directory = opt + 112 + 3 * 8
    rva, size = struct.unpack_from("<II", raw, directory)
    current = next(
        v for v in sections if v["rva"] <= rva and rva + size <= v["rva"] + v["physical_size"]
    )
    off = current["physical"] + rva - current["rva"]
    rows = [bytes(raw[i : i + 12]) for i in range(off, off + size, 12)]
    extra = set(native)
    filtered = [r for r in rows if r not in extra]
    if len(filtered) == len(rows):
        return
    table = b"".join(filtered)
    assert len(table) <= capacity
    target = s["physical"] + relative
    raw[target : target + capacity] = table + bytes(capacity - len(table))
    struct.pack_into("<II", raw, directory, s["rva"] + relative, len(table))
    image.write_bytes(raw)


"""Exact creator allocation CALL operands only; no constructor/core recompilation."""


def bytecode_source_contract(source):
    text = _frame_source_file(source, "quickjs.c").read_text(encoding="utf-8")
    lines = text.splitlines()
    layout = load_layout(source)
    alloc = [
        i + 1 for i, x in enumerate(lines) if x.strip() == "b = js_mallocz(ctx, function_size);"
    ]
    assert len(alloc) == 2, ("Need inventory of every bytecode creator", alloc)
    for before in ("function_size += fd->byte_code.size;", "function_size += bc.byte_code_len;"):
        i = next(i for i, x in enumerate(lines) if x.strip() == before)
        assert lines[i - 1].strip() == "byte_code_offset = function_size;"
        assert (
            lines[i + 1].strip() == ""
            and lines[i + 2].strip() == "b = js_mallocz(ctx, function_size);"
        )
    assert sum(bool(re.search(r"\bb->byte_code_buf\s*=", x)) for x in lines) == 2
    assert (
        "bc_buf = (uint8_t*)b + byte_code_offset;" in text and "b->byte_code_buf = bc_buf;" in text
    )
    assert "b->byte_code_buf = (void *)((uint8_t*)b + byte_code_offset);" in text
    assert "BC_READ_FLAG_ROM_DATA" not in text and "read_only_bytecode" not in text
    for size_prefix in ("fd", "bc"):
        member = "fd->" if size_prefix == "fd" else "bc."
        if layout["reference_count_model"] == "allocator-prefix":
            expected = (
                "    function_size = sizeof(*b);\n"
                "    cpool_offset = (function_size + 7) & ~7;\n"
                "    function_size = cpool_offset + "
                + member
                + "cpool_count * sizeof(*"
                + member
                + "cpool);"
            )
        else:
            assert layout["reference_count_model"] == "inline-header"
            assert layout["sizes"]["JSFunctionBytecode"] % 8 == 0
            expected = (
                "    function_size = sizeof(*b);\n"
                "    cpool_offset = function_size;\n"
                "    function_size += " + member + "cpool_count * sizeof(*" + member + "cpool);"
            )
        assert text.count(expected) == 1, ("Need4-aligned producer seed", size_prefix)
    assert "function_size += (fd->arg_count + fd->var_count) * sizeof(*b->vardefs);" in text
    assert "function_size += fd->closure_var_count * sizeof(*fd->closure_var);" in text
    assert "function_size += local_count * sizeof(*bc.vardefs);" in text
    assert "function_size += bc.closure_var_count * sizeof(*bc.closure_var);" in text
    opcode = _frame_source_file(source, "quickjs-opcode.h").read_text(encoding="utf-8")
    for name in ("get_field", "get_field2"):
        assert len(re.findall(r"^\s*DEF\(\s*" + name + r"\s*,\s*5\s*,", opcode, re.M)) == 1, (
            "Need5-byte property opcodes",
            name,
        )
    return dict(
        source_sha256=sha(_frame_source_file(source, "quickjs.c")),
        allocation_source_lines=alloc,
        bytecode_is_final_member_in_both_creators=True,
        all_bytecode_buffer_assignments_enumerated=True,
        reservation="Schema2. Production creators (js_create_function, JS_ReadFunctionBytecode) call JS_FrameOwnBytecodeAllocateCodeContext(ctx, function_size, code_len): extra=6+code_len for 0<code_len<=FRAME_MAX_CODE(2048), 0 otherwise (code_len 0/1/2047/2048/2049 -> extra 0/7/2053/2054/0 B). Legacy compatibility entry JS_FrameOwnBytecodeAllocateContext(ctx, function_size) retains extra=6+min(original_function_allocation_bytes,FRAME_MAX_CODE(2048)). Both producers 4-align code_buf; Cell=align4(code_end)+(PC_offset&~3)=(PC&~3)+ceil4(code_len); all property instructions are 5 bytes so distinct valid starts have distinct floor(PC/4) with no collisions.",
        fallback="Optional nonthrowing enlarged calloc failure or pre-CRT allocation permanently disables native hint mode before returning an original-size block. Configure CAS can initialize only mode0 and never reenables mode2. Existing ON opcode has no C/GC safepoint and can only hold a previously enlarged live bytecode. No weak owner or extra JS roots.",
    )


def decoded_allocation_refcount_path(decoded, first, ref_offset):
    """Prove the non-null return edge reaches an allocated-pointer RC store.

    MSVC can move the failure block/epilogue between CALL and success. Follow
    the decoded null test rather than increasing an arbitrary byte window.
    Only pointer copies, the null test and its explicit branch are admitted.
    """
    aliases = {"rax"}
    pc = first
    nonnull = False
    operand = (
        r"(?:\+0x0)?"
        if ref_offset == 0
        else re.escape(("+" if ref_offset > 0 else "-") + "0x" + format(abs(ref_offset), "x"))
    )
    store = re.compile(r"^mov\s+DWORD PTR \[(\w+)" + operand + r"\],0x1$")
    for _ in range(8):
        if pc not in decoded:
            return []
        row = decoded[pc]
        instruction = row["instruction"]
        match = store.fullmatch(instruction)
        if match:
            return [row] if nonnull and match[1] in aliases else []
        match = re.fullmatch(r"mov\s+(r\w+),(r\w+)", instruction)
        if match and match[2] in aliases:
            aliases.add(match[1])
            pc += len(bytes.fromhex(row["code"]))
            continue
        match = re.fullmatch(r"test\s+(r\w+),\1", instruction)
        if match and match[1] in aliases:
            branch_pc = pc + len(bytes.fromhex(row["code"]))
            branch = decoded.get(branch_pc)
            if not branch:
                return []
            edge = re.fullmatch(r"(je|jz|jne|jnz)\s+0x([0-9a-f]+)", branch["instruction"])
            if not edge:
                return []
            nonnull = True
            pc = (
                row["function_start"] + int(edge[2], 16)
                if edge[1] in ("jne", "jnz")
                else branch_pc + len(bytes.fromhex(branch["code"]))
            )
            continue
        return []
    return []


"""MS append-only code/RW/RO groups already owned by the actual parent.

Do not add COFF group kinds for each feature: their debug catalog lives before
the interpreter sections. Preserve new metadata as one contiguous late packet.
"""
