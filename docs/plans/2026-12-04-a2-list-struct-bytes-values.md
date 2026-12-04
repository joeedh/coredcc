# A2: list, struct and bytes values (2026-12-04)

- **Status:** draft 2, revised after one pressure test (§10), which broke seven of draft 1's twelve claims.
  The owner answered the four questions of §9 on 2026-12-04, each as recommended. The revision is under a
  second pressure test; V0 is being built meanwhile, since it changes no behaviour.
- **Origin:** Track A step 2 of the [integration strategy](2026-12-01-dcc-host-integration-strategy.md)
  (§6, "Values: lists, structs and bytes"; decision 3).
- **Verified against:** coredcc master `1345679`, by a survey that read every use of `PropValue` and `PropKind`,
  and then by the pressure test. Paths without a prefix are under `source/coredcc/`.
- **Words:** a *list value* is a sequence of values. A *struct value* is a set of named values, by value: it is
  not a registered struct of the datapath (`ApiStruct`), which is reached by a pointer and has members. A
  *bytes value* is a run of bytes that coredcc doesn't look into.

## 1. Problem
- `PropValue` holds scalars, vectors up to a 4x4 matrix, and a pointer. Three things need more
  (strategy §6):
  - **commands that take or return a set:** the faces to extrude, the shells of a complex, the objects to
    delete;
  - **properties and node parameters that are lists:** a color ramp's stops;
  - **schema fields** that are arrays, nested structs or blobs (Track A step 5).
- Today these are text. Block ids go as `id;id;id` in a string input (`formatBlockIds`), matrices as numbers
  with spaces between, flags as keys joined by `|`, locks as words with spaces between.
  - A set in text can't be checked against a def, isn't remapped when blocks are duplicated or appended,
    isn't seen by the garbage collector, and has to be parsed by every reader.

## 2. What exists today
- **`PropValue`** (`props/value.h`): 13 types, None to Pointer. A tag byte, a union of 32 bytes, and a
  pointer to a heap part. It is 48 bytes, which one test asserts. It has no setters: a value is made and
  then only read, copied, moved and compared.
  - **The heap part is one struct for three types:** a string, a `StableRef` and 16 doubles
    (`value.h:139-143`). A String, a Pointer and a Mat4 each allocate all of it, several hundred bytes, and a
    copy allocates again.
- **`PropKind`** (`props/kind.h`): 13 kinds, Bool to Collection. A Collection is a member of a struct and
  never a value: its items are structs reached by path, with keys.
- **A def's kind-specific part** is a variant of four metas (`props/def.h`). No def has an element type or a
  field list. A def is copied whole on every write (`PropertyBag::resolvedDef`, `effectiveDef`).
- **Switches.** clang-cl's `-Wswitch` with `/WX` stops the build at an exhaustive switch that misses a new
  enumerator. A dozen switches have a `default:` and would take it silently: `operator==` would call any two
  lists equal.
  - **About fifteen tests ask "is it a Pointer"** of a def or value at the top level only, and no compiler
    flag finds them: whether an input is remembered, whether a tool setting is allowed, whether an
    invocation's text is resolved as a path, what undo pins, what a bag keeps a cell for, what a graph
    parameter may be.
- **Text.** An invocation's values are scalars and tuples of scalars. **`[a, b, c]` is a tuple already,** the
  same as `(a, b, c)` (`parse/invocation.h:17`), and a test asserts it. A nested tuple is an error. Strings
  have five escapes and can't hold a NUL. The same literal syntax is what last-used inputs, tool settings
  and layout arguments are stored in.
  - A literal is converted against its def (`command/literal.cc:141-157`).
