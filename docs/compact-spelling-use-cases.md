# 100 DynLex syntax sugar use cases

Each row compares a current DynLex spelling with a proposal that a programmer new to DynLex can read in context. Aim for shorter expressions while keeping the words and spaces that make them read naturally. A command names what it changes or where its result goes. Assignments and returns take value phrases or conditions. Familiar domain notation such as `3D`, `M16`, and `Base64` can appear inside either form. The current column uses the shortest readable equivalent form found in the cited context. A few rows use ordinary patterns that can be declared today to show the exact spelling boundary. Those rows say so. Where a current library already provides the proposed shortening, the comparison uses that shorter baseline or drops the case.

Examples use characters available on a standard keyboard. In particular, area and volume use `m2` and `m3`. A line break in a table cell shows a source line break. Most entries omit indentation for readability. Some examples use local names for inputs and omit enclosing code so both sides can be compared on the same terms. New library aliases use ordinary pattern declarations. The compact and declaration examples identify where compilation needs a new rule.

Approval and implementation are tracked separately for each case. A checked implementation box means the proposed spelling has an executable example or a shipped library pattern.

## Compact spellings and values

| # | Approved | Implemented | Use case | Current | Proposed | Source and distinction |
|---|---|---|---|---|---|---|
| 1 | [x] | [x] | Dimension count | `a 3 D view` | `a 3d view` | [BIM views][views] already label this a 3D view. The spaced comparison uses an ordinary declared pattern. The proposal captures the integer, so `1d`, `2d`, and `3d` share one rule. Exact aliases already work. |
| 2 | [x] | [x] | Dimensions separated by x | `a 2 x 2 matrix` | `a 2x2 matrix` | The spaced form works with an ordinary `x` pattern. The shipped [matrix library][matrix] spells it `by`. The same compact rule covers pixel dimensions and three-axis grids. |
| 3 | [x] | [x] | Dimensions with a shared unit | `300 x 500 mm` | `300x500mm` | One rule for beam sections and window openings. The unit applies to both dimensions. [BIM opening and beam sizes][showcase] use the compact dimensions as labels and pass the dimensions separately in code. The comparison shows the spaced ordinary-pattern form. |
| 4 | [x] | [x] | Ordinal | `the item at 2 in values` | `the 3rd item in values` | The existing fixture uses a zero-based list lookup. An ordinal rule can validate `rd` and delegate to that getter with index 2. [Argument pack forwarding fixture][forwarding] |
| 5 | [ ] | [ ] | Scalar with a unit | `45 deg`<br>`4 m2` | Keep the current spelling. | **Declined.** Keep a space between a standalone quantity and its unit. [BIM hatches][hatch] [BIM schedules][schedule] |
| 6 | [x] | [x] | Compare with a numeric tolerance | `the absolute value of (area - 9.0) < 1e-9` | `area is less than 1e-9 away from 9.0` | Preserves a strict tolerance check. The room schedule checks a computed floor area this way. [Room schedule fixture][rooms] |
| 7 | [x] | [x] | Metric thread designation | `an M 16 bolt` | `an M16 bolt` | The spaced form can be declared with an ordinary pattern. The compact form captures the diameter in actual designations such as `M12` and `M16`. [Fastener properties][fastener] |
| 8 | [ ] | [ ] | Hexadecimal number | `18446744073709551615` | `"FFFFFFFFFFFFFFFF" in hex` | **Revised.** The phrase parses the quoted hexadecimal digits into the same unsigned integer. The radix is explicit in words and the example is five characters longer. [Wide literal fixture][wide] |
| 9 | [ ] | [ ] | Pack three colour channels | `the bim packed colour red, green and blue` | `red, green and blue as rgb color` | **Revised.** Match exactly three channels in a single value position. Parentheses around the full RGB expression make it one item in a surrounding list. A standalone `blue as rgb color` can keep its own conversion. [BIM canvas][canvas] |
| 10 | [ ] | [ ] | Render a runtime frame rate with its unit | `formatted "{rate} fps"` | Keep the current spelling. | **Declined.** Interpolation already covers frame rates and other units. [Frame status caption][fps] [String formatting][string] |

The RGB case works with two ordinary patterns today. A three-channel pattern matches the assignment `set color to red, green and blue as rgb color`. A scalar conversion can separately match `blue as rgb color`. In a surrounding list, `append (red, green and blue as rgb color) to colors` marks the entire colour expression as one item. The parentheses matter because the comma and `and` can otherwise belong to the outer list.

A declaration opts into compact spelling by placing its fixed words directly next to the numeric captures.
One rule can handle any dimension count in a view label. A shared `mm` unit belongs to the whole dimension
pair, so the surrounding pattern can use both counts in millimeters.

```dynlex
the dimension count of a {fixed integer:dimensions}[d|D] view means: dimensions
the width of a {fixed integer:width}[x]{fixed integer:height}[mm] opening means: width
the thread diameter of an [M]{fixed integer:diameter} bolt means: diameter
```

Import `lib/matrix.dl` for `a 2x2 matrix` and `lib/ordinal.dl` for `the 21st item in values`.

## Declarations

