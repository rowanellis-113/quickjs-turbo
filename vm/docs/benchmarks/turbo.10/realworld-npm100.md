# Real-World JS · 100 npm Packages — Correctness & Performance Report

- **Date**: `2026-12-07`
- **Packages verified (exact digest match vs Node.js oracle)**: **100/100** for QuickJS-Turbo & QuickJS-NG 0.17.0 (**99/100** for Bellard QuickJS — `p-queue` fails with `ReferenceError: 'DOMException' is not defined`)
- **Blocks**: `2` alternating forward/reverse · **CPU pin**: `2`

## Overall 100-Package Geometric Mean

| Metric | QuickJS-Turbo | QuickJS-NG 0.17.0 | Bellard QuickJS | Node --jitless |
| --- | ---: | ---: | ---: | ---: |
| **Body Time Geomean ↓** | **32.89 ms** | 44.97 ms | 38.50 ms | 26.15 ms |
| **Median Peak RSS ↓** | **15.2 MiB** | 15.2 MiB | 15.2 MiB | 54.6 MiB |
| **Turbo Speedup Geomean ↑** | **1.00×** | **1.37× NG** | **1.15× Bellard** | **0.80× Node** |

## 12-Category Geometric Mean Summary

| Category | N | Turbo ms ↓ | NG ms ↓ | Bellard ms ↓ | Node --jitless ms ↓ | Turbo vs NG ↑ | Turbo vs Bel ↑ | Turbo vs Node ↑ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Parsers & AST | 10 | **92.85** | 121.73 | 104.04 | 69.49 | **1.31×** | **1.12×** | **0.75×** |
| Schema & Validation | 9 | **11.72** | 15.56 | 12.88 | 9.58 | **1.33×** | **1.10×** | **0.82×** |
| Markdown & Templates | 7 | **33.37** | 42.58 | 38.20 | 20.52 | **1.28×** | **1.15×** | **0.61×** |
| Data Formats | 10 | **64.07** | 82.20 | 70.42 | 42.27 | **1.28×** | **1.10×** | **0.66×** |
| Date & Time | 6 | **14.86** | 19.25 | 16.61 | 10.65 | **1.29×** | **1.12×** | **0.72×** |
| Crypto & IDs | 9 | **32.74** | 50.25 | 42.13 | 35.92 | **1.53×** | **1.29×** | **1.10×** |
| Binary & Compression | 7 | **35.80** | 51.27 | 41.68 | 37.59 | **1.43×** | **1.16×** | **1.05×** |
| State & Reactivity | 9 | **23.20** | 26.43 | 27.90 | 14.37 | **1.14×** | **1.02×** | **0.62×** |
| Web & Routing | 8 | **23.17** | 32.67 | 27.84 | 33.72 | **1.41×** | **1.20×** | **1.46×** |
| Strings, Glob & Search | 9 | **50.27** | 90.21 | 69.13 | 31.90 | **1.79×** | **1.38×** | **0.64×** |
| Math & Geometry | 8 | **27.19** | 36.06 | 30.72 | 22.76 | **1.33×** | **1.13×** | **0.84×** |
| Utilities & Algorithms | 8 | **32.91** | 44.74 | 35.33 | 22.64 | **1.36×** | **1.07×** | **0.69×** |

## Per-Package Results (All 100 Libraries)