- **Files.** Each value has a tag that "never changes meaning" (`props/value_io.h`), 0 to 12.
  - A block entry with a tag the reader doesn't know is kept, as bytes with its references, and written
    back. A preferences bag (`readBag`) drops it with an issue. A graph definition fails to load, and the
    whole graph becomes a placeholder.
  - **An entry addresses one block.** The entry codec always writes reference index 0
    (`lib/block_io.cc:44-51`), and a bag entry with more references than one pointer needs is set aside as a
    newer build's (`:317-323`). A bag keeps one `RefCell` for each Pointer property, by name
    (`lib/bag_refs.h`).
  - **A loaded value is kept only if `coerce` leaves it exactly as it was** (`keptValue`,
    `lib/block_io.cc:278-307`). Otherwise the entry is set aside unread, and the property has its default.
  - The value codec can charge a reader's budget for keys and block ids only, and the preferences reader
    has no budget.
- **References.** A weak reference is never nulled: it reads as null while its target is absent, and as the
  target again when that comes back (`lib/block.h:80-82`). A delete leaves the cells of users alone. Only a
  save nulls a row, for a strong optional reference to a deleted block.
- **Scripts.** `Value` in TS is a scalar, a string, an array of numbers, a `Ref`, null or undefined.
  - Written, an array of 2, 3, 4 or 16 numbers is a vector or a matrix, and any other length is an error.
    A typed array counts as an array. An array of strings is the String `"A|B"`, which a Flags def takes
    as keys, an Enum def takes when it is one key, and a String def takes as it is.
  - **litestl can return a `Vector` of bound structs on both backends, and take one as an argument on WASM
    only:** on N-API an element can't be assigned (`napi_runtime.cc:592-606`). coredcc's own lists for
    scripts are builder objects (`RunInputs`, `RefList`).
- **Graphs.** Sockets carry `GraphValue`, which has no enum, flags or pointer. Node parameters are
  `PropertyDef`s of any kind but Collection, and a kernel gets them as `PropValue`s. A Pointer parameter is a
  mechanism of its own, one block reference for each parameter by name.
- **`coerce(def, value)` has no Runtime,** and `props/` depends on nothing but `base/`. Reading block ids
  from text needs a Runtime (`api/ref_text.cc`).
- **The optional-properties plan** (task list row 13, not started) rewrites the same four files of `props/`:
  it renames `None` to `Undefined`, removes the null pointer, gives every kind a rule for being absent, and
  adds a `coerce` that has the Runtime. **The script-inputs plan** (row 14) defines how a script describes an
  input.

## 3. Design

### 3.1 Three types of value
| Type | Holds | Made with | Read with |
|---|---|---|---|
| `List` | values, in order | `ofList(Vector<PropValue>)`, `ofNumbers(span)`, `ofInts(span)` | `listSize()`, `listItem(i)`, `listNumbers(out)`, `listInts(out)` |
| `Struct` | named values, in order, names unique | `ofStruct(Vector<Field>)` | `structSize()`, `structName(i)`, `structValue(i)`, `field(name)` |
| `Bytes` | bytes | `ofBytes(span)` | `tryBytes()`: a span of bytes |

- **A value is still immutable.** There is no `append` or `setField`: code builds a `Vector` and makes the
  value from it.
- **The payload is shared.** A list, struct or bytes value points to a counted, constant payload, so a copy
  is a count and not a copy of the items. `PropValue` stays 48 bytes. The count is atomic.
  - Two values with one payload are equal without looking at the items, which is what a watcher's
    comparison at each flush needs.
- **How a list keeps its items is not part of the API.** Items are read by index, by value, or in bulk as
  numbers; no call gives a span of `PropValue`s. A list of a million numbers can then be kept as an array
  of numbers later (§7) with no caller changed.
- **The heap part is split by type first:** a String allocates a string, a Pointer a `StableRef`, a Mat4 its
  doubles. This is a change of its own, with no change of behaviour, and it is what makes a list of
  pointers affordable: about 450 bytes an item today.
- **Equality and hash go into the items.** Every `default:` switch over a type or kind loses its default,
  so that the next new type stops the build.
- **Depth.** A payload knows how deep it is. More than 32 levels can't be made: `ofList` and `ofStruct` are
  a failed check for it in C++, and text, files and scripts refuse it with an error first.
- **Other limits, checked where a value is made from outside:** 2^24 items in one list, 2^16 fields in one
  struct, 64 MiB of bytes in one value.
