#!/usr/bin/env bash
# Build the test page with an installed kit and compare WebGPU with WebGL in Chrome and Safari's engine.
#
#   KIT=~/Qt/cip-<sha12> PLAYWRIGHT=<dir with node_modules/playwright> qtclient/webgpu-test/run.sh <build dir>
#
# KIT holds macos/ and wasm_multithread/. Needs the kit's emcc on PATH and Python with numpy
# and Pillow. macOS only (Safari runs through WKWebView).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
: "${KIT:?}" "${PLAYWRIGHT:?}"
mkdir -p "${1:?usage: $0 <build dir>}"; B="$(cd "$1" && pwd)"; PORT="${PORT:-8131}"
mkdir -p "$B/out"

"$KIT/wasm_multithread/bin/qt-cmake" -S "$HERE" -B "$B/page" -G Ninja -DQT_HOST_PATH="$KIT/macos" >/dev/null
cmake --build "$B/page"
cp "$HERE/page.html" "$B/page/"
[[ "$B/wkrun" -nt "$HERE/wkrun.swift" ]] || swiftc -O "$HERE/wkrun.swift" -o "$B/wkrun"

find "$B/out" -type f -delete
python3 "$HERE/server.py" "$B/page" "$B/out" "$PORT" & SERVER=$!
trap 'kill $SERVER' EXIT
sleep 0.7
cd "$B"
U="http://127.0.0.1:$PORT/page.html?e=safari"
node "$HERE/run.mjs" "$PLAYWRIGHT" out "$PORT" >out/chrome.log 2>&1 & P1=$!
./wkrun "$U&m=4&b=webgpu" 20 out/shot-webgpu-safari.png >out/safari-webgpu.log 2>&1 & P2=$!
./wkrun "$U&m=4&b=opengl" 20 out/shot-opengl-safari.png >out/safari-opengl.log 2>&1 & P3=$!
wait $P1 $P2 $P3 || true
grep -hE "GPUERROR|LOST|LOADERR|PAGEERR|EXIT|frames|no WGSL" out/*.log || true
python3 "$HERE/cmp.py"
