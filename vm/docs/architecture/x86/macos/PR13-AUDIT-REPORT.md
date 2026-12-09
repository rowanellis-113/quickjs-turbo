# PR #13 `MACOS_X86_64` 对齐外部审计与复核闭环报告

- **审计与复核对象**：PR #13（分支 `perf/wave1-7-8b-wasi-cdp`）+ 本地 `MACOS_X86_64` 对齐补丁（15 个代码/测试文件 + 本报告）
  - **初审受测版本**：`3c404b0850a2caa09c5ad8fc72589b2cfc6b0f17` + 初版对齐补丁（完成全量 993/993 CTest、Debugger ON 10/10、Zero-Python Pregen 138 文件、SDK 安装消费与 Intel macOS 基准对比）
  - **闭环复验版本**：已变基至远端最新提交 `8c5895527736e45e78f3ecc2974384b71dc2a208` + P1/P2 修复补丁（在 `8c58955` 上完成 `QJS_HYBRID_GC=ON` 与 `QJS_HYBRID_GC=OFF` 两组干净构建与校验；`QJS_HYBRID_GC=ON` 产物 `qjs` 与 `3c404b0` 版本 SHA-256 逐字节一致：`8afbca2a6c139cfe761d3bd4f1d494458dce883f15de662155f96d384aa454d4`）
- **受测环境**：Intel macOS x86-64（`MacBookPro14,1`，Intel Core i5-7360U，Darwin 22.6.0，Apple Clang 15.0.0，Xcode CLT Python 3.9.6）
- **日期**：2026-12-08
- **最终结论**：**签发门槛已全部闭环（0 项未闭环 P0/P1）**

---

## 1. 变更范围概览

全部改动共 15 个代码/测试文件 + 1 份审计文档，未触碰任何 19 个上游 QuickJS-NG `0.17.0` 根文件（`7b5f588e0f9b643e2996f291bfc861abeaceddc2`）：

| 类别                            | 文件                                                                                                                                                                                                                                                                                                                                                                 | 改动摘要                                                                                                                                                                                                                                                                                                                                                                          |
| ------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| x86-64 SysV VM 生成             | `vm/tools/x86/linux/generate-vm.py`                                                                                                                                                                                                                                                                                                                                  | 修复 `interp_put_array_el_rc_free` 在 `stream["eq_code"]` 上静默失效问题，启用 `JS_LinuxPutArrayElRcFree`；新增 `OP_close_loc` 原生 ASM 快路径 `JS_LinuxCloseLoc`                                                                                                                                                                                                                 |
| macOS Mach-O 适配与校验         | `vm/tools/x86/macos/adapt_macho.py`、`vm/tools/x86/macos/record-native.py`、`vm/tests/x86/macos/test_macho_x86.py`                                                                                                                                                                                                                                                   | 对 `qjs_inline_property_current` 施加 `always_inline`；抽出共用函数 `expected_opt_asm_syms(layout)`（按 `JSRuntime.drc_ok` 筛选，`QJS_HYBRID_GC=ON` 强查 26 项、`OFF` 强查其余 25 项），统一必查符号与 `__TEXT,__qjs_opt` 节区校验（含 `dirty_*` 镜像）；补充 `#private` / `close_loc` CFI 重命名与 ON/OFF 单测                                                                   |
| macOS Python 3.9 兼容与基准收据 | `vm/tools/common/bench/{jetstream10,bootstrap,run_bench}.py`、`vm/tools/common/bench/realworld-npm100/{run_realworld_bench,run_upstream_tests}.py`、`vm/ci/{verify_test262,generate_readme_charts,test_ci_helpers}.py`、`vm/tools/wasm/build_wasi_peers.py`、`vm/tests/common/fuzzing/fuzz_eval_diff.py`、`vm/tests/common/stability/test_ecosystem_differential.py` | 修复 `jetstream10.py` 缺少 `from __future__ import annotations` 导致的 Python 3.9 `int \| None` 崩溃；将本次 macOS 对齐补丁及已测路径中的 `Path.write_text(..., newline="\n")` 替换为兼容 Python 3.9 且保持 LF 的 `open(..., newline="\n")`；修正 `run_bench.py` 在 macOS 下收据误报 `"cpu_pin": 2` 的问题，拆分 `cpu_pin_requested` / `cpu_pin_effective` / `cpu_pin` 并补充单测 |