- **`PropValue::holdsPointer()` and `PropertyDef::holdsPointer()`** say whether there is a pointer at any
  depth. The fifteen top-level tests of §2 become these.

### 3.2 Three kinds of def
- **`PropertyDef::listProp(name, item)`:** `item` is a def for each element, of any kind but Collection, a
  list's included. Its own name is `item`. Optional `countRange(min, max)`.
- **`PropertyDef::structProp(name, fields)`:** `fields` are defs, with unique names.
- **`PropertyDef::bytesProp(name)`:** optional `maxSize(n)` and `format(tag)`. The tag is text that says what
  the bytes are (`"image/png"`); coredcc keeps it in the def and doesn't read the bytes.
- **Defaults:** an empty list, a struct of its fields' defaults, no bytes.
- **Item and field defs are shared, not copied,** by the defs that hold them, so that copying a def stays
  cheap. They can't be dynamic.
- **`sameAs` compares item and field defs.**
- **Lists are of one item def.** A command that takes mixed things takes a list of structs.
- **Until stage P1, a def that holds a pointer inside a list or struct is refused** by `validate`. A bag
  wouldn't keep cells for such pointers, and the collector would free their targets.
- No change to Collection, which stays a member with identity. `docs/embedding.md` gets the rule of thumb:
  a Collection for things that are edited in place and referred to; a list value for data.

### 3.3 `coerce`
- **A List def** takes a List: each item is coerced by the item def, and the first failure names its index
  (`stops[3]: …`). The count is checked.
  - **When no item changes, the result is the value given,** with its payload: nothing is allocated. A set
    of a list that conforms costs one pass.
  - It also takes a Vec2, Vec3, Vec4 or Mat4 when the item def is Int or Float: scripts send short arrays
    of numbers as those (§3.6). Not for any other item def: a Vec3 given to a list of Vec3 is an error,
    not three vectors.
- **A Struct def** takes a Struct: each field of the def is coerced from the value's field of that name.
  - A field the value lacks: the field's default. Once the optional-properties plan lands, its rule for a
    missing input applies to each field (§8).
  - A field the def lacks is an error that names it.
- **A Bytes def** takes Bytes, and checks the size.
- **A Flags def also takes a List of Strings,** its keys, and an Enum def a List of one String. Scripts send
  arrays of strings as lists (§3.6). The `|`-joined string stays for text.
- **Vec, Quat and Mat4 defs don't take a List.**
- **Strict for callers, lenient for files.** A value read from a file is kept when `coerce` succeeds, also
  when it filled a field the def gained or turned a key into its enum value. `keptValue` asks that for the
  three kinds, in place of "exactly as it was".
  - A struct value in a file with a field the def no longer has: the field is dropped, the rest is kept,
    and the load reports it. One stale field doesn't hide a color ramp.

### 3.4 Text
| Form | Is | Example |
|---|---|---|
| `[a, b, c]` or `(a, b, c)` | a sequence | `faces=[3, 7, 12]`, `offset=(0, 0, 1)` |
| `{name=value name=value}` | a struct | `stop={position=0.5 color=(1, 0, 0, 1)}` |
| `x"…"` | bytes, in hex | `key=x"00ff10"` |

- **A sequence is what the def makes of it.** For a Vec, Quat or Mat4 def it is a vector, and its items
  must be numbers. For a List def it is a list, and its items may be any value. So `offset=[0, 0, 1]` and
  `faces=(3, 7, 12)` both keep working.
  - A vector is printed as `(…)` and a list as `[…]`.
  - The parser's value becomes a tree; today's is a flat tuple.
- `{…}` and `x"…"` parse as nothing today, in an invocation, a path or a layout attribute.
- **What is remembered as text** (last-used inputs, tool settings):
  - only what an older build can read: scalars, vectors, and lists of scalars up to 4 KiB of text;
  - not a struct, bytes, a nested list, or anything that holds a pointer. An older build drops a
    command's whole remembered line when one argument doesn't parse.
  - A value that isn't remembered clears what was remembered for that input, so a later run doesn't get an
    old set.
