# A2: list, struct and bytes values (2026-12-04)

- **Status:** draft 1. Not pressure-tested, and nothing is built. Three questions for the owner are in §9.
- **Origin:** Track A step 2 of the [integration strategy](2026-12-01-dcc-host-integration-strategy.md)
  (§6, "Values: lists, structs and bytes"; decision 3).
- **Verified against:** coredcc master `1345679`, by a survey that read every use of `PropValue` and `PropKind`
  (§2 has what it found). Paths without a prefix are under `source/coredcc/`.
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
- Today these are text. Block ids go as `id;id;id` in a string input (`formatBlockIds`, used by eleven
  inputs and outputs here and four call sites in forgedcc), matrices as numbers with spaces between, flags
  as keys joined by `|`, locks as words with spaces between.
  - A set in text can't be checked against a def, isn't remapped when blocks are duplicated or appended,
    isn't seen by the garbage collector, and has to be parsed by every reader.

## 2. What exists today
- **`PropValue`** (`props/value.h`): 13 types, None to Pointer. A tag byte, a union of 32 bytes, and a
  pointer to a heap part for String, Pointer and Mat4. It is 48 bytes, which one test asserts. It has no
  setters: a value is made and then only read, copied, moved and compared.
- **`PropKind`** (`props/kind.h`): 13 kinds, Bool to Collection. A Collection is a member of a struct and
  never a value: its items are structs reached by path, with keys.
- **A def's kind-specific part** is a variant of four metas: numeric, enum, string, target (`props/def.h`).
  No def has an element type or a field list.
- **Switches.** clang-cl's `-Wswitch` with `/WX` stops the build at an exhaustive switch that misses a new
  enumerator. Six switches have a `default:` and would take it silently: `operator==` would call any two
  lists equal, `computeHash` would hash them alike, and `toString`, `valueComponentCount`, two JSON writers
  and several graph and driver helpers would treat a list as a vector of no components.
- **Text.** An invocation's values are scalars and tuples of scalars, and a nested tuple is an error
  (`parse/invocation.cc:182-184`). Strings have five escapes and can't hold a NUL. The same literal syntax is
  what last-used inputs, tool settings and layout arguments are stored in.
- **Files.** Each value has a tag that "never changes meaning" (`props/value_io.h`), 0 to 12. A reader keeps
  an entry with a tag it doesn't know, as bytes, and writes it back.
  - **An entry addresses one block.** The entry codec always writes reference index 0
    (`lib/block_io.cc:44-51`), and a bag entry with more references than one pointer needs is set aside as a
    newer build's (`:317-323`). A bag keeps one `RefCell` for each Pointer property, by name
    (`lib/bag_refs.h`).
  - The value codec can charge a reader's budget for keys and block ids, and for nothing else.
- **Scripts.** `Value` in TS is a scalar, a string, an array of numbers, a `Ref`, null or undefined. Written,
  an array of 2, 3, 4 or 16 numbers is a vector or a matrix and any other length is an error; an array of
  strings is flags by their keys. litestl passes a `Vector` of bound structs both ways by copying each
  element, and a `span` of numbers or bytes without a copy on N-API.
- **Graphs.** Sockets carry `GraphValue`, which has no enum, flags or pointer. Node parameters are
  `PropertyDef`s of any kind but Collection, and a kernel gets them as `PropValue`s.
- **The optional-properties plan** (task list row 13, not started) rewrites the same four files of `props/`:
  it renames `None` to `Undefined`, removes the null pointer, and gives every kind a rule for being absent.

## 3. Design

### 3.1 Three types of value
| Type | Holds | Made with | Read with |
|---|---|---|---|
| `List` | values, in order | `PropValue::ofList(Vector<PropValue>)` | `tryList()`: a span of values |
| `Struct` | named values, in order, names unique | `ofStruct(Vector<Field>)` | `tryStruct()`: fields, and `field(name)` |
| `Bytes` | bytes | `ofBytes(span)` | `tryBytes()`: a span of bytes |

- **A value is still immutable.** There is no `append` or `setField`: code builds a `Vector` and makes the
  value from it.
- **The payload is shared.** A list, struct or bytes value points to a counted, constant payload, so a copy
  is a count and not a copy of the items. `PropValue` stays 48 bytes.
  - Values are copied often: into a bag, into an undo record (old and new), out of `getValues`. A list of
    a hundred thousand ids copied at each of those would be the feature's main cost.
  - The count is atomic, so a value may be handed to another thread as today.
- **Equality and hash go into the items.** The six `default:` switches of §2 lose their defaults, so that
  the next new type stops the build.
