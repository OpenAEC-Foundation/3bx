#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="$PROJECT_DIR/build-web"
WEB_COMPILER_DIR="$PROJECT_DIR/src/web/ide/public/compiler"
WGSL_TRANSLATOR_DIR="$PROJECT_DIR/tools/wgsl-translator"
RUSTUP_BIN_DIR="${CARGO_HOME:-${HOME:?}/.cargo}/bin"
export PATH="$RUSTUP_BIN_DIR:$PATH"
. "$SCRIPT_DIR/llvm_toolchain.sh"

for dep in emcmake emcc cmake ninja git cargo curl patch; do
    if ! command -v "$dep" >/dev/null 2>&1; then
        echo "Missing required dependency: $dep"
        echo "Install Emscripten, CMake, Ninja, Git, Rust, curl, and patch first."
        exit 1
    fi
done

compiler="$(PATH="$PROJECT_DIR/build:$PATH" command -v "${DYNLEX_PROJECT_COMPILER:-dynlex}")" || {
    echo "Build or install the native DynLex compiler to prepare the shader translator." >&2
    exit 1
}
mkdir -p "$BUILD_DIR"
"$compiler" "$SCRIPT_DIR/prepare_shader_translator.dl" -o "$BUILD_DIR/prepare-shader-translator"
"$BUILD_DIR/prepare-shader-translator" --project "$PROJECT_DIR"
dynlex_ensure_llvm_toolchain web

CMAKE_ARGS=(
    -S "$PROJECT_DIR"
    -B "$BUILD_DIR"
    -G Ninja
    -U DYNLEX_LLVM_VERSION
    -DCMAKE_BUILD_TYPE=Release
    -DDYNLEX_WEB=ON
    -DLLVM_DIR="$DYNLEX_LLVM_WEB_INSTALL_DIR/lib/cmake/llvm"
)

emcmake cmake "${CMAKE_ARGS[@]}"
cmake --build "$BUILD_DIR" --target dynlex_web
(cd "$WGSL_TRANSLATOR_DIR" && cargo build --target wasm32-unknown-unknown --release --target-dir "$BUILD_DIR/wgsl-translator")
cp "$BUILD_DIR/wgsl-translator/wasm32-unknown-unknown/release/dynlex_wgsl_translator.wasm" "$BUILD_DIR/"

mkdir -p "$WEB_COMPILER_DIR"
cp "$BUILD_DIR/dynlex_web.js" "$WEB_COMPILER_DIR/"
cp "$BUILD_DIR/dynlex_web.wasm" "$WEB_COMPILER_DIR/"
cp "$BUILD_DIR/dynlex_wgsl_translator.wasm" "$WEB_COMPILER_DIR/"
if [ -f "$BUILD_DIR/dynlex_web.data" ]; then
    cp "$BUILD_DIR/dynlex_web.data" "$WEB_COMPILER_DIR/"
fi

echo "Web compiler artifacts copied to: $WEB_COMPILER_DIR"
