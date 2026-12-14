# LLVM optimizer replay on Ribbon, 14 December 2026

On six successive color edits, replay cut median end-to-end compiler CPU time
by 8.8% at `-O2` and 0.9% at `-O2 -g`. Median elapsed time fell 8.3% without
debug information and rose 3.2% with it. The debug runs used more memory.
There is no demonstrated elapsed-time gain with debug information here.

## What was measured

The native CLI compiled `examples/ribbon/main.dl` from `dynlex-ui` at
`6d6a4c7f` with `--emit-wasm --incremental-stats`. Each compiler and flag
combination started with an empty private cache. After the initial build,
the red component of `47 51 59` in `examples/ribbon/slide.dl` increased
by one on each edit through `53 51 59`. Compiler order alternated.

The control used the same compiler sources, LLVM 23 libraries, operand
ordering and object cache keys. Its `optimizeCachedLLVMModule` called
`optimizeLLVMModule(context, module)` directly at nonzero optimization
levels, skipping all optimizer snapshot work. Both compilers kept the
other incremental stages enabled.

Every one of the 28 incremental results matched a separate
`--no-incremental` build for WebAssembly bytes, stdout and diagnostics
after excluding the statistics line. The comparisons are outside the
timings. CPU is user plus system time. Wall time includes scheduling delays
on a shared machine. Each edit row gives the median of six builds, and
each cold row is one observation.

| Flags | Build | Replay | CPU (s) | Wall (s) | Optimization (ms) | Peak RSS (MiB) |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| `-O2` | Cold | Off | 16.057 | 16.248 | 1,629 | 805 |
| `-O2` | Cold | On | 16.237 | 16.254 | 1,992 | 806 |
| `-O2` | Edits | Off | 4.705 | 4.842 | 1,591 | 684 |
| `-O2` | Edits | On | 4.292 | 4.442 | 1,168 | 690 |
| `-O2 -g` | Cold | Off | 19.252 | 19.327 | 1,709 | 912 |
| `-O2 -g` | Cold | On | 19.860 | 19.869 | 2,291 | 933 |
| `-O2 -g` | Edits | Off | 4.866 | 5.480 | 1,675 | 735 |
| `-O2 -g` | Edits | On | 4.820 | 5.654 | 1,614 | 765 |

## Reuse and storage

Both replay runs skipped 592 of 597 function simplifications on the first
edit and 593 of 597 on each subsequent edit. Module passes still ran.
The first edit reused 15 of 17 WebAssembly objects. Later edits and all
control edits reused 16 of 17. One additional partition therefore required
lowering on the first replay edit, despite identical final output.

The largest optimizer snapshot was 1.50 MiB at `-O2` and 2.35 MiB at
`-O2 -g`. After six edits the entire cache occupied 206.0 MiB and 395.0 MiB
respectively, compared with 204.5 MiB and 392.6 MiB for the controls.
Each configuration replaces its previous snapshot on save.

A separate native `--emit-llvm -O2` check reused 842 of 849 simplifications
on the first edit and matched a fresh build byte for byte. These measurements
do not establish a speedup for native executables, which use ThinLTO unit reuse.