| # | Approved | Implemented | Use case | Current | Proposed | Source and distinction |
|---|---|---|---|---|---|---|
| 11 | [x] | [x] | Class fields directly under the header | `class point:`<br>`members: x, y` | `class point:`<br>`x, y` | A one-pattern header and inline `members:` both work today. [Class fixture][members] |
| 12 | [x] | [x] | Inline value function | `to get the default span:`<br>&nbsp;&nbsp;&nbsp;&nbsp;`return 1.0` | `to get the default span: return 1.0` | `to get` already supplies `execute:`. This proposal also allows its body on the header line. [Camera value functions][camera] [Shorthand rules][stages] |
| 13 | [x] | [x] | Declare a callable condition | `to get {floating-point number:value} is finite:`<br>&nbsp;&nbsp;&nbsp;&nbsp;`return (value - value) = 0.0` | `whether {floating-point number:value} is finite: return (value - value) = 0.0` | The declaration guarantees a boolean result. The pattern `value is finite` can be called or referred to as a function. [Finite-number predicate][std] |
| 14 | [ ] | [ ] | Use `means:` for replacements | `flex function read the file at path:`<br>`replacement:` | `read the file at path means:` | **Revised.** Let `means:` introduce the same replacement body, inline or indented, for actions and values. The body determines whether the pattern produces a value. The read action still publishes its result as the subject. [File read][io] |
| 15 | [ ] | [ ] | Use `means:` for an indented replacement | `function formatted {arguments:parts}:`<br>`replacement:` | `formatted {arguments:parts} means:` | **Covered by case 14.** The formatting declaration already expands as a flex because it has `replacement:`. Case 14 lets the same body use `means:`. Current `means:` requires an inline expression. [Formatted pack implementation][string] |
| 16 | [ ] | [ ] | Implicit `execute:` body | `function {integer:item} is positive:`<br>`execute: return item > 0` | `function {integer:item} is positive:`<br>`return item > 0` | This is the general default-body proposal. A plain `function` currently rejects direct statements under its header. `to get` already supplies `execute:` implicitly. [C string conversion][string] [Shorthand rules][stages] |
| 17 | [ ] | [ ] | Class member types shared by several names | `members: left as integer, right as integer` | `members: left and right as integer` | **Revised.** The type clause applies to both fields. [Inline members fixture][inline] |
| 18 | [ ] | [ ] | Set the default number width for a file | `in this file, by default:`<br>&nbsp;&nbsp;&nbsp;&nbsp;`numbers are 32 bit` | `numbers in this file are 32 bits by default` | **Revised.** The block already sets a file-wide default. The proposed spelling keeps `by default`, whose documented behavior lets explicit widths win silently. A current compiler issue applies the default to `integer` before composing `64 bit integer`, so that explicit type phrase can fail under a 32-bit default. [Number scope rules][scoperules] [Vulkan constants][vulkanconstants] |
| 19 | [ ] | [ ] | Reuse a named group of precedence targets | `before: $ + $, $ - $, $ * $, $ / $` | `before: basic arithmetic` | **Revised.** A named group would list the same explicit patterns once and reuse them across declarations. The resolver still matches full patterns, including operand slots. [Arithmetic precedence][vector] |
| 20 | [x] | [x] | Declare a flex condition | `{string:text} is empty means: text's length = 0` | `{string:text} is empty when: text's length = 0` | The flex expands at the call site and its expression must produce a boolean. [Empty-string predicate][string] |

For precedence, a library could give a repeated list of full patterns a name. The declaration and its use would look like this:

```dl
precedence group basic arithmetic: $ + $, $ - $, $ * $, $ / $
```

`before: basic arithmetic` would expand to the four listed patterns. The group supplies the argument positions and the literal words or symbols. The compiler uses those declarations to build the same precedence relationships it builds today.

### Implicit execute bodies and conditions

If a declaration uses `execute:` as its primary body, put its executable statements directly under the header. A statement on the header line starts the same body where inline bodies are supported. Normalize both spellings to an ordinary `execute:` section before matching and inference. For example, an implicit conversion could read:

```dl
implicitly convert {C string:value}:
    return the string form of value
```

Declaration metadata such as `globals:` and `before:` stays at the declaration level. An explicit body selects its own form, and combining it with a direct body should produce a diagnostic. Class fields and lifecycle hooks, caller-context replacements, and declarative `body:` and `value:` sections follow their own body rules.

For a named condition, propose **`whether`**. It uses the implicit `execute:` body and adds a boolean return contract. The words after `whether` form the callable pattern:

```dl
whether {integer:x} is positive: return x > 0
```

Use the ordinary function-reference spelling `the function named "$ is positive"` to pass the same condition to the list filter. A `whether` body must return a boolean on every reachable path.

For a flex condition, propose **`when:`** as a declaration suffix with the same shape as `means:`. The expression expands at the call site and must produce a boolean.

```dl
x is positive when: x > 0
```

With either declaration, callers use the pattern itself:

```dl
if count is positive:
    print line count
```

## Guards and outcomes

