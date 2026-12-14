#!/usr/bin/env bash
set -euo pipefail
test_case=$1
shift
case "$test_case" in
    host-target)
        uname() {
            if [ "$1" = -m ]; then printf '%s\n' "$FIXTURE_MACHINE"; else command uname "$@"; fi
        }
        . "$1"
        shift
        fixture_clang() { printf '%s\n' "$FIXTURE_TRIPLE"; }
        DYNLEX_LLVM_BOOTSTRAP_CC=fixture_clang
        while [ "$#" -gt 0 ]; do
            FIXTURE_MACHINE=$1 FIXTURE_TRIPLE=$2
            dynlex_host_llvm_target
            shift 2
        done
        ;;
    cache-backend)
        . "$1"
        # Fixture tools are portable shell scripts on every test host.
        DYNLEX_LLVM_HOST_EXECUTABLE_SUFFIX=""
        classify_cache() {
            if dynlex_llvm_install_is_current "$1" "$2"; then echo CURRENT; else echo STALE; fi
        }
        for profile in native web; do
            dynlex_llvm_marker_contents "$profile" > "$2/.dynlex-llvm-toolchain"
            header="$2/include/llvm/Config/llvm-config.h"
            printf '#define LLVM_NATIVE_TARGET LLVMInitializeX86Target\n' > "$header"
            classify_cache "$profile" "$2"
            printf '/* #undef LLVM_NATIVE_TARGET */\n' > "$header"
            classify_cache "$profile" "$2"
            rm "$header"
            classify_cache "$profile" "$2"
        done
        ;;
    layout)
        . "$1"
        printf '%s\n' "$DYNLEX_LLVM_REPOSITORY" "$DYNLEX_LLVM_REVISION" "$DYNLEX_LLVM_MAJOR_VERSION" \
            "$DYNLEX_LLVM_SOURCE_DIR" "$DYNLEX_LLVM_NATIVE_INSTALL_DIR" "$DYNLEX_LLVM_WEB_INSTALL_DIR"
        ;;
    windows-crt)
        uname() {
            if [ "$1" = -s ]; then
                printf '%s\n' MINGW64_NT
            else
                command uname "$@"
            fi
        }
        . "$1"
        dynlex_llvm_marker_contents native
        dynlex_llvm_marker_contents web
        dynlex_native_llvm_cmake_arguments
        ;;
    lld)
        . "$1"
        dynlex_prepare_llvm_source() { :; }
        dynlex_resolve_bootstrap_compilers() {
            DYNLEX_LLVM_BOOTSTRAP_CC=fixture-clang
            DYNLEX_LLVM_BOOTSTRAP_CXX=fixture-clang++
        }
        dynlex_require_command() { :; }
        emcmake() { "$@"; }
        cmake() {
            printf '%s\n' "$*"
            mkdir -p "$DYNLEX_LLVM_CACHE_DIR/$profile/install/lib/cmake/lld"
            touch "$DYNLEX_LLVM_CACHE_DIR/$profile/install/lib/cmake/lld/LLDConfig.cmake"
        }
        dynlex_build_lld native
        dynlex_build_lld web
        dynlex_build_lld native
        dynlex_build_lld web
        cat "$DYNLEX_LLVM_NATIVE_INSTALL_DIR/.dynlex-lld-toolchain"
        cat "$DYNLEX_LLVM_WEB_INSTALL_DIR/.dynlex-lld-toolchain"
        ;;
    suffix)
        . "$1"
        DYNLEX_LLVM_HOST_EXECUTABLE_SUFFIX=.exe
        dynlex_complete_host_executable_path "$2"
        ;;
    configured)
        . "$1"
        DYNLEX_LLVM_HOST_EXECUTABLE_SUFFIX=.exe
        dynlex_resolve_bootstrap_compilers
        printf '%s\n%s\n' "$DYNLEX_LLVM_BOOTSTRAP_CC" "$DYNLEX_LLVM_BOOTSTRAP_CXX"
        ;;
    pair)
        . "$1"
        dynlex_resolve_bootstrap_compilers
        ;;
    shared-cache)
        . "$1"
        printf '%s\n' "$DYNLEX_LLVM_CACHE_DIR"
        ;;
    *) exit 2 ;;
esac
