#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 2 ]]; then
    echo "Usage: $0 <image> <arch>" >&2
    exit 2
fi

IMAGE="$1"
ARCH="$2"
WORK="${RUNNER_TEMP:-/tmp}/qjs-docker-smoke-${ARCH}"
rm -rf "$WORK" && mkdir -p "$WORK"

cat > "$WORK/hello.js" << 'EOF'
print("HELLO_DISK=" + (6 * 7));
EOF
cat > "$WORK/dep.mjs" << 'EOF'
export const answer = 42;
EOF
cat > "$WORK/app.mjs" << 'EOF'
import { answer } from "./dep.mjs";
print("ESM_DISK=" + answer);
EOF
cat > "$WORK/debug_smoke.js" << 'EOF'
function compute(a, b) {
  debugger;
  return a * b;
}
print("CDP_DISK=" + compute(6, 7));
EOF

# 1. Disk script + read-only offline execution
OUT_JS="$(docker run --rm --network=none -v "${WORK}:/work:ro" "$IMAGE" hello.js)"
test "$OUT_JS" = "HELLO_DISK=42"

# 2. Disk ES module execution
OUT_ESM="$(docker run --rm --network=none -v "${WORK}:/work:ro" "$IMAGE" -m app.mjs)"
test "$OUT_ESM" = "ESM_DISK=42"

# 3. Timezone data present in distroless runtime
OUT_TZ="$(docker run --rm --network=none -e TZ=Asia/Shanghai "$IMAGE" -e 'print(new Date(0).getHours())')"
test "$OUT_TZ" = "8"

# 4. qjsc bytecode compiler available via --entrypoint
docker run --rm --network=none --entrypoint /usr/local/bin/qjsc \
    -v "${WORK}:/work" "$IMAGE" -o /work/hello.c /work/hello.js
test -s "$WORK/hello.c"

# 5. Built-in Chrome DevTools / CDP inspector bound strictly to host loopback
CID="$(docker run -d -p 127.0.0.1:19229:9229 -v "${WORK}:/work:ro" "$IMAGE" --inspect-brk=0.0.0.0:9229 debug_smoke.js)"
trap 'docker rm -f "$CID" >/dev/null 2>&1 || true' EXIT

PORT_BINDINGS="$(docker inspect --format '{{json (index .NetworkSettings.Ports "9229/tcp")}}' "$CID")"
VER_JSON=""
for _ in $(seq 1 40); do
    if VER_JSON="$(curl -fsS http://127.0.0.1:19229/json/version 2> /dev/null)"; then
        break
    fi
    sleep 0.25
done
test -n "$VER_JSON"
LIST_JSON="$(curl -fsS http://127.0.0.1:19229/json/list)"

python3 -B -c '
import json
import sys
from urllib.parse import urlparse

sys.path.insert(0, "vm/tests/common")
from test_cli_inspect import WsClient

bindings = json.loads(sys.argv[1])
ver = json.loads(sys.argv[2])
targets = json.loads(sys.argv[3])

assert isinstance(bindings, list) and len(bindings) == 1, bindings
assert bindings[0].get("HostIp") == "127.0.0.1", bindings
assert bindings[0].get("HostPort") == "19229", bindings

assert "Browser" in ver and "quickjs-turbo/" in ver["Browser"], ver
assert isinstance(targets, list) and len(targets) >= 1, targets
ws_url = targets[0].get("webSocketDebuggerUrl", "")
ws_path = urlparse(ws_url).path.lstrip("/")
assert ws_path, targets[0]

ws = WsClient("127.0.0.1", 19229, ws_path)
try:
    assert "result" in ws.call("Runtime.enable")
    assert "result" in ws.call("Debugger.enable")
    assert "result" in ws.call("Runtime.runIfWaitingForDebugger")
    saw_compute_frame = False
    for _ in range(3):
        paused = ws.wait_event("Debugger.paused")
        frames = paused["params"].get("callFrames", [])
        assert "result" in ws.call("Debugger.resume")
        if (
            frames
            and frames[0].get("functionName") == "compute"
            and "debug_smoke.js" in frames[0].get("url", "")
        ):
            saw_compute_frame = True
            break
    assert saw_compute_frame, "Never paused inside compute() in debug_smoke.js"
finally:
    ws.close()

print("DOCKER_CDP_INSPECTOR_OK", ver["Browser"], ws_url)
' "$PORT_BINDINGS" "$VER_JSON" "$LIST_JSON"

EXIT_CODE="$(docker wait "$CID")"
test "$EXIT_CODE" = "0"
CDP_LOGS="$(docker logs "$CID")"
grep -q "CDP_DISK=42" <<< "$CDP_LOGS"

docker rm -f "$CID" > /dev/null 2>&1 || true
trap - EXIT
echo "DOCKER_RUNTIME_SMOKE_OK arch=${ARCH}"
