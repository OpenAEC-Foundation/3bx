# Incremental matcher observations, 7 December 2026

The experiment reduced repeated matching on edits. Cold builds took longer,
the first edit wrote a larger snapshot, and the second edit took longer even
when every body match was reused. The measurements do not establish an overall
speedup. The prototype was retired without merging it.

## What changed

The baseline at `9fd6bda2` fingerprinted candidate signatures by their required
literal words. A declaration using the same words in a different order could
invalidate a reference even though the matcher never visited its path.

The experiment keyed a request by source, numeric spellings, lexical environment
and matching mode. It recorded the actual pattern tree lookups, including
missing edges, argument and pack edges, declaration captures, ordered endpoint
definitions and data field visibility. On replay it checked those observations
against the current tree. Both successful and failed results could be reused.
One request could have several results as declarations became available.
Body replay used the selected result's content identity. The experimental
matcher segment format advanced from v7 to v8.

Two useful regression cases survive as specifications.

1. Match `alpha beta`, then introduce `beta alpha`. The unvisited path should
   leave the original result reusable. Removing the original declaration
   should produce the same diagnostic as a fresh build. Restoring it should
   restore success.
2. Match `alpha beta` through a generic `alpha {value}` definition. Adding an
   exact `alpha beta` definition must invalidate the generic result and select
   the specific one. Compare the output with a fresh build.

## Measurements

These are individual recorded runs. The initial comparison and final rerun
have only one recorded baseline between them. The logs do not identify the
full input or provide enough repetitions to estimate variance.

| Run | Build | Elapsed (s) | Matcher key (ms) | Body hits | Body computations | Snapshot (bytes) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Baseline | Cold | 26.511 | 733 | 0 | 25,423 | 37,666,060 |
| Initial | Cold | 28.491 | 232 | 0 | 25,423 | 66,218,299 |
| Final | Cold | 27.963 | 233 | 0 | 25,423 | 62,061,462 |
| Baseline | First edit | 6.133 | 371 | 6,354 | 7,491 | 35,758,991 |
| Initial | First edit | 5.711 | 107 | 13,045 | 800 | 61,812,815 |
| Final | First edit | 6.030 | 111 | 13,045 | 800 | 57,508,761 |
| Baseline | Second edit | 4.573 | 348 | 13,741 | 104 | 33,998,161 |
| Initial | Second edit | 4.803 | 111 | 13,845 | 0 | 11,612,209 |
| Final | Second edit | 4.954 | 114 | 13,845 | 0 | 11,282,604 |

The final first edit avoided 6,691 body computations (89%). Its body resolution
time fell from 1,056 to 613 ms, while overall elapsed time fell by only 103 ms.
On the second edit, code generation and linking rose from 1,572 to 1,762 ms.
The cold snapshot grew by 65%. A future comparison should measure the whole
build, including observation recording, validation and serialization, alongside
hit counts. Use a fresh baseline incorporating the later settled-pattern reuse
change in `d9d2179c`.

The archived results come from the `stabilize-matcher-cache` build logs
`matcher-edit-benchmark.log` and `matcher-final-benchmark.log`. The matching
suite logs recorded 412 required tests, 497 integration tests and 3 compiler
regression checks passing, with zero failures or skips. These results belong
to the December 7 experiment.