- **Limits, checked where a value is made from outside** (text, a file, a script): 32 levels deep, 2^24
  items in one list, 2^16 fields in one struct, 64 MiB of bytes in one value.

### 3.2 Three kinds of def
- **`PropertyDef::listProp(name, item)`:** `item` is a def for each element, of any kind but Collection, a
  list's included. Optional `countRange(min, max)`.
- **`PropertyDef::structProp(name, fields)`:** `fields` are defs, with unique names.
- **`PropertyDef::bytesProp(name)`:** optional `maxSize(n)` and `format(tag)`. The tag is text that says what
  the bytes are (`"image/png"`, `"ubertopo.columns/2"`); coredcc keeps it in the def and doesn't read the
  bytes.
- **Defaults:** an empty list, a struct of its fields' defaults, no bytes.
- **Lists are of one item def.** A list of "anything" isn't a def: a command that takes mixed things takes a
  list of structs.
- **Not `PropSubtype`s of something else,** and no change to Collection, which stays a member with identity.
  `docs/embedding.md` gets the rule of thumb: a Collection for things that are edited in place and referred
  to; a list value for data.

### 3.3 `coerce`
- **A List def** takes a List: each item is coerced by the item def, and the first failure names its index
  (`stops[3]: …`). The count is checked.
  - It also takes what is a list in all but type: a Vec2, Vec3, Vec4 or Mat4 for a list of numbers. Scripts
    send arrays of numbers as those (§3.6).
- **A Struct def** takes a Struct: each field of the def is coerced from the value's field of that name. A
  field the value lacks gets the field's default. A field the def lacks is an error that names it.
- **A Bytes def** takes Bytes, and checks the size.
- **A Flags def also takes a List of Strings,** its keys. The `|`-joined string stays for text.
- **Vec, Quat and Mat4 defs don't take a List.** A vector stays a vector.
- Being absent follows the optional-properties plan's rule for every kind (§8).

### 3.4 Text
The literal syntax of invocations gains three forms, and values may nest in them.

| Form | Is | Example |
|---|---|---|
| `[a, b, c]` | a list | `faces=[3, 7, 12]`, `objects=["@block(…)", "@block(…)"]` |
| `{name=value name=value}` | a struct | `stop={position=0.5 color=(1, 0, 0, 1)}` |
| `x"…"` | bytes, in hex | `key=x"00ff10"` |

- `(a, b, c)` stays a tuple of scalars, for vectors.
- An empty list is `[]`, an empty struct `{}`.
- **What is stored as text** uses the same forms: last-used inputs, tool settings, layout arguments.
  - Last-used and tool settings keep a value only under a size: 4 KiB of text. Past that it is not
    remembered, as a `NotRemembered` input isn't. A Bytes input is never remembered.
- **`formatValue`** (for display) shows a list as `[a, b, c]`, cut after 64 items with the count, and bytes
  as their size.
- An invocation is still at most 1 MiB. A script that passes a large set passes a value, not text.

### 3.5 Files
- **Tags:** 13 List, 14 Struct, 15 Bytes. An older build keeps such an entry as bytes and writes it back.
- **Bodies:** a list is a count, then each item as a tag and a length-prefixed body. A struct is a count,
  then each field as a name, a tag and a body. Bytes are a length and the bytes.
- **References.** A pointer inside a list or struct is a reference of the entry, like a top-level one.
  - The entry codec gives out reference indices in the order the pointers are written, in place of always
    0. An entry's reference table already has a count.
  - `BagRefs` keeps the `RefCell`s of a list or struct property as a sequence for that property, in the
    order a walk of the value meets its pointers, and builds the value's pointers from them.
  - So pointers inside values are seen by the garbage collector, remapped by duplicate and append, and
    cleared when a weak target goes, exactly as a Pointer property's are.
- **Budget.** The value codec gains a general charge, used for every item, field and byte read.
- **Graph definitions** (`graph/def_io.cc`) take the three tags for parameters and literals, and refuse a
  pointer at any depth, as they refuse a top-level one.

### 3.6 Scripts
- **Reading:** a List is a JS array, a Struct a plain object without a prototype, Bytes a `Uint8Array` (a
  copy). Items are converted as values are.
  - A list of numbers is read in one call, into a `Float64Array` that becomes the array.
- **Writing:**
  - A plain object is a Struct.
  - A `Uint8Array` is Bytes.
  - An array of strings is a List of Strings. A Flags def takes that (§3.3), so `set(ctx, 'flags',
    ['A', 'B'])` still works.
  - An array of 2, 3, 4 or 16 numbers is still a vector or a matrix, since graph sockets and node outputs
    convert values with no def to go by. A List def takes those (§3.3). An array of numbers of another
    length is a List.
  - Any other array is a List of its items, converted in turn.
  - `list(x)` makes a List whatever `x`'s length, for the rare case that needs it, as `float(1)` makes a
    Float.
