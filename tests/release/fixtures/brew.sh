#!/bin/bash
printf '%s\n' "$*" >> "$BREW_LOG"
case "$1" in
    update) ;;
    info) [[ "$2" == llvm@20 ]] ;;
    list) [[ "${@: -1}" == freetype || ( "${@: -1}" == llvm@20 && "$MOCK_BOOTSTRAP_INSTALLED" == yes ) ]] ;;
    install) printf 'install-upgrade=%s\n' "${HOMEBREW_NO_INSTALL_UPGRADE-}" >> "$BREW_LOG" ;;
    --prefix)
        case "${2-}" in
            llvm@20|glfw|freetype|vulkan-loader|rustup) printf '%s/opt/%s\n' "$MOCK_ROOT" "$2" ;;
            '') printf '%s/homebrew\n' "$MOCK_ROOT" ;;
            *) exit 2 ;;
        esac ;;
    *) exit 2 ;;
esac
