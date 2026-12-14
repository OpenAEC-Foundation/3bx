include_guard(GLOBAL)
option(DYNLEX_USE_JEMALLOC "Use jemalloc in the compiler process" ON)

function(dynlex_link_compiler_allocator target)
    if(NOT DYNLEX_USE_JEMALLOC)
        return()
    endif()

    if(WIN32)
        # Keep the CRT's C allocation pairs together. Replace the executable's
        # C++ allocation operators, including those used by statically linked LLVM.
        find_library(DYNLEX_JEMALLOC_LIBRARY NAMES jemalloc_s REQUIRED
            PATHS "${DYNLEX_WINDOWS_DEPENDENCY_ROOT}/lib" NO_DEFAULT_PATH)
        target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/allocator/windowsNew.cpp")
        target_include_directories(${target} PRIVATE "${DYNLEX_WINDOWS_DEPENDENCY_ROOT}/include")
        target_link_libraries(${target} PRIVATE "${DYNLEX_JEMALLOC_LIBRARY}")
        return()
    endif()

    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    include(ExternalProject)
    find_program(DYNLEX_GNU_MAKE NAMES gmake make REQUIRED)
    set(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../third_party/jemalloc")
    set(binary_dir "${CMAKE_CURRENT_BINARY_DIR}/jemalloc")
    set(library "${binary_dir}/lib/libjemalloc.a")
    set(env "CC=${CMAKE_C_COMPILER}" "CXX=${CMAKE_CXX_COMPILER}" "AR=${CMAKE_AR}" "RANLIB=${CMAKE_RANLIB}")
    set(flags "-O3 -g0")
    set(options --disable-shared --disable-doc)
    if(APPLE)
        # Resolve new/delete directly in the compiler. Other C allocation
        # clients continue to reach jemalloc through its Darwin malloc zone.
        list(APPEND options --enable-cxx --with-cxx-stdlib=libcxx)
        list(APPEND env "CXXFLAGS=${flags}")
    else()
        list(APPEND options --disable-cxx)
    endif()
    if(EMSCRIPTEN)
        find_program(DYNLEX_PATCH patch REQUIRED)
        set(patch_command PATCH_COMMAND "${DYNLEX_PATCH}" -p1 -i "${root}/emscripten-pages.patch")
        # Emscripten provides single-threaded pthread stubs in libc. Its
        # madvise calls cannot discard or zero linear memory.
        list(APPEND env "NM=${CMAKE_NM}" ac_cv_lib_pthread_pthread_create=no
            je_cv_madvise=no je_cv_posix_madvise=no ac_cv_func_secure_getenv=no)
        list(APPEND options --host=wasm32-unknown-emscripten --with-lg-page=16 --with-lg-quantum=4
            --with-lg-vaddr=32 --disable-dss --disable-initial-exec-tls --disable-libdl --disable-syscall
            --with-malloc-conf=retain:true,narenas:1)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
        # Linux ARM64 releases run with kernel pages up to 64 KiB.
        list(APPEND options --with-lg-page=16)
    endif()

    ExternalProject_Add(dynlex_jemalloc
        URL "${root}/jemalloc-5.3.1.tar.bz2"
        URL_HASH SHA256=3826bc80232f22ed5c4662f3034f799ca316e819103bdc7bb99018a421706f92
        BINARY_DIR "${binary_dir}"
        ${patch_command}
        CONFIGURE_COMMAND "${CMAKE_COMMAND}" -E env ${env} "CFLAGS=${flags}"
                          <SOURCE_DIR>/configure ${options}
        BUILD_COMMAND "${DYNLEX_GNU_MAKE}" lib/libjemalloc.a
        BUILD_BYPRODUCTS "${library}"
        INSTALL_COMMAND ""
    )
    add_dependencies(${target} dynlex_jemalloc)
    if(APPLE)
        # The malloc-zone constructor must be present even though libSystem
        # already supplies malloc and the Darwin jemalloc API is prefixed.
        target_link_options(${target} PRIVATE "LINKER:-force_load,${library}")
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${library}")
    else()
        target_link_libraries(${target} PRIVATE "-Wl,--whole-archive" "${library}" "-Wl,--no-whole-archive")
    endif()
endfunction()