- **`formatValue`** (for display) shows a list as `[a, b, c]`, cut after 64 items with the count, and bytes
  as their size.
- An invocation is still at most 1 MiB. A script that passes a large set passes a value, not text.

### 3.5 Files
- **Tags:** 13 List, 14 Struct, 15 Bytes.
- **Bodies:** a list is a count, then each item as a tag and a length-prefixed body. A struct is a count,
  then each field as a name, a tag and a body. Bytes are a length and the bytes.
  - **An item or field with a tag the reader doesn't know** is skipped by its length, and the load reports
    it. In a list that is an item less; in a struct, a field less.
- **An older build:**
  - keeps a block entry of these tags as bytes and writes it back;
  - drops one from a preferences bag, with an issue (§3.4 keeps them out of preferences);
  - can't open a graph definition that has a parameter of these kinds: the graph becomes a placeholder,
    kept and written back. `docs/render-geometry.md`'s kind of note goes in the graph documentation.
- **Budget.** The value codec gains a general charge, used for every item, field and byte read, and the
  preferences reader gets a budget.
- **Enum and flags inside a value are written as keys,** as top-level ones are.
- **References inside values** are stage P1 (§3.9).

### 3.6 Scripts
- **Reading:** a List is a JS array, a Struct a plain object without a prototype, Bytes a `Uint8Array` (a
  copy). Items are converted as values are, an Int past 2^53 to a bigint as today.
  - A list whose items are all Floats is read in one call, into a `Float64Array` that becomes the array.
- **Writing,** tested in this order:
  1. a `Ref`, a `FloatValue`, a `QuatValue`, a bound value: as today;
  2. a `Uint8Array`: Bytes. **Today one of length 2, 3, 4 or 16 is a vector.**
  3. an array or other typed array of 2, 3, 4 or 16 numbers: a vector or a matrix, as today. Graph sockets
     and node outputs convert values with no def to go by. A List def of numbers takes those (§3.3);
  4. an array with a bigint in it: a List of Ints, at any length;
  5. an array of strings: a List of Strings. **Today it is the String `"A|B"`.** A Flags def and an Enum
     def take the list (§3.3); a String def no longer takes an array;
  6. any other array: a List of its items, converted in turn;
  7. an object whose prototype is `Object.prototype` or null: a Struct of its own enumerable properties.
  - `list(x)` makes a List whatever `x`'s length, as `float(1)` makes a Float.
- **Facades.** A list is built with a builder object, since litestl can't take a vector of bound values as
  an argument on N-API:
  - `newValueList()`, `valueListAdd(list, value)`, `makeList(list)`; `makeNumberList(span)` and
    `makeIntList(span)` for a typed array in one call;
  - `newValueFields()`, `valueFieldsSet(fields, name, value)`, `makeStruct(fields)`;
  - `makeBytes(span)`;
  - `listSize`, `listItem`, `listNumbers(out)`, `structSize`, `structName`, `structValue`, `bytesSize`,
    `bytesRead`.
- **Types:** `Value` and `Writable` gain the three; `PropKind`, the packed form of `PathReader` (letters `l`,
  `t`, `y`), the JSON of metadata (a list as an array, a struct as an object, bytes as their size) and the
  typed paths follow.
- **Script-defined inputs and parameters of the three kinds** wait for the script-inputs plan's way of
  describing an input (§8). Until then a script takes and returns them through inputs that C++ defines.

### 3.7 The datapath
- **A struct member may be of the three kinds,** through an accessor that gives and takes the whole value.
  `addField` maps `Vector<double>`, `Vector<int64_t>`, `Vector<bool>`, `Vector<string>` and
  `Vector<uint8_t>` fields.