| # | Approved | Implemented | Use case | Current | Proposed | Source and distinction |
|---|---|---|---|---|---|---|
| 21 | [x] | [x] | Negate a compound bound test | `if not (0 <= position < length):` | `unless 0 <= position < length:` | The list check tests both bounds. At call sites `values lacks an item at position` already gives the named inverse. [List bounds][list] |
| 22 | [x] | [x] | Return a value on a guard | `if count = 0: return an empty sequence of kind` | `return an empty sequence of kind if count = 0` | A conditional return with no else arm. [Sequence construction][sequence] |
| 23 | [ ] | [ ] | Propagate a failed lookup result | `if nameResult failed: return nameResult` | `return nameResult if nameResult failed` | **Covered by case 22.** `nameResult` is the result of extracting the filename. It holds a success flag and either the text or an error. The path library currently calls this record `filename`. [Path suffix and stem][paths] |
| 24 | [x] | [x] | Require a value to be positive | `require condition (scale > 0) reporting "A font raster scale must be positive"` | `require scale > 0 reporting "A font raster scale must be positive"` | For an ordered range, name the invalid case directly. `if first > last: fail with "Preparing font characters requires an ordered range"` keeps the original requirement. [Font scale][fontscale] [Font preparation][font] |
| 25 | [x] | [x] | Default arm of a match | `default:` | `else:` | Gives `match` the same fallback word as `if`. [Switch fixture][switch] |
| 26 | [x] | [x] | Reject a scalar JSON value | `node is neither a JSON object nor a JSON array` | `node is not a JSON container` | The baseline already uses the shipped predicate instead of separate object and array tests. [JSON container check][json] |
| 27 | [ ] | [ ] | Test the end of a read | `reading reached the end of file` | `reading reached the end` | **Revised.** Reads the end-of-file flag of the completed read. [File chunk result][io] |
| 28 | [x] | [x] | Guard on the most recent action result | `write contents to the file at path`<br>`if it failed:` | `write contents to the file at path`<br>`on failure:` | `lib/operation.dl` supplies this shorthand for `if it failed:`. Filesystem I/O imports it. Other result types can import it and provide their own `failed` predicate. [Workspace edit application][editapply] |
| 29 | [x] | [x] | Check that a lookup found an entry | `entry was found` | `entry exists` | Uses the result record's presence flag, independently of whether the lookup itself succeeded. [Workspace edit checks][editapply] |
| 30 | [ ] | [ ] | Print a result's message | `print action's error message` | `print action` | **Revised.** Add a string conversion for a result type whose display text is its message. The same conversion serves both `print action` and `print line action`. [File action fields][io] [Print patterns][string] |

`on failure:` follows the current subject `it`. File actions and path lookups can already define their own `failed` predicates, so they can both use the same guard.

For message printing, an ordinary string conversion can supply the text to both print patterns:

```dl
the string form of {file action:action} means: action's error message
```

## Loops and traversal

| # | Approved | Implemented | Use case | Current | Proposed | Source and distinction |
|---|---|---|---|---|---|---|
| 31 | [x] | [x] | Step through a loop by a fixed amount | `set cursor to 0`<br>`while cursor + 2 < the length of corners:`<br>`add 3 to cursor` | `loop cursor from 0 to (the length of corners - 2) in steps of 3:` | Visits the start of each complete triangle. The upper bound is exclusive. [IFC point traversal][ifcpoints] |
| 32 | [x] | [x] | Loop until a condition holds | `while character != 0:` | `until character = 0:` | The C string length loop searches for the terminating zero. [C string length][string] |
| 33 | [x] | [x] | Count down through zero | `loop index from start down through 0:` | `count index down from start to 0:` | The loop includes zero, and `index` names the counter. [Standard descending loop][std] |
| 34 | [x] | [x] | Traverse collection in reverse | `loop index from (the length of values - 1) down through 0:`<br>`set item to the item at index in values` | `for each item in values backwards:` | Binds items in reverse without exposing a counter. [Sequence destruction][sequence] |
| 35 | [ ] | [ ] | Walk the edges of a closed polygon | `for each first at i in corners:`<br>`set second to the item at ((i + 1) mod count) in corners` | `for each polygon edge from first to second around corners:` | **Revised.** Each corner connects to the next. With four corners the edges are `(0, 1)`, `(1, 2)`, `(2, 3)`, and `(3, 0)`. [Polygon clipping][canvas] |
| 36 | [ ] | [ ] | Consume hex characters two at a time | `while (cursor + 1) < the length of hex:`<br>`add 2 to cursor` | `for each character pair in hex as high and low:` | **Revised.** Reads disjoint pairs `(0, 1)`, `(2, 3)`, `(4, 5)`, and so on. The DWG reader leaves a final unpaired character unconsumed. [DWG hex handling][dwg] |
| 37 | [ ] | [ ] | Continue walking while the parser state is valid | `while position < the length of value and not the failure of state:` | `while position < the length of value and state is still valid:` | **Revised.** The parser-state predicate is true while its failure flag is clear. The position bound still controls when traversal is complete. [Workspace edit parser][editparse] |
| 38 | [x] | [x] | Iterate matching items | `for each item in values:`<br>`if item is valid:` | `for each item in values that is valid:` | The loop uses the item type's `is valid` predicate. [Connection perforations][connections] |
| 39 | [x] | [x] | Count occurrences in text | `set occurrences and reader to 0`<br>`while reader + the length of original <= the length of text:`<br>`if text has original at offset reader:`<br>`increment occurrences`<br>`add the length of original to reader`<br>`else: increment reader` | `set occurrences to the number of times original occurs in text` | Counts nonoverlapping exact matches. The replacement code uses this count to allocate the output buffer. [Text replacement pass][text] |
| 40 | [ ] | [ ] | Advance past a matched separator | `add the length of separator to cursor` | Keep the current spelling. | **Deferred.** The split loop already checks that the separator fits and matches at `cursor`. A shorthand should advance exactly to the end of that verified match. A standalone command would have to check the text again, so the existing addition fits this case. [Text splitting][text] [Substring match][string] |

For a counted loop, keep `loop count times:`. The word `times` tells a new reader what `count` measures.

### Repeat a single command

- [x] Approved
- [x] Implemented

`add 1 to x twice` runs the command twice in sequence. `add 1 to x 5 times` is the single-line spelling of this counted loop.

```dynlex
loop 5 times:
    add 1 to x
