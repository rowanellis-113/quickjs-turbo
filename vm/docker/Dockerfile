# syntax=docker/dockerfile:1.7
# Lightweight multi-arch QuickJS-Turbo runtime container (linux/amd64, linux/arm64).
# Ships native ASM VM (LINUX_X86_64 / LINUX_AARCH64) + default-on three-tier Baseline JIT
# (TJIT+RJIT; set -e QJS_BASELINE_JIT=0 for restricted seccomp profiles that block PROT_EXEC)
# + built-in Chrome DevTools inspector (--inspect / --inspect-brk / --inspect-wait) on distroless glibc (~10 MB compressed).
#
# Quick usage:
#   docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js
#   docker run --rm --network=none -e QJS_BASELINE_JIT=0 -v "${PWD}:/work:ro" ghcr.io/rowanellis-113/quickjs-turbo app.js
#   docker run --rm -p 127.0.0.1:9229:9229 -v "${PWD}:/work" \
#     ghcr.io/rowanellis-113/quickjs-turbo --inspect-brk=0.0.0.0:9229 app.js
#   # Emit C bytecode source via qjsc (distroless omits a C compiler/headers):
#   docker run --rm --entrypoint /usr/local/bin/qjsc -v "${PWD}:/work" \
#     ghcr.io/rowanellis-113/quickjs-turbo -o /work/app.c /work/app.js

ARG RUNTIME_BASE=gcr.io/distroless/cc-debian13
ARG QJS_DEBUGGER=ON

FROM ubuntu:24.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
      gcc-13 \
      g++-13 \
      binutils \
      cmake \
      ninja-build \
      python3 \
      git \
      ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . /src

ARG QJS_DEBUGGER=ON
RUN set -eux; \
    ARCH="$(uname -m)"; \
    case "$ARCH" in \
      x86_64)  BACKEND="LINUX_X86_64" ;; \
      aarch64) BACKEND="LINUX_AARCH64" ;; \
      *)       BACKEND="PORTABLE" ;; \
    esac; \
    CC=gcc-13 CXX=g++-13 cmake -S vm -B /build -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DQJS_FRAME_BACKEND="${BACKEND}" \
      -DQJS_DEBUGGER="${QJS_DEBUGGER}" \
      -DQJS_BUILD_CLI=ON \
      -DQJS_BUILD_LIBC=ON \
      -DQJS_PROPERTY_IC=ON \
      -DQJS_ENABLE_TURBO_CORE_OVERLAY=ON \
      -DQJS_BACKPORT_MAP_POINTER_HASH=ON \
      -DQJS_BACKPORT_PORTABLE_REGEXP=ON \
      -DQJS_FRAME_BUILD_TESTS=OFF; \
    cmake --build /build --parallel "$(nproc)" --target qjs_exe qjsc; \
    python3 -c 'import json, sys; d = json.load(open("/build/interpreter-backend.json")); exp = sys.argv[1]; assert d.get("effective") == exp, d; print("VERIFIED_BACKEND", d["effective"])' "${BACKEND}"; \
    install -Dm755 /build/qjs /out/usr/local/bin/qjs; \
    install -Dm755 /build/qjsc /out/usr/local/bin/qjsc; \
    strip --strip-unneeded /out/usr/local/bin/qjs /out/usr/local/bin/qjsc; \
    mkdir -p /out/work

FROM ${RUNTIME_BASE}

LABEL org.opencontainers.image.title="QuickJS-Turbo" \
      org.opencontainers.image.description="Still QuickJS-NG. Native ASM VM + default-on three-tier Baseline JIT (TJIT+RJIT, QJS_BASELINE_JIT=0 for zero-JIT) + Chrome DevTools inspector. QuickJS-class memory footprint." \
      org.opencontainers.image.source="https://github.com/rowanellis-113/quickjs-turbo" \
      org.opencontainers.image.licenses="MIT"

COPY --from=builder /out/usr/local/bin/qjs /usr/local/bin/qjs
COPY --from=builder /out/usr/local/bin/qjsc /usr/local/bin/qjsc
COPY --from=builder /out/work /work

WORKDIR /work
EXPOSE 9229

ENTRYPOINT ["/usr/local/bin/qjs"]