- **Inside a value by path:** `ramp.stops[2]` is a list's item, `ramp.stops[2].position` a struct value's
  field, `ramp.stops.length` a list's count. A component or an enum key may come last:
  `ramp.stops[2].color[0]`.
  - This is new machinery, beside a vector's one trailing component: `ResolvedPath` gains a kind with the
    steps taken inside the value.
  - `resolve` checks the steps against the def (a field's name, that a step fits the kind) and reads
    nothing. A step past a list's end is found when the value is read: `getValue` and `setValue` answer
    OutOfRange.
  - Writing reads the whole value, replaces the item, and writes the whole value. Undo keeps the whole
    member, as it does for a component, so it stays right when the list's length changes in between.
  - A watcher of such a path compares the item, and hears OutOfRange once when the list shrinks past it.
  - **An index is a place, not an identity.** After an insert, `stops[2]` is another stop. A gesture that
    writes `stops[2].position` while something inserts a stop writes to the stop that is third now.
- **Three commands edit a list member by path,** each a whole-value write with undo: `core.list.insert(path,
  index, value)`, `core.list.remove(path, index)`, `core.list.move(path, from, to)`. A layout can then add
  a stop without a script.

### 3.8 Undo
- A set by path keeps the old and the new value, which the shared payload makes two counts. `byteSize`
  counts a payload once for each record that holds it.

### 3.9 Pointers inside values (stage P1, after the optional-properties plan's O2)
- **An item is a reference like any other.** A bag keeps a cell for each pointer inside a list or struct
  property, as a sequence for that property, in the order a walk of the value meets them. They are seen by
  the collector and remapped by duplicate and append, since all of those go through the cells.
  - A null pointer in the value has a cell too, with no target, so cells and pointers line up by position.
- **An item whose target isn't there reads as absent, in its place.** It isn't removed, and the list keeps
  its length: when the block comes back, by an undo of its delete, the item is the pointer again. This is
  what a Pointer property does.
  - So a list of pointers may hold absent items whatever its item def says, and a reader skips them. This
    is one more case for the optional-properties plan (§8).
- **In files** the entry codec gives out reference indices in the order the pointers are written, in place
  of always 0. An older build sets such an entry aside as a newer build's, and writes it back.
- **Undo of a set** restores links to blocks that aren't Live, item by item, as it does for a Pointer member
  today (`oldTarget` and the cell in `command/set_property.cc`), and pins every block the values name. The
  pin list is a set: today's linear search would be quadratic for a large list.
- **In an invocation,** an item of a list of pointers is resolved as a Pointer argument is: ref text or a
  path.
- **Graph parameters can't hold a pointer inside a list or struct.** A node type that asks for one is
  refused when it is registered, and an edit that would store one is refused too. A Pointer parameter
  stays the one way to refer to a block.
- **`coerce` of an item with a target struct** uses the optional-properties plan's `coerce` with the
  Runtime, which knows that one struct is another's subtype.

### 3.10 Commands that take sets of blocks (stage P2)
- **Inputs that are ids in text become lists of pointers:** `objects` of the scene and object commands,
  `blocks` of block delete and duplicate, and the outputs `blocks` and `objects`. `matrices` of
  `core.object.setWorld` becomes a list of Mat4.
- **This breaks hosts, with no grace in C++.** `coerce` can't read ids from text, since it has no Runtime:
  a host that sets `objects` to `formatBlockIds(…)` text gets an error from the set, and one that reads an
  output with `asString()` fails a check. forgedcc has one such call in its kit and three in tests.
  - `blockList(lib, ids)` makes the value, so the change at each call is one line.
  - **In text, the old form still works for one release:** an invocation's `objects="id;id"` is turned into
    the list where invocations are converted, which has the Runtime. Agents and scripts that invoke by
    text keep working.
- Hosts are told a stage ahead, and it lands when both have a commit ready, as for the
  optional-properties plan's last stage.

### 3.11 Graphs
- **Parameters may be of the three kinds,** since they are defs: a color ramp's stops are a list of structs.
  Enum items inside are stored as keys.
- **Sockets and literals don't carry them.** `GraphValue` has tables and opaque payloads for bulk data, and
  `fromProp` keeps refusing a List.

## 4. Edge cases
- **A list of lists, a struct in a struct:** allowed, to the depth limit.
- **An empty list of pointers:** a List with no items. Not the same as an absent input.
- **A struct value with two fields of one name,** or a name with a NUL: can't be made; `ofStruct` checks.
- **A value from a file that breaks its def** beyond what §3.3 forgives (too many items, an item of the
  wrong type): the entry is kept unread, as a value of the wrong type is today.
- **Bytes in text** double in size, and are never remembered.
- **Two values that share a payload, on two threads:** reading and dropping are safe. Nothing writes a
  payload.
- **`toString` of a huge value:** cut, with the count.
- **A block with a list property, saved between stages V1 and V3:** the save fails and names the kind. No
  def in coredcc is a list before V3, so only a host that adopts V1 early sees it.

## 5. Stages
| Stage | What | Tests |
|---|---|---|
| V0 | The heap part split by type. No change of behaviour | The existing tests; the size of a Pointer value and of a String value, asserted |
| V1 | The three types and kinds in memory: payloads, makers, readers, equality, hash, `toString`, depth, the def metas and makers, `validate`, `sameAs`, `coerce`, the bag, `holdsPointer`. Every switch exhaustive, with the JSON and packed forms chosen. Defs that hold a pointer inside are refused. The three kinds are not remembered, not tool settings, and not saved (Unsupported, naming the kind) | Each type made, copied, compared and hashed; a copy shares its payload; `sizeof` is 48; coerce of each kind, with errors that name the index or field; a conforming list comes back with its own payload; a Vec3 into a list of numbers and not into a list of Vec3; keys into Flags and Enum; depth 32 and 33; a bag with all three; a def with a pointer inside refused |
| V2 | Text: the parser's value as a tree, sequences by def, structs, bytes; `formatLiteral`, `literalValue`, `formatValue`, `parseValue`; what is remembered; layout arguments | Every form parses and prints back; `[1, 2, 3]` for a Vec3 and `(1, 2, 3)` for a list still work; a nested sequence for a Vec is an error; hostile text through the fuzzer; a struct input isn't remembered and clears the old value; an older build's reading of what is remembered, checked by parsing it with the old rules |
| V3 | Files, without pointers: tags 13 to 15, the nested bodies, the general charge, the preferences budget, `keptValue` for the three kinds, graph definitions | Golden bytes; a round trip of every shape; a block entry of an unknown tag kept and written back; an unknown tag inside a list skipped and reported; a struct def that gained a field, and one that lost one; a file that claims a huge count refused within the budget |
| V4 | Scripts: the builders and facades, `toJs` and `fromJs`, the types, `PathReader` | On N-API and WASM: each kind there and back; the seven writing rules, with the two that changed; a struct with a `__proto__` field; a list of 100,000 numbers in one call each way; a C++-defined command with a list input and a struct output, run from a script |
| V5 | The datapath: members of the three kinds, `addField` for vectors, paths into a value, watchers, the three list commands | A member read and written whole; `stops[2].position` and `stops[2].color[0]` read, written with undo and redo, and watched; OutOfRange at read time; a write of one item keeps the others; insert, remove and move with undo; static resolve and the typed TS paths |
| P1 | Pointers inside values (§3.9), after O2 | Cells for a list of pointers; duplicate with targets inside and outside the set; append; the collector; a target deleted and brought back, with the item absent and then there again, the list's length unchanged; a save while it is deleted; undo of a whole-list write over an absent item; pins of 100,000 blocks in linear time; a graph parameter with a pointer inside refused |
| P2 | Commands that take sets of blocks (§3.10) | Each changed command by list, and by the old text in an invocation; outputs are lists; undo and redo; forgedcc's and UberTopo's callers, by their sessions |
| V7 | Times, and the feature review | Lists of 100,000 Ints and of 100,000 pointers: made, coerced, set in a bag, watched, saved, loaded, passed to a command from a script. What decides whether a list of numbers gets a flat payload (§7): more than 10 ms for any of those on the Int list |

- Each stage is gated and pushed on its own.
- V0 to V5 have no pointer in them, and deliver sets of faces, color ramps and struct values to commands and
  scripts. P1 and P2 are what sets of blocks need.
- Step 5 (schemas in files) maps litestl's arrays, nested structs and blobs onto these three, and needs V3.

## 6. Claims this design depends on
1. A payload behind a counted constant pointer keeps `PropValue` at 48 bytes and its copies cheap.
   **Survived.**
2. Nothing in coredcc mutates a `PropValue` in place. **Survived.**
3. A block entry's reference table can hold many references with no change to the file format, and an
   older build keeps such an entry and writes it back. **Survived for block entries;** preferences and graph
   definitions differ (§3.5).
4. `BagRefs` can keep a sequence of cells for one property. **Survived for remapping and the collector;
   broke for "cleared when a weak target goes",** which nothing does: §3.9.
5. The grammar can take `[…]`. **Broke:** it is a tuple today. Sequences are now read by the def (§3.4).
6. litestl passes a `Vector<PropValue>` argument. **Broke on N-API:** builders (§3.6).
7. A Flags def taking a list of keys, and a List def taking a vector, change no call that works today.
   **Broke at the edges:** limited to number items; Enum takes a one-item list (§3.3).
8. Turning an array of strings into a List breaks no caller. **Broke:** a String def took it, and a script
   input whose default was such an array was a String input. Question 4.
9. A path into a value uses the machinery of a vector's components. **Broke:** new machinery (§3.7). Undo
   and watchers do work as claimed.
10. A List-of-Pointer def can still take the id text. **Broke:** `coerce` has no Runtime. §3.10.
11. Graph parameters of the three kinds need no change to sockets or kernels. **Survived,** with
    registration and storage to change (§3.9, §3.11).
12. The optional-properties plan's rules extend without a new idea. **Broke:** four cases need it (§8).
13. (new) An older build's last-used reader loses nothing it had when it meets what §3.4 lets through.
14. (new) Splitting the heap part changes no behaviour.
15. (new) `keptValue` can be lenient for the three kinds without making a loaded value differ between two
    loads of one file.
16. (new) An index checked at read time is enough for every caller of `resolve` that today trusts a
    resolved path to be readable.

## 7. Not in this step
- **Lists on graph sockets.**
- **Named struct types for values:** a struct value's shape is a def's field list.
- **A flat payload for lists of numbers.** A list of 100,000 Ints is 4.8 MB as values. The API of §3.1
  allows keeping it as an array of numbers later; V7 measures whether to.
- **Schemas in files** (step 5).

## 8. With the optional-properties and script-inputs plans
- Plan 13 and this one rewrite `props/value.h`, `props/def.cc`, `props/bag.cc` and `props/value_io.h`, and its
  O1 renames `None`. Whichever lands second rebases onto the first.
- **What this plan needs from plan 13,** and so what P1 waits for:
  - an absent item in a list of pointers (§3.9), which its rules for Optional don't have;
  - a missing field of a struct given as an input: its rule that an implicit default doesn't count for an
    input, applied to each field;
  - the `coerce` that has the Runtime, for an item's target struct;
  - its inventory test walking item and field defs.
- **V0 to V5 don't need those.** They can come before plan 13 or after: before, they use today's rules (a
  missing field gets its default), and O2 then has three more kinds to cover.
- **Plan 14** defines how a script describes an input. Script-defined inputs of the three kinds follow its
  form, and aren't in V4.

## 9. Questions for the owner
**Answered 2026-12-04: "Yes to all", each as recommended.** So: V0 to V5 start before the optional-properties
plan, which then rebases and covers three more kinds; the type is `Struct`, "struct value" in prose; P2
changes the id-text inputs and outputs to lists, with the hosts told a stage ahead and landing together; an
array of strings from a script becomes a list, and a `Uint8Array` becomes bytes at every length.

1. **May V0 to V5 start before the optional-properties plan?** They hold no pointers and change no rule that
   plan changes, but they touch the same files, so plan 13 then rebases and covers three more kinds. P1
   and P2 wait for its O2 either way. Recommended: yes, if that plan's pressure test isn't called soon;
   otherwise this whole step follows it, as scheduled.
2. **The name of the second type.** The strategy says "struct", and the datapath already has structs
   (`ApiStruct`, `StructId`), which are registered, have members, and are reached by pointer. Recommended:
   `Struct` in the API, "struct value" in prose.
3. **Stage P2 breaks hosts at run time:** a C++ caller that passes ids as text, or reads an output as text,
   fails. Text invocations keep working for one release. Recommended: do it, with forgedcc and UberTopo
   told a stage ahead and landing together.
4. **From a script, an array of strings becomes a list.** Today it is the string `"A|B"`. Flags and enums
   keep working. What breaks: writing such an array to a String property, and a script-defined input
   whose default is an array of strings, which was a String input. A `Uint8Array` of 2, 3, 4 or 16 bytes
   also changes, from a vector to bytes. Recommended: accept both breaks; they are accidents of the old
   rule.

## 10. Pressure test record
One test, 2026-12-04, of draft 1, by a fresh agent given the plan and the repositories, and not the author's
reasoning. It read code and ran nothing.

### Survived
- Claims 1 and 2; claim 3 for block entries; claim 11 for sockets and kernels.
- No collision of `stops[2].position` with a collection's syntax; undo and fold of a write into a value;
  a watcher of an index that goes.
- `{…}` and `x"…"` are free in every text that holds an invocation.
- Two threads reading and dropping one payload.

### Broke, and what changed
- **`[a, b, c]` is a tuple today.** → A sequence is read by its def, and both brackets stay (§3.4).
- **N-API can't take a vector of bound values.** → Builder objects (§3.6).
- **"Cleared when a weak target goes" has no mechanism, and removing the item contradicted "as a Pointer
  property's".** → An absent item stays in its place and comes back (§3.9).
- **`coerce` can't take the old id text.** → No grace in C++; the old text is taken where invocations are
  converted (§3.10).
- **An array of strings isn't only ever flags.** → Enum takes a one-item list; the two real breaks are
  question 4.
- **A Vec3 given to a list of Vec3 would have become three vectors by broadcast.** → The vector form is for
  Int and Float items only (§3.3).
- **Paths into values aren't the component machinery.** → Said so, with where an index is checked (§3.7).
- **A loaded value had to come back from `coerce` unchanged,** so a struct def that gained a field lost
  every saved value. → Lenient for files (§3.3).
- **A newer tag inside a list failed the whole payload.** → Skipped by length, and reported (§3.5).
- **Graph definitions don't keep unknown tags,** and a parameter could hold a pointer inside a list. →
  §3.5, §3.9.
- **A Pointer value is about 450 bytes.** → The heap part split (§3.1, V0).
- **Fifteen top-level "is it a Pointer" tests.** → `holdsPointer` (§3.1).
- **Between V1 and V3 a bag would hold pointers with no cells.** → Defs with pointers inside are refused
  until P1 (§3.2), and the pointer work is its own stages.
- **The optional-properties plan doesn't cover four cases.** → §8, and P1 waits for O2.
- **A color ramp couldn't gain a stop from a layout.** → Three list commands (§3.7).
- **Costs the plan didn't count:** `coerce` copying a conforming list, watcher comparisons, a quadratic pin
  list, defs copied per write. → §3.1, §3.2, §3.3, §3.9.

### Added from what it found undefined
- The order of `fromJs`'s tests, and what a plain object is (§3.6).
- What is remembered, and that a value too large clears the old one (§3.4).
- Depth, and where it is checked (§3.1).
- Item and field defs: their name, sharing, no dynamic ones, `sameAs` (§3.2).
- Steps inside a value that end in a component or enum key (§3.7).
- V7's pass criterion.

### Still unverified
- Every size and time: nothing was compiled or run. The 450 bytes of a Pointer value is a reading of the
  struct.
- Claims 13 to 16, which the revision added.
- UberTopo's callers of the text inputs: a grep found none.
- Whether the re-run plan's stage C2 hashes inputs, and so lists.
- This revision itself.