---

## 2. 审计与独立复核闭环清单

### [P1 · 已闭环] `-DQJS_HYBRID_GC=OFF` 时 `record-native.py` 误报缺失 `JS_LinuxGetArrayElStrKey`

- **位置**：`vm/tools/x86/macos/record-native.py`、`vm/tests/x86/macos/test_macho_x86.py`
- **复现确认**：关闭 `QJS_HYBRID_GC` 时，`layout["offsets"]` 不含 `JSRuntime.drc_ok`，`generate-vm.py:1097` 不生成 `JS_LinuxGetArrayElStrKey`，其余 25 个 opt ASM 桩正常生成。初版无条件强查导致 `qjs` 链接完成后在 `record-native.py` 失败。
- **修复与闭环验证**：
  - 将 `JS_LinuxGetArrayElStrKey` 拆为 `HYBRID_GC_OPT_ASM_SYMS`，必查符号检查与 `__TEXT,__qjs_opt` 节区检查共用同一份 `expected_opt_asm_syms(layout)` 列表。
  - 在最新提交 `8c58955` 上通过 `QJS_HYBRID_GC=ON`（26/26 opt 桩，`required_symbols_verified=406`）与 `QJS_HYBRID_GC=OFF`（25/25 opt 桩，`required_symbols_verified=400`）两组干净构建与 CTest 复验。

### [P2 · 已闭环] `run_bench.py` 在 macOS 下收据误报生效绑核

- **位置**：`vm/tools/common/bench/run_bench.py`、`vm/ci/test_ci_helpers.py`
- **说明**：初版报告误将 `jetstream10.py` 与 `run_bench.py` 混为一谈。实测中 `jetstream10.py` 会如实标注 `unpinned (requested CPU...)`，而 `run_bench.py --target macos --cpu 2` 未对子进程绑核，却在收据中写入 `"cpu_pin": 2`。
- **修复与说明**：
  - `run_bench.py` 新增 `effective_cpu_pin()`，在收据 `host` 中区分 `cpu_pin_requested`、`cpu_pin_effective` 与 `cpu_pin`（macOS 下 `cpu_pin` 为 `null`、`cpu_pin_effective` 为 `false`），并在 `vm/ci/test_ci_helpers.py` 补齐单测。
  - 注明：Apple XNU 的 `THREAD_AFFINITY_POLICY`（`osfmk/mach/thread_policy.h`）仅提供 L2/核心亲和性调度提示，不提供 Linux `taskset` 式的硬固定核心保证。

### [P2 · 后续跟踪] 其余非阻塞观察项与既有限制

1. **Linux x86-64 `record-native.py` 段归属校验对称性**：`vm/tools/x86/linux/record-native.py` 通过 `VM.json` 动态校验符号存在性与 FDE 覆盖，完全兼容本次 `generate-vm.py` 改动，但尚未像 macOS 侧一样强查 `.qjs_linux_opt` 段归属，可在后续 PR 同步补齐。
2. **Python 3.9 `write_text(..., newline=...)` 覆盖边界**：本次修复范围严格为**本次 macOS 对齐补丁及已测路径**（`test_ci_helpers.py` 28/28、macOS 基准与 CI 辅助路径在 Xcode CLT Python 3.9.6 全绿）。PR #13 修改的 Win64 生成器（`vm/tools/x86/win64/prepare_win64_native.py`）以及仓库其余非 macOS 历史脚本（Android/WASI 工具等）仍使用 `write_text(..., newline="\n")`，需 Python 3.10+。
3. **既有限制 — `MACOS_X86_64` 组合 `-DQJS_PROPERTY_IC=OFF`**：在 `main@8d1ebbc` 与 `8c58955` + 本补丁上，`MACOS_X86_64` 配置均接受 `-DQJS_PROPERTY_IC=OFF`，随后在编译期因缺失 `JSRuntime.property_ic_epoch` 失败。该问题为既有主干限制（非本次引入），独立跟踪。

