#!/bin/bash
if [[ "$1" != "--prefix" || $# -ne 2 ]]; then
    exit 2
fi
printf '%s/opt/%s\n' "$MOCK_HOMEBREW" "$2"
