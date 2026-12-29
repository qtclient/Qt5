#!/usr/bin/env bash
# Put the tools `qsb --wgsl` runs next to qsb in an installed desktop kit:
#
#   qtclient/build-wgsl-tools.sh <kit prefix>
#
# spirv-opt (SPIRV-Tools, Apache-2.0) and naga (naga-cli, MIT or Apache-2.0),
# at the versions below. Every wasm build uses them, through the host kit, to
# translate shaders for WebGPU. Needs git, cmake, ninja, python3; fetches Rust
# into a temporary folder when cargo is not on PATH.
set -euo pipefail

SPIRV_TOOLS_TAG=vulkan-sdk-1.4.363.0
NAGA_VERSION=30.0.1

PREFIX="$(cd "${1:?usage: $0 <kit prefix>}" && pwd)"
[[ -x "$PREFIX/bin/qsb" ]] || { echo "[wgsl-tools] no qsb under $PREFIX" >&2; exit 1; }
WORK="$(mktemp -d "${TMPDIR:-/tmp}/wgsl-tools.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

spirv_opt() {
  git clone -q --depth 1 -b "$SPIRV_TOOLS_TAG" https://github.com/KhronosGroup/SPIRV-Tools.git "$WORK/tools"
  git clone -q --depth 1 -b "$SPIRV_TOOLS_TAG" https://github.com/KhronosGroup/SPIRV-Headers.git \
    "$WORK/tools/external/spirv-headers"
  cmake -S "$WORK/tools" -B "$WORK/tools-build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPIRV_SKIP_TESTS=ON \
    -DSPIRV_WERROR=OFF -DBUILD_SHARED_LIBS=OFF -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 >/dev/null
  cmake --build "$WORK/tools-build" --target spirv-opt ${CMAKE_BUILD_PARALLEL_LEVEL:+--parallel "$CMAKE_BUILD_PARALLEL_LEVEL"} >/dev/null
  install -m 755 "$WORK/tools-build/tools/spirv-opt" "$PREFIX/bin/spirv-opt"
}

naga() {
  if ! command -v cargo >/dev/null; then
    export RUSTUP_HOME="$WORK/rustup" CARGO_HOME="$WORK/cargo"
    curl --proto '=https' --tlsv1.2 -fsSL https://sh.rustup.rs | sh -s -- -q -y --no-modify-path --profile minimal
    PATH="$CARGO_HOME/bin:$PATH"
  fi
  MACOSX_DEPLOYMENT_TARGET=13.0 cargo install -q --locked --version "$NAGA_VERSION" --root "$WORK/naga" naga-cli
  install -m 755 "$WORK/naga/bin/naga" "$PREFIX/bin/naga"
}

spirv_opt
naga
"$PREFIX/bin/spirv-opt" --version | head -1
"$PREFIX/bin/naga" --version
echo "[wgsl-tools] installed in $PREFIX/bin"