---

## 3. 核心正确性、内存安全与 ABI 核查

| 核查维度                                                   | 结果     | 核查证据                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| ---------------------------------------------------------- | -------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `JS_LinuxPutArrayElRcFree`（`eq_code` 补丁与 RC 释放安全） | **PASS** | `vm/src/common/kernel/fast-slow-ops.inc:1524-1569` 先写入新元素并清空 `sp[-3..-1]`，更新 `state->{pc,sp}` 与 `frame->sf.{cur_sp,cur_pc}`，再于 `js_frame_begin_c` / `js_frame_finish_c` 区间内释放 `old_val` 与 `arr`；自引用（`r9 == r8`）已在 `generate-register.py:757` 拦截至 `interp_slow`；Dirty 路径由 `publication.py` 自动生成 `_dirty_JS_LinuxPutArrayElRcFree` 与 `_JS_FramePublishBefore_FastPutArrayElRcFree`，调用前正确发布帧。                                                               |
| `JS_LinuxCloseLoc`（`OP_close_loc` 语义与字段宽度）        | **PASS** | `quickjs-opcode.h:181` 确认 `DEF(close_loc, 3, 0, 0, loc)` 固定 3 字节；`quickjs.c:434,437` 确认 `JSStackFrame.var_refs` 为 64 位指针、`var_ref_count` 为 `uint16_t`（与 `movzx ecx, WORD PTR` 精确匹配）；仅在 `var_refs == NULL` 或 `var_ref_count <= 4` 且槽位全空时 `add r12, 3`，其余回落 `interp_slow`；与 Win64 `JS_Win64CloseLoc` / ARM64 `.Lfast_close_loc` 一致；Debugger 附加态走 `JS_DebugCallInternal` 不受绕过。                                                                               |
| `qjs_inline_property_current` 强制内联                     | **PASS** | `vm/tools/x86/linux/inline_objects.py:13` 无条件包含 `src/common/property/inline-properties.h`（ON/OFF 下源码锚点计数恒为 1）；仅扩展 `vm/tools/x86/macos/adapt_macho.py`，对 `MACOS_ARM64` 零影响；`nm` 实测二进制中 0 out-of-line 符号残留。                                                                                                                                                                                                                                                               |
| Mach-O 段布局、Unwind 与 TLS 缩减                          | **PASS** | PIE / 非可执行栈 / W^X 全通过；`__TEXT,__qjs_opt` 位于 `__TEXT,__const` 之前且具 `S_ATTR_PURE_INSTRUCTIONS`；全部预期 opt ASM 桩（含 `dirty_*` 镜像）落入 `__TEXT,__qjs_opt`；整个 Mach-O 映像含 `793` 条 FDE（`QJS_HYBRID_GC=OFF` 为 `780` 条），其中 `_JS_CVMRunFastSegment` 拥有 **1 条独立 FDE** 完整覆盖 `__TEXT,__qjs_cvm` 全部 `13,128` 字节并通过 compact-unwind 校验；TLS `__DATA,__thread_bss` 随 `rt->fast_cache_slots[8]` 缩减至 `568 B`；`quickjs-turbo.pc` 使用相对路径 `${pcfiledir}/../..`。 |
| 架构边界与上游不可变性                                     | **PASS** | `test_arch_boundaries.py`、`validate_layout.py --require-native`、`test_debugger_overlay_contract.py`、`test_property_ic_generator.py`、`test_c_source_match.py` 全部通过；19 个上游根文件零变更。                                                                                                                                                                                                                                                                                                           |

---

## 4. 实测验证矩阵（含受测基线与复现条件）

