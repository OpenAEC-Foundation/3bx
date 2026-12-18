This document explains how the compiler is supposed to behave.

All code should be as DRY, agnostic, user-friendly, and performant as possible. Do more with less code.

When we encounter an error in the users code, we add an error diagnostic and return `false` if this error could cause dependent errors. When a child function returns `false`, return `false` as well. This will make the compiler exit cleanly with a single diagnostic. We do not continue scanning for other diagnostics, because one error will cause lots of other errors most of the time and make it unclear for users what they need to focus on to fix.

When we encounter an error in the compilers code, the compiler should SCREAM. crash with crashCompilerBug.

Later stages of the compiler are very dependent on earlier stages. Every line of code has to be carefully thought out.

# Import Stage

Project dependency imports use `dynlex.json` and `dynlex.lock`, discovered by
walking upward from the importing source. An installed alias selects its locked
package's public exports before ordinary filesystem lookup. Each package resolves
its own declared dependencies. Explicit `./` and `../` imports remain relative.
Manifest and lock reads use the compilation filesystem, including editor and
browser snapshots, so recording/incremental filesystems observe metadata changes.
Invalid metadata, mismatched requests and unexported subpaths produce an explicit
dependency diagnostic. Resolution never installs or downloads packages.
See [project libraries](libraries.md) for the shared editor package manager.

Builtin sources, their syntax configuration, and native runtime paths share one
compiler installation identity. A compiler running in its build directory uses
that checkout; installed executables use the resource paths relative to their own
binary directory, as configured by GNUInstallDirs. Installed builds never borrow
libraries or runtime archives from the build checkout. Relocating a portable
installation therefore preserves its imports and builtin syntax classification.

The compiler combines all files into one large file.
Import directives use the configured spelling at any indentation level. Imported
lines retain their authored indentation and source identity; a missing indented
import reports its path at the original source columns.

The configurable `run` directive resolves a source file with the same path rules
as `import`. The child compiles in its own scope. Code generation links its entry
and private definitions into the calling program and invokes the entry each time
execution reaches the statement. A nonzero child exit status ends the program.
Dependency inspection includes nested run targets, and changing a child or one of
its inputs invalidates cached code that includes it.

Each source file fixes its display URI, canonical path and internal-library
classification when created. Matcher fingerprints, trie mutation signatures,
import deduplication and source observations share the canonical path. A provider
transition from a disk path to an equivalent editor URI therefore preserves
semantic identity without repeating filesystem normalization per query.
Content edits preserve that identity. Syntax lookup selects the current compilation's
builtin or project configuration from that classification without repeating filesystem
canonicalization for each source range.

`--dump-dependencies` exposes the importer's loaded source files and selected syntax
configuration paths as JSON. It uses the normal configured import resolution and
does not parse executable syntax or generate code. Dependency inspection completes
the import graph even for diagnostic fixtures with invalid executable characters;
ordinary compilation still validates those characters while loading sources.
An import or configuration failure returns a nonzero status and marks the dependency
report incomplete; selected configuration paths remain available for diagnosing it.

# Parse Stage

Sections are analyzed. We do basic parsing **WITHOUT hardcoding**.

Native incremental builds retain file preparation and merged-stream source chunks.
File products depend on current content and the lexical configuration they read;
import lookup remains live, including missing and shadowing candidates. Chunk
products include their incoming indentation/shorthand state and source membership,
so bracket continuations can still cross imports. A compact parallel stream holds
section-line offsets and opener/import decisions for the ordinary section analyzer.
These descriptors contain no owned strings and do not enlarge mutable code lines.
Semantic section objects are still constructed against the current program.

With `--incremental-stats`, section analysis reports header evaluations, body-line
dispatches, finalizations and locality passes with separate scoped timings. Cached
source-outline restoration reports actual node, pattern-reference and explicit
variable-reference creation. Restoration can also be demanded by later stages;
its time overlaps the stage that demands it and must not be added to that stage.
These probes perform no clock reads on
ordinary builds without statistics. Frontend stage timings also include work done
before an error; recording time never advances the stage's validity boundary.

Native incremental builds also retain eligible ordinary function bodies as whole
resolution products. Source, declaration, scope-rule, matcher-tree and precedence
proofs select reusable units. Initial and final outcomes retain their complete
positive and failed-lookup product closures. Small header-definition summaries
serve section metadata without demanding detailed matches. Source materialization,
inference, cloning and relevant provider mutations demand a unit before consuming
its matches or bindings. Reusing a typed body can leave its original resolution
product encoded for the entire build. Binding snapshots retain untouched domains;
late demands publish new source bindings to live inference identity indexes.
Selected binding demands use a function-domain reference index built after
source resolution and deferred-section reparenting. Reference publication and
removal maintain that index, so binding one demanded function does not scan
other functions' references. Whole-program binding retains its global-domain
joins. `binding_reference_visits` counts actual consumer scans;
`binding_domain_index_reference_visits` counts the initial index scan, with
separate build, selection and update counters.
Each reusable body also retains whether its source contains declared variable
constraints, including typed references bound directly to pattern parameters.
The constraint collector demands such an owner before collecting its declarations;
otherwise a cached body would conceal validation queries. Summaries reuse the
same source/matching proof as their body unit. Statistics report summary units
reused/scanned, source references scanned and `binding_constraint_demands`.
Concrete inference inputs include resolved fixed local constraints and their
declared types within that source unit's scope boundaries. A provider change can
therefore invalidate cached successes or failures without changing a function's
authored header. Signature lookup inputs remain separate from local-body inputs.
`body_resolution_units_deferred` counts units still encoded at reporting time,
`body_resolution_units_demanded` counts units restored on semantic demand, and
`body_resolution_references_restored` counts actual replayed reference outcomes.
Debug builds reuse these source-resolution products against current source ranges;
validated inference facts and typed bodies can also be restored using current
source anchors. Debug builds retain runtime bodies even when native IR exists,
so changed debug locations can regenerate IR without repeating semantic inference.
Native debug IR retains per-function queries for authored declaration and statement
locations, variable/class/member locations and referenced global debug records.
Logical source-line identities are shared with typed-body restoration. IR closure
reuse requires those queries to retain their current physical locations; moved
locations rebuild the affected IR while unchanged runtime facts remain reusable.
Body and diagnostic source readers construct anchor identities only for requested
semantic owners. The shared identity builder preserves the owner, text digest and
duplicate occurrence used by debug metadata. Generated-line origins and source
slices use the first authored physical anchor in import order. Late binding
publication updates declaration mappings. `body_source_anchor_owners_indexed` and
`body_source_anchor_lines_indexed` count actual index construction, including an
owner requested independently by separate readers; they do not claim distinct
owners across the whole process. Unrelated owners do not incur anchor hashing or
encoded/decoded anchor-map construction.
Imported debug metadata belongs to the current compilation unit, including global
declaration records. Reusing entry IR preserves the saved compile unit's global
declaration order independently of the module's canonical symbol ordering. Debug
type metadata is emitted only when it has actual records.
`debug_ir_location_queries` and `debug_ir_location_hits` expose
location validation work. This whole-unit path
currently excludes tracing and does not extend the shared incremental driver to
tooling or non-native backends.

Native incremental builds retain unresolved expression syntax with a reference
outline. An unchanged function body registers its current-source pattern and
variable references from that outline without constructing its expression tree.
Eligible ordinary owners can retain the outline itself before creating any
concrete source nodes or references. Classification and the initial/final matcher
stages validate their saved products against changed providers and lookup inputs.
Header queries consume retained logical source-line identities; semantic demand
or a relevant invalidation materializes the owner and publishes its references
before downstream consumers use them. Cache reference slots follow canonical
source order, independently of whether individual statements were parsed or
restored first. `source_owner_units_retained` and
`source_owner_references_retained` count domains still encoded in this process.
Classification and matcher replay consume source identities and numeric spellings;
their dependency checks still run when providers or bindings change. A consumer
which needs the body materializes its syntax, reattaches the existing references,
and expands it against the current completed resolution. Inference indexes that
published tree before it can be cloned or regrouped, preserving canonical source
identities. Partial parser snapshots retain unvisited products after an error;
complete snapshots prune removed products.
Generated property bodies use the same demand/publication interface. Their
receiver bindings exist before matching, while executable expression nodes wait
for a semantic consumer. Publication indexes a demanded tree before a consumer
can clone it. Body products expose their owning declaration, so work counters
use producer provenance rather than pattern spelling.
`generated_body_units_materialized` counts generated owners whose executable
syntax was demanded; `generated_body_units_deferred` counts owners whose syntax
remained unmaterialized. These counters describe actual work in this process.
The canonical inference source index shares the existing ordered scope index.
It indexes materialized syntax before inference, registers deferred scope roots
when they are demanded, and builds declaration-binding identities on their first
query. Root identities retain their scope, text and occurrence keys; published
root views remain stable as other scopes are registered.
`inference_source_scopes_indexed` and `inference_source_definitions_indexed`
expose those separate registration costs.
Parser/source products have a per-program index published independently of semantic
program and error manifests. Every attempted frontend publishes its actual products;
import and preprocessing failures retain completed and unvisited prior units without
advancing the compilation stage. A physical file product completes when its last
line is lexed, before that line's import is resolved. The index points to an atomic,
content-addressed parser snapshot and remains usable when a later stage fails.

- Which line opens a new section?
- What patterns does each section have?
- We parse inline sections and multiline statements (f.e. statements with multi line arrays) too, here.

Every array element is parsed as a complete expression. A single-element array uses its entire interior text and nested
bracket hierarchy, just as comma-separated elements do; a nested string or parenthesis is not the element by itself.

String literal decoding and source-value presentation share one escape alphabet.
Hover, purity reports and resolved-expression diagnostics print quoted, escaped
values, preserving quotes, backslashes, control characters and Unicode. LSP
Markdown code spans choose delimiters longer than every backtick run in the
formatted value so literal contents cannot terminate their presentation.

String boundaries use backslash parity: a quote preceded by an odd run of backslashes is escaped; an even run leaves
the quote unescaped. Bracket parsing, comment scanning, and source-character validation share this rule.

Function declaration shorthands are normalized before section analysis. `to`, `to get`, and `whether` become
ordinary function and `execute` sections with inline or indented bodies. `means:` becomes a flex function with
an inline replacement expression. `when:` becomes a flex function with a replacement expression, which can
follow on the same line or be indented. The two condition shorthands require a boolean result. Logical
indentation and source slices preserve the authored nesting and diagnostic locations.

`flex` and `flex function` declare the same kind of replacement pattern for commands and expressions.
`flex section` declares a pattern that can use the caller's indented body.

Function groups operate on normalized declarations before section analysis.
The source transform retains the authored scalar declaration and maps a local
group to the same visibility rule as a local modifier. For an iteration clause
it adds one replacement overload with argument packs at the named captures.
Each binding in the clause supplies an iterator and its pack to an ordinary
section pattern. That section controls ordering, evaluation and repetition
through the existing static loop and body expansion rules. The generated
call uses ordinary scalar overload resolution. Nested clauses wrap the call
in source order. The group spelling and binding markers are configured in
`lib/config.dl`. Group normalization runs on both fresh and restored source
chunks, retaining source slices and alignment of section-line metadata.

A class can declare fields directly in its body. Direct field lines use the same comma-separated member
grammar and type resolution as lines inside `members:`.

Ordinary pattern declarations can put decimal captures next to literal word runs, as in
`{fixed integer:rows}[x]{fixed integer:columns}`. The matcher tries these boundaries inside an alphanumeric
source element only as it traverses a declared pattern. The source element remains available as a whole
word, and a compact submatch cannot finish inside it. Each matched decimal capture retains the original
source span and uses the ordinary integer literal representation. Word runs and their meanings come from
the declarations.

Scope rule blocks (`in this file`, `in this class` and `in this function`, optionally followed by `, by default`) are
parsed here, because locality must be known before pattern matching. The header names the source file or nearest
enclosing class or function definition, independently of ordinary body sections. Rules inside executable nesting or
file rules inside functions warn but still apply statically to the entire named scope. Section parsing collects all
rules before applying locality to definitions, including preceding definitions, and validating `local` and `public`
modifiers. Every other rule line is an ordinary pattern reference resolved like code, but never executed. See
`docs/scope_rules.md`.

Data-section metadata (`body`, `value`, `declares`, `result`, `receiver`, and `returns`, with spellings
from the syntax configuration) describes a section's body and value. A body schema creates
an anonymous record with ordinary generated property accessors. Each field's constraint
is an ordinary expression. The parser does not recognize domain-specific child syntax.
See `docs/data_sections.md`.
Forward-reference inference instantiates the declared result schema in the requesting
context, like body-field constraints. Independent signature probes must not retain
inferred expression types on the shared schema after their compile-time values roll back.

Integer literals are parsed exactly rather than through floating-point storage.
Values fitting the existing scalar ranges use signed 32 or 64 bits or unsigned
64 bits. Larger positive values use the smallest power-of-two signed width that
holds the magnitude, starting at 128 bits. The `2^63` boundary is unsigned in ordinary expressions;
direct unary negation produces signed 64-bit minimum. Stored unsigned values,
including that boundary, use ordinary wrapping negation. Integer literals retain
their exact bits through parsing and incremental caches. Explicit floating-point literals remain 64-bit
floating-point values, rounded to nearest with ties to even independently of the
host floating-point environment. Representable subnormal values are accepted;
overflow and nonzero magnitudes that round to zero are rejected.

# Pattern Matching Stage

Patterns are matched. Here we identify:

- What is a variable
- What is an argument

Shared matcher states publish completed submatches in traversal priority order.
A completion is a queued action after the enclosing pattern's higher-priority
literal continuations. Publishing a shorter prefix immediately would let a later
parent replay that prefix ahead of a longer match which has not been explored yet.
Publication resumes the canonical parent group, including parents joined since
the action was queued; it is not another memoized matching state.

Pattern resolution commits explicit validity boundaries. Definitions and the body
references that determine their signatures become valid before top-level
references are attempted. Top-level references become valid at the next boundary,
followed by the precedence graph. Expression expansion and variable binding
complete syntax resolution for the matched bodies. Language tooling resolves all
source bodies and consumes only data guaranteed by the latest completed boundary.

Executable builds default to `--check=needed`, which can defer remaining
expressions in independent ordinary functions until inference first needs the
function. `--check=project` limits this to functions whose definitions and
bodies are wholly in the standard library or an installed dependency.
The entry file always counts as project source. `--check=all` uses eager
pattern checking throughout the import graph. The selected policy is part of
the incremental cache identity. When inference first needs a deferred function, it
matches the body with settled precedence, expands its expressions, binds local
variables and checks captures before inferring types. Headers and bodies needed
for declarations, global binding, declared type constraints, or data and
receiver sections are resolved by the frontend. Incremental builds publish
matcher and binding products only after the deferred work has completed.
`body_references_deferred_to_inference` and
`body_references_matched_on_demand` measure the scope of this work.

The matcher can also leave statements inside independent execution sections
pending while resolving their opening expressions. Inference requests the
statements when it enters a reachable section, including a branch whose
condition cannot be decided at compile time. The selection uses the inferred
section outcome, so custom section patterns backed by the same intrinsics
behave like the standard control flow. A section remains eager when its
bindings may affect an enclosing scope. Complete source checks remain eager
throughout the requested source. `execution_references_left_unmatched` counts
references still pending inside execution sections at the end of the build.

Named data-body fields become section patterns whose visibility is limited to their
owning section calls. A declared data name is indexed before expression expansion, so
multiword names and forward references use the normal variable matcher. After matching,
the declaring capture binds the result variable and supplies its spelling as a string
argument to the value expression.
Introducing a data name requeues existing body matches that could mention it in the
affected lexical scope. Removing their old variable bindings also rechecks implicit
parameters, so a newly visible multiword name can replace a call and remove its last
parameter usage before the resolved-definition boundary is committed.

Once section signatures are available, the normal matcher indexes declaring captures
before function-body resolution must finish. This discovers only declaration names;
the global call remains unresolved until the ordinary global-reference boundary.
Function bodies can therefore refer to multiword data names without creating a
dependency cycle between their own resolution and that of the declaring call.
Discovery retains source-header snapshots and refreshes its complete contribution
to each lexical name index until stable. A changed header match removes its prior
tentative name while preserving independent explicit captures. Declaring captures
give literal continuations their ordinary priority, so an optional trailing clause
does not become part of a multiword declaration name.

A section with `receiver` metadata moves its already parsed body into an ordinary
callable function with one receiver parameter. This occurs before expression expansion
and variable grouping, including for nested deferred bodies. The original section call
retains the callable definition; its value expression decides whether to store or invoke
it. Deferred bodies do not execute as caller-body control flow.

When a child inference context retains a function instantiation during a trial, its
expression constants, operand groupings, and callable selections join the caller's
trial state. The outer transaction commits or discards those results together with
the inferred body; retaining only types loses metadata needed by code generation.
Nested trial contexts look up expression constants through the complete enclosing
trial chain. Each context owns its writes, including unknown values that shadow
an enclosing constant; committing or rolling back a trial preserves that ownership.
Expressions, typed clones and trial undo records share constant storage until a
write. Unknown values share one empty slot. An undo record distinguishes that
slot from an absent entry so rollback can restore the enclosing lookup rules.

Incremental inference retains diagnostics as concrete-unit products. A warning
in one function does not exclude unrelated functions in the same file from reuse.
Variable-usage warnings consume typed bodies after overload selection, including
the selected flex expansions and declaration-based argument bindings. Uninstantiated
definitions have no typed usage to diagnose. These declaration warnings are retained
with their concrete inference units without acquiring caller traces on cache replay.
Caller retention scopes are explicit diagnostic metadata, so reusing an enclosing
unit also replays nested warnings which have no visible call-trace notes.
The analysis follows evaluation order and joins the typed control-flow alternatives.
Parameter first-access queries span every executable body section of the function.
A conditional or loop write leaves skipped paths available to a later read;
the first lexical reference alone cannot determine whether the incoming value is unused.
A first-expression read already proves that the input is used. Remaining path
analysis ends once every executable path has its first access.
Only parameters bound by the concrete call have incoming values; omitted choice
parameters are locals. Releasing an initialized managed parameter before replacement
consumes its incoming value.
Lexical capture checks remain before inference. Their scope read sets and structured
diagnostic products persist independently of successful native output, including
across intervening failures in earlier stages. Message-only configuration edits
rerender both primary diagnostics and related notes.

After the pattern trees stabilize, definitions connected through shared trie
endpoints form one syntax family, including transitive connections through choice
alternatives. Precedence is a partial order between these families. Each family's
membership and successor reachability are computed once; typed overloads share
that order. Matching then repeats with that order before committing expression
trees. An unparenthesized operand cannot contain an operator declared to bind
later than its parent, including operands inside variadic captures. If implicit
parameter discovery changes a declaration during this pass, resolution rebuilds
the families and repeats to a fixed point. Operand grouping also consumes that
same family order during type inference.
Matching records whether it resumed a completed nested match on the way to
the first complete result. Without such a continuation, precedence could not
have changed the search, so the existing match proceeds to type inference.
Otherwise references with precedence-constrained matches are rematched in
source order. `precedence_rematches` counts those lookups.
Generated class accessors precede authored syntax through a shared graph node,
so graph edges grow with accessor families and precedence targets rather than
their product. Incremental build statistics report the resulting edge count.

All pattern definitions are stored in a pattern tree, a trie structure containing pattern elements.

Matcher lookup tables deduplicate complete control and continuation states. Search priority
comes from the ordered work queue and parent/completion vectors, independently of hash-table
layout. Continuation groups for equivalent states share a canonical parent and
completion set. Both existing results and later additions propagate through that
shared group, so revisiting a memoized state cannot lose a subsequently discovered
parent. Inline storage grows when needed and never limits matching alternatives.