- **Facades:** `makeList(items)`, `makeStruct(names, values)`, `makeBytes(bytes)`; `listSize`, `listItem`,
  `listNumbers(out)`, `structSize`, `structName`, `structField`, `bytesSize`, `bytesRead`.
- **Types:** `Value` and `Writable` gain the three; `PropKind`, the packed form of `PathReader` (letters `l`,
  `t`, `y`) and the typed paths (`typed.ts`, `gen_paths.ts`) follow.
- **Script-defined inputs and parameters** (`scriptProp`, `graphProp`) may be of the three kinds: an input
  spec gives an item or the fields.

### 3.7 The datapath
- **A struct member may be of the three kinds,** through an accessor that gives and takes the whole value.
  `addField` maps `Vector<double>`, `Vector<int64_t>`, `Vector<bool>`, `Vector<string>` and
  `Vector<uint8_t>` fields.
- **Inside a value by path:** `ramp.stops[2]` is a list's item, `ramp.stops[2].position` a struct value's
  field, `ramp.stops.length` a list's count.
  - Reading resolves to the item. Writing reads the whole value, replaces the item, and writes the whole
    value, as a write of `location[2]` does today.
  - `ResolvedPath` gains a kind for it, with the steps taken inside the value. Watchers of such a path
    compare the item.
- **Nothing can be inserted or removed by path.** A command does that, on the whole value.

### 3.8 Undo
- A set by path keeps the old and the new value, which the shared payload makes two counts. `byteSize`
  counts a payload once for each record that holds it.
- **Blocks that pointers inside a value name are pinned** as a top-level pointer's block is
  (`command/set_property.cc`, `pinTarget`).

### 3.9 Commands that take sets
- **Inputs that are ids in text become lists of pointers:** `objects` of the scene and object commands,
  `blocks` of block delete and duplicate, and the outputs `blocks` and `objects`.
  - **For one release a List-of-Pointer def also takes the old text** (`id;id`), so that a host built
    against the text form keeps working, and says so once in the log.
  - `matrices` of `core.object.setWorld` becomes a list of Mat4.
- This breaks readers of the outputs: a script that got text gets an array of `Ref`s. Hosts are told
  before the stage lands, as for the optional-properties plan's last stage.

### 3.10 Graphs
- **Parameters may be of the three kinds,** since they are defs. A color ramp's stops are a list of structs.
- **Sockets don't carry them.** `GraphValue` has tables and opaque payloads for bulk data, and `fromProp`
  keeps refusing a List. A node that wants a list on a socket uses a table.

## 4. Edge cases
- **A list of lists, a struct in a struct:** allowed, to the depth limit.
- **An empty list of pointers:** a List with no items. Not the same as an absent input.
- **A struct value with two fields of one name:** can't be made; `ofStruct` checks.
- **A name with a NUL in a struct value:** refused where it is made, as strings are at the script boundary.
- **A pointer inside a value to a block that is deleted:** as for a Pointer property. A strong one keeps
  the block; a weak one is cleared, which here makes that item absent.
  - A list def's item says whether items may be absent (§8). If they may not, the item is removed, and the
    count check doesn't run again.
- **A value from a file that breaks its def** (too many items, a field the def lacks): the entry is kept
  unread, as a value of the wrong type is today.
- **Bytes in text** double in size. A large one isn't remembered (§3.4), and a document's bytes go in files
  as bytes.
- **Two values that share a payload, on two threads:** reading is safe. Nothing writes a payload.
- **`toString` of a huge value:** cut, with the count.

