# v0.17.0-turbo.11 · macOS x86-64 Real-World npm 100-Library Report

- **Host**: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` · **Date**: `2026-12-09` · **Engine commit**: `6508eeea8d90cb7bc00a2d40ec361bf78b126e7d`
- **Packages verified (exact digest match vs Node.js oracle)**: **100/100** (`QuickJS-Turbo`, `PORTABLE`, `QuickJS-NG 0.17.0`; `99/100` for `Bellard 2026-06-04` — `p-queue` fails with `ReferenceError: 'DOMException' is not defined`)
- **Blocks**: `2` alternating forward/reverse · **CPU pin**: `unpinned` (macOS has no `taskset`; serial under `caffeinate -ims`) · **TZ**: `host`
- **Raw receipt**: [macos-x86_64-realworld-npm100.json](macos-x86_64-realworld-npm100.json)

## Overall 100-Package Geometric Mean

| Metric | QuickJS-Turbo | PORTABLE | Bellard 260604 | QuickJS-NG 0.17 | Node --jitless |
| --- | ---: | ---: | ---: | ---: | ---: |
| **Body Time Geomean ↓** | **36.12 ms** | **38.52 ms** | **45.48 ms** | **50.45 ms** | **26.45 ms** |
| **Median Peak RSS ↓** | 3.1 MiB | 2.6 MiB | 2.4 MiB | 2.5 MiB | 51.0 MiB |
| **Native Turbo Speedup ↑** | **1.00×** | **1.07×** | **1.24×** | **1.40×** | **0.73×** |

## 12-Category Geometric Mean Summary (body_ms ↓)

| Category | N | QuickJS-Turbo | PORTABLE | Bellard 260604 | QuickJS-NG 0.17 | Node --jitless |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Parsers & AST | 10 | 106.13 | 111.00 | 122.03 | 134.40 | 72.13 |
| Schema & Validation | 9 | 12.86 | 12.79 | 15.41 | 17.49 | 8.38 |
| Markdown & Templates | 7 | 38.62 | 41.11 | 48.21 | 53.64 | 21.08 |
| Data Formats | 10 | 68.61 | 71.72 | 80.38 | 92.03 | 43.30 |
| Date & Time | 6 | 16.99 | 16.45 | 19.88 | 22.57 | 9.81 |
| Crypto & IDs | 9 | 34.79 | 45.20 | 48.63 | 54.47 | 35.11 |
| Binary & Compression | 7 | 37.26 | 47.33 | 48.13 | 51.76 | 38.19 |
| State & Reactivity | 9 | 24.77 | 22.59 | 32.74 | 29.75 | 14.06 |
| Web & Routing | 8 | 25.73 | 25.75 | 32.29 | 37.12 | 36.37 |
| Strings, Glob & Search | 9 | 55.64 | 57.97 | 82.18 | 107.25 | 35.10 |
| Math & Geometry | 8 | 30.56 | 34.42 | 36.58 | 38.90 | 24.81 |
| Utilities & Algorithms | 8 | 35.42 | 39.19 | 42.78 | 48.90 | 23.02 |

## Per-Package Results (All Packages)

| # | Package | Category | Match | QuickJS-Turbo | PORTABLE | Bellard 260604 | QuickJS-NG 0.17 | Node --jitless |
| ---: | --- | --- | :---: | ---: | ---: | ---: | ---: | ---: |
| 1 | `postcss` | Parsers & AST | PASS | 56.06 | 54.70 | 60.55 | 68.89 | 34.69 |
| 2 | `@babel/parser` | Parsers & AST | PASS | 134.57 | 130.56 | 146.15 | 157.81 | 67.89 |
| 3 | `js-tokens` | Parsers & AST | PASS | 63.17 | 74.51 | 93.98 | 115.67 | 71.45 |
| 4 | `acorn` | Parsers & AST | PASS | 174.78 | 190.49 | 216.42 | 231.68 | 112.72 |
| 5 | `parse5` | Parsers & AST | PASS | 124.54 | 143.09 | 147.75 | 158.44 | 89.85 |
| 6 | `espree` | Parsers & AST | PASS | 198.72 | 209.25 | 235.67 | 249.97 | 129.77 |
| 7 | `css-tree` | Parsers & AST | PASS | 115.62 | 127.31 | 135.58 | 146.19 | 75.47 |
| 8 | `htmlparser2` | Parsers & AST | PASS | 126.54 | 134.15 | 137.36 | 153.61 | 98.84 |
| 9 | `graphql` | Parsers & AST | PASS | 58.99 | 54.37 | 57.50 | 62.80 | 32.69 |
| 10 | `meriyah` | Parsers & AST | PASS | 101.88 | 100.78 | 109.15 | 118.22 | 70.68 |
| 11 | `ajv` | Schema & Validation | PASS | 36.72 | 35.62 | 37.01 | 43.73 | 21.34 |
| 12 | `zod` | Schema & Validation | PASS | 11.90 | 11.18 | 12.50 | 13.47 | 9.40 |
| 13 | `@sinclair/typebox` | Schema & Validation | PASS | 5.52 | 5.58 | 7.30 | 8.35 | 3.73 |
| 14 | `validator` | Schema & Validation | PASS | 32.33 | 30.84 | 38.04 | 45.59 | 20.17 |
| 15 | `valibot` | Schema & Validation | PASS | 9.18 | 8.35 | 9.95 | 11.50 | 5.97 |
| 16 | `yup` | Schema & Validation | PASS | 48.82 | 45.54 | 59.30 | 64.30 | 20.77 |
| 17 | `fast-json-patch` | Schema & Validation | PASS | 6.29 | 7.46 | 10.89 | 12.65 | 5.02 |
| 18 | `superstruct` | Schema & Validation | PASS | 32.26 | 27.94 | 36.47 | 40.01 | 21.28 |
| 19 | `arktype` | Schema & Validation | PASS | 1.36 | 1.69 | 1.63 | 1.82 | 1.02 |
| 20 | `marked` | Markdown & Templates | PASS | 60.36 | 58.95 | 168.14 | 180.33 | 45.87 |
| 21 | `micromark` | Markdown & Templates | PASS | 409.98 | 405.13 | 404.58 | 458.03 | 167.64 |
| 22 | `handlebars` | Markdown & Templates | PASS | 21.37 | 20.57 | 23.51 | 25.40 | 10.19 |
| 23 | `markdown-it` | Markdown & Templates | PASS | 132.07 | 136.52 | 161.03 | 170.56 | 72.27 |
| 24 | `mustache` | Markdown & Templates | PASS | 12.77 | 14.22 | 13.21 | 17.14 | 6.96 |
| 25 | `eta` | Markdown & Templates | PASS | 4.44 | 5.93 | 5.59 | 6.28 | 2.80 |
| 26 | `liquidjs` | Markdown & Templates | PASS | 32.35 | 35.10 | 31.81 | 33.16 | 16.75 |
| 27 | `js-yaml` | Data Formats | PASS | 130.90 | 141.92 | 166.45 | 184.74 | 91.66 |
| 28 | `yaml` | Data Formats | PASS | 238.00 | 219.76 | 246.24 | 264.92 | 127.94 |
| 29 | `json5` | Data Formats | PASS | 55.73 | 61.96 | 66.73 | 75.94 | 43.20 |
| 30 | `qs` | Data Formats | PASS | 33.82 | 33.58 | 37.90 | 40.84 | 17.56 |
| 31 | `ini` | Data Formats | PASS | 84.14 | 99.29 | 112.85 | 147.01 | 47.83 |
| 32 | `fast-xml-parser` | Data Formats | PASS | 112.38 | 111.68 | 129.88 | 153.62 | 70.42 |
| 33 | `jsonc-parser` | Data Formats | PASS | 53.83 | 59.50 | 61.41 | 65.74 | 39.58 |
| 34 | `smol-toml` | Data Formats | PASS | 39.02 | 39.17 | 41.37 | 44.20 | 24.03 |
| 35 | `papaparse` | Data Formats | PASS | 78.90 | 80.53 | 99.32 | 136.81 | 48.12 |
| 36 | `superjson` | Data Formats | PASS | 25.11 | 26.68 | 29.37 | 31.97 | 16.91 |
| 37 | `ms` | Date & Time | PASS | 28.48 | 26.92 | 39.06 | 48.06 | 17.68 |
| 38 | `date-fns` | Date & Time | PASS | 8.24 | 8.05 | 10.68 | 13.58 | 5.63 |
| 39 | `dayjs` | Date & Time | PASS | 23.60 | 24.80 | 28.19 | 30.26 | 8.99 |
| 40 | `croner` | Date & Time | PASS | 76.93 | 78.33 | 86.68 | 94.36 | 39.88 |
| 41 | `rrule` | Date & Time | PASS | 0.94 | 0.89 | 1.00 | 1.06 | 0.87 |
| 42 | `chrono-node` | Date & Time | PASS | 59.71 | 53.10 | 60.48 | 67.09 | 28.71 |
| 43 | `uuid` | Crypto & IDs | PASS | 21.28 | 27.76 | 26.73 | 28.83 | 24.42 |
| 44 | `nanoid` | Crypto & IDs | PASS | 3.51 | 5.55 | 5.28 | 6.08 | 4.78 |
| 45 | `@noble/hashes` | Crypto & IDs | PASS | 67.95 | 106.15 | 110.41 | 124.54 | 104.58 |
| 46 | `crc-32` | Crypto & IDs | PASS | 18.85 | 35.59 | 33.70 | 38.75 | 47.77 |
| 47 | `@noble/ciphers` | Crypto & IDs | PASS | 121.02 | 170.13 | 174.16 | 203.77 | 135.95 |
| 48 | `tweetnacl` | Crypto & IDs | PASS | 588.81 | 800.45 | 855.37 | 843.00 | 887.07 |
| 49 | `@noble/curves` | Crypto & IDs | PASS | 38.69 | 34.97 | 42.95 | 51.80 | 37.20 |
| 50 | `js-base64` | Crypto & IDs | PASS | 66.31 | 69.23 | 77.26 | 85.95 | 8.37 |
| 51 | `ulid` | Crypto & IDs | PASS | 4.27 | 4.10 | 5.86 | 6.53 | 3.70 |
| 52 | `pako` | Binary & Compression | PASS | 98.17 | 156.18 | 168.26 | 186.81 | 140.88 |
| 53 | `ieee754` | Binary & Compression | PASS | 43.32 | 56.72 | 57.07 | 56.90 | 47.15 |
| 54 | `fflate` | Binary & Compression | PASS | 67.81 | 105.92 | 97.82 | 105.33 | 108.80 |
| 55 | `protobufjs` | Binary & Compression | PASS | 11.44 | 14.13 | 14.25 | 15.77 | 10.15 |
| 56 | `lz-string` | Binary & Compression | PASS | 43.91 | 44.92 | 45.42 | 51.50 | 34.65 |
| 57 | `@msgpack/msgpack` | Binary & Compression | PASS | 37.40 | 44.23 | 46.94 | 49.28 | 27.35 |
| 58 | `cbor-x` | Binary & Compression | PASS | 18.39 | 20.20 | 20.96 | 22.20 | 17.04 |
| 59 | `p-limit` | State & Reactivity | PASS | 6.37 | 5.25 | 8.31 | 8.53 | 3.15 |
| 60 | `rxjs` | State & Reactivity | PASS | 9.11 | 10.35 | 11.24 | 11.51 | 7.75 |
| 61 | `immer` | State & Reactivity | PASS | 14.16 | 10.52 | 11.26 | 12.05 | 5.46 |
| 62 | `zustand` | State & Reactivity | PASS | 10.66 | 8.89 | 13.70 | 14.80 | 5.44 |
| 63 | `p-queue` | State & Reactivity | PASS | 8.02 | 6.79 | — | 8.54 | 8.86 |
| 64 | `mitt` | State & Reactivity | PASS | 47.47 | 41.75 | 77.43 | 86.00 | 17.42 |
| 65 | `@preact/signals-core` | State & Reactivity | PASS | 119.18 | 149.13 | 146.83 | 154.09 | 75.83 |
| 66 | `xstate` | State & Reactivity | PASS | 110.89 | 86.46 | 101.23 | 106.35 | 52.54 |
| 67 | `mobx` | State & Reactivity | PASS | 79.59 | 82.37 | 79.58 | 86.58 | 48.26 |
| 68 | `content-type` | Web & Routing | PASS | 52.68 | 70.14 | 76.10 | 78.89 | 53.38 |
| 69 | `cookie` | Web & Routing | PASS | 12.71 | 12.62 | 13.55 | 16.77 | 10.10 |
| 70 | `path-to-regexp` | Web & Routing | PASS | 9.35 | 9.13 | 13.40 | 16.22 | 11.45 |
| 71 | `hono` | Web & Routing | PASS | 8.86 | 7.12 | 9.50 | 10.63 | 34.88 |
| 72 | `rou3` | Web & Routing | PASS | 84.39 | 86.94 | 98.63 | 109.79 | 93.28 |
| 73 | `find-my-way` | Web & Routing | PASS | 104.01 | 125.10 | 125.79 | 144.00 | 62.74 |
| 74 | `radix3` | Web & Routing | PASS | 60.27 | 61.85 | 84.53 | 108.11 | 68.75 |
| 75 | `itty-router` | Web & Routing | PASS | 6.56 | 5.00 | 8.57 | 9.26 | 35.31 |
| 76 | `semver` | Strings, Glob & Search | PASS | 55.62 | 58.09 | 70.04 | 90.33 | 30.26 |
| 77 | `minimatch` | Strings, Glob & Search | PASS | 23.35 | 26.72 | 35.39 | 42.12 | 14.77 |
| 78 | `picomatch` | Strings, Glob & Search | PASS | 58.84 | 61.77 | 93.03 | 103.00 | 40.57 |
| 79 | `strip-ansi` | Strings, Glob & Search | PASS | 11.77 | 12.67 | 25.88 | 27.18 | 13.54 |
| 80 | `diff` | Strings, Glob & Search | PASS | 38.55 | 37.91 | 73.62 | 91.66 | 27.10 |
| 81 | `change-case` | Strings, Glob & Search | PASS | 51.92 | 49.40 | 60.32 | 94.22 | 29.21 |
| 82 | `slugify` | Strings, Glob & Search | PASS | 38.26 | 35.56 | 36.75 | 71.54 | 18.54 |
| 83 | `fuse.js` | Strings, Glob & Search | PASS | 567.96 | 682.71 | 605.25 | 765.97 | 258.45 |
| 84 | `minisearch` | Strings, Glob & Search | PASS | 130.68 | 133.93 | 289.84 | 372.43 | 86.75 |
| 85 | `d3-array` | Math & Geometry | PASS | 56.29 | 66.27 | 70.63 | 79.04 | 52.28 |
| 86 | `decimal.js` | Math & Geometry | PASS | 31.63 | 34.95 | 40.18 | 40.33 | 25.82 |
| 87 | `bignumber.js` | Math & Geometry | PASS | 55.14 | 59.23 | 60.83 | 67.70 | 40.27 |
| 88 | `fraction.js` | Math & Geometry | PASS | 10.82 | 8.46 | 8.99 | 10.37 | 5.47 |
| 89 | `earcut` | Math & Geometry | PASS | 33.15 | 50.00 | 52.42 | 54.63 | 30.55 |
| 90 | `gl-matrix` | Math & Geometry | PASS | 15.90 | 19.52 | 19.96 | 18.85 | 20.02 |
| 91 | `rbush` | Math & Geometry | PASS | 37.12 | 52.94 | 54.93 | 57.17 | 43.98 |
| 92 | `mathjs` | Math & Geometry | PASS | 36.64 | 32.81 | 35.91 | 39.78 | 17.92 |
| 93 | `lru-cache` | Utilities & Algorithms | PASS | 62.40 | 73.92 | 75.87 | 77.11 | 56.55 |
| 94 | `fast-deep-equal` | Utilities & Algorithms | PASS | 35.06 | 33.98 | 40.83 | 44.29 | 19.12 |
| 95 | `es-toolkit` | Utilities & Algorithms | PASS | 11.94 | 12.03 | 13.61 | 24.54 | 8.53 |
| 96 | `rfdc` | Utilities & Algorithms | PASS | 33.99 | 31.95 | 36.94 | 44.39 | 13.21 |
| 97 | `lodash-es` | Utilities & Algorithms | PASS | 36.98 | 42.62 | 45.34 | 47.41 | 20.87 |
| 98 | `colord` | Utilities & Algorithms | PASS | 36.92 | 42.59 | 50.35 | 54.22 | 26.72 |
| 99 | `mnemonist` | Utilities & Algorithms | PASS | 66.46 | 92.07 | 86.13 | 93.51 | 60.21 |
| 100 | `remeda` | Utilities & Algorithms | PASS | 30.76 | 34.45 | 36.65 | 36.58 | 19.29 |

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.11) | 6508eeea8d90cb7bc00a2d40ec361bf78b126e7d | 35efa5c7f3d414ae0c42a471348f02344d2d46c61cd0ad7104e4b668cb43b7ff |
| QuickJS-Turbo PORTABLE (turbo.11) | 6508eeea8d90cb7bc00a2d40ec361bf78b126e7d | b5a7ef1d477ecf2d26607ca57b444a3e63701bd26fcab84507466d5a119c387d |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 9390b50233697db31baa00a2b7024cd2d31fc38bfcea3da1b1a3d54c9663a916 |
| QuickJS-NG 0.17.0 | 7b5f588e0f9b643e2996f291bfc861abeaceddc2 | d738fc7f2f185bb712f76dff88f590a7786ae668d404bebe52bfe49ddb20cfc0 |
| Node v26.4.0 --jitless | v26.4.0 | 36f5b3398df70c748daeea902a28be4b8c5d163379c1979d050e8e802c37c225 |