We match with multiple iterations. This makes sure that patterns earlier in the file can call functions later in the file.
Failed body matches wait on the specific trie edges and endpoints inspected by the matcher.
Adding a definition wakes a waiting reference only when one of those conditions changes;
deadlock recovery still sees all waiting references. This avoids rescanning every failed
reference on each resolution pass.
Unmatched variable-like references become eligible for lexical binding after definition
resolution completes. Reclassification can reopen that stage; eligibility is withdrawn
while definitions are pending, then waiting references are woken again when it completes.
An expression reference that cannot mention a live implicit parameter candidate waits
until definitions are indexed, even when another reference in the same definition must
classify that candidate. This also applies to section replacements and class lifecycle
bodies; native code emission does not determine their matching dependencies.
Unchanged functions without global access can replay their
matcher keys after a top-level execution edit when the nonexecution source projection
is unchanged.
An edit inside a flex function can also preserve other functions' matcher keys:
matching checks the resolved pattern signatures and lexical declarations separately
from the flex's executable body. Scope-rule edits still invalidate that proof, and
body-driven parameter reclassification invalidates callers through the changed tree.
The saved matcher projection describes the boundary before receiver bodies become
generated functions. It stores declaration digests and content keys for only the
reference tables that differ from the expanded projection. Both boundaries share
content-addressed binary reference tables in the matcher store. A function's ordered
resolved-match identities are another binary unit whose key is its match fingerprint.
Fresh identities hash the canonical reference bytes in argument and submatch order.
References in the same projection share serialized trie paths and definition identities.
Unchanged functions carry these keys forward without copying or serializing their
individual reference records. A changed function decodes only its previous tables
and retains matching references' identities through string views. The matcher index
retains unchanged segments without repackaging their units. `matcher_projection_ms` reports capture cost.
Projection refresh and program publication copy only prior fields that will be
retained. Matcher, binding and initial-parameter products are published from the
current frontend without first copying their obsolete values. The counters
`projection_fields_copied` and `projection_fields_copy_skipped` count these
top-level field copies, not compiler functions or semantic units.
With `--incremental-stats`, `matcher_projection_detail_ms` separates owner
selection, source views, declarations, body products, headers and reference tables;
`projection_snapshot_detail_ms` separates binding/classification snapshots and
projection copies. `payload_write_detail_ms` records comparison, encoding and
writing times, in that order, for each stored payload. These are nested probes,
not additive stage totals; initial body capture occurs at the earlier resolution
boundary. Disabled probes perform no clock reads.
An unchanged tree and surrounding declarations let unchanged bodies retain their
matcher declaration digests. `matcher_declarations_reused` counts those retained
without serializing the declaration again; edits inside scope rules invalidate this proof.
Flex bodies also participate in inference and native-code invalidation even though
they have no standalone native function. Inference summaries retain observed pure
call results; a changed function becomes a stable dependency boundary only when
those results, types, and effects are all preserved. Unserializable observed results
leave that boundary unproven, so callers are checked again.

Source-owner inference inputs consume ordered resolved-match identities, including
flex, class and lifecycle owners. Initial/final lookup keys still validate cached
matching and replay, but a changed candidate tree with an unchanged selected
result does not invalidate downstream inference. Unchanged source reference units
retain their result identities; equivalent expanded-function reference units share
the same product. A changed match, variable classification or argument grouping
changes the semantic result fingerprint and propagates to its consumers.

Signature discovery uses the ordinary in-memory worklist until declaration
outputs settle. Cached parameter classifications that survive the declaration
dependency checks seed that pass. The matcher skips persistent lookup work while
these provisional definitions are being built. At the resolution boundaries it
publishes the selected results. A resolved variable retains its binding as the
result. A settled miss stores the outcome alone. The declaration fingerprints
determine when that outcome can be reused. If the index changes again within the
same resolution, the resolver retries the restored miss against the new index.

Changed declaration products invalidate settled body units whose matches or
candidate sets could change. Individual settled lookups use candidate fingerprints
when a whole unit cannot replay. These fingerprints include the definition
signatures whose required literals can occur in the reference, including numeric
spellings, possible literal fragments in compact words, and wildcard-start
patterns. Adding an overload can invalidate a cached
success or failure. Required-literal paths and query literals are sorted and
unique. `matcher_key_computations` and `matcher_signature_lookups` report work on
these fingerprints separately from matcher executions.
Lexical scope is fingerprinted again for every lookup, so a new declaration can invalidate the previous match.
Resolved declaration projections audit settled signature inputs once at the frontend boundary. A shared value
stream describes identities, pattern elements, choices, implicit promotions, locality, conversions, return contracts
and precedence metadata to both a lightweight fingerprint writer and the structured writer used by semantic consumers.
Persistent function projections retain only the fingerprints: no consumer needs their full declaration values.
The aggregate consumes ordered section/fingerprint pairs. An unchanged signature retains its fingerprint even when
its executable body changed; a changed implicit parameter or external scope rule changes the settled fingerprint.
`declaration_fingerprints` covers pattern providers and lifecycle units. Reusable function/lifecycle membership is
the existing `matches` key set, which excludes flex and nested-definition owners. Input auditing remains work:
statistics report its time and checked unit count separately from changed/reused projection units.
These products describe resolved declarations, not inferred body behavior; matcher,
inference, diagnostic and backend dependencies still govern those later results.
Source, syntax-profile, matcher-tree, scope-rule and global-binding proofs can retain unchanged declaration inputs without
auditing them again. Changed bodies still audit their settled signatures before this proof may stop propagation.
Declaration retention is independent of native-body eligibility: a flex body edit audits its own signature and
can retain unrelated declaration inputs when that signature is unchanged. Its expansion, inference, diagnostics
and generated code still follow their separate body dependencies. Scope-rule edits remain outside this proof.
Inactive-source eligibility is checked before requesting its declaration aggregate, so an ineligible source edit
does not force an unused whole-program input audit.

We discover what is a variable based on these principles:

- A single-word function pattern is never a variable. Therefore, all functions with single-word patterns are parsed in the first round.
- Words authored as `[word]` or `{literal:word}` are always literal and are never eligible for implicit parameter promotion.
- A single word as an argument to an intrinsic is always a variable, unless it references a single-word function. Since functions are parsed before references to them, we are guaranteed that single-word functions exist from the start.
- Alphanumeric strings in argument positions of pattern calls are variables.
- `{name}` explicitly introduces or references a variable. The name can contain multiple words separated by spaces.
- `{type:name}` does the same and constrains the variable to values accepted by the type expression. This syntax works both in pattern definitions and in executable code.
- After a multi-word name has been introduced explicitly, later unbraced occurrences of that full name are matched as one variable in the same lexical scope and its children.
  An exact visible explicit name is resolved before attempting a pattern call, including an operand nested in another call.
  At the start of an operator expression, that operand also precedes a colliding literal prefix function.
  Explicit single-word parameters and locals follow the same operand priority, so a local `height` in `height is finite`
  precedes a colliding `height is {value}` prefix pattern. Standalone single-word functions retain their normal priority
  over parameter and local names. Data declaration names follow explicit operand priority for single-word names as well.
  Literal continuations keep their normal priority;
  whitespace surrounding an intrinsic argument does not change its variable identity.

A square-bracket group without a top-level `|` is an explicit literal and is flattened into its ordinary literal elements.
`{literal:text}` produces the same representation. Square-bracket groups with alternatives remain choice elements.

`{arguments:name}` captures a non-empty sequence of source expressions, joined
with the configured comma separator and final conjunction. A normal capture wins
for a single argument when both spellings exist; a variadic capture also accepts
one argument when no ordinary spelling matches. Parentheses delimit an element's
expression normally. There is one trie path for a variadic declaration, independent
of argument count. Each matched element retains its caller-owned pack, element index and caller bindings;
resolution does not generate declarations for different arities. Captures resolve the current element root, so operand regrouping updates the original argument tree. The compilation context retains captured source bodies for its arena lifetime.
Forwarding an extracted argument reference into another pack preserves its original
capture and caller bindings. It does not capture the forwarding variable again;
recursive expansion checks therefore recognize the same source argument.

Capture names are type-agnostic unless a type expression appears before the colon. There is no lexical word-capture type; finite concepts such as shader stages are represented by literal patterns, and text values use an ordinary string type constraint.

We use this logic to determine what is a variable and what is not, all the way from the simplest intrinsics to the most complex functions.

The consequence: an unused argument is not an argument.

Retain and release bodies are independent function scopes for local variables.
Implicit declaration grouping and explicit lookup include the lifecycle body
itself, then stop there instead of binding a same-named top-level declaration.
Nested sections and flex replacements still share variables within that body.
Ordinary functions retain their explicit `globals` declaration behavior.
Implicit flex locals belong to their own expansion. Explicit enclosing declarations
and globals remain visible. A top-level variable captured by a replacement needs
shared storage because the replacement can expand inside another function.

Pattern matching is type-agnostic. This is because we cannot easily match based on types if we do not even know whether a variable exists yet. Also, variables come from the callee to the caller (the function signature defines what is a variable), while types come from the caller to the callee (the arguments define the type).

The consequence: we cannot know what order nested expressions should have.

Example:

```text
print line value + other
```

Without type inference, a match cannot establish whether `print line value` produces a value usable by `+`.

Since we are fully agnostic, we will make all left expressions subexpressions:

```text
(print line value) + other
((value + value) + value) + value
```

Pattern elements are not splittable, except for `Other` tokens in pattern references.
for example, 5*-3 should result in -15. therefore, we match for '*-' first. that doesn't work, so we match for '*' after and submatch, using the '-' in the submatch.

Intrinsic arguments are **ALWAYS** stored as `[name, arg1, arg2]`, etc. So the left operand of `+` in the `add` intrinsic is `[1]` and the right operand is `[2]`.

We sort all expression arguments by their source position, since they did not get added in order. After this, **NO** sorting is done.

# Type Resolution Stage

Before type resolution starts, the compiler initializes the selected target's LLVM data layout. This does not generate or
reorder code. It supplies the target ABI facts needed by compile-time operations such as `size of`; later code generation uses
the same module and layout.
Native executable module setup also declares the argument-count and argument-values globals with their initializers.
Inference-time IR reuse can therefore validate these globals before code generation starts. The entry-point body stores
the actual command-line arguments when the program runs.

`size of` requires a concrete runtime type with a complete layout. A class with uninferred members remains generic even
after constructing instances of it; requesting its size reports a source diagnostic. Use the type of a particular instance
to measure that instantiation. Pointers to generic classes are sized independently of their pointee layout.

Class property access follows every pointer level to the owning object. Reading, writing, and taking a property's
address use that same owner, and pointer provenance follows the same chain. The owner expression is evaluated once.
Synthetic properties of other types, such as a C string's `data`, retain their existing representation.

Declaration return contracts are checked on the inferred result of the ordinary function body: `to` requires `nothing`,
while `to get` and `means:` require a value. The check participates in operand-grouping trials so the declaration error wins
over a secondary error at the call site.

We loop over the code like it would get executed.

Before inferring executable code, we infer every pattern argument type constraint with the same expression inference engine.
Freshly parsed constraint expressions expand their entire expression tree before inference,
including pattern calls nested inside intrinsics or array expressions.
Pattern matching has already recorded all candidates, but it has not selected an overload. Signature inference resolves
constraint dependencies first, selects overloads from inferred argument types, and requires every constraint expression to
produce a pure compile-time type or constraint value. An unresolved candidate defers a call only while that candidate can still
match its arguments. A known argument mismatch excludes it, including when another parameter is unresolved. On-demand signature
probes can establish necessary structural domains for exclusion, but cannot select a callee. Their cached domains omit speculative
class-layout indices, and nested class probes restore the enclosing layout transaction. If a full pass makes no progress, the
remaining signature dependency is cyclic and compilation fails.

Exact expression types and parameter requirements use separate models. `DataType` describes one exact expression type.
`TypeConstraint` describes the structural domain accepted by a pattern parameter and may additionally require a compile-time-known
value. The `constraint` meta-type carries `TypeConstraint` values just as the `type` meta-type carries type-reference values.
`@intrinsic("fix", value)` converts a type or constraint value into the same structural constraint with its compile-time-known
requirement enabled. Type and constraint shaping uses the same surface patterns; shaping a constraint preserves the constraint
category. A compile-time-known requirement is not an overload axis, so definitions which differ only by `fix` are duplicates.
Type values retain both meanings when used in a signature: their constraint view controls overload matching, while their exact type
view declares a concrete runtime representation when one is required for a callable ABI. For example, `integer` accepts every signed and
unsigned integer width as a constraint but denotes a signed 32-bit integer as a standalone type value. Code generation consumes that recorded exact
view; it does not reinterpret the constraint.

Number types are composed from properties with `@intrinsic("and", left, right)`, which accepts exactly the values both
type or constraint operands accept. `integer` leaves the sign unspecified and accepts signed and unsigned integers;
`signed` and `unsigned` restrict the sign. The result keeps an exact type view whenever its properties determine a
number kind, completing an unspecified sign and width with the built-in defaults.

Number rules (`numbers are ...`) are inferred in the declared type-constraint worklist.
Their expressions carry static type-constraint references, including nested expressions.
Inactive-function reuse skips only runtime expression references, so an unused
function's scope rules still resolve and participate in that worklist after edits.
Constraints written in a scope
whose number rule is still pending wait for it. Number type phrases and numeric literals written in a scope with a
number rule receive the rule's properties where they leave them unspecified; flex replacements keep the rules of the
file that defines them. A literal whose type came from a rule yields to an explicitly typed parameter that rejects it,
as an implicit conversion candidate. Rule warnings are collected during inference and reported once it settles,
keeping the outermost of nested phrases.

Without number rules, an integer literal uses a 32-bit signed integer type when its value fits, a
64-bit signed integer type through the signed range, and an unsigned 64-bit
integer type above that range. The exact magnitude of signed 64-bit minimum is
also accepted so unary negation can form that signed value; it can be explicitly
cast to an unsigned 64-bit integer. Native and WebAssembly integer type values accept positive whole-byte
widths within LLVM's integer type limit, including 128, 256 and non-power-of-two
widths. Signed and unsigned arithmetic, casts, shifts, comparisons, division,
remainder and control-flow cases use the declared width at compile time and runtime.
Constant evaluation uses arbitrary-width integer bits and preserves signedness.
Pure execution reads each literal's finalized inferred value, including number-rule
typing. Integer-to-float casts round directly to the selected IEEE precision.
Specialization keys, editor value displays and persisted inference values retain
the complete value and width. Decimal formatting and digit counting operate on
the original integer type, without narrowing to a machine word.
Floating-point type references admit 32 and 64 bits. Invalid widths are rejected
when the type reference is formed, before code generation.
Integer casts retain the target-width bits. Floating-point to integer casts
truncate toward zero and are compile-time-known only when the truncated value
fits the target signed or unsigned width, matching the native LLVM conversion.
The positive `2^63` literal participates in floating-point conversion, Boolean
conversion and mixed numeric comparison like other unsigned values.

Known numeric pointer addresses have a distinct compile-time value category. Null
construction, integer/pointer casts, pointer equality, and pointer arithmetic preserve
that category with the selected target's pointer width and pointee size. They never
dereference host addresses. Default scalar construction supplies its zero value to
ordinary constant evaluation, so null-guarded control flow follows the known condition.

Floor, ceiling, and round preserve an integer operand exactly, without converting it to floating point.
For floating-point operands they preserve the operand width; round chooses the nearest integer value,
with half-way values rounded away from zero. Constant evaluation uses the same operand precision and
rounding rules as native code generation.

After all constraints are concrete, we validate overlapping overload domains. Only then can normal call inference select
overloads. Declaration order never selects an overload.

this implies:
 - functions and classes are instantiated on USAGE. for functions when they're called, for classes with the construct intrinsic. so if a class or function is never used, NO instantiation is created.

Class layout resolution keeps symbolic references throughout a mutually recursive
instantiation transaction, including inline fields and array elements. An active
symbolic layout is distinct from an unspecified generic member type. Once those
references resolve, the graph of inline storage must be acyclic; a pointer breaks
the storage cycle. Infinite inline storage produces a configured source diagnostic.

Member lists split only at commas outside brackets and string literals. A member's
type can be any ordinary type expression, including an intrinsic containing named
types. Type-reference expansion visits pending arguments beneath an already parsed
outer expression, and unresolved references retain type-constraint diagnostics.

The compiler NEVER expands flexes to look for something like an intrinsic. instead, the compiler walks the code normally and once intrinsics are encountered, it does something with them.

Recursive function inference runs complete body passes until the instantiation stabilizes.
A successful, type-valid body pass that encountered no return intrinsic establishes a
`nothing` result before the convergence decision, even if recursive calls need another
pass. Encountering a return whose operand is still unresolved is distinct from encountering
no return. Return observations belong to the active instantiation, reset for each body
pass, and participate in inference-trial rollback. Returns inferred inside a nested
function do not determine the caller's result.

Taking a reference to a function whose body is already being inferred retains
that callable's identity. Its unresolved result records the same recursive
dependency as a direct call, so the owning body pass can establish its result
and revisit the reference. A reference does not invoke the function or require
another traversal of the active body.

An ordinary overload lookup with unresolved recursive operands is deferred until
the existing body reinference pass deduces those operands. Reads and assignments
of a pending local retain the dependency observed by their owning function pass.
Nested function passes keep separate observations, so an unrelated callee's error
remains a failure. Fixed Boolean results can be inferred while their operand checks
await the next pass; a condition whose type is still pending preserves its section
outcome and permits traversal to the return that resolves the recursive cycle.
Flex overloads explicitly accepting unresolved arguments still participate in
selection, including return wrappers that must record the return observation.

Binding scopes are immutable frames linked to their caller scope. Copying a scope or resolving a binding retains
that existing chain without copying its maps. Pushing and popping change only the active stack; snapshots and returned
caller scopes retain their original frames. Each invocation introduces all declarations from its definition scope,
including captures omitted by the selected choice path. Lookup searches from the innermost frame outward and stops at the
invocation that declares the requested variable; an omitted capture is that invocation's local variable. An actual argument
resolves in the binding frame's caller scope, so forwarding preserves its caller's identity. Constraints follow the same
scope boundaries. Type-resolution cache keys retain the ordered frames and declarations. Frame visitation runs from the
outermost frame inward.

Inference constants, pointer provenance, pure evaluation and native storage use the same lexical storage keys.
Each macro call site has its own storage scope. Recreating a body during inference preserves that call site's scope,
while separately elaborated argument-pack iterations have distinct scopes. Thus omitted captures cannot inherit
another invocation's values, and repeated inference of one runtime loop converges on the same storage slots.

Flex inference resets local variable types in the declaration scope before inferring its replacement bodies, including
parameters omitted by a choice path. Tracked local values and pointer facts reset when a macro invocation begins. Each invocation saves and restores local types in the declaration and its descendants,
so a nested invocation cannot replace its caller's inferred local types. Explicit declared type constraints remain in force.

Argument packs are compile-time source captures passed between replacement
definitions, rather than runtime array values. Ordinary `type extent` reads their
length and `extract element` selects a captured expression at a compile-time index.
Storing that reference binds the loop variable to the original expression; reading
it or assigning through it resolves in its captured caller scope. Inferring a
reference assignment target does not execute the expression previously bound there.
Thus the same `for each` replacement handles arrays, lists and heterogeneous packs.
No separate pack-iteration intrinsic exists.

Pack construction keeps its elements unevaluated; their value/address diagnostics
are consumed when an extracted expression is actually used. An unresolved
variable read contributes a deferred value-use diagnostic, while storage targets
remain inferable. Reusing an argument-inference observation requires both its
execution-state input and its expression type to match. A later store can refine
that type without changing the tracked execution state, so state equality alone
does not justify reusing an earlier unresolved-read observation.

A loop that selects argument references retains a separately inferred body for
each compile-time iteration, with fresh local types for that iteration. Every caller-body transfer inside those iterations
also owns its corresponding inferred caller body. Native generation emits those
bodies in order; pure evaluation consumes the same bodies. Conditions must remain
compile-time-known while elaborating such a loop. Ordinary runtime loops keep
their existing fixed-point inference and runtime branches.

