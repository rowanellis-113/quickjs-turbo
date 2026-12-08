# syntax=docker/dockerfile:1.7
# Reproducible multi-arch (linux/amd64, linux/arm64) benchmark image for QuickJS-Turbo.
#
# Pre-installs the exact pinned benchmark toolchain:
#   - GCC 13, CMake, Ninja, Python 3, GNU time, taskset
#   - Node.js v24.13.0 (golden oracle + WASI host + optional --jitless peer)
#   - WASI SDK 34.0 + Wasmtime v48.0.11 (WASM32_TURBO + WASI peer builds & execution)
#   - Bellard QuickJS 2026-06-04 (native -O3 binary + source for WASI peer build)
#   - Optional pre-bundled offline corpora:
#       * V8-v7 (official v8/v8@3.14.5, 10 SHA-256 verified files, PREINSTALL_V8=1)
#       * JetStream 3.0 (WebKit/JetStream@06785cf861ac sparse checkout, PREINSTALL_JETSTREAM=1)
#       * Real-World 100 npm ESM bundles (PREINSTALL_NPM100=1)
#
# Build from repository root:
#   docker build -f vm/tools/common/bench/docker/Dockerfile -t quickjs-turbo-bench .
#
# Run one-command benchmark against your checkout:
#   docker run --rm --cpuset-cpus=2 -v "$PWD":/src quickjs-turbo-bench --suite micro56 --mode native
#   docker run --rm --cpuset-cpus=2 -v "$PWD":/src quickjs-turbo-bench --suite v8,jetstream,npm100 --mode all

FROM ubuntu:24.04

ARG TARGETARCH
ARG NODE_VERSION=24.13.0
ARG WASI_SDK_MAJOR=34
ARG WASI_SDK_VERSION=34.0
ARG WASMTIME_VERSION=48.0.11
ARG BELLARD_VERSION=2026-06-04
ARG PREINSTALL_V8=1
ARG PREINSTALL_JETSTREAM=1
ARG PREINSTALL_NPM100=1

ENV DEBIAN_FRONTEND=noninteractive \
    CC=gcc-13 \
    CXX=g++-13 \
    WASI_SDK=/opt/wasi-sdk \
    WASMTIME=/opt/wasmtime/wasmtime \
    BELLARD_SRC=/opt/bellard-quickjs \
    BELLARD_BIN=/opt/bellard-quickjs/qjs \
    QJS_BENCH_CACHE=/cache \
    QJS_PREBAKED_V8=/opt/qjs-bench/v8-v7 \
    QJS_PREBAKED_JETSTREAM=/opt/qjs-bench/JetStream \
    QJS_PREBAKED_NPM100=/opt/qjs-bench/realworld-npm100 \
    PATH="/opt/node/bin:/opt/wasmtime:${PATH}"