| 验证项目                                        | 受测基线                                            | 配置 / 复现条件                                                                                                                                                                                               | 结果                                                                                                      |
| ----------------------------------------------- | --------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------- |
| Release `QJS_HYBRID_GC=ON` 干净构建 + 核心测试  | **`8c58955` + 终版补丁**                            | `-DQJS_FRAME_BACKEND=MACOS_X86_64 -DQJS_PROPERTY_IC=ON -DQJS_HYBRID_GC=ON`                                                                                                                                    | **PASS**（`required_symbols_verified=406`，映像 FDE `793`，`qjs` SHA-256 与 `3c404b0` 一致）              |
| Release `QJS_HYBRID_GC=OFF` 干净构建 + 核心测试 | **`8c58955` + 终版补丁**                            | `-DQJS_FRAME_BACKEND=MACOS_X86_64 -DQJS_PROPERTY_IC=ON -DQJS_HYBRID_GC=OFF`                                                                                                                                   | **PASS**（`required_symbols_verified=400`，映像 FDE `780`，`PLATFORM_FASTPATHS_OK`，6/6 目标 CTest 全通） |
| Release 全量 CTest（993 项）                    | `3c404b0` + 对齐补丁（独立复核亦于 `8c58955` 复验） | **`ulimit -Sn 256`**（当 macOS 宿主 fd 软上限高达 `1048575` 时，上游 `tests/test_std.js` 的 100 ms 管道回调断言在原版 QuickJS 0.17.0 与候选版均会触发 `992/993`；将测试子进程设 `ulimit -Sn 256` 后全量通过） | **993/993 PASS**                                                                                          |
| Debugger 构建 + 测试                            | `3c404b0` + 对齐补丁                                | `-DQJS_DEBUGGER=ON -DQJS_FRAME_BACKEND=MACOS_X86_64`                                                                                                                                                          | **10/10 PASS**                                                                                            |
| Zero-Python Pregen 导出与重编                   | `3c404b0` + 对齐补丁                                | `export-pregen.py`（138 文件）+ `-DQJS_USE_PREGEN_ASM=ON`                                                                                                                                                     | **PASS**（`PLATFORM_FASTPATHS_OK`）                                                                       |
| SDK 安装与 C/C++11 消费链接                     | `3c404b0` + 对齐补丁（独立复核 C/C++11 2/2）        | `cmake --install` + 可重定位 `quickjs-turbo.pc`                                                                                                                                                               | **PASS**                                                                                                  |
| CI Helper / Mach-O 策略 / 架构与格式校验        | **`8c58955` + 终版补丁**                            | `test_ci_helpers.py`（Python 3.9.6）、`test_macho_x86.py`、`test_arch_boundaries.py`、`validate_layout.py --require-native`、`ruff format --check`、`prettier --check`                                        | **28/28 PASS** / 全绿                                                                                     |

---

## 5. Intel macOS x86-64 基准快照（`3c404b0` + 对齐补丁，与 `8c58955` `ON` 二进制逐字节一致）

- **`realworld-npm100`（100/100 Node.js 差分全通，2 轮正反交替）**：
  - 4 引擎同机对比：QuickJS-Turbo **`38.24 ms`**（vs `PORTABLE` `45.41 ms` **1.19×**、vs Bellard `48.62 ms` **1.25×**、vs Stock NG 0.17.0 `53.74 ms` **1.41×**，12/12 全类别胜 NG，95/100 胜 NG）。
  - 对决 `main (3081acec)`：**`39.60 ms` vs `42.78 ms`（+8.0%，1.08×）**，11/12 类别提速（Crypto & IDs `+21.6%`、State & Reactivity `+12.7%`），中位峰值 RSS `3.2 MiB` vs `3.4 MiB`。
- **JetStream-17（17/17 校验全通，Darwin `THREAD_AFFINITY_POLICY` 提示 + 2 轮正反交替）**：`163.31 ms` vs `main` `164.04 ms`（`+0.45%`；`bigint-noble-ed25519` `+7.48%`、`prettier-wtb` `+6.09%`、`Air` `+5.45%`）。
- **V8-v7 / micro56（对决 `main`）**：V8-v7 `1606.0` vs `1626.7`（`-1.27%`，静默轮 `1666.5` vs `1637.5` `+1.77%`）；micro56 `44.91 ns` vs `44.43 ns`（`-1.06%`，在代码布局波动范围内）。