Control-flow classification is an outcome of that normal inference walk. A control-flow intrinsic emits a typed section outcome, and a flex call may forward the outcome produced by its inferred replacement. A section flex forwards the outcome of its final top-level replacement statement after the preceding statements have executed. A function flex forwards a control-flow outcome only when its replacement is a single expression; control flow in a multi-line function flex remains internal to that function flex. When replacement inference transfers caller-body control, the outcome is recorded on the exact replacement expression that performed the transfer and enclosing flex calls forward it normally. A direct outcome already recorded on an active flex call takes precedence over the replacement expression's forwarded outcome. Transfer identity is the complete active flex-invocation path plus the transfer expression, with reusable clones normalized to their template nodes. This lets retries of one logical invocation share the inferred caller body while distinct direct, helper, and nested-helper call sites produce the required duplicate-transfer diagnostic. The section walker consumes outcomes in execution order: infer an `if` header, infer its reachable body, infer the next alternative header, then infer that reachable body. Before merging the fallthrough state of a conditional, the following section header may be trial-inferred through the ordinary inference transaction to determine whether its outcome continues the same chain. This uses the produced outcome only; it never inspects pattern text or searches an expansion for a particular intrinsic. Section overloads use the same type constraints and ambiguity checks as function overloads. Header inference selects the overload before its produced control-flow outcome is consumed. Parameters introduced by the section may remain unresolved until the selected replacement binds them; overload selection must be determined by the other header arguments, without depending on inference of the caller body.

The section walker records finalized fallthrough metadata on every top-level expression it reaches. An expression without that metadata is outside the inferred execution paths and remains intentionally uninferred. Code generation consumes this metadata before inspecting an expression, so it emits only paths whose overloads, types, and control flow were finalized by inference.

Data-section inference consumes the caller body structurally. Normal expression
inference produces each child's value, and the body's type constraints route it into
scalar fields or array elements. Named field sections select a destination explicitly;
omitted sequences are typed empty arrays. The value block reads the resulting anonymous
record through `section body` or a named `section field`. An optional result constraint
checks the value and supplies forward-reference types. A deferred body is inferred as
a separate callable instantiation; receiver lookup and local-variable validation stop
at function boundaries.

Section outcomes are value state stored through copy-on-write ownership. Ordinary expressions
share the empty outcome; a mutation detaches the complete outcome before writing. Clones and
retained inference snapshots therefore preserve independent conditions and condition types.

A section flex replacement is executed line by line in source order during inference, compile-time execution, and code generation. `execute body` transfers execution to the caller body at that exact point; if neither an outcome nor an executed `execute body` consumes it, the caller body executes after the replacement. Variables introduced by the active replacement scopes are bound structurally while the caller body runs, then those bindings end when control returns to the replacement. Every flex invocation allocates unbound runtime locals in its declaration scope as well as its replacement scopes. An optional parameter absent from the selected pattern path has local storage when the replacement assigns it; allocation supplies no initial value. Bound parameters continue to refer to caller arguments. Managed locals are released when their owning invocation ends. These rules use the already-selected flex definition, inferred replacement body, and section ownership stacks. They do not rediscover behavior from pattern text.

We track each variable that could possibly be a constant. A variable reference can be constant. Constant means compile-time-known here. It does not guarantee that the value does not change later. Execution-state maps retain an explicit unknown entry after a write or control-flow merge invalidates a previously known value, so an older expression value cannot reappear as the current variable value.

The output map of a function instantiation records writes through reference
parameters even when their types stay the same. An impure call invalidates the
corresponding caller storage, so a loop counter changed by the call loses
its previous constant value. Type refinements propagate through the same map.

The same execution walk records pointer facts. Address provenance retains a set of possible variable-storage targets,
an explicit null alternative, static literal storage, and whether other origins are unknown. A null pointer and a value
containing no pointers are different facts. A `static reference` identifies immutable static storage, independently of the values or pointer fields in its initializer. Provenance does not recursively re-read that initializer to identify the resulting address. Assignments replace the destination's facts; alternatives and loop joins combine the possibilities.
Opaque writes discard certainty about affected pointer storage. Numeric operations and conversions on encoded addresses
retain their possible origins for alias tracking but make their storage uncertain. These facts are opportunistic: DynLex does not guarantee
memory safety, require ownership annotations, or run an additional safety-analysis pass. Memory diagnostics may report
only proven violations; a possible violation or unknown origin is insufficient. Deallocation remains implemented in DynLex.
The normal intrinsic walk records proven null memory accesses and writes to literal storage, including pointer calls,
atomic operations, and class property accesses. Expressions carry those proofs separately for value use and address use;
the section walker reports them when an executed statement consumes the corresponding operation. Flex replacements
forward their result's proofs and any preceding statement effects. Normal function instantiations summarize their body
violations for runtime calls. Type-only queries consume neither runtime form, and taking the address of a dereference
does not load the pointee. Asking for a function result's type does not suppress a violation at a later runtime call.
`check deallocation` consumes the recorded pointer facts and emits no runtime code. The standard-library deallocation
patterns perform that check before calling their allocator's release function; the compiler does not recognize external
function names. Known variable or literal storage cannot be deallocated, while null and unknown alternatives remain
accepted. Parameter storage can alias heap storage and is therefore unknown. Library deallocations use these patterns rather than bypassing the check with raw external calls.

Writing a concrete value through storage whose nested class subtype is still unspecified refines that storage type. Function instantiations record refinements to parameter storage and apply them to the caller, so a generic container can bind its element subtype on its first write without losing it at the function boundary. This only completes unspecified structure; it never changes an already concrete member type.
Structurally equivalent recursive layouts retain the established storage type,
even when their internal instantiation IDs differ. Only added structure propagates
as a refinement, so equivalent layouts cannot generate an unbounded chain of
function specializations.

Assignments involving unfinished structure record type equations between lexical storage views. Fully determined types need no new equations; writes to existing roots still propagate through their earlier equations. Views project fields, aggregate elements and
pointer depth, so refinement through a copied pointer also completes the corresponding subtype in its source. These are
static type requirements, separate from runtime pointer provenance. Their state survives execution-only restoration,
including skipped conditional operands, and rolls back with a rejected grouping candidate. Macro invocations keep distinct
storage roots; equations from a completed invocation cannot overwrite another invocation's reusable variable metadata.
Subject values retain the source expression and its caller bindings for structural type refinement. Implicit conversions
contribute their result type rather than equating that result with the unconverted source storage.

We can reorder expressions based on types if this is the first valid instantiation, but we cannot change what is a variable and what is not.

**ALL** types of each previous line have to be deduced right away, except in recursive function code. we loop over the function code again if not all types were resolved. if no progress is being made, we emit diagnostics.

Each loop pass walks its body once in execution order. Loop inference joins the entry state with the state produced by one body pass, then repeats the ordinary header and body walk until constants and the subject reach a fixed point. A statically true first header uses the first iteration's result as the fixed-point entry because that iteration is guaranteed; an unknown first header also retains the zero-iteration entry path. Assignments remain precise within each pass, and only values which actually differ across reachable iteration counts become unknown. A body proven unreachable by the header is not inferred and does not contribute variable, subject, or return-type state. Runtime body annotations join the first entry with every reachable later entry; a later returning pass cannot replace the first pass's branch choices. This annotation join is separate from the precise post-loop state established by a guaranteed first iteration.

We infer top-down, left to right. So we infer the top-level expression. Before inferring it, we infer the arguments. If those arguments are expressions with arguments as well, no problem, since we infer recursively.

The `store` intrinsic does not break this, since `store` should always be used left of where the value is used.

Example:

```dynlex
set count to 1 and increment count
```

We infer:

```dynlex
{nothing:first} and {nothing:second}
```

We infer the arguments first, so we infer `first` and `second` after. `count` has a type when we get to `second`.

- We infer `count`. If `count` is compile-time-known, we set its value to that value. If it is unset, we keep it unset but do not emit an error yet. The intrinsic checking will do that.
- We infer `1`. We set the compile-time value to the value of the literal.
- Now we infer the `set variable to value` flex.
- We infer the `store` intrinsic. We resolve `variable` and `value`.
- We set the value of `variable` to `1`.
- We set the result of this `store` intrinsic to `nothing`.
- We infer `increment`.
- We infer the second `count`, which reads `1` from the variable.
- We resolve `value`.
- Etc.

So we build up compile-time values hierarchically: from the bottom of the tree to the top (a natural result of top-down inference while inferring the arguments first).

When we encounter a value that cannot be known at compile time, values that build on it also cannot be known at compile time. For those, we track only types, not values.

When processing a function call, we infer that function right away so we can know return types. We do the same with flexes. When a (flex) function fails on typing, we just reorder the expression that is calling it, since we are still inferring that one.

Argument type inference and argument execution have separate effects. After selecting a replacement, inference restores the
caller's execution state from before the preliminary argument walk. The replacement then applies argument effects where its
bindings are used. The preliminary walk records each argument's input and output execution state. A binding can replay that
transition when its caller bindings, assignment-target role, input state and inferred tree still match. Tree revisions and
stored results reject reuse after reinference or regrouping. These dependencies include complete replacement/caller/loop
bodies and the source expressions reached through argument references; an argument reference is not a leaf of the inference
result. Comparing stored results does not substitute a variable's current
execution value. This state includes constants, address provenance, type refinements, the subject and the owning
instantiation's effect summary. Repeated or reordered uses with different inputs are inferred normally. Restoration retains
inferred types, grouping selections and recursive inference dependencies, avoiding exponential speculative inference for
nested replacements around effectful arguments.

Subject values belong to their function invocation during pure evaluation, just like local variable values. Publishing an addressable subject borrows its location. The standard assignment pattern uses the `assign` intrinsic to store and publish the same evaluated destination. Internal `store` operations preserve the current subject. Publishing a computed managed value retains its lifecycle effects. Writes through a subject have the effects of writing the published storage. A subject whose assignment depends on recursive inference stays pending with that dependency until a body pass resolves its value.

A replacement's result is the current root expression of its selected source line. Regrouping can move the original
template node beneath another expression, so template-node identity does not determine the replacement's result.

Boolean `and`, `or`, and `select` infer every operand for typing, while execution effects come only from selected paths.
Native code branches on the generated condition value; values known on one inference pass do not establish a constant
runtime condition across loop iterations. LLVM may simplify branches whose generated conditions are constant.

`type of` and `type extent` inspect an operand's inferred type without executing that operand. Their argument inference must
therefore leave the caller's execution state unchanged, and pure evaluation returns their stored result without walking the
operand. This also applies through ordinary replacement patterns. A type-producing function that actually performs I/O remains
impure and cannot be a type constraint.

after we have successfully inferred a function, if it is a pure function and all arguments are compile time known. we execute the function in compile time and retrieve the result from it. evaluating a pure function shouldn't modify anything, only give a compile time value as result.
Purity includes implicit lifetime operations. Constructing, copying, returning or
forming arrays of values with custom managed lifecycles can invoke user code and
contributes an effect, even when a function returns a constant scalar. Plain data
operations remain pure. These effects use the ordinary instantiation summaries and
dependency cascade; folding a result cannot discard cleanup or its target checks.

Each root pure evaluation shares one execution budget across nested calls, expressions,
sections and loop iterations: at most 1,000,000 expression/section entries and 256
simultaneously active entries. Exhausting either resource unwinds the entire evaluation
and reports a compile-time evaluation limit at its root call. It must never resume an
enclosing caller with an unknown value or cache a partial result as a completed value.
Unwinding restores active body and flex scopes; an inference trial still owns its usual
diagnostics and cache journal. Compiler invariant failures remain compiler failures.

When pure execution cannot determine the path through a conditional, switch, or
loop, it unwinds the root evaluation and leaves execution to the generated code.
An unresolved condition can still affect later stores and returns in the caller.

Pure Store execution resolves the destination through all caller binding layers
and already selected flex expansions, using the same shared traversal as purity
classification and code generation. The right-hand side still evaluates in its
original binding stack. An intermediate replacement parameter is not a new local
destination when it forwards a caller variable.

Section-flex inference assigns caller-body execution to one explicit transfer
site or to the implicit continuation after its replacement. Pure evaluation
consumes this static classification: an explicit transfer can execute zero or
many times in a loop, and does not become an implicit continuation when its
loop has no iterations. A function return from a caller body propagates before
checking the enclosing loop or conditional's normal header outcome. Distinct
duplicate transfer sites remain inference errors; runtime iteration does not
create another static transfer site.

Local storage is identified by its source declaration and the instantiated body
that declares it. Expression clones retain their owning body; nested bodies link
to their parent, and flex roots link to the call-site body. Resolving a caller
binding preserves the referenced expression's storage identity. Pure execution,
native allocations and finalized local types use this same identity, so nested
uses of one definition cannot overwrite each other's local storage. Each pure
flex invocation resets and restores only its own local keys.

Type phrases describe types. Direct value construction is explicit: `a new {type}` value-initializes a concrete runtime type, while `a new {type} from ...` supplies constructor values. `nothing` is not constructible. `return nothing` is the sole natural-language exception: it is a valueless return, whereas `return the type nothing` returns the compile-time type value.

`(print line value) + other` is incorrect because printing produces `nothing`, which numeric `+` does not accept.

We know this because we instantiate `print line value` and walk over the code just like we do with the code in the main section. We store the return type so we do not have to instantiate functions with the same (possibly incorrect) combinations again and again. We assume functions always return the same type for the same argument types and constants.

All instantiations of a function have the same operand reordering for each code line, but can use different overloads. The first valid instantiation determines reordering.

Native semantic queries retain their observed grouping inputs and resulting
groupings, including the absence of a prior choice. Reuse requires those inputs
to match the current execution order. Publishing a cached choice participates in
the caller's grouping transaction; rejecting that trial removes its choice.
The compiler records these dependencies where an operand can change parents.
A chain of prefix calls must start at its first prefix. A chain of suffix calls
must end at its last suffix. Interior arguments and parenthesized operands
start separate regions. When no region allows an alternative layout, the
inferred body can be reused whether or not an earlier call chose its grouping.
Already inferred callees contribute observations of their current grouping state
to enclosing queries. Removing an earlier call therefore restores ambiguity
checking when the remaining call becomes the first instantiation. Portable node
layouts can stay encoded until source inference actually demands that body.
Grouping products refer to each storage scope identity by content digest. The
entry and concrete inference results share its bytes. Replay loads identities
on demand and requires every identity its grouping proof uses.
Interface comparison uses the resulting operand trees; ambiguity-check progress
remains part of the execution precondition, while actual diagnostics have their
own retained product. Selected-grouping replay can disable further ambiguity
search after it has already retained the selected diagnostics. Its grouping flags
alone therefore do not establish whether a semantic result is complete.
A concrete query separately records whether its caller requested ambiguity
diagnostics. Type-only probe results remain reusable by probes; a later call
requiring those diagnostics infers the body before publishing its grouping.
Inference replay also retains which concrete instances must already be available
and which instances its execution makes available. These effects roll back with
grouping trials. Queries with no grouping observations or completion dependencies
have independently available facts and add no grouping execution effect. Reading
an existing dependent instance depends on that available result;
its historical negative observations are not newly published source groupings.
Reading that result retains its completed-callee closure, so an earlier completion
and a fresh execution publish the same availability effects. Loading facts for an
instance already completed by a reused caller does not execute its grouping
effects again or demand its historical first-execution inputs. Its current
operand-layout and diagnostic-profile checks still apply at ordinary use sites.
Native IR validation compares operand layouts separately from these compiler
availability effects, which do not themselves change emitted function bodies.
Constant observations retain their actual operand layouts as part of the query
proof. Reinference captures its new grouping result before retaining prior
argument/result observations. Persisted observation joins apply the same layout
check alongside the existing type and global inputs; different groupings may
produce different constants for identical argument types and values.

We reuse the same strategy (code) for flex functions where possible, keeping it DRY.

Each function body is contained in one source file. Includes at file scope may
join complete definitions; they must not insert statements, case labels or closing
braces into another file's function body.

Node handling, conditional branch merging, overload selection and flex-entry
bookkeeping have separate, non-inlined call boundaries. This keeps their scratch
space out of traversal frames for other expression kinds and recursive callees.
These boundaries preserve the compiler's native stack budget, including the
Windows default stack.

The grouping candidate generator also has a non-inlined entry point. This keeps
coroutine allocation elision from placing its suspended enumeration state in
the recursive inference stack.
Execution snapshots retain immutable instantiation-effect records through shared
ownership. Recursive argument and grouping frames do not reserve an inline copy
of that aggregate when no function instantiation is active. Snapshot copies share
the immutable record; restoring a snapshot still copies its effects into the owner.

Inside an active grouping trial, an expression with at most one grouping-capable
node has no alternative operand grouping. It uses that fixed structure and the
parent trial's rollback journal directly, while still inferring current types,
overloads, effects and diagnostics. This skips candidate generation and a nested
transaction; it does not reuse a prior typed result. Native incremental statistics
and editor traces expose the actual count as `unique_grouping_trials_skipped`.

Unary arithmetic intrinsics require numeric scalar or vector values. Classes, pointers, arrays, matrices, booleans, and type values are rejected during inference, before code generation. Floating-point vector negation uses the element type to select floating-point instructions.

Dereference requires a pointer operand. A deduced non-pointer operand produces a
configured type diagnostic during inference, including inside selected overload
bodies, rather than leaving an untyped expression for code generation.

## Operand Reordering

Binary infix patterns may declare `associativity: left` or `associativity: right`.
Grouping generation rejects operand spans with no legal root before enumerating
their siblings. Declared associativity must constrain the search itself, rather
than causing an already-enumerated sibling to be discarded repeatedly.
This is a syntax-family rule shared by typed overloads and choice spellings;
contradictory declarations are errors. It determines grouping, not algebraic
equivalence or reassociation by an optimizer. The rule applies to directly
connected parent and operand operators: an intervening function starts another
chain. Only binary infix uses of a family participate in its chains; prefix
choice spellings remain capture boundaries. Explicit operand parentheses take
precedence. The standard `+`, `*`, `and` and `or` families group to the left.
Unspecified families retain ambiguity checking. The grouping complexity limit
counts operators with unconstrained relative order, so declared chains can be
long without being classified as ambiguous.

We iterate over all possible operand orders until we find a valid one.

All instantiation types are known when instantiating a function and do not change. We use this fact for reordering.

The `store` and `assign` intrinsics infer their destination type from the assigned value. Their wrappers use flex functions so the destination belongs to the caller.

We prefer sub-first, aka `left = subexpression`, just like pattern matching.

A function's return value may never be unused. This prevents wrong groupings. Public value-producing patterns therefore use noun, adjective, or predicate phrases whose values are consumed by their surrounding sentence. Imperative action patterns return `nothing`. Only replacement-level compiler or library code may intentionally drop a raw intrinsic result with the `discard` intrinsic.

Discarding a command preserves any function return produced while executing it. Inference reads that outcome through the
argument's existing bindings, and pure execution propagates the transfer without discarding the function's return value.

Enclosed expressions like `1 + 4` in `the minimum of 1 + 4 and 5 + 6` are inferred first. When an ordering in the parent expression fails, different orderings in enclosed expressions are tried.

So:

```text
(x + y squared) * z + 2
```

Initial sub-first order:

```text
(((x + y) squared) * z) + 2
```

Inner increment:

```text
((x + (y squared)) * z) + 2
```

All inner orderings have been tried. All inner orderings reset. Outer increment:

```text
((x + y) squared) * (z + 2)
```

Inner increment:

```text
(x + (y squared)) * (z + 2)
```

With multiple separate subexpressions, iterate over `1` first, reset `1` and step `2`, iterate `1` again, step `2` again, and when `2` is finished reset both and do the same with the outer expression.

So, outer/inner-right/inner-left:

```text
000
001
010
011
100
101
etc.
```

For every increment, we need to reset and revalidate the whole expression tree. This is because some intrinsics have side effects.

