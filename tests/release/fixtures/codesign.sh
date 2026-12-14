#!/bin/bash
if [[ "$1" == "--verify" ]]; then
    exit 0
fi
if [[ "$1" != "--display" ]]; then
    exit 2
fi
printf 'Authority=%s\n' "$MOCK_APPLICATION_IDENTITY" >&2
printf 'TeamIdentifier=%s\n' "$MOCK_TEAM_ID" >&2
printf 'CodeDirectory v=20500 flags=%s\n' "$MOCK_CODE_FLAGS" >&2
printf 'Timestamp=Jul 30, 2026 at 3:02:35 PM\n' >&2
