# Debugging QuickJS-Turbo with Chrome DevTools

## Pause on the first line

The inspector is off by default. From the repository root, build an inspector-enabled CLI and launch the bundled Hello World example.

```sh
cmake -S vm -B build/inspector -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_DEBUGGER=ON
cmake --build build/inspector --target qjs_exe
./build/inspector/qjs --std --inspect-brk examples/hello.js
```

1. Open `http://127.0.0.1:9229/json/list` in Chrome. Copy the target's `devtoolsFrontendUrl` value into the address bar and open it.
2. In **Sources**, execution pauses on `console.log("Hello World")`. Choose **Resume script execution** to print `Hello World` and finish the program.

Keep `--std` for this example. With the default Linux build, the one-line script can otherwise emit its initial pause with an empty call stack.

With `--inspect`, the script starts immediately and DevTools can attach while it runs. Use `--inspect-wait` to wait for a client before running and keep an idle program available until the client disconnects. To choose another port, pass it after `=`, for example `--inspect-brk=127.0.0.1:9230`, and use that port in the discovery URL.

You can also enable the inspector without changing CLI flags via `QJS_INSPECT` or `QJS_INSPECT_BRK` (when no explicit `--inspect*` flag is passed; `QJS_INSPECT_BRK` takes precedence). Accepted values: `1` / `true` (default `127.0.0.1:9229`), `port`, `host:port`, or `[::1]:port`:

```sh
QJS_INSPECT_BRK=127.0.0.1:9230 ./build/inspector/qjs --std examples/hello.js
```

## What you can inspect

| Task | How to use it |
| --- | --- |
| Source debugging | Set a line breakpoint in **Sources**, step through calls, and evaluate a Watch expression in the selected frame. For an esbuild bundle, enable linked source maps and keep the `.map` file beside the bundle so DevTools can resolve the original files. |
| CPU profile | Start the CPU profiler before the work of interest, resume JavaScript if paused, and stop recording while the target is still connected. `Profiler.start` and `Profiler.stop` collect samples at engine safe points as JavaScript executes. |
| Heap snapshot | In **Memory**, select **Heap snapshot** and take a snapshot while the objects of interest are still live. QuickJS streams the heap graph to DevTools. |

For source display and line breakpoints, launch the JavaScript source. With deserialized `qjsc` bytecode, exception pauses, CPU profiles and heap snapshots are available, but the inspector does not register the original source for line breakpoints. [Source and bytecode regression tests](../../../tests/common/test_debugger_bytecode.py)

## Embedding the inspector

The engine debug core lives in `libqjs`. It exposes breakpoints, stack frames, sampling, and peak-bounded heap snapshots through `quickjs-turbo-debug.h`. Link `quickjs-turbo::qjs-cdp-core` for the serverless Chrome DevTools Protocol (CDP) session (zero listener sockets or background threads), creating a session with `QJS_CdpCreate`, registering embedder hooks via `QJS_CdpSetEmbedderHooks`, and feeding incoming messages to `QJS_CdpDispatch`. Link `quickjs-turbo::qjs-cdp` when you also want the built-in loopback HTTP/WebSocket dev server.

For the built-in server, initialize the options with `QJS_CdpServerOptionsInit`, call `QJS_CdpStartServer` on the engine thread, and service `QJS_CdpPoll` from the host event loop. Call `QJS_CdpStopServer` before freeing the host context. [Public API](../../../quickjs-turbo-debug.h) · [Serverless CDP consumer](../../../tests/common/consumer/cdp_core_consumer.cc) · [Built-in server consumer](../../../tests/common/consumer/cdp_consumer.cc)

> [!IMPORTANT]
> CMake consumers linking `quickjs-turbo::qjs` automatically inherit `-DQJS_DEBUGGER`. For non-CMake integrations (Make, Meson, Rust FFI, etc.), prefer `pkg-config --cflags --libs quickjs-turbo-cdp` (or `quickjs-turbo-wasi-cdp` for WASI), which injects `-DQJS_DEBUGGER=1` and the required link flags automatically. Only if `pkg-config` is unavailable, define `-DQJS_DEBUGGER=1` manually when including `quickjs-turbo-debug.h`; otherwise only `QJS_DebugIsSupported()` is declared.

## Platform support

All targets default to `-DQJS_DEBUGGER=OFF` (including prebuilt Release SDKs). Enable `-DQJS_DEBUGGER=ON` when building from source (cannot be combined with `-DQJS_DISABLE_PARSER=ON`; offline Pregen bundles must match the same `QJS_DEBUGGER` setting).

| Target / Backend | `qjs-cdp-core` (serverless) | `qjs-cdp` (built-in WS / `--inspect`) | Notes |
| --- | :---: | :---: | --- |
| Linux `x86-64` / `ARM64` (`LINUX_X86_64`, `LINUX_AARCH64`) | Yes | Yes | CI-verified with real Chrome DevTools (`debugger.yml`) |
| Windows `x64` MSVC (`/MD`, `/MT`) & MinGW (`WIN_X86_64`) | Yes | Yes | `ws2_32`/`bcrypt` dynamically loaded so `/MT` stays `KERNEL32.dll`-only; MSVC CI-verified with real Chrome |
| macOS `x86-64` / `ARM64` (`MACOS_X86_64`, `MACOS_ARM64`) | Yes | Yes | CI-verified with real Chrome DevTools (`debugger.yml`) |
| Android NDK (`ANDROID_ARM64`, `ANDROID_X86_64` + multi-ABI `PORTABLE`) | Yes | Yes | Pass `--debugger ON` to `build_android_ndk.py` (build-verified in `ci.yml`) |
| iOS / Apple XCFramework (`MACOS_ARM64` / `PORTABLE`) | Yes | Yes | Supported via CMake `-DQJS_DEBUGGER=ON` (off by default in `product-ios-arm64.sh`) |
| WebAssembly (`WASM32_TURBO` / `PORTABLE`, WASI & Emscripten) | Yes | Stub only (host bridges transport) | Includes `qjs-wasi-cdp` flat bridge; WASI Preview 1 / browser sandboxes lack `listen()` sockets; CI-verified on Wasmtime + Node WASI. See [WASI / `quickjs-wasi` CDP guide](../wasm/WASM32-TURBO.md#chrome-devtools-protocol-cdp--quickjs-wasi-integration) |
| Generic `PORTABLE` (Debug / ASan+UBSan / TSan) | Yes | Yes | CI-verified in `debugger.yml` |