For example, the `store` intrinsic has a side effect:

```text
set destination to source and print destination
```

The second `destination` type is not known at first and should be set by the `load` intrinsic.

Therefore, we sadly cannot just use a recursive "increment until next valid option."

Therefore, we have to separate increments, validation, and clearing.

- An increment changes a grouping somewhere (or potentially multiple groupings, as long as groupings have finished iterating).
- Validation infers the whole tree recursively.
- Clearing clears all types from the tree recursively.

Grouping candidates are produced by a pull enumerator. It suspends after one candidate, fully unwinds the native generation stack,
and lets validation run before it resumes. It never stores all possible candidates. The suspended state contains only the current
choice indices and one compact expression-pointer layout for the active candidate, because validation may temporarily apply another
layout to the same expression nodes.

To detect ambiguity, we have to keep incrementing until we find another fully passing tree or finish. When encountering the first valid state, we save this state by saving the expression pointers.

A successful candidate keeps its complete inference transaction alive while the pull enumerator checks whether another candidate exists. If the enumerator finishes, that final successful transaction is promoted directly, including all nested subgrouping transactions; the one-candidate case follows the same path. If another candidate exists, the retained transaction is rolled back before that candidate is inferred. A later successful candidate replaces the retained transaction only if its complete grouping snapshot is identical, including argument subtrees and explicit-group flags. A different valid grouping inside an enclosed argument is an ambiguity even when the surrounding call is unchanged; the first valid complete grouping is retained.

A candidate whose validity depends on an unresolved recursive call is deferred, rather than counted as a second passing tree. A resolved alternative can establish the return type needed for the normal body reinference pass to check those deferred alternatives. Dependency observations belong to the individual candidate.

A code line that observed an unresolved recursive dependency does not publish its provisional grouping as a reusable ordering. The next body pass enumerates its alternatives again with the newly deduced types. Independent, resolved lines can still commit their groupings during that pass.

Nested trials and cached-grouping inference borrow the caller's fixed roots through parent-linked scopes. They collect only their own resolved roots. Type requests through flex bindings honor all active scopes, so the caller's selected expression tree cannot be regrouped behind its reference. Each scope is restored before its owning transaction or inference call ends.

Replaying a selected snapshot fixes only nodes actually present in that snapshot. Callee body groupings are journaled separately and must not be frozen after their transaction has been rolled back. A committed code line or an already-ordered cloned header fixes every node of its own snapshot, even when an enclosing caller supplies a different fixed-root scope. This keeps independently valid subexpressions from being regrouped into an invalid parent condition during reuse.

We do not clone the expression tree for reordering; we reorder it. Even when storing the correct state and continuing to search for the next valid state so we can give ambiguity warnings, we store our choices instead of cloning the expression tree.

reusable expression trees are cloned only to own per-usage inference state: once for each function instantiation and flex expansion. the original tree is unmodified.

Each instantiated body owns its cloned nodes independently of the mutable argument tree. Replacing a body releases those nodes when its last user ends. All inference-created expression storage goes through the inference context. Trial journals retain provisional bodies and standalone expression storage until rollback or promotion finishes, including conversion probes, section result constraints, body fields and receivers, and when nested journals are absorbed. A rollback restores borrowed expression and instantiation state before releasing that storage. Saved execution states retain the body and lexical owner chain of their subject assignment until the state is restored or discarded; owner references do not participate in subject identity or fixed-point comparison.

User conversions are ordinary unary pattern calls in the inferred tree. Candidate probes borrow the source expression
and use the trial journal to restore it; they do not clone its subtree. A committed conversion moves the existing source
root under its call and retains the argument storage through rollback or promotion. The call keeps the source's statement
placement and execution metadata. Grouping reads the authored operand beneath inserted calls, so its snapshots contain
only source operators. Type, value, memory, and code-generation passes consume the same ordinary call tree. There is no
conversion side link or late conversion-materialization pass.

We do not use pointers to expression-pointer locations (`expression**`), since those can be dangling pointers.

**ALL** functions can be seen as one of these 4 categories of operators.

The **ONLY** thing we check for this is:

- Does the operator start with an argument?
- Does it end with an argument?

All other arguments are **IRRELEVANT**. We can never start or end with 2 arguments, since `$$` would just merge into one name when the user supplies two concatenated names `arg1` and `arg2` as `arg1arg2`. A space (` `) is a **SEPARATOR**, a pattern element of type `other`.

Prefix operator:

```text
not $
set $ to $
vector of $ $ #
```

Postfix operator:

```text
$ doubled
$%
```

Infix operator:

```text
$ + $
```

Other operator:

```text
true
a $ bit integer
```

Some orderings are ambiguous.

For example:

```text
the maximum of 5 and 3 + 4
```

Did the user mean `(the maximum of 5 and 3) + 4` or `the maximum of 5 and (3 + 4)`? Both parse correctly. Because of the left-expression-equals-subexpression nature, the compiler will choose the first one. This behavior might cause glitches. But even humans will not be able to tell without context. We would like the user to specify which option to choose.

# Code Generation Stage

Program optimization defaults to `-O2` for all compilation entry points. Explicit
optimization flags override that default; `-g` selects debug information without
changing optimization, while DAP compilation explicitly requests `-O0`.

A DAP restart compiles the saved source while GDB stops the old program. The
compiler output and the executable loaded by GDB have separate paths so the
linker can work without modifying the running image. The adapter reloads symbols
in the existing GDB session after the old program exits and compilation succeeds.
A compile error leaves the session available for another restart. Disconnect
waits for GDB to finish shutting down before acknowledging the request.

We already know which patterns call which instantiations, the type of every variable, etc. But now, we branch off into compilation target: browser, machine code, SPIR-V, etc.

Conditional alternatives nest on the previous condition's false edge. Each `else if`
owns a merge block that forwards to its enclosing merge, while execution after the
chain continues at the original `if` exit. This preserves nested selections for
SPIR-V and its WGSL/GLSL translators. Terminating alternatives remove unreachable
forwarding blocks before the section exit is finalized.

Array literals and class construction compose SSA aggregate values directly, allowing
LLVM to fold static operands into constant aggregates. Named global data that lowers
without runtime instructions remains a module constant, including forward and cyclic
static descriptions. Runtime initializers execute in the declaration's lexical scope
and transfer one owning snapshot into storage; readers never reuse instructions from
another function or rerun the initializer. Function-local data owns scoped storage and captures a fresh
value whenever its declaration executes. Declaration storage identity selects the
initializer: main data retains its original inferred expression even when a cloned
replacement reads it; instance-local data uses its owning lexical clone.
Managed reads retain the snapshot and ordinary
scope cleanup releases its owner. `static reference` publishes an immutable global
before lowering its initializer, allowing cyclic static graphs; the initializer must
lower to a constant. Generating a nested function saves, clears and restores the
static-reference depth along with the other function-local codegen state.
`deferred body` uses ordinary native
callable generation, while the body record and receiver intrinsics use their inferred
expressions. There is no runtime data-section builder pass.
After cached IR is imported, static references receive names from the first use
in the ordered function/global IR graph. Their names therefore do not depend on
which function was generated first or restored from cache. This changes names
only: separate objects with equal initializers retain separate addresses. Private
static components unreachable from every function and named global are removed.

Ordinary memory reads fold addresses into initialized immutable globals before
emitting loads, using the target data layout. This includes fields, dereferences
and pointer chains, so one static description can compose another. Globals are
published without an initializer while their initializer is being lowered; cyclic
graphs must not observe a fabricated zero value. Mutable storage and atomic or
volatile reads retain their runtime semantics.

Calls with an inferred pure, compile-time-known result materialize it directly
when their runtime operands lower to LLVM constants, using the same scalar emitter
as fixed parameters. Arguments are evaluated first and their temporary lifetimes
are released normally, preserving effects from argument expressions. Static
aggregates can therefore contain values computed by ordinary pure functions.
Operands requiring loads or runtime instructions retain the selected function call.
Inference-time loop observations alone do not justify replacing runtime computation.

Class declarations and synthetic section-body records retain their declaration
ranges for debug information. Debug types are cached per class instantiation;
temporary composite types allow recursive pointers to refer to the completed
record. Global variables carry the resulting debug expressions. Entering a new
generated function clears the caller's instruction location, so an empty or
fully folded body cannot inherit the caller's debug scope.

Every generated function has one return cleanup exit. Its initialized owning slots are
released in reverse registration order after the whole body has been generated, including
subject slots introduced after an earlier return site. A loop can initialize such a slot
on one iteration and return before its source declaration on the next. Scoped cleanup
clears the same initialization flags so the shared exit releases each live value once.
Each section expansion records where its local storage begins. Nested expansions
of the same flex release only their own locals, preserving the outer collection
when an inner loop finishes.
Returned owning values transfer their retained reference across that cleanup.

Raw pointers are non-owning, regardless of their pointee type or pointer depth. Managed-lifecycle classification checks
the pointer representation before inspecting array elements or class fields. Owning array values retain elements in forward
order and release them in reverse order; pointer copies, arguments, returns, and fields do not retain or release their pointees.

Custom class lifecycle sections supplement the lifecycle of owning fields.
Retain visits fields before the class's custom retain section. Release runs the
class's custom release section before releasing fields in reverse order.
Runtime lifecycle discovery includes those fields even when the parent has
custom sections, including zero-initialized owning fields.

Lifecycle inference follows runtime expressions from main, exposed functions and their selected callees. Type-only
operands do not make their class lifecycle bodies reachable. Runtime owning values, nested owning fields and explicit
destruction do; lifecycle bodies can in turn require more runtime types. Retain/release declaration pairing is validated
when the class section is finalized, before any type consumer can inspect its lifecycle,
independently of runtime use. Intrinsic type-only operand classification is shared with memory diagnostics.
Resolved data-field values and symbolic callable constants participate in this graph:
their generated arrays and callbacks can own managed values even when the containing
description is only emitted as static data.

External call signatures come entirely from their inferred DynLex operands; code generation does not identify or special-case
library function names. `@intrinsic("call", library, function, return type, arguments...)` emits a fixed signature.
These C-ABI calls are available for native CPU and WebAssembly output. Intrinsic target metadata rejects them during
SPIR-V inference, before code generation.
`@intrinsic("variadic call", library, function, return type, fixed argument count, arguments...)` emits the first
`fixed argument count` argument types as the fixed prefix and marks the remaining parameters variadic. Only the variadic suffix
receives C's default argument promotions: booleans and integers narrower than 32 bits become 32-bit integers, 32-bit floats become
64-bit floats, and pointers remain pointers. Platform-sized C types are expressed by standard-library type patterns built from
compile-time build information.

`target is` accepts execution backends (`cpu`, `wasm`, `gpu`) and native operating systems (`windows`, `macos`, `linux`).
Operating-system predicates use the same native host target as code generation and are false for WebAssembly and SPIR-V.
These are compile-time predicates, so platform-specific native calls in unselected branches are not inferred or linked.
`lib/platform.dl` exposes the operating-system checks as natural-language patterns.

Runtime-loaded native symbols use `@intrinsic("call pointer", callee pointer, return type, arguments...)`. The callee is an
opaque runtime pointer and the return type is a concrete compile-time type; the remaining operands define its fixed, nonvariadic C
ABI signature. Native pointers identify callable addresses; WebAssembly pointers identify entries in the module's function table.
Both pointer calls and typed `invoke` calls support CPU and WebAssembly targets; SPIR-V rejects them. Library authors
must ensure the runtime pointer and stated signature match, and should keep this intrinsic inside a natural-language wrapper pattern
that obtains the symbol from the relevant loader, so application code calls the wrapper rather than spelling ABI metadata at each use
site.

Vertex shaders declare typed inputs using `@intrinsic("shader vertex input", name, location, type)`.
The name, unsigned 32-bit location and type are compile-time values. Inputs accept 32-bit signed
integers, unsigned integers and floats, either scalar or vectors of two, three or four elements.
Names and locations identify one consistent interface across all reachable calls. The conventional
`Position` input uses the same interface at location zero and is declared only when read; a shader
can instead use its own position format or no vertex buffers. Conflicting names, locations and types
produce source diagnostics before SPIR-V emission. Volatile loads preserve actual GPU inputs.
Browser reflection exposes logical input names, locations and emitted scalar/vector formats alongside
uniform bindings; it resets for each compiled stage. `lib/shader.dl` supplies the natural-language
input declaration, while the renderer owns buffer strides and offsets.

Atomic scalar access uses `@intrinsic("atomic load", pointer, order)`, `atomic store`, `atomic exchange`, `atomic fetch add`,
and `atomic fetch sub`. Orders are literal `relaxed`, `acquire`, `release`, `acq_rel`, or `seq_cst`; loads cannot use release or
acq_rel, and stores cannot use acquire or acq_rel. Operations are CPU-only. The pointee must be a concrete naturally aligned scalar:
Boolean, 8/16/32/64-bit signed or unsigned integer, 32/64-bit float, or pointer; fetch add/sub only accept integers. Boolean storage
is one byte. The caller owns correct scalar storage alignment and must not mix atomic and non-atomic concurrent accesses. `lib/atomic.dl`
keeps ordering metadata in natural-language wrappers, including default sequentially consistent and relaxed/release/acquire forms.

JSON number nodes retain their original validated decimal lexeme for serialization. `the signed 64 bit JSON integer read from value`
and `the unsigned 64 bit JSON integer read from value` return typed result values with a success status; they parse that lexeme
without a floating-point conversion and reject wrong JSON kinds, fractional or exponent syntax, negative unsigned syntax,
and out-of-range magnitudes. Signed `-0` reads as zero, while unsigned `-0` is rejected. `a new JSON number from` signed or unsigned 64-bit integers writes the exact
decimal lexeme. The existing `number` member and JSON-number getters remain approximate floating-point views for compatibility;
they are not an integer interchange API.

Native callable definitions and external-call declarations and call sites apply the same narrow-scalar ABI extension attributes.
Booleans use `zeroext`, and 8/16-bit integers extend according to signedness. Non-Darwin AArch64 (AAPCS64) leaves these scalars
unextended; Win64 extends only Booleans. Internal pattern calls keep their separate by-reference calling convention.
Generated function symbols identify their declaration and complete concrete argument types,
including class layouts inside arrays and callback signatures. Definition identities follow
source headers and lexical ownership rather than line numbers; type identities visit each
reachable class layout once. Code generation and incremental inference share this identity
encoder. Reordering calls cannot exchange two specializations' symbols or cached bodies.
Compile-time type descriptors can identify an unbound class without requiring a
runtime layout. Concrete inference summaries still require complete types.
Exposed C-callable wrappers retain their public pattern-and-signature names;
internal specializations and callbacks use the complete identities above.
Internal function generation preserves each runtime argument's storage address space and caches the resulting ABI on
the inferred instantiation. Forwarding a global reference retains its original storage; local and global references can
therefore select distinct LLVM functions for the same inferred argument types.
A Boolean's LLVM `i1` type alone does not guarantee a canonical C Boolean.

For browser program builds, the compiler first serializes the verified LLVM module
in symbol order and resolves diagnostic ranges while their source lines are alive.
It then releases the inferred trees and original module. The optimizer reads the
serialized module into a fresh LLVM context and releases the bitcode before running
the optimization passes. Shader builds retain the original context for reflection.

WebAssembly object emission is followed by the pinned LLD WebAssembly driver, embedded in both native and browser
compilers. Each link consumes the compiler's relocatable objects and uses one thread, including in single-threaded Web Workers.
The linker resolves all code and data relocations, exports `main`, and reserves the first 16 bytes for null.
Static data precedes the aligned 8 MiB stack, and the immutable `__heap_base` export identifies the first heap address,
including any BSS that has no active data segment. The module defines its own stack pointer and exports its function table as
`__indirect_function_table`, so host imports can retain and invoke typed callbacks after `main` returns. The
browser runtime supplies linear memory and host functions, reads that linked heap boundary, and allocates from it;
it does not compute another stack or static-data layout. Relocatable objects are never treated as executable modules.

Shader uniforms declare a nonempty name, an unsigned 32-bit binding, and a compile-time type
using `@intrinsic("shader uniform", name, binding, type)`. Numeric 32-bit scalars and
vectors of two through four components preserve their signedness. Float32 matrices
of two through four rows and columns use explicitly padded row records with a sixteen-byte row stride.
Each uniform occupies one block member at offset zero. Repeated declarations must
agree on name, binding and type. Browser reflection reports the scalar kind, row
count and column count from the emitted block layout.

Sampled shader resources use compile-time image and sampler binding values. The
`shader image` and `shader sampler` intrinsics produce immutable identities;
`shader sample level` and `shader sample compare` consume fixed binding references
and runtime float32 coordinates. Image dimensions, depth/comparison compatibility
and scalar/vector operand shapes are checked during inference. Code generation
registers the used interface, rejects collisions with other resources or numeric
uniforms, and emits numeric sampling operations. SPIR-V interface lowering replaces
those operations with image/sampler loads and native sampling instructions, removing
the internal callable declarations. Binding names remain debug metadata, without
runtime string arrays or extra numeric capabilities. Resource
declarations produce no runtime objects. Ordinary pure functions and fixed
parameters preserve their identities through inference and specialization. Browser
reflection reads the emitted separate image/sampler resources and verifies their
bindings and image shapes against the declared interface. See `docs/shader_resources.md`.

Browser translation exposes the GLSL writer's exact combined-image/sampler
associations. Additional samplers for one image receive virtual SPIR-V image
bindings only during GLSL translation; reflected bindings project those aliases
back to the original image. WGSL consumes the original separate resource interface.
GLSL ES 3.00 translation also legalizes SPIR-V bit reversal into unsigned shifts
and masks before parsing the target module. LLVM may recognize authored arithmetic
as `OpBitReverse`, while WebGL 2 has no `bitfieldReverse` builtin. Scalar and vector
operands retain all 32 bits, including signed inputs through bitcasts. Constants
are shared by type, and the legalized module is validated again. WGSL and native
SPIR-V retain their supported bit-reversal operation.
Before shader-source emission, nonempty switch fall-through is lowered to
conditional case bodies within one default case. Each body is moved once; runtime
flags preserve fall-through and completion, while the surrounding switch preserves
break and enclosing-loop continue targets. The normalized module is validated
again. This permits optimized if chains which contain valid SPIR-V fall-through
without changing authored code or disabling optimization.

The pinned Naga frontend also analyzes complete function control-flow graphs
before assigning SPIR-V blocks to lexical bodies. An immediate postdominator
before a declared selection merge is a shared continuation, even when the binary
places it before one of its predecessors. Registering that join at the header
prevents shared output stores from being captured by the first parsed arm.
Unreachable switch defaults have no defined exit edge in this analysis; genuine
returns and fragment kills keep their exit edges.
The dependency archive digest and source patch are pinned in
`metadata/SHADER_TRANSLATOR` and `tools/wgsl-translator/patches/`. Web builds
prepare that source under `.cache/shader-translator/`; they never modify Cargo's
shared registry. Direct Cargo builds first run `dynlex 'run scripts/prepare_shader_translator.dl'` from the checkout.

LLVM expands wide arithmetic according to the selected target. The browser runtime
provides LLVM's i128 compiler-runtime arithmetic and numeric conversion imports
using exact BigInt limbs. Floating-point conversions round directly to the target
precision, including f32 halfway cases, and wide results use the WebAssembly sret ABI.

Function references retain their symbolic definition, pattern path and inferred
callable instantiation as compile-time values. Pure calls and address casts preserve
that identity; code generation materializes the callable symbol when emitting a
constant. Static callback tables therefore remain constant data when their entries
use ordinary library patterns. Host addresses and WebAssembly table indices are
assigned by linking rather than guessed during inference.

