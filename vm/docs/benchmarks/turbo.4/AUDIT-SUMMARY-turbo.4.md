# Verification of the turbo.4 candidate measurements

We measured the **turbo.4 candidate** on December 19, 2026. The two Macs ran [`803b431c`](https://github.com/rowanellis-113/quickjs-turbo/commit/803b431c). The other six targets ran [`faa017e4`](https://github.com/rowanellis-113/quickjs-turbo/commit/faa017e4). The [published turbo.3 SDKs](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.3) remain the current downloads.

[All results](BENCHMARK-turbo.4.md) · [Non-macOS checksums](SHA256SUMS) · [Method and repeat results](BENCHMARK-turbo.4-non-macOS.md)

| Target | Main comparison | C→JS | Candidate | Turbo.3 control |
| --- | --- | --- | --- | --- |
| Linux x86-64 | [Report](linux-x86_64.md) · [JSON](linux-x86_64.json) | [Report](nsh-jscall-linux-x86_64.md) · [JSON](nsh-jscall-linux-x86_64.json) | `faa017e4` | `60cf9195` |
| Linux ARM64 | [Report](linux-aarch64.md) · [JSON](linux-aarch64.json) | [Report](nsh-jscall-linux-aarch64.md) · [JSON](nsh-jscall-linux-aarch64.json) | `faa017e4` | `60cf9195` |
| Android ARM64 | [Report](android-arm64.md) · [JSON](android-arm64.json) | [Report](nsh-jscall-android-arm64.md) · [JSON](nsh-jscall-android-arm64.json) | `faa017e4` | `60cf9195` |
| Windows x64 MSVC | [Report](win64-msvc.md) · [JSON](win64-msvc.json) | [Report](nsh-jscall-win64-msvc.md) · [JSON](nsh-jscall-win64-msvc.json) | `faa017e4` | `60cf9195` |
| Windows x64 MinGW | [Report](win64-mingw.md) · [JSON](win64-mingw.json) | [Report](nsh-jscall-win64-mingw.md) · [JSON](nsh-jscall-win64-mingw.json) | `faa017e4` | `60cf9195` |
| macOS x86-64 (Intel) | [Report](macos-x86_64-pr56.md) · [JSON](macos-x86_64-pr56.json) | [Report](nsh-jscall-macos-x86_64-pr56.md) · [JSON](nsh-jscall-macos-x86_64-pr56.json) | `803b431c` | `0a7deeb4` |
| macOS ARM64 (M1) | [Report](macos-arm64-pr56.md) · [JSON](macos-arm64-pr56.json) | [Report](nsh-jscall-macos-arm64-pr56.md) · [JSON](nsh-jscall-macos-arm64-pr56.json) | `803b431c` | `30851965` |
| WASI | [Report](wasm32-wasi.md) · [JSON](wasm32-wasi.json) | [Report](nsh-jscall-wasm32-wasi.md) · [JSON](nsh-jscall-wasm32-wasi.json) | `faa017e4` | `60cf9195` |

## Coverage and limits

- Linux x86-64 (WSL2), Windows and WASI used CPU 2 on the Ryzen host. Linux ARM64 and Android used CPU 1 on Graviton2. Android used NDK r27c API 29 static Bionic binaries on the ARM Linux host.
- The Intel Mac used Node 26.4.0 with `--jitless`. Apple M1 measured the candidate, turbo.3 and NG. Node supplied reference outputs for npm100 on M1. We omit unmeasured Node and Bellard performance values there.
- Native V8 scores use four blocks. Micro 56 uses the geometric mean of the case medians across six blocks, or two on M1. JetStream-17 uses two blocks of two body times per case. Stock NG on MSVC hit the stack limit in `prettier-wtb`. Its JetStream aggregate is unavailable.
- WASI used three runs under each host. The original runner included `sort_bench` in its 57-case value. The normalized chart drops that case before computing Micro 56. See the [sample record](raw/wasm32-wasi-samples.json).
- [npm100](realworld-npm100.md) ran 100 packages in two blocks. Bellard completed 99 in all three environments. Its native run lacked `DOMException` for `p-queue`. The WASI runs returned no result marker. The separate nine upstream suites on the site come from the turbo.3 archive.
- The [framework and compiler-memory measurements](../turbo.9/) predate this candidate. The [published release audit](../turbo.3/AUDIT-SUMMARY-turbo.3.md) covers the downloadable SDKs.

## Local verification

Run these checks from the repository root with Python 3 and Node.js. The first checks the site data, rendered panels and documentation against the measurement records. The second verifies the README charts.

```sh
python3 -B vm/ci/check_release_peers.py
python3 -B vm/ci/generate_readme_charts.py --check
```