| # | Package | Category | Match | Turbo ms ↓ | NG ms ↓ | Bellard ms ↓ | Node ms ↓ | vs NG ↑ | vs Bel ↑ | vs Node ↑ |
| ---: | --- | --- | :---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | `postcss` | Parsers & AST | PASS | **51.61** | 62.95 | 54.95 | 34.70 | 1.22× | 1.06× | 0.67× |
| 2 | `@babel/parser` | Parsers & AST | PASS | **112.77** | 141.57 | 120.98 | 66.37 | 1.26× | 1.07× | 0.59× |
| 3 | `js-tokens` | Parsers & AST | PASS | **58.66** | 104.39 | 85.38 | 68.90 | 1.78× | 1.46× | 1.17× |
| 4 | `acorn` | Parsers & AST | PASS | **146.74** | 200.60 | 174.72 | 111.19 | 1.37× | 1.19× | 0.76× |
| 5 | `parse5` | Parsers & AST | PASS | **108.36** | 147.44 | 122.11 | 82.72 | 1.36× | 1.13× | 0.76× |
| 6 | `espree` | Parsers & AST | PASS | **164.59** | 214.24 | 186.58 | 119.78 | 1.30× | 1.13× | 0.73× |
| 7 | `css-tree` | Parsers & AST | PASS | **100.35** | 128.43 | 114.86 | 75.86 | 1.28× | 1.14× | 0.76× |
| 8 | `htmlparser2` | Parsers & AST | PASS | **114.97** | 147.08 | 118.36 | 93.30 | 1.28× | 1.03× | 0.81× |
| 9 | `graphql` | Parsers & AST | PASS | **47.01** | 55.21 | 48.51 | 30.46 | 1.17× | 1.03× | 0.65× |
| 10 | `meriyah` | Parsers & AST | PASS | **98.28** | 116.23 | 99.75 | 69.62 | 1.18× | 1.01× | 0.71× |
| 11 | `ajv` | Schema & Validation | PASS | **33.66** | 38.01 | 29.29 | 20.00 | 1.13× | 0.87× | 0.59× |
| 12 | `zod` | Schema & Validation | PASS | **11.40** | 12.83 | 10.75 | 10.26 | 1.12× | 0.94× | 0.90× |
| 13 | `@sinclair/typebox` | Schema & Validation | PASS | **4.90** | 7.00 | 5.98 | 3.88 | 1.43× | 1.22× | 0.79× |
| 14 | `validator` | Schema & Validation | PASS | **28.65** | 40.89 | 34.94 | 19.17 | 1.43× | 1.22× | 0.67× |
| 15 | `valibot` | Schema & Validation | PASS | **8.46** | 10.30 | 8.59 | 6.51 | 1.22× | 1.02× | 0.77× |
| 16 | `yup` | Schema & Validation | PASS | **41.05** | 53.89 | 49.90 | 21.17 | 1.31× | 1.22× | 0.52× |
| 17 | `fast-json-patch` | Schema & Validation | PASS | **5.79** | 10.79 | 8.81 | 5.35 | 1.86× | 1.52× | 0.92× |
| 18 | `superstruct` | Schema & Validation | PASS | **30.98** | 38.19 | 30.56 | 21.46 | 1.23× | 0.99× | 0.69× |
| 19 | `arktype` | Schema & Validation | PASS | **1.24** | 1.67 | 1.29 | 2.83 | 1.34× | 1.03× | 2.27× |
| 20 | `marked` | Markdown & Templates | PASS | **49.24** | 146.87 | 154.80 | 38.14 | 2.98× | 3.14× | 0.77× |
| 21 | `micromark` | Markdown & Templates | PASS | **298.90** | 345.34 | 291.78 | 155.09 | 1.16× | 0.98× | 0.52× |
| 22 | `handlebars` | Markdown & Templates | PASS | **20.00** | 20.98 | 18.83 | 10.57 | 1.05× | 0.94× | 0.53× |
| 23 | `markdown-it` | Markdown & Templates | PASS | **107.11** | 143.59 | 129.85 | 68.54 | 1.34× | 1.21× | 0.64× |
| 24 | `mustache` | Markdown & Templates | PASS | **11.43** | 14.19 | 11.06 | 7.25 | 1.24× | 0.97× | 0.63× |
| 25 | `eta` | Markdown & Templates | PASS | **4.27** | 3.90 | 3.55 | 2.79 | 0.91× | 0.83× | 0.65× |
| 26 | `liquidjs` | Markdown & Templates | PASS | **29.95** | 30.01 | 27.38 | 17.66 | 1.00× | 0.91× | 0.59× |
| 27 | `js-yaml` | Data Formats | PASS | **121.82** | 171.13 | 148.44 | 85.95 | 1.40× | 1.22× | 0.71× |
| 28 | `yaml` | Data Formats | PASS | **213.54** | 237.71 | 213.86 | 124.20 | 1.11× | 1.00× | 0.58× |
| 29 | `json5` | Data Formats | PASS | **51.37** | 66.67 | 60.42 | 40.14 | 1.30× | 1.18× | 0.78× |
| 30 | `qs` | Data Formats | PASS | **30.45** | 34.98 | 30.60 | 18.83 | 1.15× | 1.00× | 0.62× |
| 31 | `ini` | Data Formats | PASS | **72.81** | 128.00 | 98.78 | 42.62 | 1.76× | 1.36× | 0.59× |
| 32 | `fast-xml-parser` | Data Formats | PASS | **109.84** | 137.32 | 113.53 | 65.75 | 1.25× | 1.03× | 0.60× |
| 33 | `jsonc-parser` | Data Formats | PASS | **51.36** | 61.40 | 54.79 | 40.72 | 1.20× | 1.07× | 0.79× |
| 34 | `smol-toml` | Data Formats | PASS | **37.56** | 42.18 | 36.76 | 25.17 | 1.12× | 0.98× | 0.67× |
| 35 | `papaparse` | Data Formats | PASS | **78.40** | 112.23 | 85.40 | 45.22 | 1.43× | 1.09× | 0.58× |
| 36 | `superjson` | Data Formats | PASS | **23.68** | 29.07 | 26.51 | 17.36 | 1.23× | 1.12× | 0.73× |
| 37 | `ms` | Date & Time | PASS | **27.93** | 35.15 | 30.80 | 16.29 | 1.26× | 1.10× | 0.58× |
| 38 | `date-fns` | Date & Time | PASS | **8.84** | 12.13 | 9.72 | 4.88 | 1.37× | 1.10× | 0.55× |
| 39 | `dayjs` | Date & Time | PASS | **16.72** | 27.84 | 23.32 | 10.15 | 1.66× | 1.39× | 0.61× |
| 40 | `croner` | Date & Time | PASS | **61.09** | 87.37 | 77.26 | 39.48 | 1.43× | 1.26× | 0.65× |
| 41 | `rrule` | Date & Time | PASS | **0.99** | 0.94 | 0.82 | 1.71 | 0.95× | 0.83× | 1.73× |
| 42 | `chrono-node` | Date & Time | PASS | **43.32** | 52.33 | 47.56 | 26.73 | 1.21× | 1.10× | 0.62× |
| 43 | `uuid` | Crypto & IDs | PASS | **20.12** | 28.89 | 24.88 | 22.57 | 1.44× | 1.24× | 1.12× |
| 44 | `nanoid` | Crypto & IDs | PASS | **3.92** | 6.36 | 5.14 | 5.12 | 1.62× | 1.31× | 1.31× |
| 45 | `@noble/hashes` | Crypto & IDs | PASS | **72.59** | 131.22 | 127.12 | 94.89 | 1.81× | 1.75× | 1.31× |
| 46 | `crc-32` | Crypto & IDs | PASS | **15.46** | 28.08 | 23.26 | 45.25 | 1.82× | 1.50× | 2.93× |
| 47 | `@noble/ciphers` | Crypto & IDs | PASS | **109.54** | 199.80 | 147.71 | 125.97 | 1.82× | 1.35× | 1.15× |
| 48 | `tweetnacl` | Crypto & IDs | PASS | **608.85** | 885.42 | 733.93 | 810.47 | 1.45× | 1.21× | 1.33× |
| 49 | `@noble/curves` | Crypto & IDs | PASS | **34.96** | 45.90 | 35.55 | 31.63 | 1.31× | 1.02× | 0.90× |
| 50 | `js-base64` | Crypto & IDs | PASS | **47.16** | 68.48 | 61.14 | 16.18 | 1.45× | 1.30× | 0.34× |
| 51 | `ulid` | Crypto & IDs | PASS | **4.45** | 5.43 | 4.70 | 3.84 | 1.22× | 1.06× | 0.86× |
| 52 | `pako` | Binary & Compression | PASS | **87.75** | 171.33 | 145.57 | 135.44 | 1.95× | 1.66× | 1.54× |
| 53 | `ieee754` | Binary & Compression | PASS | **46.63** | 62.11 | 55.67 | 46.21 | 1.33× | 1.19× | 0.99× |
| 54 | `fflate` | Binary & Compression | PASS | **62.68** | 94.13 | 78.50 | 105.37 | 1.50× | 1.25× | 1.68× |
| 55 | `protobufjs` | Binary & Compression | PASS | **11.01** | 16.39 | 12.65 | 8.93 | 1.49× | 1.15× | 0.81× |
| 56 | `lz-string` | Binary & Compression | PASS | **41.41** | 48.06 | 36.68 | 31.61 | 1.16× | 0.89× | 0.76× |
| 57 | `@msgpack/msgpack` | Binary & Compression | PASS | **36.70** | 48.11 | 40.55 | 29.84 | 1.31× | 1.11× | 0.81× |
| 58 | `cbor-x` | Binary & Compression | PASS | **17.55** | 24.53 | 18.26 | 19.08 | 1.40× | 1.04× | 1.09× |
| 59 | `p-limit` | State & Reactivity | PASS | **5.80** | 7.25 | 7.75 | 3.04 | 1.25× | 1.34× | 0.53× |
| 60 | `rxjs` | State & Reactivity | PASS | **8.37** | 10.31 | 8.96 | 7.81 | 1.23× | 1.07× | 0.93× |
| 61 | `immer` | State & Reactivity | PASS | **11.10** | 10.87 | 9.77 | 4.96 | 0.98× | 0.88× | 0.45× |
| 62 | `zustand` | State & Reactivity | PASS | **9.79** | 12.58 | 11.05 | 7.38 | 1.28× | 1.13× | 0.75× |
| 63 | `p-queue` | State & Reactivity | FAIL | **6.24** | 7.22 | 0.00 | 10.71 | 1.16× | — | 1.72× |
| 64 | `mitt` | State & Reactivity | PASS | **54.80** | 70.31 | 64.33 | 15.13 | 1.28× | 1.17× | 0.28× |
| 65 | `@preact/signals-core` | State & Reactivity | PASS | **128.04** | 151.45 | 115.48 | 73.56 | 1.18× | 0.90× | 0.57× |
| 66 | `xstate` | State & Reactivity | PASS | **97.18** | 92.84 | 88.77 | 50.44 | 0.96× | 0.91× | 0.52× |
| 67 | `mobx` | State & Reactivity | PASS | **86.74** | 86.25 | 74.27 | 49.76 | 0.99× | 0.86× | 0.57× |
| 68 | `content-type` | Web & Routing | PASS | **50.58** | 76.33 | 66.40 | 52.95 | 1.51× | 1.31× | 1.05× |
| 69 | `cookie` | Web & Routing | PASS | **11.62** | 14.50 | 12.99 | 8.71 | 1.25× | 1.12× | 0.75× |
| 70 | `path-to-regexp` | Web & Routing | PASS | **8.32** | 12.42 | 10.14 | 9.90 | 1.49× | 1.22× | 1.19× |
| 71 | `hono` | Web & Routing | PASS | **7.28** | 8.60 | 7.69 | 28.58 | 1.18× | 1.06× | 3.93× |
| 72 | `rou3` | Web & Routing | PASS | **81.75** | 103.00 | 85.27 | 93.45 | 1.26× | 1.04× | 1.14× |
| 73 | `find-my-way` | Web & Routing | PASS | **94.32** | 140.41 | 112.18 | 63.07 | 1.49× | 1.19× | 0.67× |
| 74 | `radix3` | Web & Routing | PASS | **57.27** | 96.41 | 71.07 | 72.80 | 1.68× | 1.24× | 1.27× |
| 75 | `itty-router` | Web & Routing | PASS | **5.28** | 7.88 | 7.89 | 29.83 | 1.49× | 1.49× | 5.65× |
| 76 | `semver` | Strings, Glob & Search | PASS | **54.10** | 77.14 | 62.32 | 29.20 | 1.43× | 1.15× | 0.54× |
| 77 | `minimatch` | Strings, Glob & Search | PASS | **23.29** | 39.22 | 32.11 | 15.84 | 1.68× | 1.38× | 0.68× |
| 78 | `picomatch` | Strings, Glob & Search | PASS | **51.24** | 87.57 | 82.58 | 30.81 | 1.71× | 1.61× | 0.60× |
| 79 | `strip-ansi` | Strings, Glob & Search | PASS | **7.81** | 18.68 | 19.42 | 10.88 | 2.39× | 2.49× | 1.39× |
| 80 | `diff` | Strings, Glob & Search | PASS | **33.96** | 86.08 | 64.50 | 26.83 | 2.53× | 1.90× | 0.79× |
| 81 | `change-case` | Strings, Glob & Search | PASS | **49.67** | 83.87 | 53.65 | 25.23 | 1.69× | 1.08× | 0.51× |
| 82 | `slugify` | Strings, Glob & Search | PASS | **38.04** | 61.34 | 29.88 | 15.46 | 1.61× | 0.79× | 0.41× |
| 83 | `fuse.js` | Strings, Glob & Search | PASS | **514.71** | 636.52 | 517.92 | 243.05 | 1.24× | 1.01× | 0.47× |
| 84 | `minisearch` | Strings, Glob & Search | PASS | **123.25** | 283.69 | 209.81 | 86.81 | 2.30× | 1.70× | 0.70× |
| 85 | `d3-array` | Math & Geometry | PASS | **53.66** | 72.80 | 61.18 | 49.07 | 1.36× | 1.14× | 0.91× |
| 86 | `decimal.js` | Math & Geometry | PASS | **27.49** | 35.92 | 32.68 | 24.49 | 1.31× | 1.19× | 0.89× |
| 87 | `bignumber.js` | Math & Geometry | PASS | **49.12** | 58.85 | 53.41 | 34.59 | 1.20× | 1.09× | 0.70× |
| 88 | `fraction.js` | Math & Geometry | PASS | **10.66** | 8.72 | 7.75 | 5.30 | 0.82× | 0.73× | 0.50× |
| 89 | `earcut` | Math & Geometry | PASS | **27.31** | 53.48 | 43.55 | 26.38 | 1.96× | 1.59× | 0.97× |
| 90 | `gl-matrix` | Math & Geometry | PASS | **13.72** | 21.30 | 16.90 | 16.70 | 1.55× | 1.23× | 1.22× |
| 91 | `rbush` | Math & Geometry | PASS | **30.06** | 53.07 | 42.39 | 38.75 | 1.77× | 1.41× | 1.29× |
| 92 | `mathjs` | Math & Geometry | PASS | **34.34** | 35.29 | 30.74 | 19.16 | 1.03× | 0.90× | 0.56× |
| 93 | `lru-cache` | Utilities & Algorithms | PASS | **54.43** | 92.19 | 63.66 | 46.64 | 1.69× | 1.17× | 0.86× |
| 94 | `fast-deep-equal` | Utilities & Algorithms | PASS | **32.43** | 39.80 | 31.62 | 19.22 | 1.23× | 0.97× | 0.59× |
| 95 | `es-toolkit` | Utilities & Algorithms | PASS | **10.02** | 16.94 | 11.16 | 9.60 | 1.69× | 1.11× | 0.96× |
| 96 | `rfdc` | Utilities & Algorithms | PASS | **35.21** | 39.41 | 31.42 | 14.14 | 1.12× | 0.89× | 0.40× |
| 97 | `lodash-es` | Utilities & Algorithms | PASS | **34.98** | 44.96 | 36.75 | 21.19 | 1.29× | 1.05× | 0.61× |
| 98 | `colord` | Utilities & Algorithms | PASS | **39.02** | 52.39 | 47.42 | 26.09 | 1.34× | 1.22× | 0.67× |
| 99 | `mnemonist` | Utilities & Algorithms | PASS | **59.33** | 88.69 | 74.80 | 57.67 | 1.49× | 1.26× | 0.97× |
| 100 | `remeda` | Utilities & Algorithms | PASS | **27.27** | 31.40 | 26.39 | 17.83 | 1.15× | 0.97× | 0.65× |