Vertex-to-fragment interpolants declare a nonempty name, an explicit unsigned 32-bit location,
interpolation mode and 32-bit numeric scalar or vector of two through four components. Each stage
uses those locations directly, including when a fragment consumes only a subset of vertex outputs.
`shader interpolant output` takes `(name, location, interpolation, value)` and
`shader interpolant input` takes `(name, location, interpolation, type)`. Integer values require
flat interpolation. Repeated declarations within a stage must agree on name, location, type and
interpolation; different names cannot occupy one location. Signed interface values preserve their
SPIR-V signedness, with bitcasts at LLVM's signless load and store boundaries. `FrontFacing` is a
Boolean fragment-only `shader input`. The standard shader library supplies natural-language
wrappers; no application-specific syntax is involved.
`shader derivative` takes a compile-time axis (`x` or `y`) and a runtime float32
scalar or vector of two through four components. It preserves the operand type,
is fragment-only, and emits LLVM's SPIR-V derivative intrinsic. The operation is
convergent and cannot be evaluated as a pure function of one invocation's value.
Derivatives must execute in uniform control flow across neighboring fragments;
browser translation retains the target's derivative-uniformity validation.
The SPIR-V 1.4+ entry-point interface contains all emitted module globals, including private variables, while excluding
function-local storage. The entry-point checker validates emitted shader modules with `spirv-val --target-env vulkan1.3`.

Shader integer lowering preserves signed opcode interpretation in operand and
result types, with bitcasts at signless SSA boundaries. This includes numeric
conversions, division, remainders, shifts, comparisons and signed GLSL extrema.
Constant logical addresses use typed, losslessly narrowed indices instead of
unnecessarily requiring 64-bit indexing.
The shader backend patches its SPIR-V bytes in memory before writing the
finished artifact to a file or standard output.

# Incremental Native Builds

Structured native program payloads use definite-length CBOR emitted by the
existing JSON library. Their cache reader copies bounded string spans, reserves
array storage and builds containers with an explicit stack. Sorted object keys
benefit from insertion hints; malformed lengths, duplicate keys and trailing data
are rejected. The matcher classification payloads use this same reader. Executable
manifests and individual inference-summary records retain their own JSON formats;
module payloads retain LLVM bitcode. All readers select the format from the
artifact contract. Compiler identity keeps incompatible derived snapshots separate.

Native executable, native object, LLVM text and WebAssembly file builds use incremental compilation automatically. The default
cache lives under `dynlex/compiler` in the operating system's user cache directory:
XDG cache storage on Unix, Darwin user cache storage on macOS, and LocalAppData
on Windows. `--cache-dir <directory>` overrides that location, `--no-incremental`
performs a clean build, and `--incremental-stats` reports the actual cache directory
and reuse. Cache overrides and statistics apply to these four output modes.
LLVM text output uses the same incremental semantic and unoptimized function-IR
products, with its output mode in the program identity. Its final text has an
independent content-addressed artifact; no native objects are lowered or linked.
An unchanged output or diagnostic-wording edit does not rewrite that file. A
missing/damaged destination or a changed output path restores the text directly;
an evicted text artifact regenerates it from saved IR. Streams replay cached text
on each invocation. Ordinary and incremental LLVM emission canonicalize symbol order before
optimization and share final rendering, with explicit output I/O errors. Private debug-cache products never enter the output.
`llvm_outputs_built` and `llvm_outputs_restored` expose artifact work.

For optimized LLVM text, standalone objects and native CLI WebAssembly output,
the compiler can reuse LLVM's function simplification pipeline inside the
ordinary module pass sequence. A snapshot belongs to one compiler, input,
target and option set. Atomic replacement keeps one snapshot per configuration
under the same 512 MiB eviction budget as the other products. An eviction
causes the next optimization to record a new snapshot.

Each function's input includes its IR, referenced declarations and initializers,
debug ownership, value naming state and cached analysis results. The compiler
checks these inputs and the previous pipeline's symbol lookups (including
absence), module flags, named metadata and name allocations. A matching run
can restore the optimized body, assumption cache and appended module symbols
or skip a pipeline which previously left the body unchanged. Changed inputs,
unreplayable mutations and further visits to a function after call graph changes
run LLVM normally. Module passes, including inlining, still run. Optimized
native executables continue to reuse ThinLTO units separately. Neither
`-O0` nor `--no-incremental` records optimizer snapshots.

`llvm_optimizer_pipelines_reused` and `llvm_optimizer_pipelines_executed`
count actual simplification runs skipped and performed under replay.
`llvm_optimizer_bodies_restored` and `llvm_optimizer_unchanged_bodies_reused`
split the skipped runs. Snapshot size, load and store time are available as
`llvm_optimizer_snapshot_bytes`, `llvm_optimizer_load_ms` and
`llvm_optimizer_store_ms`. Cached bitcode carries a versioned header with
the module and function name counters so removed names still affect the
next LLVM-generated name exactly as in a fresh build.
The importer discards temporary name allocations made while LLVM replaces
declarations with cached definitions. The bitcode writer emits local names
in IR order so insertion order in the symbol table cannot change the cache
key for identical generated code.

LLVM passes can visit a value's users in the order that operands were attached.
Cloning a cached body changes that order. Both fresh and incremental builds
reattach instruction operands in program order before module optimization and
after each function simplification. This keeps call-site traversal, generated
names and printed predecessor lists consistent across builds.
See the [Ribbon replay measurements](profiling/optimizer-replay.md) for the
cost of recording and reusing these products.

Native object output shares the frontend and unoptimized function-IR products.
The complete object is an independently cached artifact. An unchanged object
stays in place, and a missing or changed destination restores its bytes directly.
An evicted artifact is lowered from saved IR. A changed object uses the shared
optimizer and whole-module lowering, with `objects_built` and `objects_reused` reporting
that work. The compiler skips linking. Standard output receives the cached bytes
on each invocation. On a cache miss, a temporary seekable file lets the object
writer and ELF debug post-processing finish before the binary stream is written.
WebAssembly output from the native CLI uses its own target configuration and
reuses frontend results and unoptimized function IR. Clean and incremental
builds both read the serialized IR before optimization. LLVM derives its
initial value naming and use order from that representation.
The optimizer's result is split into up to sixteen code
groups and a separate static-data group. Components constrained by LLVM aliases,
COMDATs, or block addresses stay together. The compiler gives local symbols
hidden linker-visible names so references can cross object boundaries.

Each group's bitcode and target configuration identify its relocatable object.
Function and object keys encode only the metadata kinds, operand bundles and
synchronization scopes the unit references. Registering a name while optimizing
an unrelated function cannot invalidate an unchanged object's key.
An active edit runs the shared optimizer and prepares the groups for comparison. Groups whose inputs match saved objects skip machine lowering.
Unchanged object keys and a valid destination skip linking. Destination changes,
output damage and standard output link the saved objects for the current
destination, keeping the module name selected by the linker. If an object was
evicted, the compiler reads the saved unoptimized IR and lowers the missing
group while reusing the other objects. `objects_built`, `objects_reused`,
`native_functions_lowered`, `optimization_ms`, `native_unit_ms` and `link_ms`
report the work.

The browser IDE's Run worker starts an in-memory session with
`dynlex_web_init_incremental`. It sends changed files and deletions to the
compiler and keeps the latest entry per build mode (ordinary WebAssembly,
traced WebAssembly, vertex shader and fragment shader). An entry or worker
reset discards the associated products. The single-build API uses
`dynlex_web_init` and retains no incremental products.

The worker reuses a successful artifact and diagnostics when all observed
source and configuration inputs still match, including missing files. An edit
can reuse parsed syntax and pattern matches through the same checks as editor
analysis. Type inference and IR generation run on the current program. Identical
WebAssembly input bitcode skips optimization and linking. Changed bitcode runs
whole-module optimization and reuses relocatable objects for identical groups.
Failed edits return diagnostics without exposing the previous artifact. The
compiler log's `incremental` object records output and module reuse, syntax and
match hits, and the numbers of objects built and reused.

A complete native result is reusable while every filesystem observation remains identical. Source edits that
only add, remove or change comments or trailing whitespace also reuse the result when
debug locations, execution traces and diagnostics cannot become stale. The semantic
comparison uses each source file's configured comment prefix and retains line boundaries
between executable text. Source digests, source projections and diagnostic relocation
use the physical source line index, including CR, LF and CRLF terminators. Comments
containing the reserved argument byte remain observable to the source loader.
Observations include source/config contents, canonical source
identities and failed lookup candidates; a newly created higher-priority import or
configuration therefore invalidates the result.
Within a compilation, successful lookups of the same immutable native source
reuse its content hash and canonical identity, including after observation
tracking is reset for another stage. Missing lookups are checked again. Each
compiler process observes sources afresh, so an edit or newly created import
is visible on the next build. `file_observation_requests`,
`file_observations_computed`, and `file_observations_reused` report this work.
The cache records structured warnings and notes, including source locations and
configured message keys, variants and placeholders. Comment edits relocate their
source locations without rebuilding the frontend. An edit confined to messages in
`config.dl` rerenders those diagnostics without recompiling. Configuration reads
retain their own observations, including missing paths searched during discovery,
separately from source imports. Creating, deleting, or shadowing a message-only
configuration therefore updates diagnostics without reevaluating compiler stages
or touching the executable. Its message block adds no structural syntax identity.
An imported source named `config.dl` still has an ordinary source dependency.
Invalid configuration is diagnosed before any cached result can be reused.
The program entry is a small manifest of observations, diagnostics, object keys,
and content-addressed keys for generated LLVM bitcode, function projection, dependency
graph, inference summaries, native units, and optimization-unit inputs.
Unchanged and comment-only builds inspect the
manifest without parsing these larger payloads; they load LLVM bitcode only if an object
must be rebuilt. Executable source edits first load the function projection.
They load the dependency graph, inference summaries, and generated IR only if type
inference must run again. Missing optimized objects load only their own optimized bitcode.
`cache_payloads_loaded` reports the
number of payloads read on a build.
An evicted manifest payload invalidates the program entry. Evicting an individual
optimized unit or object only affects builds that need that artifact.
Failed builds store diagnostic records and failed lookups separately from the
last successful native result. A failure during file loading or preprocessing
records the observed files, including missing import candidates, and retains
previously completed semantic products. An unchanged source or message-only
configuration edit replays the errors without rerunning the frontend. A later
code edit reuses a failed lookup only while its
source and candidate pattern tree are equivalent; a successful build retires the
failed snapshot.
Concrete inference results have a semantic snapshot independent of successful native
output. A failed build retains completed healthy units and terminal failed units,
including typed bodies, class facts, selected dependencies and relative diagnostics.
Rejected grouping trials freeze these portable products before their instantiation
slots and class layouts are rolled back. Logical storage identities include structural
type identities, so reusing a physical class-layout index cannot alias another query.
An intervening parse failure carries the last semantic snapshot forward. Editing an
unrelated function can reuse the unchanged error; introducing a matching pattern
invalidates the affected result through its ordinary matching inputs.
Conversion queries retain their visible registry, implicit-only mode, and each
candidate's compiled declaration and parameter constraints, including candidates
whose source constraints reject the argument. Registry membership is available
before constraint inference; typed lookup inputs are compared after that stage
completes. Adding a conversion or changing its accepted domain therefore rechecks
the units that consulted it. Outcome-body reads remain separate dependencies.
`inference_failures_reused` counts concrete failed results restored from that snapshot.
The last native snapshot has a separate eligibility proof: agreement with newer
semantic facts alone does not validate machine code generated for older types.

Preinference runs before entry execution establishes global types. A speculative
read waits when its global type is unavailable, and a failed preinference probe is
provisional until an actual demand establishes the error. It cannot become a terminal
cached failure or a complete typed body. Configured failure details retain their
message keys and placeholders through inference transactions and nested diagnostic
messages, allowing wording-only edits to rerender both whole-build and concrete-unit
error products.
The compiler linker build ID (or executable content digest when the format has no
build ID), effective compiler options and host CPU features identify the computation. Modification timestamps are never a correctness criterion.
Mach-O executables use their linker UUID. Universal executables select the process's
CPU type and subtype before inspecting that slice, so the installed universal
compiler and its thin native build share an identity. A missing or invalid process
slice is an error.
Build-ID inspection opens binary bytes without a null-terminator requirement,
so page-aligned compiler executables are mapped instead of copied in full.
The cache's size limit evicts entries by successful access time. Reading a
verified entry refreshes its cache-file timestamp, so repeated reuse keeps hot
optimization units ahead of older results that no longer participate in builds.
Trimming reads each artifact's size and timestamp together in one filesystem
metadata query. Equal timestamps are ordered by path. Missing entries remain
independently evictable, while non-file artifacts and other I/O errors are reported.
Validating a program manifest also records access to its payload references,
without loading their contents. Comment and unused-body edits can therefore
retain lazy payloads under cache pressure without evicting their current result.

After an executable source edit, the frontend reconstructs sections and pattern trees.
The native cache restores unresolved expression trees for unchanged expression text
before section analysis and for temporary type-constraint expressions during inference.
It also restores parsed declaration elements before pattern resolution. Every range
is rebased onto the current logical line. Ordinary expressions register their current
section's pattern references and explicit captures; temporary expressions keep their
references unregistered and resolve against the current tree when evaluated. Both
restore source tokens. Expressions that emitted parse diagnostics are parsed again.
`--incremental-stats` counts expression and definition parse hits and misses from
the preceding compiler invocation, including temporary expression hits separately.
After resolution, declared-constraint queries retain an explicit pending, ready,
failed or blocked state, their readiness pass, results, structured diagnostics and the
sections read by their expressions. Variable
definitions are mapped to their owning sections; their source ranges can lie
on a function's header line, which belongs to its parent section. A later build
reuses unaffected probes at their recorded readiness pass. Each query retains
its source visibility, owning declaration and reads. Compiled declarations are
compared individually, including flex and class patterns; adding, removing or
changing one does not discard unrelated queries. Precedence, scope rules and
the surrounding source outside pattern definitions still establish context.
The constraint-context projection masks pattern declarations and execution because
their individual fingerprints and reader edges account for those inputs. Removing
a flex definition therefore invalidates its readers instead of the whole stage.
The saved dependency graph also invalidates a probe when an edited
body reaches a definition or binding read by its expression. Every probe attempt
records syntactic candidates and bindings, including deferred attempts and
rejected grouping trials. Temporary unbound names retain the lexical scopes
searched by their lookup. They remain ordinary inference inputs: selecting an
unbound reference reports the configured source error, while rejected candidates
retain their negative dependency without producing an error. Body edits use those recorded edges instead of a
textual approximation: editing subtraction cannot invalidate a literal type name
merely because the name contains a hyphen. Each probe also links its reads to
the declaration whose signature it determines. Invalidation follows those edges
and ordinary callers to a fixed point, including signature dependencies between
probes. Independent queries retain their values and parsed-expression products
even when an earlier probe changed or they originally needed a later pass.
An incomplete constraint stage saves its own query index and dependency graph,
independently of completed ordinary-inference state. Correcting one failed query
therefore preserves independent results from the first failed compilation.
Unvisited queries have no invented result or readiness pass. A still-valid prior
product remains retained when an earlier error prevents its current demand;
its diagnostics are published only if ordinary evaluation reaches that query.
Failed queries replay their configured diagnostics at that same demand point,
including current source locations, related notes and quick fixes.
Query diagnostic products retain selected warnings before display duplicate
suppression. Their emission discriminators and shared publication identities
survive replay through normal diagnostic publication. Removing an earlier query
therefore neither loses a later query's suppressed warning nor emits it twice.
A cyclic fixed point retains each pending query as blocked, with a shared
dependency on the signatures in that frontier. Each query records its own owner
and actual reads; invalidation expands the blocked-owner set once, without
storing all pairs of owners in every query. Replaying a blocked query preserves deferral; the
cycle diagnostic still follows a complete pass without progress. Adding an
independent invalid constraint therefore reports the same first error as a clean
build, and an independent successful constraint can add a pass without exposing
a premature cached cycle error. An intervening
earlier-stage failure preserves the preceding query index. These products do
not advance the compilation stage or expose unfinished signatures to ordinary
function inference. Their index payloads use the same integrity checks, atomic
publication and independent eviction as other semantic payloads.
The completed frontend projection remains eligible even when no native build has
succeeded. Initial parameter counts, declaration classification, deferred body
resolution, precedence replay and per-reference match fingerprints consume that
validated projection through their ordinary dependency checks. Failed constraint
inference does not discard those completed earlier-stage products. The saved
frontend diagnostic-source set still prevents skipping bodies whose resolution
produced diagnostics.
An edit confined to top-level execution can retain a probe whose recorded
dependency roots exclude the top-level section. The nonexecution source
projection checks that declarations and other ambient code are unchanged;
probes that read top-level declarations, or call a function that reads globals,
run again through the saved reverse dependency graph.
New or changed pattern declarations invalidate a saved probe only when a visible
canonical path can match its text, or the changed declaration reaches one of its
recorded dependencies. Removed declarations follow their saved reader edges.
Candidate paths require every fixed literal, independently for each choice
alternative. Captures do not make a path universal when it still requires words
or punctuation. Queries use complete lexer words and punctuation bytes; a word
such as `in` is absent from `integer`. The query uses the constraint text;
changed ordinary body matches propagate through their owning graph units.
Surrounding source strings do not enter that query.
Potential matches rerun the affected probes. Global declaration identities use positions
within their source files, so adding lines to an earlier imported file does not
change the identity of an unchanged global declaration.
The cache also records resolved constraint values and their dependency roots. When a
probe is reusable and its result has a portable type identity, the compiler
installs that result directly in the current declaration and carries
forward its dependency roots. It also skips parsing that constraint expression when
a saved query identity matches. Readiness, values and dependency roots are aligned
by identity before inference, so inserting or removing a declaration cannot shift
another query's result. Retained lookup reads use the same identity to locate their
original record when the next snapshot is captured. Other results are committed
by inference as before.
Number rules retain their successful constraint result through this same product.
Fresh inference validates the rule intrinsic and records its diagnostics; replay
installs the validated properties and publishes the retained diagnostics once.
An edited provider invalidates that result through the ordinary query dependencies.
Section identities use the source file's canonical path. Reaching the same file
through a different import spelling preserves the IDs used by cached match and
inference dependencies.
Class references are keyed by stable class-section paths. Committed class
instantiation field types and function signatures are saved with the constraint
probe schedule. When the class declaration still has the same fields, the
compiler restores its instantiation table before decoding reusable constraint
values, including recursive class layouts. Snapshots also carry each class request's
parameter types and compile-time values and its optional construction argument types.
Restoration rebuilds request keys using the current declaration identities, so later
inference reaches the restored layout instead of creating a second recursive graph.
Scoped request identities that cannot be persisted leave class-constraint restoration
unproven. An edited class declaration makes its saved constraint values ineligible
for reuse.
Matched-dependency collection stops at separately owned code-generation sections,
including class `retain` and `release` bodies. Their runtime dependencies belong to
their own graph units, so editing a lifecycle helper preserves class-layout
constraints while still regenerating the affected lifecycle code and diagnostics.
`constraint_probes_reused`, `constraint_probes_run`, `constraint_values_reused`, and
`constraint_expressions_reused` report these separate decisions.
`constraint_prepare_ms` measures restoring query eligibility, classes and values;
`constraint_snapshot_ms` measures capturing their current products. `cache_write_ms`
also measures failed-build snapshot construction and publication.
The six entries
of `inference_stage_ms` measure declared constraints, pattern conflicts,
incremental preinference, root inference, exposed and managed functions, and final
variable and return validation, in that order.
It reuses pointer-free matcher results from the previous build in both the initial
resolution and precedence matching passes for unchanged references when the active pattern definitions, the reference's
source line and position mapping, relative lexical declaration visibility, and
non-message syntax configuration have the same fingerprints. Matcher keys cover wildcard patterns and
literal starts that could occur in the reference, in its own pattern tree and the
function tree used for nested matches. Adding an unrelated pattern can therefore keep
matches in unchanged calls, even when the added source line shifts their line numbers.
Definition fingerprints use pattern content and order without absolute line numbers, so
inserting an executable line before unchanged definitions also keeps their matches.
A cached match that uses a subset of the overloads identifies them in file and
source order. Replaying a match reconstructs that subset in the current endpoint
order, so moving an import preserves file-private visibility.
Matcher results live in content-addressed segments selected by the first byte of
their input digest. A small index records each segment's payload key and entry
count. Segments load on demand, and their storage owns the string views used by
restored metadata. Snapshot capture retains a segment directly when its complete
set of live keys and values is unchanged; only changed segments are encoded,
hashed and written. Removed records do not survive merely because another record
in their segment is still live. An unchanged or comment-only build reads only the
program manifest, so it does not parse matcher results merely to relink the executable.
An evicted index causes normal matching on the next code edit. An evicted segment
discards only its own results; other segments remain reusable. Corrupt entries
report their cache error instead of silently becoming misses.
Successful matches are rebound to the new tree and expression objects. Failed matches
restore their trie dependencies, so later definition insertions still retry them.
Classification and deferred replay share an immutable decoded reference-metadata
unit. Its source shapes and saved lookup keys are decoded once per content identity;
later consumers borrow that result without copying or decoding the unit again.
`reference_metadata_units_loaded` and `reference_metadata_units_reused` report these
separate operations. This metadata sharing does not bypass lookup-key or pattern-tree
validation.
New or removed matching overloads change the relevant tree fingerprint and invalidate
cached matches from that point in resolution. Precedence-pass results also include
the syntax families participating in associativity or precedence reachability in
their fingerprint, so a changed precedence rule cannot reuse a stale grouping and
an unrelated definition with no precedence relation leaves the fingerprint intact.
Within a compilation, a newly indexed more-specific definition requeues callers of
less-specific patterns only when at least one canonical path can occur in that
reference's matcher input. Missing literal words exclude a path; numeric arguments
use their matcher spelling. The specificity search uses the definition's indexed
canonical paths after insertion. This keeps unrelated callers resolved during cold and
edited builds while retaining rematches for genuinely competing patterns.
Body references whose parsed elements do not contain a pending implicit
parameter candidate wait until definitions are indexed. A substring of another
word is not a candidate. They resolve once against the completed tree, avoiding
failed matches and later specificity retries. A single-word alternative can
still promote an implicit parameter from its body,
so early indexing alone does not make its references eligible to wait.
Implicit-parameter candidate counts use one section-tree walk. Each body
reference contributes once to candidate words in ancestor definition sections,
including nested definitions. `variable_like_count_references_scanned` counts
those references. Native builds retain the initial counts by declaration identity,
candidate word set, and body digest. Unchanged definitions restore their counts before resolution;
an edit inside a nested definition invalidates the containing definitions' counts
as well. The walk visits references only for definitions whose counts need to be
computed. `variable_like_count_units_reused` reports restored count maps.
`parameter_count_cache_ms` measures cache input preparation, lookup, and recording.
With compatible observations and non-message syntax, initial classification
inputs for authored declarations retain their existing identity when the source
header, body, enclosing definition bodies, candidate state and effective locality
are unchanged. The body digests include metadata,
nested definitions and source-file transitions. Effective locality is recorded
separately because a rule outside those bodies can change it. Generated declarations
record the section which produces them, including anonymous body records, property
accessors, data-field declarations and lowered callbacks. The input proof refers
to the originating source unit and its body, following producer chains instead of
interpreting generated pattern text. A changed producer reconsiders its generated
signatures; unchanged producer bodies retain their inputs.
This skips declaration-input evaluation, not the dependency checks which can
reactivate a declaration after a provider changes. `classification_input_units_built`
and `classification_input_units_reused` count those initial input decisions;
lexical-environment units have their own input and dependency processing.
An ordinary nested function has no implicit closure. Validation reports a
reference to an outer runtime local and directs the author to pass it as an
argument; global variables remain accessible.
For an unchanged ordinary function body, an edited build can replay the saved
matcher key for those deferred references after checking the indexed pattern-tree
signature, declarations of reusable functions, and source outside their bodies.
When that whole-tree signature changes, the cache compares saved digests for
each set of required literals in the indexed paths. An unchanged top-level
function may still replay its reference keys when its declaration, surrounding
source, and root lexical declarations are stable, and each changed path requires
a literal missing from its header, body, transformed references, and numeric
arguments. A changed path with no required literals can affect every body.
Potential matches compute keys normally, so newly relevant overloads and failed
lookups rematch.
Path snapshots are stored by compiler and tree fingerprint. An edit that keeps
the initial and final trees identical reuses their fingerprints without reading
or rebuilding the path lists. A changed tree loads the prior lists on demand.
`matcher_path_snapshots_loaded` and `matcher_path_snapshots_built` count that work.
`matcher_snapshot_bytes` reports newly serialized segment and index bytes.
`matcher_segments_loaded`, `matcher_segments_missing`, `matcher_segments_built`,
`matcher_segments_reused`, and `matcher_segment_bytes_loaded` distinguish cache
reads, partial eviction, new payloads and directly retained payloads. Segment
encoding and content fingerprints belong to `matcher_serialize_ms`; the index
fingerprint belongs to `matcher_digest_ms`.
`matcher_serialize_ms`, `matcher_digest_ms`, and `matcher_store_ms` separate its
serialization, content-address calculation, and checksummed storage costs;
their `_cpu_ms` counterparts measure compiler-process CPU time. These are
components of the matcher snapshot timer, rather than additional stage costs.
The matcher still restores the result and its dependencies; changed bodies and
changed matching environments compute
their keys normally.
`body_resolution_reference_visits` counts references examined by the resolution
loop, including restored matches. `body_resolution_match_cache_hits` counts
restored successful and failed matcher results, while
`body_resolution_match_computations` counts actual matcher executions. The
remaining visits include explicit-variable handling and references waiting on
unchanged failed-match dependencies.
The body-reference ownership counters split parsed references by their nearest
definition. Ordinary functions are grouped by whether this compiler process
instantiated them; a function whose IR was imported from cache therefore appears
in the uninstantiated group. Flex, conversion, and other definitions are counted
separately. These counters expose the work still done for bodies whose code was
reused without current-process inference.
Unchanged deferred references in definitions can also restore their initial
resolution as a unit after declarations are indexed. Functions, flexes, section
replacements and class bodies share this mechanism, independently of native
function generation. References that classify
implicit parameters run first. Reuse requires unchanged source, declarations and
lexical bindings, and a matching environment that cannot affect the saved results.
Root explicit declarations and data names are checked even when the indexed tree
is unchanged: adding a multiword variable can replace an earlier pattern lookup.
The existing binary matcher cache stores each unit's reference indices, direct
variable outcomes, exact source spans and positive or failed lookup keys. The
JSON projection stores only the unit's content key. Restored matches and variable
references rejoin the ordinary expansion and precedence-invalidation machinery.
Definition units associated with prior frontend diagnostics run the normal
resolver. Their identities include enclosing definitions and note locations;
unrelated bodies in the same file remain eligible for reuse. Failed snapshots
retain completed matcher products for healthy units. Typed inference diagnostics
have their own retained products and do not exclude those units from body-resolution
or declaration-classification reuse.
`body_resolution_units_reused` and `body_resolution_references_restored`
count this restoration, separately from references evaluated by the resolver.
File-local declaration inputs and exported classification signatures include each
pattern definition's source URI. Moving a definition between imported pattern
blocks therefore reconsiders its callers even when its spelling and owning
section header stay unchanged.

