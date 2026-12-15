# LLVM optimizer replay patches

The build applies these patches to a private copy of the fork pinned in
`metadata/LLVM_TOOLCHAIN`. The shared checkout and packaged source archive
stay at that revision. The patches carry local work from the
`dynlex-incremental-optimizer-hooks` branch, based on `102332db2c`, through
`d8c99a5f05`. The pinned revision also contains the subsequent ARM build fix.

| Patch | Purpose |
| --- | --- |
| Analysis | Inspect cached alias, assumption, profile and library facts and restore assumptions. |
| Bitcode | Emit local names in IR order, encode only referenced registries for isolated inputs and preserve reader state during materialization. |
| IR | Observe scoped queries and symbol changes and restore unique name counters. |
| Passes | Wrap LLVM's function simplification pipeline without changing its pass order. |

To reproduce the original hooks in the LLVM repository, run the following
for each component named in the table. The checked-in Bitcode patch also
changes `writeFunctionLevelValueSymbolTable` to visit arguments, blocks and
instructions in IR order. Keep that change when refreshing the hooks.

```bash
git diff 102332db2c d8c99a5f05 -- llvm/{include/llvm,lib,unittests}/"$component" >"$component.patch"
```

Bump the toolchain schema in `metadata/LLVM_TOOLCHAIN` when changing the
patches. This invalidates installed libraries, interrupted builds and CI caches.
