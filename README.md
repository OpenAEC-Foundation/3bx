# DynLex

[![Join the DynLex Discord](https://img.shields.io/badge/Discord-Join%20the%20community-5865F2?logo=discord&logoColor=white)](https://dynlex.com/discord)

A natural-language-like programming language that compiles to native code via LLVM.

UI libraries and the native/browser ribbon, Snake and text demos live in the separate
`dynlex-ui` repository. This compiler supplies their generic section and callback facilities.

## Features

- Pattern-based syntax that reads like English
- Compiles to native executables via LLVM
- Static typing with full type inference
- Standard library written in DynLex itself
- Named compile-time values via zero-argument replacement functions (see [`docs/named_compile_time_values.md`](./docs/named_compile_time_values.md))
- VS Code extension with LSP support

CAD and BIM geometry lives in the separate
[dynlex-cadkernel](https://github.com/OpenAEC-Foundation/dynlex-cadkernel)
repository.

## Build

```bash
./scripts/build.sh
```

Requires C++23, Clang 20 or newer, CMake, Ninja, `nlohmann_json`, Git, and GNU
binutils on ELF systems. `scripts/build.sh` checks out and caches the exact LLVM
23 fork recorded in `metadata/LLVM_TOOLCHAIN`; system LLVM installations are not
used. Linked Git worktrees automatically share the primary checkout's
`.cache/llvm-toolchain` directory. The matching LLD WebAssembly driver is built
and embedded in both compilers to finalize executable modules and their memory layout.
Set `DYNLEX_LLVM_CACHE_DIR` to use an explicit
cache location instead. Build that toolchain independently with:

```bash
./scripts/build_llvm.sh native
```

Native and browser compiler builds link jemalloc by default. On Windows,
jemalloc supplies the compiler's C++ allocation operators and the CRT manages
its C buffers. Configure with `-DDYNLEX_USE_JEMALLOC=OFF` for allocator
comparisons or AddressSanitizer builds.

The normal build uses `-O2` while retaining debug information and compiler
invariants. Use `./scripts/build.sh --debug` when an unoptimized executable is
needed for source-level debugging.
Use `./scripts/build.sh -j1` to limit compilation to one job. `-j N`,
`--jobs N`, and `--jobs=N` also accept a positive job count.

## Tests

```bash
./scripts/test.sh
./scripts/test.sh --integration
```

The compiler build prepares the required C++ test executables before the
120-second process-tree budget starts. The budget covers the entire required
suite, including compiling and running DynLex fixtures and running the C++
and auxiliary checks. Required fixture builds and non-cache compiler checks
disable incremental reuse. Cache regressions start with fresh test projects.
For `./scripts/test.sh --run-only`, prepare the compiler and C++ test executables
with `./scripts/build.sh --test-tools`. The same process-tree budget applies.
The integration suite covers larger library and application programs, additional
compiler regressions, runtime behavior and tooling. It has individual check timeouts
but no overall 120-second limit. Release verification runs both suites.
The required gate checks cold and warm incremental builds, edit invalidation,
object recovery, managed global storage, and cache-entry integrity. The longer
incremental scenarios run in the integration suite. Linux, macOS, and Windows
CI also run those scenarios in a dedicated step with
`./scripts/test.sh --compiler-regressions --run-only`.
The CAD fixtures and their verifier live in dynlex-cadkernel.

Integration compilations have a 30-second default budget (60 seconds on Windows)
to include optimization of application libraries. Required fixtures retain their
10-second default (20 seconds on Windows). Fixture-specific compilation budgets
still apply through `compile_timeout_seconds.txt`.

### Replay a Studio editing session

On Linux, build the local website with Studio and run these commands from the
DynLex checkout. The replay uses Google Chrome, Xvfb, xvfb-run, xauth, xdotool,
xclip, FFmpeg and timeout. Live viewing also uses ffplay and mkfifo.

```bash
./build/dynlex scripts/browser_test_server.dl -o build/fixture-server
./build/dynlex scripts/studio_replay.dl -o build/studio-replay
./build/studio-replay --watch --speed slow --seed 8
```

By default the replay serves `../dynlex-website/build/site` on loopback.
Use `--site PATH` for another build containing `ide/index.html`. Chrome runs
muted with a fresh profile and private display and clipboard. Omit `--watch`
to run entirely in the background. The viewer only displays the replay.

Both scenarios edit the starter program, accept completions with Tab and
the mouse, check two runs using Copy output and verify the finished source.
The tickets replay also presses Enter with suggestions open, indents with
Tab and undoes both edits before finishing the word.
They use desktop input at both sizes. Screen positions and brightness checks
target the default Studio layout and theme.

- [`--scenario rental`](scripts/studio_trip.dl) is the default. Change the
  group size after resizing from 1280×900 to 390×844 and check that each
  person's share changes from 160 to 120.
- [`--scenario tickets`](scripts/studio_tickets.dl) calculates concert
  proceeds. Finish a long expression in the narrow editor, open suggestions
  with Ctrl+Space, then change attendance and return to the desktop layout.
  The expected proceeds change from 240 to 300.

Choose `--speed fast`, `normal` or `slow` for base delays of 35, 90 or 350 ms.
Slow is the default. In the slow rental replay, the typist pauses for 650 ms
after each letter of `pri`, `rent` and `guests`. The replay samples the first
menu row on screen and logs elapsed time within the word and potential keys
saved after paying for Tab. These checkpoints use exact prefixes. Elsewhere
the typist still varies speed and makes mistakes. The checks expect the menu
to appear after two letters and disappear when only one letter remains.
The times include screen capture and are not measurements of server latency.
Omit `--seed` for a time-based seed. Reuse the printed seed and speed on the
same system to repeat the intended keystrokes, pauses and mistakes. Browser
rendering and compilation times can change how long the replay waits. The
[typing code](scripts/studio_typing.dl) varies the rhythm, hits adjacent
QWERTY keys and backspaces one or two characters before retyping. Some runs
click Find beside Run and recover with Escape. Completion and output timeouts
save a screenshot in the working directory and exit with an error.

To check the typing and correction sequences without opening Chrome, run
`./build/dynlex run scripts/test_studio_typing.dl`.

## Browser Compiler

DynLex can be built as a browser-hosted compiler module (`dynlex_web.js/.wasm`).
The website and its editor are written in DynLex and rendered by the shared UI
library. Browser JavaScript supplies the graphics and compiler-worker adapters.
This target requires Emscripten (`emcmake`, `emcc`) and a native DynLex compiler
to prepare the pinned shader translator. The build looks in `build/` and on `PATH`.
Set `DYNLEX_PROJECT_COMPILER` to select another executable. The build compiles and
caches a WebAssembly version of the same pinned LLVM fork with the WebAssembly
and SPIR-V targets.
The build uses SPIRV-Cross for shader reflection and a pinned Naga WebAssembly
module to validate and translate emitted SPIR-V into WebGPU's WGSL.
See [stage interfaces](docs/shader_interfaces.md) for typed vertex/fragment values
and [resource bindings](docs/shader_resources.md) for textures, samplers and uniforms.

Build compiler WASM artifacts and copy them into the web app:

```bash
source ~/emsdk/emsdk_env.sh
./scripts/build_web.sh
```

The build script uses the active Emscripten SDK and builds the exact web LLVM
toolchain recorded in `metadata/LLVM_TOOLCHAIN`.

`./scripts/build_web.sh` refreshes `src/web/ide/public/compiler/dynlex_web.js` and
`src/web/ide/public/compiler/dynlex_web.wasm` and
`src/web/ide/public/compiler/dynlex_wgsl_translator.wasm`; commit those files
when updating the deployed web compiler.

Run the compiler WASM smoke test:

```bash
./scripts/test_web_smoke.sh
```

The website is maintained in [dynlex-website](https://github.com/OpenAEC-Foundation/dynlex-website).
The reusable UI framework is maintained in [dynlex-ui](https://github.com/OpenAEC-Foundation/dynlex-ui).
DynLex Studio and the embeddable code editor are maintained in [dynlex-ide](https://github.com/OpenAEC-Foundation/dynlex-ide).
This repository provides their compiler service and runtime distribution.

The POSIX browser test launcher serves its fixture directory on loopback. Build
the server once and start it directly with

```bash
./build/dynlex scripts/browser_test_server.dl -o build/fixture-server
./build/fixture-server path/to/fixtures 8765
```

Set `DYNLEX_TEST_SERVER_EXECUTABLE` to that executable to reuse it across
browser tests.

On a push to `master`, compiler CI packages the tested browser SDK. Once CI
passes, the pipeline calls the website repository's deployment workflow with
that SDK. A push to the website's `master` calls the same workflow and builds
the current compiler revision through browser CI.

Export a relocatable compiler package after building the browser compiler:

```bash
./build/dynlex 'run scripts/package_web_compiler.dl' -- --output build/dynlex-web.zip
```

The content-addressed package includes the browser compiler, standard library,
shader translator, generic compiler services, runtime, build tools, installer and
compiler branding. Consumers pin its manifest hash and build without a compiler
checkout. `scripts/compile_project.mjs` uses the browser compiler by default. Set
`DYNLEX_PROJECT_COMPILER` to an absolute installed compiler executable to compile
CPU jobs natively against the package standard library; shader jobs continue to
use the pinned browser compiler and translator. The installer is maintained at `scripts/install_release.sh`; the
canonical logo is `resources/branding/dynlex-icon.svg`.

Compiler WASM C ABI exports:
- `dynlex_web_init`
- `dynlex_web_set_main_source`
- `dynlex_web_compile_and_emit_wasm`
- `dynlex_web_compile_and_emit_shader_spirv`
- `dynlex_web_get_diagnostics_json`
- `dynlex_web_get_output_wasm_ptr` / `dynlex_web_get_output_wasm_len`
- `dynlex_web_get_output_wasm_base64`
- `dynlex_web_get_output_shader_spirv_base64`
- `dynlex_web_get_shader_reflection_json`
- `dynlex_web_get_compiler_log_json`
- `dynlex_web_lsp_exchange_json`

## Install Dependencies

Linux (apt/dnf/pacman/zypper):

```bash
./scripts/install.sh
```

macOS (Homebrew):

```bash
./scripts/install.sh
if brew info llvm@20 >/dev/null 2>&1; then
  export PATH="$(brew --prefix llvm@20)/bin:$PATH"
else
  export PATH="$(brew --prefix llvm)/bin:$PATH"
fi
export PATH="$(brew --prefix rustup)/bin:$PATH"
export LIBRARY_PATH="$(brew --prefix glfw)/lib:$(brew --prefix freetype)/lib:$(brew --prefix vulkan-loader)/lib:$(brew --prefix)/lib${LIBRARY_PATH:+:$LIBRARY_PATH}"
```

The installer reuses tools already available on `PATH` and installs missing
Homebrew formulae without upgrading unrelated installed packages. The Homebrew
LLVM formula supplies the bootstrap Clang only; DynLex links the pinned fork
built by `scripts/build_llvm.sh`. Native graphics use the Vulkan loader on
Linux and Windows and the Vulkan loader with MoltenVK on macOS. The installer
also installs the pinned Rust 1.87.0 `wasm32-unknown-unknown` toolchain used to
build the browser's SPIR-V-to-WGSL translator.

Windows (winget):

```powershell
.\scripts\install.ps1
```

The Windows installer also installs `nlohmann_json`, GLFW, FreeType, and the
Vulkan loader through the pinned vcpkg manifest, then exports the package paths
used by `scripts/build.sh`.

## Usage

Compile a source file:

```bash
./build/dynlex program.dl -o program.out && ./program.out
```

Run a source file directly, optionally passing arguments after `--`:

```bash
./build/dynlex 'run program.dl'
./build/dynlex 'run program.dl' -- 'two words'
```

Inside a DynLex file, `run child.dl` executes the child's top-level statements
when control reaches that line. The compiler resolves the file using import
paths and links its compiled code into the parent executable. The child has its
own definitions and receives the parent's command-line arguments. You can deploy
the executable on its own with the usual runtime libraries.

From a repository checkout, the semantic token inspector and scanner can run the
same way.

```bash
./build/dynlex 'run scripts/lsp_tokens.dl' -- tests/lsp/cursor_commit/main.dl --tokens-after-open
./build/dynlex 'run scripts/scan_tokens.dl' -- tests/lsp/cursor_commit
```

The test suites still use `./scripts/test.sh`, `./scripts/test.sh --integration`
and `./scripts/test.sh --compiler-regressions`. The test runner builds its DynLex
helpers in a temporary directory. The benchmarks and GDB pretty-printers use Python.

Other development tools accept arguments after `--` as well.

```bash
./build/dynlex 'run scripts/check_conventions.dl' -- src/cpp/compiler/parseContext.cpp
./build/dynlex 'run scripts/test_entrypoints.dl' -- --report build/entrypoints.json
./build/dynlex 'run scripts/fuzz.dl' -- --seed 1347 --iterations 5
./build/dynlex 'run scripts/profile_main_heatmap.dl' -- --max-mains 10
```

The heatmap uses Linux `perf` and requires permission to sample the compiler.

Generated programs use `-O2` by default, including terminal source and WebAssembly
output. Select `-O0` for unoptimized code or `-O3` for additional optimization;
the last optimization flag wins. `-O2` does not enable fast math.
For source-level debugging, use `-g -O0`; `-g` alone retains the default `-O2`.

Use `--check` to choose which function bodies to check for pattern errors.

| Option | Checks |
| --- | --- |
| `--check=needed` (default) | Bodies needed to resolve declarations or compile the program. |
| `--check=project` | Also checks unused bodies in the entry file and its source imports outside the standard library and installed packages. |
| `--check=all` | Checks unused bodies in every imported file, including the standard library and installed packages. |

All modes load imports and resolve declarations. Errors that require concrete argument
types are checked during type inference for the calls being compiled. In VS Code, set
`"check": "project"` or `"check": "all"` in your DynLex launch configuration.

Native executable, object, LLVM text and WebAssembly builds automatically reuse results from previous invocations.
To inspect the cache location and compilation work:

```bash
./build/dynlex program.dl --incremental-stats -o program.out
```

Unchanged source/configuration and compiler options reuse the complete compilation.
Comment edits can reuse analyzed code, and diagnostic-message edits in `config.dl` update
warnings and errors without recompiling. After code edits, unaffected parser and
matcher results can be restored. Without debug information or execution tracing,
eligible functions also reuse inference summaries and generated LLVM bodies at all
optimization levels. Optimized executable builds cache LLVM optimization by symbol groups,
including the callees imported into each group. Native
partitions reuse cached objects, and an unchanged executable skips linking.
Some stages still reconstruct shared state after code edits.
The cache checks file contents (including imports and syntax configuration), compiler
identity and target options. Corruption is reported as an error. Disk usage is limited
to 512 MiB in the system user cache directory under `dynlex/compiler`.
Use `--cache-dir <directory>` to choose a different location or `--no-incremental`
to perform a clean build. Deleting the cache is safe and makes the next build cold. Optional statistics
report frontend reuse and the numbers of reused/rebuilt objects on stderr.

Emit a native object for a definition-only library. `--no-main` omits the
entry point and rejects executable top-level statements; `exposed function`
declarations provide the callable C ABI. With no `-o`, object output is written
as `program.o`.

```bash
./build/dynlex library.dl --emit-object --no-main
```

`--no-main` can also be combined with `--emit-llvm` for definition-only LLVM
IR. Definition-only libraries cannot use command-line argument intrinsics,
because those values are initialized by DynLex's generated entry point.

Or execute DynLex source directly. Command-line source automatically imports
`lib/commands.dl`, which provides the standard library and command-oriented
libraries such as file operations:

```bash
./build/dynlex print line 3
./build/dynlex 'set x to 3 and add 2 to x and print it'  # prints 5
./build/dynlex 'move "a.txt" to "b.txt"'
./build/dynlex 'find files containing "L_NAME@_main(i" under "/home/jan"'
```

The outer single quotes in the file-operation examples preserve DynLex's string quotes
when the source passes through the shell.

The file search includes hidden files and binary contents, skips discovered
symbolic links and special files, and reports inaccessible paths on standard error. See
[file content search](docs/file_search.md) for reusable search actions, byte
offsets, result ownership, and command exit statuses.

## Release

Compiler/release version source of truth is [`metadata/VERSION`](./metadata/VERSION).

Releases use `YEAR.WEEK.REVISION`, with ISO week numbers and a revision starting
at zero each week. Compiler, editor extension and WGSL translator share this
version. Release tags have a `v` prefix. The release clock uses UTC.

Create and push a release tag with the next version for the current week:

```bash
./scripts/release.sh         # or an explicit version: ./scripts/release.sh 2026.45.1
```

Windows MSI stores the year as an offset from 2000 (`26.45.1` for public version
`2026.45.1`) because its first version field is limited to 255. The compiler and
all source package metadata retain the full public version. The MSI registers
the installed executable and adds its bin directory to the system PATH.
The release also carries relocatable archives for the editor extension’s
per-user installation on Windows, macOS and Linux.

## ASan Leak Check (With Third-Party Suppressions)

For sanitizer leak checks that ignore known process-lifetime allocations from
third-party libraries (for example LLVM internals), use:

```bash
./scripts/asan_leak_check.sh
```

By default this runs `build-asan/dynlex` with `scripts/lsan.supp`.

## Performance Benchmarks

Benchmark details, reproducible source programs, compiler settings, and
hardware-specific results:

- [`tests/benchmarks/01_sum_100m.md`](./tests/benchmarks/01_sum_100m.md)
- [`tests/benchmarks/02_collatz.md`](./tests/benchmarks/02_collatz.md)

Times are hardware- and toolchain-dependent; run the benchmark files locally
for your exact environment.

## Ubuntu PPA Packaging

Launchpad packaging lives in [`packaging/launchpad`](./packaging/launchpad). Use
that directory for Debian metadata, source-package builds, and PPA publishing so
the project root stays focused on the compiler itself.