```

The standard library patterns take a command and evaluate the count once before the first repetition. A count of zero or less skips the command. The suffix binds to the nearest command, so `set x to 1 and add 10 to x twice` leaves `x` at 21. When the first command accepts grouped destinations, parentheses mark where that command ends, as in `(add 1 to x) and add 10 to x twice`. Repetition uses the same rules for `it` as a counted loop. Use an indented loop body for several commands.

`once`, `twice`, `thrice`, and `5 times` are all repetition counts. Command suffixes such as `move forward thrice` come with `lib/std.dl`. Import `lib/repetition.dl` to use the standalone words as values, for example in `"ha" repeated thrice` from the text library. This keeps variable names such as `twice` available in projects that use the command suffixes.

A pattern can capture the same value with `{repetition count:repetitions}` and read its integer with `repetitions's count`.

```dynlex
import lib/repetition.dl

whether {integer:actual} jumps match {repetition count:repetitions}:
    return actual = repetitions's count

print line 3 jumps match thrice
```

## Collections

| # | Approved | Implemented | Use case | Current | Proposed | Source and distinction |
|---|---|---|---|---|---|---|
| 41 | [ ] | [ ] | List literal with multiple items | `set values to a list containing first`<br>`append second and third to values` | `set values to a list containing first, second and third` | The single-item constructor and grouped append already exist. The proposal extends the constructor to multiple items. [List library][list] [Collection fixture][forwarding] |
| 42 | [ ] | [ ] | Select the second-to-last item | `the item at (the length of ends - 2) in ends` | `the second-to-last item in ends` | The undo history reads the previous end offset to find the start of the latest edit. [Undo history][history] |
| 43 | [ ] | [ ] | Append all items from another list | `for each point in outerRing: append point to profileCorners` | `append every item in outerRing to profileCorners` | Appends the elements of a runtime list in order. Existing grouped append takes an argument pack. [List append][list] [Scene profile assembly][scene] |
| 44 | [ ] | [ ] | Filter into a new list | `for each value in values:`<br>`if @intrinsic("invoke", test, value): append value to result` | `set result to the items in values that pass the test` | Calls the predicate stored in `test` on each value, and collects passing values in order. [BIM group member filtering][groups] [Typed callbacks][callbacks] |
| 45 | [ ] | [ ] | Collect a derived value for every input | `for each spot in positions:`<br>`append (a cad vector2 with x spot's x and y spot's y) to flat` | `set flat to positions projected onto the plan` | The scene makes a new list by taking only x and y from each position. The result still has the same order as the input. [Plan projection in the scene][scene] |
| 46 | [ ] | [ ] | Ask whether any item passes a test | `for each item in values:`<br>`if @intrinsic("invoke", test, item): return true`<br>`return false` | `return whether any item in values passes the test` | Stops at the first positive result. An empty list produces false. [Sequence membership loop][sequence] [Typed callbacks][callbacks] |
| 47 | [ ] | [ ] | Find the index of the first item that passes a test | `for each item at index in values:`<br>`if @intrinsic("invoke", test, item): return index`<br>`return -1` | `return the index of the first item in values that passes the test` | Preserves the zero-based index and returns -1 when no item passes. [List index search][list] [Typed callbacks][callbacks] |
| 48 | [ ] | [ ] | Remove and read the last item | `remove the last item from values and set item to it` | `remove the last item from values into item` | The command removes the item and writes it to the named destination. [List removal][list] |
| 49 | [ ] | [ ] | Store at a list position | `replace item at index position in values with replacement` | `set the item at position in values to replacement` | Uses the existing checked write with a zero-based position. [List replacement][list] |
| 50 | [ ] | [ ] | Transfer the items of a list to a sequence | `a sequence taking the items from values` | `a sequence taking over values' items` | The items move to the new sequence. The list itself stays allocated and becomes empty. [Sequence transfer][sequence] |

## Records, references, and storage

