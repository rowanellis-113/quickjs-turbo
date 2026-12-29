# syntax=docker/dockerfile:1.7
# Reproducible multi-arch (linux/amd64, linux/arm64) benchmark image for QuickJS-Turbo.
#
# Pre-installs the exact pinned benchmark toolchain for the 5-way comparison
# (QuickJS-Turbo TJIT, QuickJS-Turbo TVM, QuickJS-Turbo PORTABLE, Bellard QuickJS latest,
# and QuickJS-NG latest):
#   - GCC 13, CMake, Ninja, Python 3, GNU time, taskset
#   - Node.js v24.13.0 (npm100 differential correctness oracle & WASI host only; no --jitless)
#   - WASI SDK 34.0 + Wasmtime v48.0.11 (WASM32_TURBO + WASI peer builds & execution)
#   - QuickJS-NG v0.19.0 (native Release binary + source for WASI peer build)
#   - Bellard QuickJS 2026-06-04 (native -O3 binary + source for WASI peer build)
#   - Optional pre-bundled offline corpora:
#       * V8-v7 (official v8/v8@3.14.5.10, 10 SHA-256 verified files, PREINSTALL_V8=1)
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
ARG NG_VERSION=0.19.0
ARG BELLARD_VERSION=2026-06-04
ARG PREINSTALL_V8=1
ARG PREINSTALL_JETSTREAM=1
ARG PREINSTALL_NPM100=1

ENV DEBIAN_FRONTEND=noninteractive \
    CC=gcc-13 \
    CXX=g++-13 \
    WASI_SDK=/opt/wasi-sdk \
    WASMTIME=/opt/wasmtime/wasmtime \
    NG_SRC=/opt/quickjs-ng \
    NG_BIN=/opt/quickjs-ng/qjs \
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

# Install Node.js, WASI SDK, and Wasmtime matching TARGETARCH (amd64 / arm64) with strict SHA-256 checks.
RUN set -eux; \
    case "${TARGETARCH:-$(dpkg --print-architecture)}" in \
        amd64|x86_64) \
            NODE_ARCH="x64"; \
            NODE_SHA="e798599612f4bb71333a3397ab0d095fd62214e115aea45aa858a145fc72d67e"; \
            WASI_ARCH="x86_64"; \
            WASI_SHA="b761e3a0721dbae9c09a0059e5fdb2bf917d1b4a8a7b430fb3b5aafb0984b2c4"; \
            WT_ARCH="x86_64"; \
            WT_SHA="662d75719d9619feb70f4b365592c195dc9f62adf9707d4c7f10b0feac938192"; \
            ;; \
        arm64|aarch64) \
            NODE_ARCH="arm64"; \
            NODE_SHA="aa881151bd0f9f154a0424dd60a72e9ce10672619121658c278a24327ef46831"; \
            WASI_ARCH="arm64"; \
            WASI_SHA="f7e243dff54d60bcc576e94d6166b69f410f2500ae4a9ceef34315be10e77971"; \
            WT_ARCH="aarch64"; \
            WT_SHA="b849d6f371f4affed3e2ad81183dfa0ce15db71e6fdf5f1c0c65f46cd0854ec7"; \
            ;; \
        *) \
            echo "Unsupported TARGETARCH: ${TARGETARCH:-unknown}" >&2; \
            exit 1; \
            ;; \
    esac; \
    mkdir -p /opt/node /opt/wasi-sdk /opt/wasmtime; \
    curl -fsSL -o /tmp/node.tar.xz "https://nodejs.org/dist/v${NODE_VERSION}/node-v${NODE_VERSION}-linux-${NODE_ARCH}.tar.xz"; \
    echo "${NODE_SHA}  /tmp/node.tar.xz" | sha256sum -c -; \
    tar -xJf /tmp/node.tar.xz --strip-components=1 -C /opt/node; \
    curl -fsSL -o /tmp/wasi-sdk.tar.gz "https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-${WASI_SDK_MAJOR}/wasi-sdk-${WASI_SDK_VERSION}-${WASI_ARCH}-linux.tar.gz"; \
    echo "${WASI_SHA}  /tmp/wasi-sdk.tar.gz" | sha256sum -c -; \
    tar -xzf /tmp/wasi-sdk.tar.gz --strip-components=1 -C /opt/wasi-sdk; \
    curl -fsSL -o /tmp/wasmtime.tar.xz "https://github.com/bytecodealliance/wasmtime/releases/download/v${WASMTIME_VERSION}/wasmtime-v${WASMTIME_VERSION}-${WT_ARCH}-linux.tar.xz"; \
    echo "${WT_SHA}  /tmp/wasmtime.tar.xz" | sha256sum -c -; \
    tar -xJf /tmp/wasmtime.tar.xz --strip-components=1 -C /opt/wasmtime; \
    rm -f /tmp/node.tar.xz /tmp/wasi-sdk.tar.gz /tmp/wasmtime.tar.xz; \
    node --version; \
    /opt/wasmtime/wasmtime --version; \
    /opt/wasi-sdk/bin/clang --version

# Fetch, SHA-256 verify, and build QuickJS-NG latest (v0.19.0) while preserving source for WASI.
RUN set -eux; \
    mkdir -p /opt/quickjs-ng; \
    curl -fsSL -o /tmp/quickjs-ng.tar.gz "https://github.com/quickjs-ng/quickjs/archive/refs/tags/v${NG_VERSION}.tar.gz"; \
    echo "99e20b45dc75293abad3a795957de1a5302e16bdbc707c93550aaf20c9891baf  /tmp/quickjs-ng.tar.gz" | sha256sum -c -; \
    tar -xzf /tmp/quickjs-ng.tar.gz --strip-components=1 -C /opt/quickjs-ng; \
    rm -f /tmp/quickjs-ng.tar.gz; \
    cmake -S /opt/quickjs-ng -B /tmp/ng-build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DQJS_BUILD_CLI=ON \
        -DQJS_BUILD_EXAMPLES=OFF; \
    cmake --build /tmp/ng-build --parallel "$(nproc)" --target qjs_exe; \
    cp /tmp/ng-build/qjs /opt/quickjs-ng/qjs; \
    rm -rf /tmp/ng-build; \
    /opt/quickjs-ng/qjs -e "print('NG_OK')"

# Fetch, SHA-256 verify, and build Bellard QuickJS reference peer (-O3 -DNDEBUG) while preserving source for WASI.
RUN set -eux; \
    mkdir -p /opt/bellard-quickjs; \
    curl -fsSL -o /tmp/bellard.tar.xz "https://bellard.org/quickjs/quickjs-${BELLARD_VERSION}.tar.xz"; \
    echo "b376e839b322978313d929fd20663b11ba58b75df5a46c126dd19ea2fa70ad2a  /tmp/bellard.tar.xz" | sha256sum -c -; \
    tar -xJf /tmp/bellard.tar.xz --strip-components=1 -C /opt/bellard-quickjs; \
    rm -f /tmp/bellard.tar.xz; \
    make -C /opt/bellard-quickjs -j"$(nproc)" CC=gcc-13 CONFIG_LTO= 'CFLAGS_OPT=$(CFLAGS) -O3 -DNDEBUG' qjs; \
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
