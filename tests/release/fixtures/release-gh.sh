#!/usr/bin/env bash
set -euo pipefail
case "$1 $2" in
  "auth status") ;;
  "run watch")
    shift 2
    printf '%s\n' "$*" >> "$DYNLEX_RELEASE_TEST_WATCH_LOG"
    ;;
  "repo view") echo fixture/dynlex ;;
  "run list")
    shift 2
    while [[ $# -gt 0 ]]; do
      if [[ "$1" == --workflow ]]; then
        case "$2" in
          pipeline.yml|release.yml) echo "$2" >> "$DYNLEX_RELEASE_TEST_LOG" ;;
          *) echo "Wrong workflow: $2" >&2; exit 1 ;;
        esac
      fi
      shift
    done
    echo 1
    ;;
  *) echo "Unexpected GitHub command" >&2; exit 1 ;;
esac