| # | Approved | Implemented | Use case | Current | Proposed | Source and distinction |
|---|---|---|---|---|---|---|
| 51 | [x] | [x] | Construct a record by named fields | `@intrinsic("construct", a bim layer record, "brick" as string, 0.1)` | `a bim layer record with material "brick" and thickness 0.1` | The typed material field can use the existing implicit conversion from a C string. The field names identify the meaning of each argument. [Layer construction][layers] [String conversion][string] |
| 52 | [ ] | [ ] | Copy a record with changed fields | `set result to camera`<br>`set result's span to 1.0`<br>`set result's target to the cad zero vector3` | `set result to camera with a span of 1.0 and a target of the cad zero vector3` | **Revised.** Keep the copy-and-update behavior and find a shorter phrase. [Analytic camera fitting][camera] |
| 53 | [x] | [x] | Update multiple fields on one receiver | `set values' length and values' capacity to 0` | `set the length and capacity of values to 0` | Both `set the length and capacity of values to 0` and `set value's length and capacity to 0` share one receiver. [Sequence builder reset][sequence] |
| 54 | [x] | [x] | Swap two values | `set swap to copyStart`<br>`set copyStart to copyFinish`<br>`set copyFinish to swap` | `swap copyStart and copyFinish` | Preserves both old values before the assignments. [BIM copy direction][swap] |
| 55 | [x] | [x] | Write a typed null pointer | `0 as pointer to kind` | `a null kind pointer` | For example, `set x to a null person pointer` gives `x` a null value with the person pointer type. [Empty sequence constructor][sequence] |
| 56 | [x] | [x] | Point a variable at a field | `set link to the address of (link's next)` | `point link at link's next` | Sets the pointer to the address of the field. Used while walking a pipeline list. [Pipeline list traversal][pipeline] |
| 57 | [x] | [x] | Allocate slots with the same initial value | `storage for count slots initialized with value` | `storage for count copies of value` | Keeps the existing initialized allocation and ownership. [Array storage][array] |
| 58 | [x] | [x] | Release a range of initialized values | `for each slot at index in values:`<br>`destroy the value at data + index` | `destroy the first count items in data` | Destroys the specified elements in order. This step precedes resetting the list length in `clear`. [List clear][list] |
| 59 | [ ] | [ ] | Reallocate a typed buffer | `the checked allocation from data resized to count items of kind` | `data resized to count items` or `data resized to count kind's` | **Revised.** Infer the element type from typed storage, or name the kind explicitly. Preserve checked allocation and ownership. [Checked allocation][std] |
| 60 | [x] | [x] | Publish a value from a caller-context replacement | `set the subject to the UTF-8 code point starting in text at byte offset` | `publish the UTF-8 code point starting in text at byte offset` | Publishes a computed outcome with the existing subject lifetime. [UTF-8 decode action][unicode] |

A named constructor can be declared next to its class. The declared pattern identifies each argument and
keeps the normal type checks and implicit conversions.

```dynlex
to get a bim layer record with [material] {string:material} and [thickness] {floating-point number:thickness}:
    return @intrinsic("construct", a bim layer record, material, thickness)
```

## Text construction and editing

| # | Approved | Implemented | Use case | Current | Proposed | Source and distinction |
|---|---|---|---|---|---|---|
| 61 | [x] | [x] | Create a DynLex string from a C literal | `"brick" as string` | `string "brick"` | Both `string` and `the string` prefixes work with an ordinary typed pattern. The cast baseline is shorter than `the string form of "brick"`. [String conversion][string] |
| 62 | [ ] | [ ] | Search text ignoring case | `(the lowercase form of row's name) contains wanted` | `row's name contains wanted ignoring case` | **Revised.** The current lowercase operation folds ASCII letters. The proposed wording uses Unicode simple case folding, which also handles case pairs such as accented letters. [ASCII lowercase][text] [Unicode search][unicodesearch] [BIM type manager][typemanager] |
| 63 | [ ] | [ ] | Slice a string by byte positions | `the substring of text from start spanning (finish - start) bytes` | Needs a clearer spelling. | **Revised.** The current form gives a start offset and a length in bytes. An endpoint spelling needs to make it clear that the slice stops before `finish`. [Text trimming][text] [Path basename and suffix][paths] |
| 64 | [x] | [x] | Split text into whitespace-delimited words | `the whitespace words in text` | `text split into words` | Keeps the existing treatment of whitespace and empty words. [Whitespace tokenization][textscan] |
| 65 | [x] | [x] | Get the JSON-escaped form of text | `the escaped JSON form of text` | `text escaped for JSON` | Produces a value with the existing JSON escaping and quote handling. [JSON string escaping][json] |
| 66 | [x] | [x] | Replace text in place | `set text to text with original replaced by replacement` | `replace original with replacement in text` | The command writes the result back to `text`. The existing value expression remains `text with original replaced by replacement`. [Text replacement][text] [IFCX export][ifcxescape] |
| 67 | [x] | [x] | Repeat text in place | `set x to x repeated count times` | `repeat x count times` | The command writes back to `x`. Repetition preserves every character, including spaces, and rejects negative counts. [Text repetition][text] |
| 68 | [x] | [x] | Count the decimal digits in a number | `the count of decimal digits in value` | `the number of digits in value` | Counts decimal digits and leaves out the sign. String formatting uses this count to size buffers. [Decimal digit count][string] |
| 69 | [x] | [x] | Split text into lines | `text split at "\n"` | `the lines in text` | Splits on line feeds and preserves empty parts, as in the current settings reader. [BIM settings file reader][settings] |
| 70 | [ ] | [ ] | Recognize a CRLF line ending at an offset | `input has "\r\n" at offset cursor` | `input has "\r\n" at cursor` | **Revised.** Keep the literal byte sequence visible. The shipped pattern spells out `at offset cursor`, where `cursor` is a byte offset. [Substring match][string] [JSON-RPC header parsing][framing] |

