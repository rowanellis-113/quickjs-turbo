# QuickJS-Turbo v0.18.0-turbo.5 benchmark report

## Development builds from PR #64

These December 29 runs predate the `arguments` and `Function.prototype.call` changes in [#73](https://github.com/rowanellis-113/quickjs-turbo/pull/73). Compare engines within each row. The two Macs ran JetStream-17, Linux ran ten cases and Wasmtime ran eleven.

| Host and report | Build | Mode | V8-v7 ↑ | Same-host control ↑ | NG version | NG score ↑ | Micro 56 ns/op ↓ | JetStream ms ↓ |
| --- | --- | --- | ---: | ---: | --- | ---: | ---: | ---: |
| [Linux x86-64](../pr64/linux-x86_64.md) | `9cabaf0b` | TJIT | 3,765.0 | TVM 2,337.0 | 0.19.0 | 1,147.0 | 17.35 | 80.79 (10) |
| [macOS ARM64](../pr64/macos-arm64.md) | `43e39488` | TJIT | 5,519.4 | TVM 3,054.5 | 0.18.0 | 1,615.2 | 12.82 | 57.00 (17) |
| [macOS x86-64](../pr64/macos-x86_64.md) | `ff5ddf55` | TJIT | 3,311.3 | TVM 2,076.8 | 0.18.0 | 1,023.4 | 26.14 | 92.65 (17) |
| [Wasmtime 48](../pr64/wasm32-wasi.md) | `03a91cc8` | TVM + WJIT | 1,051.0 | PORTABLE + WJIT 933.0 | 0.19.0 | 712.0 | 71.26 | 180.53 (11) |

Linux paired the TJIT build with earlier controls from `03a91cc8`. Both WASI configurations enabled WJIT, so their ratio measures the backend difference. The Linux and WASI NG executables match the archived SHA-256 hashes and both report `0.19.0`. The Mac reports identify NG `0.18.0` by commit `d7215b0a`.

The older [eight-platform interpreter report](../turbo.4/BENCHMARK-turbo.4.md) and [100 npm packages](../turbo.4/realworld-npm100.md) cover `turbo.4`. Their Node.js comparisons, archive sizes and memory readings belong to those builds.

## Reproduce the measurements

Start in a fresh build directory. Set `REPO` to the repository path, `V8_DIR` to the V8-v7 corpus from the [benchmark runner](../../../tools/common/bench/README.md), `WASI_SDK` to WASI SDK 34 and `WASMTIME` to the Wasmtime 48.0.11 executable. Run on Linux with CPU 2 available. Save the script below as `run.py` next to the build directories.

```sh
mkdir src
git -C "$REPO" archive 519b40b5670ac7618e271c2d1d8ac7c211759b82 | tar -xC src
cmake -S src/vm -B native -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DQJS_FRAME_BACKEND=AUTO -DQJS_BASELINE_JIT=AUTO -DQJS_FRAME_BUILD_TESTS=OFF
cmake --build native --parallel 1 --target qjs_exe
cmake -S src -B ng -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DQJS_ENABLE_TURBO=OFF -DQJS_BUILD_EXAMPLES=OFF
cmake --build ng --parallel 1 --target qjs_exe
for dir in native ng; do
  gcc -O3 -DNDEBUG -Isrc src/vm/tools/common/bench/nsh_root_jscall_microbench.c "$dir/libqjs.a" -lm -ldl -lpthread -o "$dir/call"
done
python3 -B run.py linux
python3 -B src/vm/tools/wasm/build_wasi_peers.py --wasi-sdk "$WASI_SDK" --build-root wasi/build --out-dir wasi/bin --only turbo-tjit,ng --ng-src src --jobs 1
python3 -B run.py wasm
python3 -B run.py linux --repeat-calls
```
