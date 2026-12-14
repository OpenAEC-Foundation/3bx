DynLex builds the Unix and WebAssembly compiler allocators from the upstream
[jemalloc 5.3.1 release archive](https://github.com/jemalloc/jemalloc/releases/tag/5.3.1).
The Windows vcpkg baseline supplies the same version. The browser patch obtains
aligned pages from Emscripten's growing program break. Released extents are
retained for reuse within the compiler worker. The allocator's license ships
beside the browser module and in the native installation.
