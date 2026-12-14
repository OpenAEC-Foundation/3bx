#!/bin/bash
if [[ "$1" != "-arch" || "$3" != "-l" || $# -ne 4 ]]; then
    exit 2
fi
library="$4"
printf '%s:\n' "$library"
printf 'Load command 0\n          cmd LC_ID_DYLIB\n         name %s (offset 24)\n' "$library"
case "$(basename "$library")" in
    libfreetype.6.dylib)
        printf 'Load command 1\n          cmd LC_LOAD_DYLIB\n         name %s/opt/libpng/lib/libpng16.16.dylib (offset 24)\n' "$MOCK_HOMEBREW"
        printf 'Load command 2\n          cmd LC_LOAD_DYLIB\n         name %s/opt/brotli/lib/libbrotlidec.1.dylib (offset 24)\n' "$MOCK_HOMEBREW"
        ;;
    libbrotlidec.1.dylib)
        printf 'Load command 1\n          cmd LC_LOAD_DYLIB\n         name @rpath/libbrotlicommon.1.dylib (offset 24)\n'
        printf 'Load command 2\n          cmd LC_RPATH\n         path @loader_path/../lib (offset 12)\n'
        ;;
esac
printf 'Load command 3\n          cmd LC_LOAD_DYLIB\n         name /usr/lib/libSystem.B.dylib (offset 24)\n'
