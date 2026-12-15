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
    patches)
        export DYNLEX_LLVM_CACHE_DIR="$PWD/patch-fixture"
        . "$1"
        mkdir -p "$DYNLEX_LLVM_CACHE_DIR"
        cd "$DYNLEX_LLVM_CACHE_DIR"
        DYNLEX_LLVM_PROJECT_DIR="$PWD"
        mkdir -p source/{llvm/test,cmake,libc,third-party} third_party/llvm
        printf 'original\n' >source/llvm/input
        mkdir -p source/llvm/utils/tools
        printf 'tool\n' >source/llvm/utils/tools/helper
        (cd source/llvm/utils && ln -s tools/helper helper)
        printf '%s\n' '--- a/llvm/input' '+++ b/llvm/input' '@@ -1 +1 @@' '-original' '+patched' >third_party/llvm/IR.patch
        prepare() {
            dynlex_prepare_llvm_profile "$DYNLEX_LLVM_NATIVE_BUILD_DIR" "$DYNLEX_LLVM_NATIVE_INSTALL_DIR" native
        }
        prepare
        test ! -L native/build/source/llvm/utils/helper
        cmp source/llvm/utils/tools/helper native/build/source/llvm/utils/helper
        touch native/build/compiled
        prepare
        test -f native/build/compiled
        DYNLEX_LLVM_TOOLCHAIN_SCHEMA=changed
        prepare
        test ! -f native/build/compiled
        test ! -d native/build/source/llvm/test
        cat source/llvm/input native/build/source/llvm/input
        ;;
    select-lld)
        . "$1"
        mkdir -p selection/{old,new}/lib/cmake/lld
        cd selection
        for install in old new; do
            dynlex_llvm_marker_contents native >"$install/.dynlex-lld-toolchain"
            printf 'set(LLD_INCLUDE_DIRS "%s")\n' "$install" >"$install/lib/cmake/lld/LLDConfig.cmake"
        done
        {
            echo 'cmake_minimum_required(VERSION 3.25)'
            echo 'project(LldSelection NONE)'
            echo 'set(DYNLEX_LLVM_INSTALL_DIR "${CMAKE_SOURCE_DIR}/new")'
            printf 'set(DYNLEX_EXPECTED_LLVM_TOOLCHAIN_ID "%s")\n' "$(dynlex_llvm_marker_contents native)"
            sed -n '/^set(DYNLEX_LLD_TOOLCHAIN_MARKER /,/^include_directories(SYSTEM .*LLD_INCLUDE_DIRS/p' "$DYNLEX_LLVM_PROJECT_DIR/CMakeLists.txt"
            echo 'if(NOT LLD_INCLUDE_DIRS STREQUAL "new")'
            echo '    message(FATAL_ERROR "Stale linker headers")'
            echo 'endif()'
        } >CMakeLists.txt
        cmake -S . -B build -G Ninja -DLLD_DIR="$PWD/old/lib/cmake/lld" >&2
        echo selected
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