Declaration classification has its own persistent dependency graph. Its inputs
include the parsed declaration, reference source spans and lexical bindings
when implicit candidates remain, lexical ancestors, scope rules, and ambient
declarations. The body input records scope structure, source identities, and binding
order relative to references. Inserting or editing a literal-only execution statement
therefore preserves classification while its executable body is still rechecked.
Bodies containing nested definitions retain their complete body input.
Each reference contributes its
possible literal spellings from its normalized matcher input, including numeric arguments,
and the matcher trees used by its references. Quoted intrinsic names and surrounding
source text do not participate in those lookups. A declaration contributes
canonical paths with words that could become parameters omitted from the required
literals. These potential matches account for unsuccessful lookups and new patterns,
independently of the functions selected during inference.
Query edges honor the matcher's source visibility, including file-local patterns.
Every reference reads both its outer matcher tree and the function tree used by
nested captures. The visibility check applies to those nested function lookups as
well, so a new visible function can retract a cached parameter discovered in a
section header while an imported file-local function remains excluded.
They also use the resolver's shared definition-to-tree mapping, so a conversion
cannot invalidate an ordinary function lookup. Units with no references do not
perform lookups. A declaration-input change
rechecks potential edges even when its required literals stay the same.
Potential paths also retain a lower bound on consumed matcher positions. Captures
and words need one position; punctuation uses its non-space byte count because
the matcher can split punctuation tokens. A query records an upper bound from its
normalized elements and accepted numeric spellings. Paths above that bound cannot
be dependencies. If any function spelling can consume no input, captures may use
empty subexpressions, so the query has no finite bound. Adding or removing such a
spelling refreshes the query metadata through the normal dependency graph.
New query units find possible dependencies through an index of rare required
literals instead of comparing every pair of units. Paths without required literals
remain candidates for every nonempty reader. `classification_candidate_checks`
counts the candidates checked after this filtering.
Visible-name environments are separate graph units for ancestor scopes. They record
parsed bindings and inputs of potential data-declaration calls. Their query edges also
include non-declaring competitors, so adding an overload that suppresses a declaration
invalidates its readers. Unrelated root execution does not change those environments.
An edit invalidates readers through both the prior and current graph. Propagation
through a cycle invalidates every affected member before any cached parameter is
installed, so old recursive signatures cannot sustain a removed parameter. A body
edit cannot change the classification of a header with no live implicit candidates;
that declaration's input therefore excludes the body.
Classification distinguishes changed inputs from changed exported signatures.
Strongly connected components use both the old and current edges, including deleted
providers. A component with changed inputs resolves normally as a group. Unchanged
downstream components may provisionally restore their saved headers and bodies.
During resolution, the compiler compares ready header and visible-name exports.
Each header becomes available when its definitions settle. Name environments use
the definition-completion boundary where declarations are indexed, before those
declaring calls resolve. An unresolved call elsewhere cannot delay a ready
producer's changed export or leave cached downstream parameters in diagnostics.
An unchanged export stops the cascade. A changed export
retracts the directly dependent cached components, removes their indexed headers
and body-derived parameter bindings, restores their cached initial word counts,
and resolves those bodies normally. Their
exports then determine whether another step is needed. Visible-name environments
settle their potentially changed provider closure before publishing names, so
provisional headers cannot leave stale data declarations in a lexical scope.
`classification_units_potentially_invalidated` counts reverse-reachable units;
`classification_units_invalidated` counts units evaluated, and
`classification_units_reactivated` counts cached units restarted by changed exports.
`classification_cascades_stopped` counts retained units from the potential cascade.
Failed local-variable lookups track whether definition resolution currently permits
unmatched names. Each transition back to completed definitions wakes those lookups,
including after cached classification reopens the definition phase.
The topology, reference-literal sets, potential signatures, and promoted parameters
are separate content-addressed CBOR records in the matcher store. Unchanged query
and dependency units retain their records. Promotion locations use reference
ordinals and normalized pattern positions within the owning definition, so comments
and inserted literal-only statements do not change their identity.
An unchanged top-level body without nested definitions can restore its parameter
classification when its dependencies and lexical environment remain valid and its
saved body resolution is available. The compiler installs those parameters through
the normal binding operations before indexing the declaration. Bodies with prior
frontend diagnostics still run normal resolution. The source projection and body
digest establish that a skipped body's text is unchanged.
Body digests frame source-file transitions as well as text: moving identical code
between files can change file-local overload visibility. A changed body can reuse
only its header when its classification input and complete dependency closure are
unchanged; its references remain on the ordinary resolution worklist.
`classification_header_only_units_reused` counts these separate header restorations.
After indexing, selected bodies rejoin the deferred worklist. A changed pattern tree
validates each body's lookup dependencies rather than restarting the declaration
phase. Bodies that mix eager and on-demand references save the settled subset with
its source ordinals. If the declaration graph and source inputs still validate,
the next build restores that subset and keeps the remaining references on demand.
If the body match needs to run again, its previously eager references still resolve
before inference. This preserves valid body trees for later
function-value queries and keeps lexical bindings available to validation and
inference. `cached_body_resolution_references_skipped` counts the early
resolver visits bypassed by this replay. `classification_parameters_reused` and
`classification_units_invalidated` expose classification reuse and cascading
invalidation. Query and dependency-unit counters separate reused graph metadata
from work performed for the edit; `classification_ms` measures the stage. Pattern-tree
keys combine active definition contributions independent of insertion order;
removing and readding the same definition restores its earlier key.

Declared-constraint source identities are built once per actual declaration target
during a constraint pass. Element, variable-reference and number-rule targets have
separate keys. Source-path components are indexed on demand, and line-occurrence
indexes visit only the queried line's owning scope. Persistent identity bytes are
unchanged, including duplicate declaration ordinals. The
`constraint_identity_computations`, `constraint_identity_cache_hits`,
`constraint_identity_sections_indexed` and `constraint_identity_lines_indexed`
counters expose this work.

Variable ownership has separate persistent products after expression expansion.
Queries are partitioned by spelling and lexical function boundary. A declared
global reader joins the ancestor domains it can reach before ownership is
computed, preserving capture checks for nested functions. Products record scope
identities, definition ordinals and reference-group ordinals rather than pointers.
Named scope metadata and relative declaration/reference ordering identify each
input; changing a literal value need not change that binding result.
Completed products survive a later failure and an intervening earlier-stage
failure. A completed binding stage retires queries that no longer exist.

Unchanged ordinary bodies can retain their binding-input fingerprint through
the source-body and resolution products, declaration environment, configuration,
precedence and nonexecution-source observations. Other domains check their named
scope inputs directly. Receiver lowering fixes the source scope tree before its
identity index is shared by binding replay, capture validation and the frontend
snapshot. Data-call preparation changes expressions and initializers without
changing that tree.
`binding_units_evaluated`, `binding_units_reused`, `binding_inputs_reused` and
`binding_references_classified` distinguish ownership analysis from input reuse.
`binding_references_rebound` and `binding_groups_materialized` count the live
references and variables still recreated by this frontend. Cached ownership does
not yet eliminate that reconstruction. `binding_ms`, `binding_input_ms`,
`binding_lookup_ms`, `binding_evaluation_ms` and `binding_record_ms` separate the
stage cost from its cache and analysis costs.

Matcher input literals are encoded as hex byte sequences so non-ASCII punctuation
substrings remain portable. Their records belong to classification units rather
than a program-wide literal set. `cached_body_selection_ms` measures early selection.
Unchanged references replay saved precedence-pass keys when their first-pass
keys and precedence families still match. If the final indexed tree changed,
the cache compares the changed paths' required literals against each
owning function before replay; a potentially affected function rematches.
Changes that alter precedence rules or participating families also rematch. A precedence
rebuild never carries replay keys into a later pass.
An edit confined to eligible unread function bodies can stop after pattern
resolution and validation. This includes flex bodies: absence of a native
instantiation alone does not prove that inference did not consume a body.
Recorded inference reads, constraint probes, callable queries and the dependency
closure of retained IR keep consumed bodies active, including reads from rejected
trials and compile-time-only calls. Only owners represented in the logical source
stream enter the inactive source mask; a generated accessor with no source body
cannot mask an input. Exposed functions and owners containing nested definitions
remain outside this path.
An unchanged inactive body with no remaining implicit-parameter candidates can
skip resolution even when its pattern begins with a word used by other calls;
its declaration cannot change through body-driven parameter promotion.
The cache compares declarations and all source text outside those bodies. It
compares the current preinference diagnostics with their saved records and
reuses later warnings when their source files were not edited; pending scope-rule
warnings still prevent this path.
For inline functions, the source projection masks the mapped body span while retaining
the declaration on the same physical line.
It refreshes body and resolved-match fingerprints for edited inactive functions,
then reuses the prior inferred result and linked objects. Active function edits
traverse type inference again; eligible unchanged instantiations reuse cached summaries.
`type_inference_reused` reports whole-result reuse; `function_body_inference_passes`,
`preinferred_instantiations`, `inference_source_definitions_indexed`,
`ir_generation_ms`, `objects_built` and `link_ms` expose remaining work rather than
counting inherited products as newly restored functions.
Blank and comment-only logical lines do not contribute to function-body fingerprints.
When inference is reused, the saved constraint-probe schedule and class instantiations
remain attached to the next snapshot even if its frontend projection was rebuilt.
A compile-time-folded function may have no emitted LLVM body. When its caller's
LLVM body is reused, the snapshot retains the folded callee as active through
the saved section-dependency graph, even if that callee was not instantiated
again during the current build.

For native builds without debug or execution tracing, the compiler
can import cached generated LLVM bodies of unchanged functions after a code edit at every
optimization level. Generated bodies are saved after target attributes and verification,
before LLVM optimization. The program saves that generated module once. Each optimized
unit stores its bitcode separately for native lowering and object regeneration.
Optimized native builds form units from symbol groups constrained by aliases, COMDATs,
resolvers and block-address users. Each unit records its raw definitions, referenced
declaration interfaces and module environment. Unchanged units restore bitcode with its
ThinLTO summary without cloning the module again. Changed inputs run the ThinLTO pre-link
pipeline before summary construction, so import decisions use simplified body sizes.
The combined ThinLTO index supplies
optimization cache keys that include imported callees, linkage decisions and target
configuration. A changed callee therefore reoptimizes affected importing units. The
backend uses at most two workers, bounded by the available physical cores, and
stores optimized bitcode and a separate summary of each unit's
definitions and references. The native emitter follows these summaries from the
original exported roots. It omits units whose callers were fully inlined, without
combining their LLVM modules or lowering their bodies. Unit preparation keeps
link-once definitions available to other units; the root decision still uses the
original linkage. References use target symbol names, including references from
module assembly. Imported bodies that native code can still refer to contribute
their dependencies; unused imports do not keep other units live.

Each live optimized unit's bitcode and target configuration identify its native
object query. An unchanged optimized result skips native lowering even when its
input had to be optimized again. A missing object can be regenerated from that
unit's bitcode. If that bitcode was also evicted, only demanded units reenter the
optimizer. Object keys identify the emitted bytes, so an unchanged native result
can stop invalidation before linking.

