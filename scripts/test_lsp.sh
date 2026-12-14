#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"

project="$(cd "$SCRIPT_DIR/.." && pwd)"
compiler="$project/build/dynlex"
if [[ ! -f "$compiler" && -f "$compiler.exe" ]]; then compiler+=.exe; fi
server="${DYNLEX_LSP_SERVER:-$compiler}"
case "$server" in
    /* | ?:/* | ?:\\*) ;;
    *) server="$project/$server" ;;
esac

node "$SCRIPT_DIR/generate_call_colors.mjs" --check
if [[ $# -eq 1 ]]; then
    exec "$1" "$project" "$server"
fi
exec "$compiler" run "$SCRIPT_DIR/test_lsp.dl" -- "$project" "$server"
