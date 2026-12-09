# v0.17.0-turbo.11 · macOS x86-64 Real-World npm 100-Library Report

- **Host**: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` · **Date**: `2026-12-09` · **Engine commit**: `6508eeea8d90cb7bc00a2d40ec361bf78b126e7d`
- **Packages verified (exact digest match vs Node.js oracle)**: **100/100** (`QuickJS-Turbo`, `PORTABLE`, `QuickJS-NG 0.17.0`; `99/100` for `Bellard 2026-06-04` — `p-queue` fails with `ReferenceError: 'DOMException' is not defined`)
- **Blocks**: `2` alternating forward/reverse · **CPU pin**: `unpinned` (macOS has no `taskset`; serial under `caffeinate -ims`) · **TZ**: `host`
- **Raw receipt**: [macos-x86_64-realworld-npm100.json](macos-x86_64-realworld-npm100.json)

## Overall 100-Package Geometric Mean

| Metric                     | QuickJS-Turbo |     PORTABLE | Bellard 260604 | QuickJS-NG 0.17 | Node --jitless |
| -------------------------- | ------------: | -----------: | -------------: | --------------: | -------------: |
| **Body Time Geomean ↓**    |  **44.54 ms** | **45.93 ms** |   **54.22 ms** |    **60.75 ms** |   **31.53 ms** |
| **Median Peak RSS ↓**      |       3.2 MiB |      2.7 MiB |        2.3 MiB |         2.5 MiB |       50.9 MiB |
| **Native Turbo Speedup ↑** |     **1.00×** |    **1.03×** |      **1.20×** |       **1.36×** |      **0.71×** |

## 12-Category Geometric Mean Summary (body_ms ↓)

| Category               |   N | QuickJS-Turbo | PORTABLE | Bellard 260604 | QuickJS-NG 0.17 | Node --jitless |
| ---------------------- | --: | ------------: | -------: | -------------: | --------------: | -------------: |
| Parsers & AST          |  10 |        131.68 |   133.50 |         147.32 |          161.13 |          87.30 |
| Schema & Validation    |   9 |         17.70 |    16.04 |          18.48 |           21.95 |          10.16 |
| Markdown & Templates   |   7 |         46.87 |    50.03 |          55.65 |           63.14 |          24.69 |
| Data Formats           |  10 |         84.78 |    86.30 |          96.07 |          114.71 |          53.15 |
| Date & Time            |   6 |         21.06 |    20.01 |          24.58 |           27.51 |          11.79 |
| Crypto & IDs           |   9 |         40.34 |    51.89 |          56.19 |           62.26 |          41.32 |
| Binary & Compression   |   7 |         43.67 |    55.54 |          57.79 |           60.12 |          44.36 |
| State & Reactivity     |   9 |         30.13 |    26.48 |          39.78 |           36.15 |          16.74 |
| Web & Routing          |   8 |         30.94 |    30.32 |          38.22 |           45.75 |          43.66 |
| Strings, Glob & Search |   9 |         67.05 |    68.13 |          99.25 |          128.90 |          41.40 |
| Math & Geometry        |   8 |         37.31 |    40.17 |          42.84 |           46.88 |          29.50 |
| Utilities & Algorithms |   8 |         46.57 |    47.37 |          50.82 |           57.96 |          26.93 |

## Per-Package Results (All Packages)

|   # | Package                | Category               | Match | QuickJS-Turbo | PORTABLE | Bellard 260604 | QuickJS-NG 0.17 | Node --jitless |
| --: | ---------------------- | ---------------------- | :---: | ------------: | -------: | -------------: | --------------: | -------------: |
|   1 | `postcss`              | Parsers & AST          | PASS  |         72.15 |    69.86 |          74.87 |           84.25 |          42.62 |
|   2 | `@babel/parser`        | Parsers & AST          | PASS  |        171.32 |   158.90 |         179.13 |          192.07 |          83.48 |
|   3 | `js-tokens`            | Parsers & AST          | PASS  |         75.15 |    87.24 |         112.16 |          133.75 |          85.77 |
|   4 | `acorn`                | Parsers & AST          | PASS  |        213.82 |   227.37 |         266.10 |          283.74 |         137.66 |
|   5 | `parse5`               | Parsers & AST          | PASS  |        150.24 |   172.56 |         177.91 |          193.02 |         111.59 |
|   6 | `espree`               | Parsers & AST          | PASS  |        259.30 |   249.13 |         283.76 |          302.99 |         159.27 |
|   7 | `css-tree`             | Parsers & AST          | PASS  |        136.24 |   147.30 |         158.66 |          169.65 |          88.14 |
|   8 | `htmlparser2`          | Parsers & AST          | PASS  |        151.62 |   159.47 |         161.77 |          171.54 |         116.38 |
|   9 | `graphql`              | Parsers & AST          | PASS  |         69.72 |    64.51 |          68.05 |           78.84 |          40.11 |
|  10 | `meriyah`              | Parsers & AST          | PASS  |        140.67 |   125.39 |         136.48 |          143.17 |          83.73 |
|  11 | `ajv`                  | Schema & Validation    | PASS  |         47.02 |    42.88 |          46.87 |           55.44 |          25.91 |
|  12 | `zod`                  | Schema & Validation    | PASS  |         16.58 |    13.43 |          14.45 |           15.80 |          10.99 |
|  13 | `@sinclair/typebox`    | Schema & Validation    | PASS  |          6.48 |     7.21 |           8.62 |           11.21 |           4.69 |
|  14 | `validator`            | Schema & Validation    | PASS  |         43.02 |    37.73 |          47.30 |           58.44 |          24.92 |
|  15 | `valibot`              | Schema & Validation    | PASS  |         11.74 |     9.51 |          11.79 |           14.49 |           6.88 |
|  16 | `yup`                  | Schema & Validation    | PASS  |         62.62 |    58.03 |          77.27 |           85.03 |          27.69 |
|  17 | `fast-json-patch`      | Schema & Validation    | PASS  |         16.41 |    10.71 |          12.80 |           16.04 |           5.88 |
|  18 | `superstruct`          | Schema & Validation    | PASS  |         40.86 |    34.94 |          45.88 |           49.02 |          25.07 |
|  19 | `arktype`              | Schema & Validation    | PASS  |          1.59 |     2.17 |           1.70 |            2.13 |           1.23 |
|  20 | `marked`               | Markdown & Templates   | PASS  |         79.49 |    71.32 |         196.98 |          213.44 |          55.81 |
|  21 | `micromark`            | Markdown & Templates   | PASS  |        492.81 |   486.71 |         474.24 |          554.07 |         199.23 |
|  22 | `handlebars`           | Markdown & Templates   | PASS  |         29.91 |    27.29 |          27.34 |           30.46 |          12.05 |
|  23 | `markdown-it`          | Markdown & Templates   | PASS  |        155.24 |   164.20 |         190.61 |          206.02 |          85.98 |
|  24 | `mustache`             | Markdown & Templates   | PASS  |         13.78 |    17.12 |          15.65 |           19.52 |           8.39 |
|  25 | `eta`                  | Markdown & Templates   | PASS  |          5.28 |     7.75 |           5.96 |            6.82 |           2.93 |
|  26 | `liquidjs`             | Markdown & Templates   | PASS  |         37.53 |    37.98 |          36.42 |           40.51 |          19.79 |
|  27 | `js-yaml`              | Data Formats           | PASS  |        163.12 |   171.43 |         198.40 |          223.12 |         105.79 |
|  28 | `yaml`                 | Data Formats           | PASS  |        292.38 |   265.23 |         295.52 |          318.89 |         154.90 |
|  29 | `json5`                | Data Formats           | PASS  |         66.39 |    72.93 |          79.88 |           95.89 |          52.09 |
|  30 | `qs`                   | Data Formats           | PASS  |         42.98 |    39.62 |          44.82 |           65.64 |          22.14 |
|  31 | `ini`                  | Data Formats           | PASS  |        101.00 |   117.57 |         132.83 |          176.12 |          56.73 |
|  32 | `fast-xml-parser`      | Data Formats           | PASS  |        152.27 |   138.11 |         164.34 |          186.26 |          86.29 |
|  33 | `jsonc-parser`         | Data Formats           | PASS  |         65.58 |    69.39 |          73.54 |           83.52 |          47.23 |
|  34 | `smol-toml`            | Data Formats           | PASS  |         49.09 |    47.46 |          48.47 |           52.28 |          34.03 |
|  35 | `papaparse`            | Data Formats           | PASS  |         93.05 |   102.06 |         115.30 |          158.02 |          55.97 |
|  36 | `superjson`            | Data Formats           | PASS  |         30.59 |    31.95 |          35.58 |           38.91 |          21.64 |
|  37 | `ms`                   | Date & Time            | PASS  |         33.06 |    32.43 |          45.18 |           54.51 |          21.34 |
|  38 | `date-fns`             | Date & Time            | PASS  |         11.75 |     9.66 |          12.74 |           17.07 |           6.56 |
|  39 | `dayjs`                | Date & Time            | PASS  |         29.87 |    32.59 |          34.77 |           36.72 |          11.30 |
|  40 | `croner`               | Date & Time            | PASS  |         93.89 |    93.63 |         103.06 |          111.93 |          47.65 |
|  41 | `rrule`                | Date & Time            | PASS  |          1.08 |     1.02 |           1.47 |            1.38 |           1.00 |
|  42 | `chrono-node`          | Date & Time            | PASS  |         74.27 |    65.65 |          72.62 |           82.40 |          35.62 |
|  43 | `uuid`                 | Crypto & IDs           | PASS  |         25.55 |    31.25 |          35.75 |           34.05 |          29.45 |
|  44 | `nanoid`               | Crypto & IDs           | PASS  |          3.81 |     6.42 |           5.90 |            7.00 |           5.97 |
|  45 | `@noble/hashes`        | Crypto & IDs           | PASS  |         76.88 |   120.23 |         129.71 |          139.59 |         118.24 |
|  46 | `crc-32`               | Crypto & IDs           | PASS  |         21.22 |    39.48 |          37.74 |           43.42 |          55.22 |
|  47 | `@noble/ciphers`       | Crypto & IDs           | PASS  |        152.68 |   202.91 |         214.34 |          231.55 |         155.44 |
|  48 | `tweetnacl`            | Crypto & IDs           | PASS  |        656.84 |   917.82 |         970.89 |          965.80 |        1020.35 |
|  49 | `@noble/curves`        | Crypto & IDs           | PASS  |         46.99 |    42.20 |          48.20 |           59.85 |          43.40 |
|  50 | `js-base64`            | Crypto & IDs           | PASS  |         77.72 |    80.33 |          87.70 |          104.09 |          10.05 |
|  51 | `ulid`                 | Crypto & IDs           | PASS  |          4.86 |     4.54 |           6.15 |            6.99 |           4.42 |
|  52 | `pako`                 | Binary & Compression   | PASS  |        113.51 |   181.01 |         186.33 |          212.04 |         163.66 |
|  53 | `ieee754`              | Binary & Compression   | PASS  |         52.98 |    68.11 |          66.61 |           66.28 |          55.23 |
|  54 | `fflate`               | Binary & Compression   | PASS  |         77.16 |   113.20 |         112.36 |          123.08 |         124.71 |
|  55 | `protobufjs`           | Binary & Compression   | PASS  |         13.62 |    16.82 |          17.79 |           18.32 |          11.61 |
|  56 | `lz-string`            | Binary & Compression   | PASS  |         49.93 |    51.90 |          57.95 |           59.33 |          39.55 |
|  57 | `@msgpack/msgpack`     | Binary & Compression   | PASS  |         45.23 |    52.87 |          54.76 |           58.08 |          32.86 |
|  58 | `cbor-x`               | Binary & Compression   | PASS  |         21.22 |    25.31 |          27.36 |           25.99 |          19.89 |
|  59 | `p-limit`              | State & Reactivity     | PASS  |          7.33 |     6.25 |           9.78 |            9.79 |           3.65 |
|  60 | `rxjs`                 | State & Reactivity     | PASS  |         12.90 |    12.35 |          13.53 |           14.11 |           8.89 |
|  61 | `immer`                | State & Reactivity     | PASS  |         17.12 |    13.50 |          13.74 |           19.31 |           6.39 |
|  62 | `zustand`              | State & Reactivity     | PASS  |         12.22 |    10.21 |          16.29 |           17.54 |           6.08 |
|  63 | `p-queue`              | State & Reactivity     | PASS  |          8.62 |     7.04 |              — |            9.40 |          11.41 |
|  64 | `mitt`                 | State & Reactivity     | PASS  |         53.80 |    48.15 |          89.81 |           98.33 |          20.00 |
|  65 | `@preact/signals-core` | State & Reactivity     | PASS  |        151.31 |   170.54 |         176.76 |          178.42 |          91.78 |
|  66 | `xstate`               | State & Reactivity     | PASS  |        149.13 |   105.54 |         132.63 |          131.14 |          66.78 |
|  67 | `mobx`                 | State & Reactivity     | PASS  |         98.89 |    98.54 |         100.56 |          104.33 |          58.42 |
|  68 | `content-type`         | Web & Routing          | PASS  |         62.37 |    81.80 |          89.64 |           96.59 |          61.87 |
|  69 | `cookie`               | Web & Routing          | PASS  |         15.31 |    14.72 |          15.36 |           20.07 |          12.09 |
|  70 | `path-to-regexp`       | Web & Routing          | PASS  |         10.01 |    10.35 |          15.07 |           18.95 |          13.33 |
|  71 | `hono`                 | Web & Routing          | PASS  |         12.60 |     9.24 |          11.67 |           14.66 |          44.77 |
|  72 | `rou3`                 | Web & Routing          | PASS  |        100.19 |    99.68 |         116.26 |          137.22 |         108.03 |
|  73 | `find-my-way`          | Web & Routing          | PASS  |        123.82 |   139.43 |         145.35 |          172.41 |          71.08 |
|  74 | `radix3`               | Web & Routing          | PASS  |         71.25 |    72.68 |          98.17 |          129.75 |          85.63 |
|  75 | `itty-router`          | Web & Routing          | PASS  |          7.88 |     6.13 |          11.35 |           11.63 |          44.95 |
|  76 | `semver`               | Strings, Glob & Search | PASS  |         71.11 |    70.21 |          85.92 |          109.01 |          36.27 |
|  77 | `minimatch`            | Strings, Glob & Search | PASS  |         28.48 |    34.13 |          42.49 |           49.33 |          18.79 |
|  78 | `picomatch`            | Strings, Glob & Search | PASS  |         67.35 |    70.54 |         106.78 |          125.38 |          46.99 |
|  79 | `strip-ansi`           | Strings, Glob & Search | PASS  |         13.20 |    13.30 |          33.52 |           30.39 |          13.73 |
|  80 | `diff`                 | Strings, Glob & Search | PASS  |         45.09 |    45.59 |          91.01 |          107.81 |          33.09 |
|  81 | `change-case`          | Strings, Glob & Search | PASS  |         63.11 |    59.07 |          72.05 |          121.60 |          35.02 |
|  82 | `slugify`              | Strings, Glob & Search | PASS  |         48.23 |    42.91 |          43.36 |           87.20 |          21.97 |
|  83 | `fuse.js`              | Strings, Glob & Search | PASS  |        693.54 |   782.28 |         720.47 |          914.85 |         300.54 |
|  84 | `minisearch`           | Strings, Glob & Search | PASS  |        159.81 |   155.68 |         349.21 |          458.38 |         106.20 |
|  85 | `d3-array`             | Math & Geometry        | PASS  |         64.64 |    76.88 |          85.09 |           90.59 |          60.16 |
|  86 | `decimal.js`           | Math & Geometry        | PASS  |         38.66 |    40.82 |          45.01 |           51.38 |          31.55 |
|  87 | `bignumber.js`         | Math & Geometry        | PASS  |         75.87 |    72.19 |          73.52 |           84.79 |          47.77 |
|  88 | `fraction.js`          | Math & Geometry        | PASS  |         13.19 |     9.39 |          10.48 |           12.57 |           6.16 |
|  89 | `earcut`               | Math & Geometry        | PASS  |         38.78 |    58.72 |          60.48 |           63.90 |          35.72 |
|  90 | `gl-matrix`            | Math & Geometry        | PASS  |         19.75 |    20.81 |          23.09 |           22.66 |          23.54 |
|  91 | `rbush`                | Math & Geometry        | PASS  |         42.84 |    66.04 |          63.17 |           66.39 |          51.89 |
|  92 | `mathjs`               | Math & Geometry        | PASS  |         45.78 |    39.55 |          43.60 |           48.94 |          23.55 |
|  93 | `lru-cache`            | Utilities & Algorithms | PASS  |        159.07 |    94.35 |          91.85 |           92.17 |          66.52 |
|  94 | `fast-deep-equal`      | Utilities & Algorithms | PASS  |         40.33 |    40.40 |          45.53 |           54.55 |          22.15 |
|  95 | `es-toolkit`           | Utilities & Algorithms | PASS  |         13.59 |    14.80 |          16.01 |           28.56 |           9.52 |
|  96 | `rfdc`                 | Utilities & Algorithms | PASS  |         39.60 |    38.53 |          43.43 |           51.46 |          15.46 |
|  97 | `lodash-es`            | Utilities & Algorithms | PASS  |         44.28 |    49.92 |          53.15 |           54.72 |          24.71 |
|  98 | `colord`               | Utilities & Algorithms | PASS  |         46.17 |    51.84 |          63.84 |           66.27 |          32.21 |
|  99 | `mnemonist`            | Utilities & Algorithms | PASS  |         83.46 |   109.79 |         101.72 |          110.11 |          71.00 |
| 100 | `remeda`               | Utilities & Algorithms | PASS  |         37.55 |    41.01 |          44.32 |           43.15 |          22.57 |

## Executables

| Configuration                     |                        Source or version |                                                          SHA-256 |
| --------------------------------- | ---------------------------------------: | ---------------------------------------------------------------: |
| QuickJS-Turbo (turbo.11)          | 6508eeea8d90cb7bc00a2d40ec361bf78b126e7d | 35efa5c7f3d414ae0c42a471348f02344d2d46c61cd0ad7104e4b668cb43b7ff |
| QuickJS-Turbo PORTABLE (turbo.11) | 6508eeea8d90cb7bc00a2d40ec361bf78b126e7d | b5a7ef1d477ecf2d26607ca57b444a3e63701bd26fcab84507466d5a119c387d |
| Bellard QuickJS 2026-06-04        |                               2026-06-04 | e7fac90ea0d8f3ce5b47a255f0d0293c1d1805b387959e304589d7df8b879bc9 |
| QuickJS-NG 0.17.0                 | 7b5f588e0f9b643e2996f291bfc861abeaceddc2 | d738fc7f2f185bb712f76dff88f590a7786ae668d404bebe52bfe49ddb20cfc0 |
| Node v26.4.0 --jitless            |                                  v26.4.0 | 36f5b3398df70c748daeea902a28be4b8c5d163379c1979d050e8e802c37c225 |
