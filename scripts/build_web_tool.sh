#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
compiler="$(PATH="$PROJECT_DIR/build:$PATH" command -v "${DYNLEX_PROJECT_COMPILER:-dynlex}")" || {
    echo "Build or install the native DynLex compiler to compile browser tools." >&2
    exit 1
}
output="$2"
if [[ "$compiler" != /* ]]; then compiler="$PWD/$compiler"; fi
if [[ "$output" != /* ]]; then output="$PWD/$output"; fi

# Resolve lib/ imports against the bootstrap compiler's own standard library.
# The checkout may already require newer syntax and intrinsics.
cd "$SCRIPT_DIR"
exec "$compiler" "$SCRIPT_DIR/$1.dl" --no-incremental -o "$output"