`string "content"` is a value phrase. `repeat x 2 times` is a command that changes `x`:

```dl
set x to the string "hello " and repeat x 2 times
```

The space in `"hello "` is part of the input. The command duplicates the exact string, so `x` becomes `"hello hello "`.

## Parsing and bytes

| # | Approved | Implemented | Use case | Current | Proposed | Source and distinction |
|---|---|---|---|---|---|---|
| 71 | [x] | [x] | Test the whole string against a regular expression | `text matches the regular expression described by pattern` | `text matches the regex in pattern` | Uses full-match semantics, including validation of the regular expression. [Regex library][regex] |
| 72 | [x] | [x] | Find the next occurrence of text | `the index of fragment in text starting at start` | `the next index of fragment in text from start` | Returns a byte index or the existing missing sentinel. Includes `start` in the search. [Text search primitive][text] |
| 73 | [x] | [x] | Select a JSON member by key | `the JSON member named key in document` | `the JSON member for key in document` | Keeps the existing lookup result and ownership. [JSON member getter][json] |
| 74 | [x] | [x] | Test the presence of a YAML entry | `node has YAML entry named name` | `node has an entry named name` | The node type supplies the YAML context. The check tests presence, including entries without a scalar value. [YAML mapping access][yaml] |
| 75 | [x] | [x] | Decode Base64 into a destination | `set result to the Base64 decoding of source` | `decode source from Base64 into result` | The command writes the full decode result, including success, decoded bytes, and any error offset. [Base64 patterns][base64] |
| 76 | [x] | [x] | Get the URL-safe Base64 form of text | `the Base64 URL form of source` | `source as URL-safe Base64` | Uses the existing URL-safe alphabet and its unpadded form. [Base64 patterns][base64] |
| 77 | [ ] | [ ] | Lowercase an ASCII character | `the lowercase ASCII character corresponding to value` | `the ASCII lowercase character for value` | ASCII identifies the byte operation. It lowercases bytes for `A` through `Z` and leaves other bytes alone. [ASCII character patterns][text] |
| 78 | [ ] | [ ] | Read a UTF-8 code point at a byte boundary | `the UTF-8 code point starting in text at byte offset` | `the UTF-8 code point at byte offset in text` | A code point is a numbered position in Unicode. For example, `A` is code point 65. An encoded code point takes one to four UTF-8 bytes. The result also carries decoder status and byte offsets. [UTF-8 decoding][unicode] |
| 79 | [x] | [x] | Find the line number for a byte offset | `the line number at byte offset offset in index` | `the line number for byte offset in index` | Uses the existing line index and numbering. [Text line index][unicode] |
| 80 | [x] | [x] | Get text encoded as UTF-16 | `the UTF-16 encoding of text` | `text encoded as UTF-16` | Produces the same UTF-16 representation for native callers. [UTF-16 export][unicode] |

`decode source from Base64 into result` is a command. For a value on the right of an assignment, the current spelling is `set result to the Base64 decoding of source`.

The Unicode result classes generate field getters such as `the error byte offset of result` and
`result's error byte offset`. The `succeeded` and `failed` patterns each use typed alternatives for the
four result classes. The [Unicode integration fixture][unicodefixture] exercises both predicates and
the generated getters.

## Numbers, math, and types

| # | Approved | Implemented | Use case | Current | Proposed | Source and distinction |
|---|---|---|---|---|---|---|
| 81 | [x] | [x] | Name a floating-point type by width | `32 bit floating-point` | `a 32-bit float` | The term names the same concrete 32-bit floating-point type. [Primitive type patterns][std] |
| 82 | [x] | [x] | Compute a rounded quotient of decimal magnitudes | `the rounded decimal quotient of numerator by denominator` | `the rounded quotient of numerator by denominator` | The input types identify the decimal arithmetic. [Decimal conversion call][decimalbinary] |
| 83 | [ ] | [ ] | Square a number | `offset's x * offset's x` | `offset's x squared` | An ordinary value function can square any numeric expression and evaluate it once. The field example shows one use. [Shader signed distances][shaderart] |
| 84 | [ ] | [ ] | Raise a value to a variable power | `value to the power of exponent` | `value raised to exponent` | The exponent can come from an expression or a variable. [Power pattern][std] |
| 85 | [ ] | [ ] | Select the lower numeric value | `the minimum of left and right` | Keep the current spelling. | **Declined.** `Minimum` names the operation clearly. [Minimum and maximum][std] |
| 86 | [x] | [x] | Get a rounded value | `the rounded value of value` | `value rounded` | Produces the rounded result and preserves the existing rules for halfway values. [Math patterns][std] |
| 87 | [x] | [x] | Limit a value to a range | `value clamped between low and high` | `value limited to low through high` | Produces `low` below the range, `high` above it, and the original value within it. [Clamp patterns][std] |
| 88 | [x] | [x] | Convert an angle from degrees | `degrees * 3.141592653589793 / 180.0` | `degrees in radians` | Produces the converted angle, as needed by the hatch code. [Hatch direction conversion][hatch] |
| 89 | [ ] | [ ] | Get the length of a vector from its components | `the square root of (dx * dx + dy * dy)` | `the length of a vector of dx and dy`<br>`the length of a vector of [dx, dy]` | **Revised.** A vector constructor takes the two components directly or reads them from an array. The existing length function measures the resulting vector. [Vector library][vector] [Canvas magnitude][canvas] |
| 90 | [x] | [x] | Round to the nearest grid step | `(the floor of ((along / 0.05) + 0.5)) * 0.05` | `along rounded to the nearest 0.05` | Takes a positive, finite step and preserves the BIM editor's rounding rule, including ties toward the larger coordinate. [Grid snapping][gridsnap] |