## 5. Stages
| Stage | What | Tests |
|---|---|---|
| V1 | The three types and kinds in memory: payloads, makers, readers, equality, hash, `toString`, the def metas and makers, `validate`, `coerce`, the bag. Every switch made exhaustive. Writing one to a file or to text is Unsupported | Each type made, copied, compared and hashed; a copy shares its payload; `sizeof` is 48; coerce of each kind, with errors that name the index or field; a Vec3 into a list of numbers; keys into Flags; nested values to the depth limit and one past it; a bag with all three; every exhaustive-over-types test updated |
| V2 | Text: the invocation grammar, `formatLiteral` and `literalValue`, `formatValue` and `parseValue`, last-used and tool settings with the size rule, layout arguments | Every form parses and prints back the same; nesting; the old "tuples can't nest" case still fails for tuples; hostile text (unclosed, too deep, too long, bad hex) through the fuzzer; a large input isn't remembered |
| V3 | Files: tags 13 to 15, the nested bodies, the budget, references inside values (entry codec, `BagRefs`), graph definitions, undo's pins | Golden bytes; a round trip of every shape; an older reader (tag unknown) keeps and writes back; pointers inside a list are remapped by duplicate and append, seen by the collector, and cleared when weak; a file that claims a huge count is refused within the budget |
| V4 | Scripts: facades, `toJs` and `fromJs`, the types, `PathReader`, script-defined inputs and parameters | On N-API and WASM: each kind there and back; an array of strings into Flags and into a list; numbers of every length; a struct with a `__proto__` field; a large list of numbers in one call; a script command with a list input and a struct output |
| V5 | The datapath: members of the three kinds, `addField` for vectors, paths into a value, watchers | A member read and written whole; `stops[2].position` read, written with undo and redo, and watched; a write of one item keeps the others; nothing inserted by path; static resolve and the typed TS paths |
| V6 | Commands that take sets (§3.9), with the old text still taken | Each changed command by list and by text; outputs are lists; undo and redo; forgedcc's and UberTopo's callers, by their sessions |
| V7 | Times, and the feature review | A list of 100,000 pointers: made, coerced, copied, saved, loaded, and passed to a command from a script |

- Each stage is gated and pushed on its own.
- V1 to V4 are what "commands take or return a set" and script inputs need. V5 is what a color ramp in a
  property sheet needs. V6 is what breaks hosts.
- Step 5 (schemas in files) maps litestl's arrays, nested structs and blobs onto these three, and needs V3.

## 6. Claims this design depends on
1. A payload behind a counted constant pointer keeps `PropValue` at 48 bytes and its copies cheap.
2. Nothing in coredcc mutates a `PropValue` in place, so sharing a payload is safe.
3. An entry's reference table can hold many references with no change to the file format, and an older
   build treats such an entry as unread and writes it back.
4. `BagRefs` can keep a sequence of cells for one property and stay correct through duplicate, append and
   the collector.
5. The grammar can take `[…]`, `{…}` and `x"…"` without making any text that is valid today mean something
   else.
6. litestl passes a `Vector<PropValue>` argument and return on both backends.
7. Making a Flags def take a list of keys, and a List def take a vector, changes no call that works today.
8. `fromJs` can turn an array of strings into a List without breaking a caller: every such array is written
   to a Flags def today.
9. A path into a value can be resolved, written through and watched with the machinery that components of
   a vector use.
10. The eleven text inputs and outputs can become lists while a List-of-Pointer def still takes the text.
11. Graph parameters of the three kinds need no change to sockets or kernels.
12. The optional-properties plan's rules extend to the three kinds without a new idea.

## 7. Not in this step
- **Lists on graph sockets.**
- **Named struct types for values:** a struct value's shape is a def's field list. Giving it the members of
  a registered struct is possible later.
- **Typed lists stored flat** (a million floats as one array). A list of a million Float values is 48 MB.
  Bulk numbers are a Bytes value with a format tag, or a block's own data.
- **Editing a list in place by path** (insert, remove, move).
- **Schemas in files** (step 5).

## 8. With the optional-properties plan
- Both rewrite `props/value.h`, `props/def.cc`, `props/bag.cc` and `props/value_io.h`, and that plan's O1
  renames `None`. Whichever lands second rebases onto the first.
- **If that plan goes first** (the schedule today): this one starts from `Undefined`, and each of the three
  kinds gets its Optional rule as O2 gave the others. An absent item in a list is `Undefined`, allowed only
  if the item def is Optional.
- **If this one goes first:** O2 has three more kinds to cover, and V1's "being absent" uses today's rules
  (an Optional def takes None).
- Either way V1 doesn't touch what O1 and O2 change in meaning; it adds enumerators and cases.

## 9. Questions for the owner
1. **Which goes first: this step or the optional-properties plan?** That plan waits on a pressure test you
   said you would call. Recommended: this step's V1 to V4 first if that test isn't soon. They add cases and
   change no existing rule, and O2 then covers three more kinds in one pass; waiting holds up script
   inputs, queries and node parameters that need lists.
2. **The name of the second type.** The strategy says "struct", and the datapath already has structs
   (`ApiStruct`, `StructId`), which are something else: registered, with members, reached by pointer.
   Recommended: `Struct` in the API as the strategy has it, with "struct value" in prose, and never "struct"
   alone for it.
3. **Stage V6 breaks the outputs of eleven commands for hosts.** Recommended: do it, with the text form of
   inputs still taken for one release, and tell forgedcc and UberTopo a stage ahead.

## 10. Pressure test record
Not done yet.
