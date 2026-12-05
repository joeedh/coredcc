# Feature review: list, struct and bytes values (2026-12-04)

- **What was reviewed:** Track A step 2, stages V0 to V5b, commits `aaab2b2..0d89e52`: the three value types,
  their defs, the text and file forms, scripts, struct members, paths into a value, and the list commands.
  The reference is [values.md](../values.md); the plan is
  [A2](../plans/2026-12-04-a2-list-struct-bytes-values.md).
- **How:** a fresh agent given the commits, the docs and the plan, and not the author's reasoning. It read
  code, and compiled one file for sizes. It built and ran nothing else.
- **Outcome:** no defect in the value types themselves (payload counts, copies, equality, hashing, the
  makers) or in the file reader's bounds. Sixteen findings at the edges, of which fourteen are fixed, one is
  refused with an error where it was wrong, and one is documented. The fixes are in one commit after the
  review, `70abbb9`.

## Findings and what was done
| # | Finding | Done |
|---|---|---|
| 1 | Undo records didn't count what a list, struct or bytes value holds, so the history's budget didn't bound them. A hundred writes into a 100,000-item list kept 480 MB that the budget saw as 30 KB | `SetProperty::byteSize` and the graph's `memSizeOf` add `deepBytes()` for the three types. A test reads the history's size |
| 2 | A bigint in an array of 2, 3, 4 or 16 items became a double, so a list of Ints lost digits at exactly those lengths, and `set(get())` changed the value | A bigint counts as a vector's component only while a number holds it exactly; past 2^53 the array is a list of Ints. Tested at lengths 2 and 3, through a command and back |
| 3 | The layout validator refused every condition on a list, though the run-time test (`valueHolds`) takes them | `isCondition` takes a List or Bytes member, and a place in a value by where it ends. The static resolver's target now carries the steps. Tested from a script |
| 4 | Reading a `Vector` field past a value's limits (2^24 items, 64 MiB) failed a check | The field's getter uses the checked makers and gives None, which the read reports as an error |
| 5 | `core.list.*` on a NoUndo member was applied a second time by undo then redo: the write makes no undo step, and the command's record re-ran it | Refused, with FailedPrecondition: a NoUndo list is written whole. Tested. A command that records nothing for such a member would be the better answer and needs executor support |
| 6 | A parsed invocation cost 384 bytes for each item of a sequence, 200 MB for a 1 MiB invocation | `RawValue`'s names and bytes are `std::vector`s without inline room. Not measured again |
| 7 | The metadata of a path into a value that ends in a component or a key lacked `component`, `key`, `of`, the item's names and the Bool default. The TS `PathMeta` declared none of `item`, `fields`, `minCount`, `maxCount`, `maxSize`, `format` | `pathMeta` writes them for such a path, and `PathMeta` declares them. Tested for a key and for a list's item def |
| 8 | `addField` didn't check the field's type against the def's kind; a mismatch failed a check at the first read or write | It fails a check where the member is declared, as the array-length mismatch does |
| 9 | A watcher of a place the list no longer reaches was told again at each change of the list's length, since the error's message held the length. The doc said "once" | The read's message no longer holds the length. Tested: shrinking twice tells it once |
| 10 | `keptValue` answered "kept" for any two unlike types, so a saved Vec3 loaded into a def that had become a list of clamped numbers was clamped, and the next save lost the values | A vector into a list is compared component by item; any other change between a compound type and another is not kept, so the entry stays unread. Tested |
| 11 | `GraphDef::setExtra` checked only the top-level type for a pointer; a list holding one was accepted and every later save failed | It asks `holdsPointer()` |
| 12 | `formatLiteral` failed a check on a scalar of the wrong type one level down | A value that isn't of its def's type is an error at every level. Tested |
| 13 | Nothing walked a shared payload once, so a value built by sharing could be small in memory and vast when written, coerced or compared | A value has at most 2^26 items and fields in all, counted where they are held (`kValueMaxParts`), checked when it is made. Tested: 64 copies of 64 copies, five levels deep, is refused |
| 14 | A write through a path didn't check the stored value against the place's def: a host value that disagrees with its def reached a failed check | The component and key steps, and the list commands, check the value's type and answer Internal |
| 15 | The doc's example def failed `validate()`: a count range of 1 to 64 with the empty default | The example is fixed |
| 16 | `formatValue` cut a struct after 64 fields without saying so | It says so, as for a list |

## Tests added for the gaps it listed
- The history's size after writes of a large list.
- A list inside a struct value: `core.list.insert` and `move` on `stops[0].marks`, an index after an index,
  the length of a nested list.
- The list commands at a count range's end, on a read-only member and on a NoUndo member.
- Two paths into one member written in one gesture, as one undo step; a cancelled gesture.
- `Vector<bool>`, `Vector<float>` and `Vector<int64_t>` fields.
- A bigint at a vector's length into a list; metadata of a key inside a value; layout conditions on a list,
  a length and a key inside a value.

## Left, and written down
- **A cyclic array from a script** ends in a JS RangeError from `fromJs`'s recursion, not a ScriptError.
- **`{names: true}` for enums inside a value,** and typed TS paths into a value.
- **The list commands inside another command's exec, and inside an undo group,** have no test. A member
  whose undo handler runs a command with a `redo` slot that isn't RerunSafe would be refused by `runSub`.
- **The limits of 2^24 items, 2^16 fields and 64 MiB** are tested only through the parts limit and the
  budget, not at their own edges.
- **A NoUndo list** can't be edited by the list commands (finding 5).
- **A struct value's size,** about 700 bytes for two fields, and a list of numbers' 48 bytes an item: see
  values.md, "What it costs".