Cases 86–88 can use ordinary library patterns.

## File and application workflows

| # | Approved | Implemented | Use case | Current | Proposed | Source and distinction |
|---|---|---|---|---|---|---|
| 91 | [x] | [x] | Read into a result variable | `read the file at path and set reading to it` | `read the file at path into reading` | Writes the complete read result to `reading` and publishes it as the subject. The same destination rule gives `read up to limit bytes from stream into chunk` for a bounded read. [Workspace file read][editapply] [File search stream read][filesearch] |
| 92 | [x] | [x] | Get the parent of a path | `the parent path of input using style` | `the parent of input using style` | Keeps the lexical path operation and the explicit path style. [Path parent][paths] |
| 93 | [x] | [x] | Find a path relative to a base | `the path from input relative to foundation using style` | `input relative to foundation using style` | The path result still records failure. [Relative paths][paths] |
| 94 | [x] | [x] | Look up a filesystem entry | `the file system entry at path` | `the entry at path` | Preserves the lookup result, including entry type and presence. [Filesystem entry][nativefs] |
| 95 | [x] | [x] | Get the next entry from an open directory | `read the next directory entry from directory` | `read the next entry from directory` | The reader gets one entry from the open directory. [Directory iteration][io] |
| 96 | [x] | [x] | Use a temporary directory for a block | `create a temporary directory and set scratch to it`<br>`remove the filesystem tree at scratch's directory path` | `with a temporary directory as scratch:` | The block works with the creation result and owns the corresponding cleanup. [Temporary directory fixture][temporary] |
| 97 | [x] | [x] | Remove a directory and its descendants | `remove the filesystem tree at path` | `remove the directory tree at path` | Uses the same recursive removal for directories and publishes the operation status. [Filesystem removal][io] |
| 98 | [x] | [x] | Normalize a workspace file URI | `the normalized workspace file URI for input inside root` | `the workspace URI for input inside root` | Keeps both normalization and the workspace boundary check. [Workspace URI handling][uri] |
| 99 | [x] | [x] | Copy text into a string buffer at an offset | `copy label into (the data of buffer) at offset startPlace` | `copy label into buffer at byte startPlace` | The command writes into a writable string buffer at a checked, zero-based byte offset. [IFCX label copy][ifcx] |
| 100 | [x] | [x] | Copy a filesystem entry | `copy the filesystem entry at source to destination` | `copy the entry at source to destination` | Copies the entry and publishes the existing operation status. [Filesystem copy][io] |

`with expression:` evaluates the expression once and exposes its value as `resource` inside the block. The block releases its reference to a managed value at exit, including an early return.

```dynlex
to get the input stream for path:
    open the file at path for streaming reads
    return it

with (the input stream for path):
    read up to limit bytes from resource into chunk
```

`with a temporary directory as scratch:` uses the scoped form internally and gives the body the creation result. Check `scratch failed` to handle creation errors. A successfully created directory is removed at block exit, even if the body saves its path or returns it early. A cleanup failure reports the filesystem error and stops the program.

## Wording decisions

These examples record the design review. The case checkboxes track which examples are available in DynLex today.

| Prefer | Avoid | Reason |
|---|---|---|
| `a 2x2 matrix`, `a 3d view`, `the 21st item in values` | Compact spellings invented for the language alone | Use notation people already type and read in the domain. Ordinals give a position in ordinary language. |
| `45 deg`, `4 m2` | `45deg` or a superscript in the area unit | Keep the space that readers expect and use characters people can type directly. |
| `string "brick"` | `text "brick"` | The type name tells the reader that the value is a DynLex string. |
| `set x to a null person pointer` | `set x to null person pointer` | Keep articles when they make the phrase grammatical. |
| `loop count times:` | `repeat count:` | The header tells the reader what `count` measures. |
| `whether x is positive: return x > 0` or `x is positive when: x > 0` | `to get integer is positive` | The declaration reads as a condition with a named input. |
| `repeat x 2 times` | `set x to repeat "hello " 2 times` | Repetition as a command changes the named variable. An assignment needs a value phrase. |
| `decode source from Base64 into result` | `set result to decode Base64 source` | The command states where the result goes. Use `the Base64 decoding of source` when an expression is needed. |
| `return whether any item in values passes the test` | `return any item in values satisfies accepts` | Name the test and give the condition a natural subject and verb. See case 46 for its status. |
| `if it failed:` or `on failure:` after an action | `if filename failed:` for a filename string | A read or lookup result carries failure. The path or filename identifies the input. |
| `the minimum of left and right` | `the lower of left and right` | The familiar name identifies the operation. |
| `input has "\r\n" at cursor` | A new special-purpose predicate for the same match | Keep the literal bytes and the position in the phrase. The shipped spelling says `at offset cursor` (case 70). |
| `the parent of input using style` and `read the next entry from directory` | Repeating `path` or `directory` in the operation name | The typed operands and surrounding function supply the context. Keep an argument such as `style` when it determines behavior. |
| `with a temporary directory as scratch:` | Repeating setup and cleanup at each exit from the block | The block names the resource and the library handles its lifetime. |

