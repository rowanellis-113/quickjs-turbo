# Reuse the complete SysV x86-64 native test matrix (excluding GNU-binutils-only ELF checks).
set(qjs_linux_abi_dir "${qjs_android_x86_abi_dir}")
include("${CMAKE_CURRENT_LIST_DIR}/../linux/InterpreterTests.cmake")