`ir_generation_ms`, `generated_ir_snapshot_ms`, `optimization_input_ms`,
`optimization_index_ms`, `optimization_backend_ms`, `native_reachability_ms`, and
`native_unit_ms` separate these costs. `optimization_input_units_built`,
`optimization_input_units_reused`, `optimization_units_built`, and
`optimization_units_reused` expose input and optimization reuse.
Input preparation also reports `optimization_interface_ms` for declaration and
environment projection, `optimization_symbol_ms` for definition dependencies,
`optimization_input_check_ms` for input validation and loading, and
`optimization_input_build_ms` for constructing and simplifying changed inputs.
Index construction still visits the input set on active edits. `native_functions` counts function
definitions in live units; `native_functions_lowered` counts those handed to native
code generation. `native_unreachable_units` counts optimized units that need no
native object.
The compiler compares
each function body separately, so changing one function does not invalidate its
unchanged neighbors in the same file. A newly added or removed ordinary function
does not invalidate an existing function when its own declaration, body, and
resolved reference matches are unchanged. The cache compares nonfunction
declarations and executable source outside ordinary function bodies separately;
changed overloads invalidate functions whose resolved matches change. Calls to other generated functions form a
reuse closure: every cached callee must also be unchanged. Cached functions that
read mutable globals are linked to the current globals only when their LLVM types
and initializers match. Class layouts use structural LLVM structs so
cached function imports do not renumber type identities or invalidate unrelated
object partitions. Reused function IR
retains the native libraries required by external calls, so a caller edit cannot
drop a link dependency.
Inference effects retain the global declarations accessed by each concrete call,
including accesses reached through callees. Cached facts restore these declaration
identities alongside writes and address provenance. Callers therefore validate
global types before accepting IR whose dependency closure reads those globals,
even when the caller has no direct global reference. Local parameters with the
same name do not change the identity of a callee's global declaration.
Referenced callback code also contributes IR dependencies without being executed
by the referencing function. If its globals are not materialized yet, IR validation
queries the current global type inputs before accepting the saved closure. This
proof is evaluated at most once per concrete IR query. Existing globals still
require matching LLVM types, linkage, and initializers. `cached_ir_global_input_checks`
and `cached_ir_global_input_hits` count these deferred checks and successful proofs.
Dependency reachability handles recursive call cycles; an unchanged cycle remains
reusable when none of its reachable functions changed. The compiler scans each
cached function's LLVM dependencies once per build, including references in
global initializers. The `cached_ir_dependency_scans` and
`cached_ir_dependency_hits` counters track that work. Internal function names
include the stable definition identity, concrete argument layouts, and the
destination of compile-time type arguments. Exported callable names keep their
ABI spelling.
Callable wrappers participate in the same IR reuse protocol as specialized
functions. A wrapper can retain its body when the target's interface is stable
and its implementation is rebuilt. Reused callers and new code therefore refer
to one wrapper address for a callable; importing a second internal definition
would change function-pointer equality.
Successful native builds persist direct section dependencies from resolved matches
and inferred call selections, with reverse edges for invalidation. When the next
build has the same matching environment, an edited section marks only its reverse
reachable callers dirty; a preinferred section with an unchanged interface stops
that propagation. Inference variants restored from cache carry their prior call
dependencies forward, while newly inferred variants capture current calls.
Imported LLVM functions retain their prior variant dependencies when their bodies
were not re-inferred.
Source-match edges are separate products from inferred selections and reads. Their
producer version includes the owning unit's body layout and its native-match,
expanded-reference and scoped source-reference product identities. The root's layout
covers its own scopes rather than requiring an authored definition-body record.
Semantic source scopes stop at nested declarations and independently emitted bodies,
including retain/release. The `source_match_units` map in the matcher projection
publishes their reference products; classification retains its broader owner view.
Inference fingerprints
read these same matching products and compiled declarations independently of native
emission. A flex or class source unit therefore retains its lookup dependencies,
and adding an overload below an unchanged forwarding flex invalidates its cached
native callers. An unchanged encoded body retains these edges without constructing its
references; a missing or changed product demands only that owner's match result.
Failed constraint snapshots retain the same source-match products independently
of ordinary typed inference. Repairing a constraint can consume those newer
matches without reconstructing unrelated bodies from an older native snapshot.
Section reads record direct dependencies. Trial ancestors follow the recorded
callee edges, so fresh and retained callee inference produce the same section
dependency view. Constraint-probe observations retain their own read closure.
`matched_dependency_facts_reused`, `matched_dependency_facts_captured`, and
`matched_dependency_owners_demanded` report this graph work separately.

When a body edit preserves its inferred interface, the compiler can reuse the
entry point's inference and IR. This checks the top-level execution source,
matching environment, typed constraints, class layouts, diagnostics, and the
cached entry's LLVM dependency closure. Entry replay restores its global types
for the ordinary exposed-function and lifecycle inference passes. Cached class
layouts that constraint reuse did not restore can be installed after the entry's
dependencies validate, provided current class declarations and committed layouts
agree. Imported entry IR also supplies globals that exposed functions reference.
The `root_execution_reused` counter records when the entry was imported.
Lifecycle discovery also follows each preinferred function whose body will be
generated. These bodies can require managed cleanup when the entry IR is reused.

Global type outputs retain independently validated entry-prefix queries. A prefix
records its actual source, positive/failed lookup, callee, value and external
global-type reads, together with class facts at that checkpoint. Globals produced
inside the prefix are outputs of its execution proof. They do not become circular
external inputs merely because a store also observes its target's type. A worklist
can restore proved outputs and preinfer changed readers before checking the whole
entry. These types are provisional until entry reuse succeeds; ordinary entry
inference receives the original types if that proof fails. Knowing an older type
alone never validates a producer. The current prefix source proof can still cover
the entire unchanged entry; this is not statement-level incremental execution.
`global_type_producers_captured`, `global_type_producers_checked` and
`global_type_producers_restored` expose the work.

Entry preparation extends compatible class-instance prefixes transactionally.
Existing indices and layouts must agree; referenced class cycles are reserved
before field decoding, and request collisions reject reuse. Failed restoration
rolls back appended instances and requests. Cached entry globals are bound to their
actual LLVM declarations before replacement code generation. Managed globals keep
the saved initialization-flag identity, so regenerated writers and reused entry
code use the same storage.

The graph follows instantiated replacement bodies, caller bodies, static loop
iterations, and data expressions, including compile-time-only callable queries.
A callable lookup records its spelling, source visibility, visible candidates,
and the sections or declared constraint probes that read it. Inference records
the lookup even when a conversion or grouping trial is rejected. An empty
candidate set is a dependency, so adding a visible definition can invalidate
the earlier rejection. A definition local to another file leaves the lookup
valid. A conversion probe also records the body it tested, so changing that
body can make a previously rejected conversion applicable. Deleted sections
propagate invalidation through their saved reverse edges. The
`callable_lookups_checked` and `callable_lookups_changed` counters measure
validation after a pattern tree edit. Rejected trials and restored constraints
keep the bodies they read active across edited builds, even when those bodies
have no emitted IR.
The graph speeds preinference and codegen
eligibility checks; section parsing and resolution still rebuild their state.
Inference dependencies are also recorded per concrete instantiation. A unit retains
the fingerprints of the source and compiled signatures it consumed, the exact
callee instantiations it read, and callable lookup candidate fingerprints. Rejected
trials contribute their reads even when they leave no selected call expression.
Compile-time evaluation records body reads for the caller and each active pure
value computation, so a nested callee edit invalidates cached observed values.
Storage scopes identify observations within a process and survive key refinement;
the persisted graph uses section paths and final concrete keys. Discarded trials'
observations are projected into their callers. Cycle checks commit a reusable result
only after the entire reachable cycle has been checked.
Within a compiler process, dependency checks share per-query proof nodes. Reading
a callee interface or observed value records the query's consumer, including reads
which later reject a proof. Accepting new inference products invalidates their
recorded transitive consumers instead of clearing unrelated positive proofs.
Consumer traversal handles cycles and is demand-driven; it does not rebuild a
whole reverse index after each acceptance. The dependency records being checked
remain persistent across processes; these memoized validity proofs belong to the
current inferred context. `inference_query_checks`, `inference_query_units_checked`,
`inference_query_proof_hits`, `inference_query_proofs_invalidated`,
`inference_query_proofs_retained` and `inference_query_consumer_edges_visited`
count actual work. With statistics enabled, `inference_query_check_ms` and
`inference_query_invalidation_ms` measure checking and invalidation separately.
Retention is counted per invalidation event; successive events can retain the
same proof again. Unit-check counts expose actual reevaluation separately.
Disabled timing probes perform no clock reads.
Aggregate dependency units are captured only when a retained output's dependency
closure requests them. Unchanged units retain their records. Source input fingerprints
are computed once after declared constraints and signature templates are finalized,
and shared by reuse checks and persistence. `inference_unit_inputs_computed` and
`inference_unit_input_ms` expose that work; `inference_units_captured`,
`inference_units_reused`, `inference_aggregate_units_captured`, and
`inference_aggregate_units_reused` distinguish new and retained dependency records.
With `--incremental-stats`, `dependency_graph_ms` includes successful and failed
dependency-product publication. The setup, sections, reverse, units and lookups
subphase timings are disjoint. Matched-dependency timing overlaps sections;
unit capture, normalization and global propagation are nested within units.
Section visits, normalized units and global dependency-edge visits count actual
work, including repeated edge visits during propagation. Skipped publication
reports zero work. These scoped probes read no clocks when statistics are disabled.
Source-only section dependency records can retain their previous outputs when
current matched edges are equal and no inferred variants, reads or lookups contribute.
Main execution retains its separate inference proof. An unused edit can leave its
producer pending until a consumer needs the graph; that consumer validates the new
matches before considering record reuse. `dependency_graph_source_only_sections_reused`
counts these retained records within `dependency_graph_entries_reused`.
The interface comparison captures only the instantiation just preinferred.
Other variants, including unchanged variants of that same function, retain their
summaries and generated IR independently. The same encoder produces
the final persistent summaries. `preinfer_summary_sections_captured` and
`preinfer_summary_instantiations_captured` count this comparison work separately
from successful preinference requests.
Preinference restores a saved variant's argument types only after its dependency
unit requires reevaluation. A stable callee interface can therefore preserve a
caller before decoding its arguments. `preinfer_argument_variants_decoded` counts
these restoration attempts.
Inference summaries are immutable records for individual concrete variants.
A small manifest stores each record's content hash and reuse eligibility flags.
Only a variant consumed by preinference or ordinary inference loads its record;
retaining other variants does not expand their types or observed values.
Each record interns its structural types, including nested class layouts,
array elements, and callback signatures. Loading restores the identities used
by inference validation and summary keys. A discarded trial captures its concrete
variant directly. Publication compares its complete facts with prior records for
that invocation before interning types and encoding a new summary. Diagnostics
and the selected body have independent references.
`inference_summary_units_loaded`, `inference_summary_units_encoded`, and
`inference_summary_units_written` expose this work, with
`inference_summary_load_ms` and `inference_summary_encode_ms` timings.
Records can be evicted independently: a missing demanded record runs ordinary
inference, and an unvisited missing record is removed from the next snapshot.
Missing value observations invalidate their dependency units and callers, so
retained IR cannot outlive the observations used to validate future edits.
Availability is recorded before dependency validation. A record disappearing
after that observation reports an error, as with other concurrent payload eviction.
Instantiation keys include portable compile-time arguments as well as argument
types. Scalar values preserve their exact representation; type and constraint
values preserve their properties and referenced class layouts. Function values
name their source section, exact definition and signature path, and inferred
argument and return types. These identities also support fixed function-valued
arguments. Summary manifests retain the referenced inference units even when
they have no native body or observed return values.
Decoding interns symbolic references in a transaction, then restores their
complete inference facts before committing the reachable graph. Cyclic value
tables therefore never run ordinary inference against partly restored effects.
A cache miss rolls back the whole transaction, and trial journals include every
indirectly restored target. Runtime lifecycle discovery materializes a referenced
body only when reusable native IR is unavailable, using its inferred argument
types and compile-time parameter values (including deferred callback receivers).
That traversal includes selected calls inside restored bodies: a symbolic type
fact alone does not satisfy their executable dependency. Each runtime instantiation
is prepared once. A shared runtime-constant query distinguishes inference observations
from values whose runtime inputs cannot change. It follows captured and flex bindings,
fixed parameters and explicit pure intrinsic inputs; mutable storage does not qualify.
Only those constant pure calls omit the executable demand, while preserving argument
evaluation, managed temporaries and their effects. Type-valued calls consume argument
types independently of runtime values.
`function_body_inference_passes`
counts actual function-body inference, including this materialization work.
Summaries restore
parameter input and output types, constant bindings, and compile-time requirements.
Preinference recreates those bindings before inferring a requested variant.
Pure calls with known arguments can reuse their summaries and observed values
without loading an executable body. Typed executable bodies are separate immutable
records, loaded only when a new argument must be evaluated or reusable native IR
is unavailable. Loading one retains its selected overloads, concrete callees,
bindings, expanded sections, static-loop bodies, control-flow outcomes, memory
diagnostic descriptors, and source identities. Source-template edges bind to the
current parse context; graph-owned expressions share a context-owned arena.
Source anchors use owning sections and expression text rather than physical line
numbers, so preceding comments do not detach a body from its declarations.
Logical storage scopes are interned as a graph. Invocations name their parent,
call site, and iteration once; root scopes share the body's type and value tables.
Nested bodies therefore do not repeat their entire scope ancestry or concrete
argument layouts. Captured argument expressions retain their binding frames and
reconstruct process-local identities when loaded.
Source references use local tables as well: sections, definitions, declarations,
source lines, and matcher nodes are stored once per body. Ranges and source
expression edges contain table indices instead of repeated source paths.
Canonical source edges and lexical declaration identities share one index built
at the resolved-pattern boundary, before inference mutates borrowed expressions.
Compact parent and child edges preserve the same view for encoding and restoration;
portable descriptors are materialized only when requested. Trial snapshots reuse
this index. `inference_source_index_builds`, `inference_source_expressions_indexed`,
`inference_source_expressions_encoded`, `inference_source_expression_lookups`, and
`inference_source_index_ms` expose construction and actual descriptor work.
Each concrete instantiation retains its canonical storage scope independently of
its optional executable body. Fact restoration, diagnostic publication, value-read
tracking and dependency capture use that scope without cloning source expressions.
Ordinary calls and callable requests check reusable facts and native IR before
materializing a source body. A new compile-time input loads the saved typed body;
ordinary inference clones source only when no reusable executable body is available.
Lifecycle discovery visits typed bodies when present and retains the native
dependency closure for reused functions. `source_function_body_clones`,
`source_body_clones`, `source_body_expressions_cloned` and `source_body_clone_ms`
expose the remaining source-template materialization work separately from typed
body loading and inference.
Class layouts needed by a typed body or inference facts have separate immutable
records. Restoration validates the current declaration and existing layout prefix,
reserves the complete dependency closure, and fills recursive fields before
committing. Unrelated classes are not loaded. Fact and body restoration use one
transaction, including referenced function values and trial journals.
Body type records refer to those validated layouts by class and instantiation index;
they do not repeat a recursive layout proof for every pointer or type reference.
Class records retain the inputs of completed instantiation requests, including
bound types, constant values, and constructor argument types. Restoration rebuilds
the request memo with current-process identities after restoring layouts. This
prevents a repeated request from constructing a duplicate mutually recursive
layout cycle with different indices. Request insertions participate in both
restoration rollback and rejected inference trials. A class record with request
inputs that the persistent value codec cannot represent is ineligible for replay.
A missing demanded body runs ordinary inference; an unavailable class or callee
rolls back the restoration. Previously validated observations still consumed by
cached callers remain attached when a body is loaded or re-inferred.
`inference_bodies_loaded`, `inference_bodies_encoded`, `inference_bodies_written`,
`inference_body_load_ms`, and `inference_body_encode_ms` distinguish this work
from actual body inference. `inference_classes_loaded`, `inference_classes_restored`,
and `inference_classes_written` expose layout work. Updating observed values retains
the existing body record; editing a body does not rewrite its unchanged interface
record.
`inference_body_encode_ms` includes constructing the graph records as well as
serializing and saving them. `inference_body_capture_ms` measures graph construction
within that total; it is not an additional stage cost.
Typed body persistence follows its consumers. A pure function producing a value
keeps its body for future argument evaluations. Any inferred function without
native IR keeps a body for its first runtime materialization. Other functions
retain their native IR and inference facts without serializing an unused AST.
Class-layout references belong to the inference facts independently of a body
record. Once an impure function acquires native IR, the next snapshot retires
its former body reference. Valid body-query records remain eligible after their
last current caller is removed, so reintroducing a call can reuse the earlier
computation while its source and dependency inputs remain unchanged.
Interface comparison reevaluates previously observed argument sets. Runtime
callers depend on the callee's inferred types and effects; compile-time consumers
also retain fingerprints of the particular arguments and result they read.
These fingerprints are frozen when the observation is made, before a rejected
trial can discard the compiler objects used by a function-valued argument.
Portable observed values are stored once in the callee's summary instead of
being duplicated into every caller. A changed result
therefore invalidates its consumers while another argument's unchanged result can
preserve its callers. Nested pure execution records these reads for the function
performing the computation. `value_dependency_queries_checked` and
`value_dependency_queries_reused` count comparisons against freshly checked
results. Unknown or nonportable results retain a body dependency, so an interface
comparison cannot silently validate an observation it cannot represent.
When an unchanged cached body is loaded or inferred to evaluate a new argument, it retains
previously validated observations still consumed by cached callers. The saved
completeness flag describes those observations, rather than all possible inputs.
`preinfer_pure_values_checked` counts the observed calls checked for this comparison.
Retained summaries keep their dependency variants even when their bodies are not
visited and they have no native function. A later query reuses the result together
with the dependencies needed to invalidate it.
Value-state records retain their completeness markers even when no observed value
could be serialized and no native body was emitted. Dropping that marker could
incorrectly validate an old caller after a later edit. Unused prior summaries
without value state or retained native IR are removed.
The graph payload stores section paths once and indexes forward, reverse, and
per-instantiation edges by path number. Concrete keys and source fingerprint versions
also have shared tables, so repeated dependencies do not duplicate their hashes.
Loading retains the compact encoding alongside its semantic graph. Capture records
whether forward edges, reverse edges and instantiation lists changed. Publication
reuses those encoded columns and the path table when the ordered path identities
are unchanged; adding or removing an identity rebuilds every path-indexed column.
Matched-input rows retain their encoding when their version and indexed dependencies
match. Inference-unit rows are compared against the current shared key/source tables
and retained in place when all encoded fields agree. Rebuilding the dictionaries in
canonical order avoids accumulating obsolete entries. New observations, shifted
key IDs, changed values and path additions/removals still rebuild affected rows.
The codec lives in `incrementalGraphCodec.cpp` and has direct roundtrip/edit coverage.
This avoids reconstructing equal JSON rows; it still visits current dictionaries
and compares inference fields. It does not make graph capture or whole-payload
CBOR serialization incremental.
The retained encoding and change markers are process-local producer state, not
additional persisted graph fields. `graph_encoding_columns_reused`,
`graph_encoding_columns_built`, `graph_encoding_records_built` and
`graph_encoding_records_reused` report actual
conversion work at native graph publication.
Variants whose compile-time arguments
cannot form an inference-summary key store the union of their selected edges
under the reserved `*` variant key. Importing their IR retains those edges, so
successive edits do not invalidate unrelated callers. A reused inference or IR
variant without its saved edges is an internal inconsistency.
Loading it restores the same graph used
by the dependency checks while avoiding repeated long path strings in the cache.
Section cache identities use source URI, normalized header, section type, and a
same-identity sibling ordinal. Inserting a different definition before an existing
function leaves that function's identity and cached inference or IR intact.
Declaration fingerprints include each resolved pattern element's classification.
When a body edit removes the last use of an implicit parameter, the changed
declaration invalidates saved caller matches even though its spelling is unchanged.
When adding or changing a declaration prevents whole-program declaration reuse,
unchanged top-level functions can still reuse their saved declaration entries.
This checks their body and header, syntax configuration, scope rules, and the
required literals of paths changed in the initial and final indexed
pattern trees. Functions that declare root globals also require the same root
binding positions; other functions cannot bind those globals. The whole-program
declaration fingerprint includes new entries.
When the declaration and surrounding source projections are stable, an edited
build carries resolved-match fingerprints forward for unchanged function bodies
and recomputes fingerprints for edited bodies or changed matching environments.
Edited bodies retain a fingerprint
per reference and the matcher dependency key that produced it. A reference with
the same key after a later edit reuses its fingerprint; changed references are
fingerprinted again. The function fingerprint is assembled from those reference
fingerprints, so a later overload addition can still compare the edited body.
Precedence matcher-key replay compares the current matcher tree and a compact
signature of precedence-bearing declarations with their saved versions. When
both agree, it carries forward the saved full precedence fingerprint. A rule
edit recomputes the full fingerprint before any saved final matcher key is used.
If an added literal pattern cannot occur in any precedence-bearing declaration
or its rule text, the saved fingerprint also remains valid; wildcard changes
still trigger the full check.
If top-level execution changes but its global declarations keep the same names
and locations, directly declared functions also retain their resolved-match
fingerprints. Their inference and generated code still follow the ordinary
dependency checks for changed global values.
When only top-level execution changes, the all-function projection first compares
function-body digests, indexed pattern-tree signatures, precedence, global declaration
identity, and source with top-level execution masked. If those inputs agree, it
retains saved declaration and match fingerprints and refreshes only source views
that include execution. The reuse count is reported by `projection_top_level_sections_reused`.
These source projections use the configured comment scanner and ignore blank
lines and trailing whitespace, so a comment-only build does not invalidate the
next executable edit.
Each file's projection also stores its source digest and the section-mask
fingerprint. Temporary masks use arrays indexed by physical source line, retaining
separate spans for mixed declaration/body lines without allocating tree nodes for
each line. An edited build reuses the projection of an unchanged imported file
when both fingerprints match. `--incremental-stats` reports reused and scanned
source projections; semantic compatibility compares the projected text digest,
so a comment insertion does not invalidate the next executable edit.