RUN apt-get update && apt-get install -y --no-install-recommends \
        bash \
        binutils \
        ca-certificates \
        cmake \
        curl \
        g++-13 \
        gcc-13 \
        git \
        make \
        ninja-build \
        python3 \
        time \
        util-linux \
        xz-utils \
    && rm -rf /var/lib/apt/lists/*

# Install Node.js, WASI SDK, and Wasmtime matching TARGETARCH (amd64 / arm64).
RUN set -eux; \
    case "${TARGETARCH:-$(dpkg --print-architecture)}" in \
        amd64|x86_64) \
            NODE_ARCH="x64"; \
            WASI_ARCH="x86_64"; \
            WT_ARCH="x86_64"; \
            ;; \
        arm64|aarch64) \
            NODE_ARCH="arm64"; \
            WASI_ARCH="arm64"; \
            WT_ARCH="aarch64"; \
            ;; \
        *) \
            echo "Unsupported TARGETARCH: ${TARGETARCH:-unknown}" >&2; \
            exit 1; \
            ;; \
    esac; \
    mkdir -p /opt/node /opt/wasi-sdk /opt/wasmtime; \
    curl -fsSL "https://nodejs.org/dist/v${NODE_VERSION}/node-v${NODE_VERSION}-linux-${NODE_ARCH}.tar.xz" \
        | tar -xJ --strip-components=1 -C /opt/node; \
    curl -fsSL "https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-${WASI_SDK_MAJOR}/wasi-sdk-${WASI_SDK_VERSION}-${WASI_ARCH}-linux.tar.gz" \
        | tar -xz --strip-components=1 -C /opt/wasi-sdk; \
    curl -fsSL "https://github.com/bytecodealliance/wasmtime/releases/download/v${WASMTIME_VERSION}/wasmtime-v${WASMTIME_VERSION}-${WT_ARCH}-linux.tar.xz" \
        | tar -xJ --strip-components=1 -C /opt/wasmtime; \
    node --version; \
    /opt/wasmtime/wasmtime --version; \
    /opt/wasi-sdk/bin/clang --version

# Fetch and build Bellard QuickJS reference peer (-O3 -DNDEBUG) while preserving source for WASI peer builds.
RUN set -eux; \
    mkdir -p /opt/bellard-quickjs; \
    curl -fsSL "https://bellard.org/quickjs/quickjs-${BELLARD_VERSION}.tar.xz" \
        | tar -xJ --strip-components=1 -C /opt/bellard-quickjs; \
    make -C /opt/bellard-quickjs -j"$(nproc)" CC=gcc-13 CFLAGS_OPT="-O3 -DNDEBUG" qjs; \
    /opt/bellard-quickjs/qjs -e "print('BELLARD_OK')"

COPY vm/tools/common/bench/bootstrap.py /opt/qjs-bench/bootstrap.py
RUN chmod +x /opt/qjs-bench/bootstrap.py \
    && git config --system --add safe.directory '*' \
    && mkdir -p /src /cache /out

# Optionally pre-fetch offline V8-v7 (SHA-256 verified) and JetStream 3.0 (pinned sparse checkout)
RUN set -eux; \
    if [ "${PREINSTALL_V8}" = "1" ]; then \
        python3 -B -c "from pathlib import Path; import sys; sys.path.insert(0, '/opt/qjs-bench'); import bootstrap; p = bootstrap.ensure_v8_corpus(None, Path('/tmp/pre-v8'), True, None); import shutil; shutil.move(str(p), '/opt/qjs-bench/v8-v7')"; \
        rm -rf /tmp/pre-v8; \
    fi; \
    if [ "${PREINSTALL_JETSTREAM}" = "1" ]; then \
        python3 -B -c "from pathlib import Path; import sys; sys.path.insert(0, '/opt/qjs-bench'); import bootstrap; p = bootstrap.ensure_jetstream_corpus(None, Path('/tmp/pre-js'), True, None); import shutil; shutil.move(str(p), '/opt/qjs-bench/JetStream')"; \
        rm -rf /tmp/pre-js; \
    fi

# Optionally pre-bundle the 100 pinned npm real-world workloads into self-contained ESM dist/ files
# so container runs need zero network access and zero npm install time.
COPY vm/tools/common/bench/realworld-npm100 /tmp/npm100-src
RUN set -eux; \
    if [ "${PREINSTALL_NPM100}" = "1" ]; then \
        node /tmp/npm100-src/build_bundles.mjs --work-dir /opt/qjs-bench/realworld-npm100 --install; \
        python3 -B -c "from pathlib import Path; import sys; sys.path.insert(0, '/opt/qjs-bench'); import bootstrap; print(bootstrap.corpus_fingerprint(Path('/tmp/npm100-src')))" \
            > /opt/qjs-bench/realworld-npm100/corpus.sha256; \
        rm -rf /opt/qjs-bench/realworld-npm100/node_modules \
               /opt/qjs-bench/realworld-npm100/entries \
               /opt/qjs-bench/realworld-npm100/package.json \
               /opt/qjs-bench/realworld-npm100/package-lock.json; \
    fi; \
    rm -rf /tmp/npm100-src /root/.npm

LABEL org.opencontainers.image.source="https://github.com/rowanellis-113/quickjs-turbo" \
      org.opencontainers.image.description="Reproducible Native & WebAssembly benchmark environment for QuickJS-Turbo" \
      org.opencontainers.image.licenses="MIT"

WORKDIR /src
ENTRYPOINT ["python3", "-B", "/opt/qjs-bench/bootstrap.py"]
CMD ["--suite", "micro56", "--mode", "native"]