## What the boundary cases tell us

- Use ordinary phrases for library operations and keep lexical rules for source spellings where two or more pieces need to touch. For example, `2x2` needs two integer captures around `x`, but `A2` and `F12` already work as fixed literal names.
- Require the complete compact spelling and an unambiguous split. A numeric run can end at `x` in `2x2`, and an ordinal can use a suffix from a declared vocabulary. A name such as `box2x2` stays whole.
- Keep units and meanings in DynLex. A library can define a spaced unit phrase such as `4 m2` and validate the ordinal suffix in `21th`. A quoted value such as `"FF" in hex` gives the library an exact boundary for the digits.
- Retain the smallest readable current fallback. Use `scale "1:50"` or ordinary numeric arguments in a library that already offers them. Syntax punctuation such as the section colon and the remainder operator needs a separate justification before it can also join a bare value.

## Source references

The baseline comparisons use DynLex at `9fd6bda2` and Open BIM Studio at `733eb1d`. The spaced dimension, matrix, size, unit, and metric thread patterns were checked by compiling them. The case checkboxes record later implementation decisions.

[matrix]: ../lib/matrix.dl
[std]: ../lib/std.dl
[list]: ../lib/list.dl
[sequence]: ../lib/sequence.dl
[string]: ../lib/string.dl
[array]: ../lib/array.dl
[text]: ../lib/text.dl
[unicodesearch]: ../lib/text_search.dl#L23
[unicode]: ../lib/unicode.dl
[unicodefixture]: ../tests/integration/unicode_library/main.dl
[regex]: ../lib/regex.dl
[json]: ../lib/json.dl
[yaml]: ../lib/yaml.dl
[base64]: ../lib/base64.dl
[paths]: ../lib/path_operations.dl
[io]: ../lib/filesystem_io.dl
[nativefs]: ../lib/filesystem_native.dl
[uri]: ../lib/workspace_edit_uri.dl
[stages]: stages.md
[scoperules]: scope_rules.md
[vulkanconstants]: ../lib/vulkan_constants.dl
[members]: ../tests/required/argument_pack_property_assignment/main.dl
[inline]: ../tests/integration/one_line_sections/main.dl
[wide]: ../tests/required/wide_integer_literal/main.dl
[switch]: ../tests/integration/match_otherwise/main.dl
[views]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/views/common/bim_view.dl#L168
[showcase]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/ui/shell/bim_systems_showcase.dl#L40-L44
[hatch]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/materials/bim_hatch.dl#L118-L134
[schedule]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/ui/shell/bim_app_parts.dl#L1558-L1559
[fastener]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/ui/properties/bim_fastener_properties.dl#L12-L21
[canvas]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/viewer/bim_canvas.dl
[camera]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/viewer/analytic_camera.dl#L15-L24
[dwg]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/exchange/dxf_dwg/bim_dwg_bits.dl#L288-L302
[connections]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/elements/connection/bim_connection_geometry.dl#L75-L99
[groups]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/bim/bim_groups.dl#L52-L63
[layers]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/architectural/spaces/tests/area_plans.dl#L21-L26
[forwarding]: ../tests/integration/argument_pack_forwarding/main.dl
[editparse]: ../lib/workspace_edit_parse.dl
[fps]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/ui/panels/bim_view_status.dl#L150-L161
[swap]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/ui/editor/bim_editor_core.dl#L1979-L1981
[ifcx]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/exchange/ifcx/bim_ifcx.dl#L231
[textscan]: ../lib/text_scan.dl
[decimalbinary]: ../lib/decimal_binary.dl#L41
[rooms]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/views/schedules/tests/room_schedule.dl#L55
[scene]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/viewer/bim_scene.dl
[typemanager]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/ui/properties/bim_type_manager.dl#L355-L361
[font]: ../lib/font.dl#L343
[fontscale]: ../lib/font.dl#L224
[editapply]: ../lib/workspace_edit_apply.dl
[vector]: ../lib/vector.dl#L14
[framing]: ../lib/json_rpc_framing.dl#L215
[shaderart]: ../lib/shader_art.dl#L47

[callbacks]: ../lib/callbacks.dl
[filesearch]: ../lib/file_search.dl#L91
[pipeline]: ../lib/graphics_pipelines.dl#L119-L122
[gridsnap]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/ui/editor/bim_editor_base.dl#L695
[history]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/ui/shell/bim_change_history.dl#L43-L47
[ifcxescape]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/exchange/ifcx/bim_ifcx.dl#L113-L115
[ifcpoints]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/ifc/bim_ifc_read.dl#L375
[settings]: https://github.com/OpenAEC-Foundation/open-bim-studio/blob/733eb1d27596a961bbcdf87f2eeecab7a01e84a5/ui/shell/bim_app_files.dl#L128
[temporary]: ../tests/integration/filesystem_streaming_temp/main.dl