For active edits, the native cache also persists inference summaries for functions
with concrete runtime argument and return types, including class pointers.
Managed `retain` and `release` bodies use the same concrete-unit summaries and
dependency checks. An unrelated edit reuses their inference and IR; editing one
lifecycle body invalidates that unit, while a changed owner layout invalidates
the corresponding typed lifecycle instantiations.
An enclosing unit fingerprints the declarations of separately generated child
units, rather than their executable bodies. A lifecycle body edit therefore
leaves its class's layout-source input unchanged; adding or removing a lifecycle
declaration still changes that input.
A pure function returning a value reuses its summary when its call arguments are not all
known at compile time. A call with known arguments uses a saved return value when
available; otherwise it restores the typed body for compile-time evaluation.
An unavailable body is inferred normally.
For a pure function, the cache also stores scalar return values by scalar argument
values together with the query's complete global input proof. Observations from
different input contexts are not merged. A repeated
known-argument call can use that value without reinferring the body; a new
argument evaluates the retained typed body normally. Nested callee
body reads remain dependencies of the observed value.
Reading a named global declaration also records its initializing entry execution.
This happens before pure evaluation can discover a constant value, so provider
calls, declaration arguments and compile-time control flow remain dependencies
when the reader's source and the global's structural type stay unchanged.
An absent execution scope means a source read; an engaged scope with a null
storage identity means entry execution. Pure evaluation preserves that distinction
when forwarding dependency reads.
Summaries record return address provenance and storage-parameter relationships, plus
writes, known constants, address provenance, and address escapes for global variables.
Storage origins retain their lexical declaration and logical invocation across compiler
processes. Ordinary invocation identities include the owning function and its typed
instantiation key. Flex invocations add their parent invocation, source expression,
and argument-pack iteration. Body recreation retains the ordinary invocation's storage
scope. Source-expression identities ignore comment lines and preceding unrelated
statements, so moving an unchanged invocation preserves its cached effects.
Type-constraint probe identities also follow their declaring section and source
declaration. Moving later declarations after an earlier statement is removed preserves
their probe schedule and inferred constraint values.
Typed conversion instantiations participate in inference-summary and LLVM IR reuse.
An interface-stable conversion body edit can retain its callers. Existing conversion
body reads participate in the constraint dependency graph. Added conversions also
invalidate constraint probes whose earlier selection could change.
Class type identities include every reachable instantiation's field types. Each layout
is visited once per root, in discovery order, so shared and recursive graphs do not
expand into nested copies. A changed layout prevents reuse. Each concrete unit records portable declaration identities and
structural type fingerprints for the globals its inference observed. Unrelated
global type changes do not invalidate that unit. Source fingerprints also retain
only the global binding names declared by that executable scope and its active
children, including absent declarations. Adding or removing an unrelated name
does not invalidate every global reader. Reads are separate query products,
so trial rollback removes execution effects while retaining dependencies, including
reads that produced an error or rejected a conversion. Restored facts retain those
reads for the next snapshot. Global access effects inherited from a callee do not
become direct query reads by its caller. Each unit stores `direct_global_inputs`
separately from its transitive `global_inputs` proof. Discarded scopes without an
independent portable unit contribute their direct reads to the enclosing query.
The unit graph propagates global inputs through callee
and value dependencies to a fixed point, including recursive and aggregate units.
An unavailable or conflicting type context cannot validate a cached query.
Saving an otherwise source-eligible query retains its original input proof even
when an early error leaves the current globals untyped. Demand validates that proof
against the current inputs; snapshot retention does not replace it with the failed
build's incomplete context. Attaching an older executable body to new facts also
requires the older body's input proof to match.
Global writes, known constants and taken addresses also use declaration identities,
so a caller parameter with the same name cannot hide a callee's global effect.
Native reuse checks each referenced function's inputs against its native dependency
record, even when a newer failed compilation supplied the semantic facts. These
checks also cover callbacks and compile-time decisions which leave no mutable
global reference in the resulting LLVM body.
`global_input_definitions_indexed` counts the shared global index entries;
`global_type_input_reads_recorded` counts distinct scope/declaration observations.
`global_type_inputs_captured`, `global_type_inputs_checked`, and
`global_type_input_fingerprints_computed` expose the dependency work. Saving a unit
without global inputs does not scan the program's global types. A summary
is reused only if its source body, compiled pattern declarations, observed concrete
dependencies and its cached IR closure are unchanged. Other instantiations still
run ordinary inference. Each concrete unit also retains a diagnostic product with
unit-relative inference traces, configured message identities, quick fixes and
source anchors. Restoring its facts restores that product without publishing it;
the selected call supplies its current outer trace. Shared publication identities
prevent enclosing products and repeated calls from emitting a warning twice.
A selected diagnostic is retained before display-level duplicate suppression,
so every typed instantiation and enclosing unit has its own product even if
another call displayed that warning first. Entry execution has a separate
observation product, captured before exposed-function and lifecycle validation;
replaying entry IR publishes only that product. Later validation retains its
own demand and publication order.
A warning in one function therefore does not exclude other functions in the same
file from inference reuse. Functions imported from cached IR count as active when
deciding whether an edited body can be ignored. This prevents a later callee edit
from reusing the preceding build's type inference and executable.
An edit to top-level executable code can retain global-reading function summaries
when those functions and their dependencies are unchanged. Replay compares the
current inferred global types; IR import separately compares the emitted global
types and initializers. The changed top-level body is inferred and generated.

Every concrete summary retains the invoked definition and ordered argument names,
rather than recovering them from one authored pattern path. Its invocation proof
also includes the compiled declaration, including inferred parameter constraints.
A changed declaration requires ordinary call selection before old argument bindings
can be used again. Given restorable
concrete argument types and execution effects, the compiler can infer
affected instantiations in dependency order.
It compares every instantiation's return type and execution effects with the prior
summary. An equivalent interface stops invalidation at that instantiation: higher callers
retain their inference summaries and LLVM bodies, while the function is generated
anew and linked to them. A changed interface continues through callers until an
equivalent interface is found or the entry point is reached. This path compares
inferred results rather than guessing from edited source text.
Speculative requests from the previous executable are needed only when the entry's
own inputs permit replay. When those inputs changed, ordinary entry inference
demands its current concrete calls and refreshes their dependencies. It does not
pre-infer obsolete variants or functions whose last call was removed.
Completed ordinary trials also publish concrete queries for subsequent demands,
including queries which existed in the previous executable.
Their body snapshots are captured before grouping rollback removes trial values,
preserving finalized literal values and other inferred expression constants.
When their input proof still matches, another grouping trial restores those facts
instead of inferring the variant again. Existing native variants use the same
interface comparisons as explicit probes to invalidate or preserve their callers.
Restoring an already available invocation checks the grouping and ambiguity results published for that scope. A checked layout also satisfies a query that required the same unchecked layout.
Queries inside an active probe can refresh completed dependencies without starting
another speculative probe. Native replacement bodies are activated after entry and
exposed-function inference, outside grouping rollback. Lifecycle discovery consumes
new replacements as its worklist grows. New pure argument observations retain the
original typed-body artifact rather than serializing that unchanged body again.
When no body artifact has been published, the first retained query captures its
available typed body even if that body existed before the rejected trial.
Only bodies queued for native replacement retain a one-shot transfer beyond their
probe. Activation consumes those records and releases the remaining transfers.
Requests decoded before entry inference retain their argument identities for native
activation. Those identities precede the entry's rollback scopes; requests decoded
inside entry trials are materialized again after those scopes have finished.

Restored instantiations identify the immutable product supplying their facts and
selected dependencies. That product can come from an earlier process or from a
query computed during the current build. Trial rollback restores the product
identity with the instantiation; dependency capture consumes the selected edges
of that exact producer instead of assuming they exist in the previous snapshot.
`inference_instantiations_reused` counts restoration from previous-build facts;
`inference_products_restored_current_build` counts restoration of freshly computed
products. The latter does not claim that their original inference was skipped.
All products frozen by one trial rollback share a class snapshot because its table
remains unchanged until that capture finishes. Separate rollback batches have
separate class snapshots. Native incremental compilation maintains one storage-origin
index as scopes are created, refined and rolled back. Logical aliases retain the
first ordered origin. `inference_storage_indices_built` counts this index and
`inference_storage_origins_indexed` counts its origin updates, without rescanning
all prior scopes for each rollback batch.
`inference_class_states_captured` counts class table
captures within these immutable query snapshots, including the final build snapshot.
Each captured class retains its artifact reference alongside its raw state. Bodies
and facts share that reference without copying the class tables or repeating a deep
artifact lookup. `inference_class_record_requests` counts artifact lookups, and
`inference_class_record_ms` measures their lookup, encoding and storage work; those
timings can overlap body capture and are not an additional stage cost.
Class-dependency collection and layout restoration share the summary codec's type
traversal. Their read-only mode visits the same type references without creating
replacement JSON records or copying unrelated inference facts. Encoding and decoding
retain the same representation and reference order.
Typed expression snapshots use positional records and store their field names once
per body for inspection tools. Source and pattern references are memoized within
each body. Completed record arrays move into the snapshot without copying the
whole expression graph. A probe can transfer a freshly encoded body directly to
its reader while also retaining the disk artifact. `inference_body_transfers`
counts those transfers, which skip a file read and JSON parse. Unconsumed body
records are released when the probe finishes.
Each body also interns its compile-time values. Scalar keys retain the value's
variant and exact bits, including floating-point signed zero and NaN payloads.
Repeated type, constraint and capture values share their encoded record; readers
still materialize independent mutable value objects. `inference_body_values_encoded`
counts distinct records and `inference_body_value_references` counts their uses.
Concrete callees are interned per body as well, so repeated calls do not rebuild
the callee's argument identities and dependency key. Their references use the
body's shared instantiation table. `inference_body_instantiations_encoded` and
`inference_body_instantiation_references` count distinct records and their uses.

Preinference holds diagnostics relative to the concrete unit's logical storage
scope. Its publication and duplicate-suppression state stays speculative. A
selected call adds its current outer inference trace and queues those diagnostics
through the same grouping transaction as ordinary inference. Shared publication
identities prevent repeated calls or enclosing units from publishing the same
emission twice. Removing the last call leaves its speculative diagnostics
unpublished. Callable validation inherits its caller's pending diagnostic queue,
ambiguity-detection setting and trace; a committed function-value trial therefore
retains warnings from the selected body. A unit that produces a new diagnostic
keeps its callers dependent until their calling context is checked. Removing a
diagnostic has the same requirement. Invalidation stops only when both the
inference interface and the relative diagnostic product remain equivalent.
Matching return types alone do not establish an equivalent result. A separate caller
chain supplies diagnostic ancestry; the local expression stack identifies the
expression currently being inferred. Return-type reuse requires a valid
instantiation, so failed exposed-unit inference is retried at its actual
validation request. `preinferred_diagnostics_deferred` counts unit-relative
records, and `deferred_inference_diagnostics_published` counts actual emissions.
`inference_diagnostic_units_restored` and `inference_diagnostic_records_restored`
count loaded unit products and records, including the entry observation.

At O0, native emission divides the generated IR
into independently linkable LLVM components keyed by stable symbol names. Independent
functions do not share hash buckets; a changed function does not lower unrelated
functions merely because their names hash to the same number. Local symbols receive a stable
program namespace and hidden external linkage. Aliases, resolvers, COMDAT groups, and
block-address users remain together. The native dependency snapshot records each
partition's definitions and referenced declaration interfaces, including attributes,
metadata and named types. Reused function IR retains its symbol dependencies. Global
initializers and module settings are fingerprinted separately. An unchanged partition
reuses its object before cloning or printing its IR; only affected or evicted units
construct a partition module. `native_partition_modules_built`,
`native_partition_modules_skipped`, `native_function_dependencies_reused`, and
`native_dependency_ms` expose this work. The native snapshot is a separate cache payload
loaded only when native partition processing is required.
Constructing a changed native partition or ThinLTO input copies only its owned
definitions. LLVM value remapping materializes referenced declaration interfaces
on demand, including dependencies in attributes and metadata. Cycles are handled
by declaring selected definitions before cloning bodies and initializers. Aliases,
indirect functions, block addresses, COMDAT groups and module metadata retain
their existing ownership. Unrelated declarations are never copied into the unit.
`native_partition_definitions_cloned`, `native_partition_declarations_cloned`,
`optimization_input_definitions_cloned` and `optimization_input_declarations_cloned`
count these actual allocations; a reused unit contributes zero.
Interned string literals use content-derived names and hidden ODR linkage, with
COMDAT selection on supported targets, so importing cached bodies preserves the
same literal objects instead of introducing renamed duplicates.
Each affected O0 partition's complete IR and target
configuration identify its object cache entry; code changes, changed declarations,
inlined callees, globals and debug metadata are reflected in that identity. Unchanged
objects are reused. The linker receives multiple object paths through a response file.
If the ordered object keys and required libraries are unchanged,
and the existing executable still matches the recorded output digest, an edited build
skips linking. Native library names use a shared sorted order for ordinary linking
and incremental capture, so discovery and restoration order do not alter linker
inputs. An unchanged, comment-only, or message-only configuration build also
skips linking while that output identity matches. This is native partition reuse, matcher query reuse, the unused-body
fast path, function IR reuse, and inference-summary reuse. The last two paths skip
inference and code generation for eligible unchanged functions during active edits.
The program cache records its ordered object keys. An unchanged or
comment-only build with a missing or changed output links those cached objects directly
without parsing or splitting the LLVM IR. If an object was evicted, the saved IR
regenerates the missing unit or O0 partition before linking. The cache tracks DynLex source,
compiler, and output identities; changes made solely to native linker inputs are
outside its invalidation model.
After an executable edit, a successful frontend and code generation pass whose
LLVM IR is identical to the prior result also reuses the cached object keys, and links
only if the required libraries or output identity differ.
This still validates the edited source and updates diagnostics and matcher data.

Cache entries carry BLAKE3 integrity checks and are published with atomic rename.
Loading a program manifest retains immutable file snapshots for its payloads.
Later stages decode those retained snapshots rather than reopening their paths,
so concurrent cache eviction cannot invalidate an active build. Single-entry
lookups also open and retain the file before reading its contents.
Windows eviction uses POSIX file disposition to remove the name while existing
mappings retain the payload. Managed global storage follows the LLVM definitions
that replace its temporary declarations during cached IR linking.
Invalid entries and I/O failures are explicit errors. Linking uses private temporary
copies so cache eviction cannot remove linker inputs. Entries are limited to 256 MiB;
the disk cache is trimmed to 512 MiB after a build. A checkpoint records the
total logical size of published entries. The compiler stages entry bytes before
taking the publication lock, then accounts for replacements and removals while
holding the lock. Cache readers continue to own their immutable snapshots.
When the checkpoint matches the directory and stays within the budget,
finalization skips entry enumeration. Initial accounting, a changed directory,
an interrupted publication or an over-budget total uses a full scan.
When the total exceeds 512 MiB, eviction reduces it to 508 MiB or less so
subsequent small publications can reuse the checkpoint.

# LSP Interaction

Import and observation graphs use the source's canonical file identity; their
consumers retain the client's main-document URI. Editor snapshots share that
identity across symlinks, directory junctions and Windows short path spellings.
Equivalent open aliases must provide the same content for a compilation.
Cursor queries normalize the requested identity once, and source mappings,
tokens, symbols and completions compare the source's stored canonical path.
Authored display URIs remain available independently of semantic identity.
Document reads use the current provider for known imported files, including when
semantic contexts are reused or an unrelated import is incomplete.

The language server retains semantic contexts per main document and analysis
profile. A new analysis request reloads configuration and validates actual source
observations, including failed import lookups, content, canonical identity and
internal-library classification. If those source inputs and non-message syntax
identities are unchanged, it updates configured diagnostic messages, related notes
and quick-fix titles without repeating compilation. Native and editor builds share
the filesystem observation implementation and diagnostic provenance. Configuration
lookup dependencies include missing candidates, so opening a nearer configuration
or closing an unsaved document refreshes its consumers.

A successful editor context also survives comment and trailing-whitespace edits
when configured lexical code remains identical on every physical source line.
The proof compares the importer's immutable source snapshots, not a live provider
that may now prefer an editor buffer over disk. It validates current source
characters through the importer's shared validator, retains missing/shadowing
lookup checks, and requires unchanged syntax and source identity. Semantic ranges
keep their original coordinates; comment tokens read the current editor document.
Edits which move executable lines still reconstruct the ordinary current-source
context. This boundary adds no disk products or extra user setting.

Tooling also retains the native parser's unresolved expression and definition
products, including temporary type-constraint syntax. Parser inputs and the
current builtin/project non-message syntax identity select reusable products.
Restoration creates ordinary nodes, references and bindings at current ranges;
matching and inference determine their current meaning. A failed analysis keeps
its used syntax plus one last complete set; success prunes earlier entries.
The trace reports actual expression parses, reused expressions and definitions,
reused temporary expressions (a subset of expression reuse), and encoded syntax
bytes. This cache adds no disk product or configuration option.

Ordinary source edits reconstruct a current-source context and reuse the native
matcher's positive and failed lookup products through compiler hooks. The same
candidate, binding, precedence and configuration fingerprints validate those
results; restored matches bind to the current tree and source ranges. Each profile
retains the committed match keys and encoded results directly in memory. A failed analysis
keeps its used queries and the last successful product set, without accumulating
historical failed queries. The next successful analysis prunes that earlier set.
Temporary hooks are detached before publishing the context. Source preparation,
classification and type inference still run through the ordinary tooling pipeline.
The existing LSP trace option reports evaluated/reused contexts, actual matcher
computations and hits, and retained encoded matcher bytes through log messages.
The actual WebAssembly host API can be checked with
`node scripts/test_web_lsp.mjs build-web/dynlex_web.js` after building that target.

When hovering over an expression, the already-evaluated compile-time value and type are shown.
The source occurrence maps to its inferred expression in the selected callable
instance. Repeated uses of one variable can have different values, including an
explicitly unknown value after runtime input. Hover and semantic constant markers
read these occurrence-specific facts; they never borrow an earlier known value
from another use of that binding. Signature parameters use their instance's
parameter facts because their declarations are outside executable expressions.
Nested definitions form independent instance boundaries.

Compiler ranges and source slices use UTF-8 byte offsets. Editor-facing APIs use
UTF-16 columns: incoming edits and cursor positions convert to bytes, and outgoing
ranges, semantic tokens, web diagnostics, and execution traces convert back.
Normalized semantic tokens map each authored source slice separately. Formatted literal text and braces receive string annotations, while embedded expressions keep their own tokens.
Source files share line indexing; the semantic token encoder is shared by the
language server and tagged-token inspection tools.
Constant-variable modifiers index direct source-expression facts on their first
query within a semantic-token request. Reference and definition lookups share
that index and retain their distinct reference identities. Instantiation and
constant-parameter values continue to use the owning scope. A later request
builds its index against the current compilation context.
Configuration message validation accepts the same arbitrary identifiers, nested
variants and quoted empty values as the compiler loader. Message completions read
the current builtin configuration through the editor filesystem, independently
of a partially written project configuration. Both message names and variant
names come from that data.

Document symbols combine the authored ranges of their opening line, own code,
and descendant sections. Anonymous execution and branch sections contribute to
the enclosing symbol's extent; named nested definitions also remain child symbols.
