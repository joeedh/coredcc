# A2: list, struct and bytes values (2026-12-04)

- **Status:** draft 3, after two pressure tests (§10, §11). The owner answered the four questions of §9 on
  2026-12-04, each as recommended. **V0 to V5b are built** (`aaab2b2`, `028713c`, `c10e3ac`, `d687486`, `7102b5e`, `1935864`,
  `0d89e52`), and V7, the times and the feature review, is done (`419dcd1`, `70abbb9`). §12 says what
  building found. What works is in [values.md](../values.md).
- **Left: P1a, P2 and P1b.** P1 is split after its pressure test (2026-12-06, §3.9, §13). P1a and P2 are
  pushed in one window with the optional-properties plan's O3, so the hosts change once (the owner,
  2026-12-05, that plan's OQ-O13; §8 here). P1b, pointers that a block keeps, has a plan of its own and is
  built (2026-12-08, [its plan](2026-12-07-a2-p1b-kept-pointers.md), which replaces §3.9's P1b part).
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
- **Each maker has a checked form for input from outside:** `makeList` and `makeStruct` return a `Result`.
  `ofList` and `ofStruct` are the same with a failed check in place of the error, for code that built the
  input itself. Text, files and scripts use the checked forms.
  - A struct's names are unique, not empty and without a NUL. They need not be identifiers.
  - Two struct values are equal when they have the same names in the same order, with equal values.
- **The payload is shared.** A list, struct or bytes value points to a counted, constant payload, so a copy
  is a count and not a copy of the items. `PropValue` stays 48 bytes. The count is atomic.
  - Two values with one payload are equal without looking at the items, which is what a watcher's
    comparison at each flush needs.
- **How a list keeps its items is not part of the API.** Items are read by index, by value, or in bulk as
  numbers; no call gives a span of `PropValue`s. A list of a million numbers can then be kept as an array
  of numbers later (§7) with no caller changed.
- **The heap part is split by type first** (V0, built): a String allocates a string (56 bytes), a Pointer a
  `StableRef` (216), a Mat4 its doubles (128), where each allocated all 400 before. A Pointer item in a list
  is still its 48 bytes, those 216 and an allocation of its own.
- **Equality and hash go into the items.** Every `default:` switch over a type or kind loses its default,
  so that the next new type stops the build.
- **Depth.** A payload knows how deep it is. More than 32 levels can't be made: `ofList` and `ofStruct` are
  a failed check for it in C++, and text, files and scripts refuse it with an error first.
- **Other limits, checked where a value is made from outside:** 2^24 items in one list, 2^16 fields in one
  struct, 64 MiB of bytes in one value.
- **`PropValue::holdsPointer()` and `PropertyDef::holdsPointer()`** say whether there is a pointer at any
  depth. The fifteen top-level tests of §2 become these.
- **`PropValue::deepBytes()`** counts a value with everything it holds, for the byte sizes that undo records
  and payload fields report (`SetProperty::byteSize`, `detail::fieldsMemSize`).
- **The hash is computed at each call,** not kept in the payload. V7 measures whether that is enough.

### 3.2 Three kinds of def
- **`PropertyDef::listProp(name, item)`:** `item` is a def for each element, of any kind but Collection, a
  list's included. Its own name is `item`. Optional `countRange(min, max)`.
- **`PropertyDef::structProp(name, fields)`:** `fields` are defs, with unique names.
  - **The kind is `PropKind::StructValue`,** and the value type `PropValue::Type::Struct`. Scripts already
    get the word `Struct` as the kind of a path that ends on a struct instance (`pathKindName`,
    `bind/ts/index.ts:73`), and a test asserts it, so a kind of that name would make the two the same to
    a script.
- **`PropertyDef::bytesProp(name)`:** optional `maxSize(n)` and `format(tag)`. The tag is text that says what
  the bytes are (`"image/png"`); coredcc keeps it in the def and doesn't read the bytes.
- **Defaults:** an empty list, a struct of its fields' defaults, no bytes.
- **Item and field defs are shared, not copied,** by the defs that hold them, so that copying a def stays
  cheap. They can't be dynamic.
  - A dynamic def of the three kinds may change its count range and nothing else: its item def and its
    fields are fixed.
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
  - It also takes a Vec2, Vec3, Vec4 or Mat4 when the item def is Int, Float, Bool, Enum or Flags: scripts
    send short arrays of numbers as those (§3.6), and read enum and flags items as numbers. Each component
    is coerced as a number given to the item def would be. Not for any other item def: a Vec3 given to a
    list of Vec3 is an error, not three vectors.
- **A Struct def** takes a Struct: each field of the def is coerced from the value's field of that name.
  - A field the value lacks: the field's default. Once the optional-properties plan lands, its rule for a
    missing input applies to each field (§8).
  - A field the def lacks is an error that names it.
- **A Bytes def** takes Bytes, and checks the size.
- **A Flags def also takes a List of Strings,** its keys, and an Enum def a List of one String. Scripts send
  arrays of strings as lists (§3.6). The `|`-joined string stays, in text too.
  - An empty List is no flags. An Enum def doesn't take one.
- **Vec, Quat and Mat4 defs don't take a List.**
- **A value from a file is kept when it is what `coerce` gives back, apart from two things** that `keptValue`
  forgives for the three kinds: a field the def has gained, filled with its default, and a key turned into
  its enum or flags value, which is how those are stored.
  - **Anything else leaves the entry unread, whole,** as a value of the wrong type is today: a field the def
    doesn't have, an item past the count range, a number outside the hard range. The property has its
    default, and the entry is written back as it was. Nothing is dropped by a build that doesn't know it.
  - So a host that removes a field from a struct def hides the saved values until it migrates them. Renames
    and removals are what schemas (step 5) are for.
  - **A graph parameter is stored as coerced.** A parameter is coerced at each read today, and a failure
    gives the default without a word (`graph/def.cc:343-350`). A loaded definition's parameters of the
    three kinds are coerced once when it is loaded and kept so; a read of one then costs a pass and
    allocates nothing. One that doesn't coerce is kept unread with the definition, and reported.

### 3.4 Text
| Form | Is | Example |
|---|---|---|
| `[a, b, c]` or `(a, b, c)` | a sequence | `faces=[3, 7, 12]`, `offset=(0, 0, 1)` |
| `{name=value name=value}` | a struct | `stop={position=0.5 color=(1, 0, 0, 1)}` |
| `x"…"` | bytes, in hex | `key=x"00ff10"` |

- **A sequence is what the def makes of it.** For a Vec, Quat or Mat4 def it is a vector, and its items
  must be numbers. For a List def it is a list, and its items may be any value. So `offset=[0, 0, 1]` and
  `faces=(3, 7, 12)` both keep working. For a Flags def it is its keys: `modes=[A, B]`.
  - Every literal is converted with a def today (`command/literal.cc`), from an invocation, a layout, a
    tool setting and a remembered input alike.
  - A struct's names are bare when they are identifiers, and quoted otherwise: `{"my name"=1}`.
  - The parser counts depth, since it now recurses, and refuses more than 32 levels.
  - A vector is printed as `(…)` and a list as `[…]`.
  - The parser's value becomes a tree; today's is a flat tuple.
- `{…}` and `x"…"` parse as nothing today, in an invocation, a path or a layout attribute.
- **The three kinds are not remembered, and aren't tool settings.** An input of one starts each run at its
  default, in memory as in the preferences file.
  - A remembered set would be given to the next run that doesn't pass one: `mesh.extrude(faces=[3, 7, 12])`
    and then `mesh.extrude()` would extrude 3, 7 and 12 again.
  - An older build drops a command's whole remembered line when one argument doesn't parse.
  - An input that should be remembered can opt in later, with its own rule for what an older build sees.
- **`formatValue`** (for display) shows a list as `[a, b, c]`, cut after 64 items with the count, and bytes
  as their size. Numbers in a list are shown with the item def's unit. `parseValue`, which reads what a
  person typed into a field, doesn't take the three kinds.
- An invocation is still at most 1 MiB. A script that passes a large set passes a value, not text.

### 3.5 Files
- **Tags:** 13 List, 14 Struct, 15 Bytes.
- **Bodies:** a list is a count, then each item as a tag and a length-prefixed body. A struct is a count,
  then each field as a name, a tag and a body. Bytes are a length and the bytes.
  - **An item or field with a tag the reader doesn't know leaves the whole entry unread:** kept as bytes
    with its references and written back, as an entry of an unknown tag is. The length prefix is what lets
    the reader find the entry's end. Dropping the one item would shift every later index, and a save
    would make that permanent.
  - **A pointer inside a value is written with a tag of its own, 16,** and not the top-level Pointer's 12. A
    build from before P1 doesn't know it, so it keeps such an entry whole. With tag 12 it would have parsed
    the list and written every pointer back as the entry's first reference
    (`lib/block_io.cc:44-51`, `:114-118`).
- **An older build:**
  - keeps a block entry of these tags as bytes and writes it back;
  - drops one from a preferences bag, with an issue (§3.4 keeps them out of preferences);
  - can't open a graph definition that has a parameter of these kinds: the graph becomes a placeholder,
    kept and written back. `docs/render-geometry.md`'s kind of note goes in the graph documentation.
- **Budget.** The value codec gains a general charge, used for every item, field and byte read.
- **Enum and flags inside a value are written as keys,** as top-level ones are. A def knows whether it holds
  one (`holdsEnum()`), so a save rebuilds only the values that need it.
- **References inside values** are stage P1 (§3.9).

### 3.6 Scripts
- **Reading:** a List is a JS array, a Struct a plain object without a prototype, Bytes a `Uint8Array` (a
  copy). Items are converted as values are, an Int past 2^53 to a bigint as today.
  - A list whose items are all Floats is read in one call, into a `Float64Array` that becomes the array.
- **Writing,** tested in this order:
  1. a `Ref`, a `FloatValue`, a `QuatValue`, a bound value: as today;
  2. a `Uint8Array`, a Node `Buffer` among them: Bytes. **Today one of length 2, 3, 4 or 16 is a vector.**
  3. an array or other typed array of 2, 3, 4 or 16 items that are all numbers, bigints or booleans: a
     vector or a matrix, as today. Graph sockets and node outputs convert values with no def to go by. A
     List def of numbers takes those (§3.3);
  4. an array of strings, at any length but 0: a List of Strings. **Today it is the String `"A|B"`.** A Flags
     def and an Enum def take the list (§3.3); a String def no longer takes an array;
  5. any other array, the empty one too: a List of its items, converted in turn. A number is a Float and a
     bigint an Int, as they are alone;
  6. a plain object: a Struct of its own enumerable properties with string names.
  - **Arrays, typed arrays and plain objects are told by their tag** (`Array.isArray`,
    `Object.prototype.toString`), and a plain object also by a prototype that is null or has a null
    prototype. `instanceof` fails for one made in NW.js's other realm (`bind/ts/geometry.ts:155-156`).
  - `list(x)` makes a List whatever `x`'s length and items, as `float(1)` makes a Float. It is how a script
    passes three Ints past 2^53.
- **What changes for a script that works today,** beyond the two the owner accepted (question 4):
  - `[]` is a List, where it was no flags. A Flags def takes it (§3.3), so `set('flags', [])` still works.
  - `['']` given to a Flags def is refused by `coerce`, with a ScriptError; it was a TypeError.
  - `[1, '2']` and `[null, 0]` at lengths 2, 3, 4 and 16 are Lists; they were vectors by accident.
- **Facades.** A list is built with a builder object, since litestl can't take a vector of bound values as
  an argument on N-API:
  - `newValueList()`, `valueListAdd(list, value)`, `valueListMake(list)`; `valueListOfNumbers(span)` and
    `valueListOfInts(span)` for a typed array in one call;
  - `newValueFields()`, `valueFieldsSet(fields, name, value)`, `valueStructMake(fields)`;
  - `valueBytesMake(span)`;
  - `valueListSize`, `valueListItem`, `valueListItems(list)`, which says whether every item is a Float,
    every item an Int, or neither, `valueListNumbers(out)`, `valueListInts(out)`, `valueStructSize`,
    `valueStructName`, `valueStructValue`, `valueBytesSize`, `valueBytesRead`.
  - The names start with `value` because `bytesRead` and `bytesByteSize` are a library's
    (`bind/manager.cc:281`).
- **Types:** `Value` and `Writable` gain the three, and the typed paths follow.
  - **The `PropKind` and `PathKind` unions gain them in V1,** since a test that the pre-commit gate runs
    requires the union to match the bound enum (`tests/wasm/enums.types.ts:16`).
  - **The packed form of `PathReader`** nests the letter coding it has: an entry of the three kinds has the
    letter `l`, `t` or `y`. A list's payload is an array of pairs, each a value's own letter and payload; a
    struct's is an array of triples that start with the field's name. Enums inside come without keys.
  - **The JSON of metadata,** which has the def: a list is an array, a struct value an object, and enums
    inside are keys.
  - **Bytes are hex in both,** as in the text form. Scripts read bytes of any size through the facades.
  - **A property's metadata carries its item def, its fields, the count range and the bytes' limits**
    (built in V1), which the typed paths need.
  - `{names: true}` gives keys for enums and flags inside a value too, where a def is known.
- **Between V1 and V4 a script can't read the three kinds:** `toJs` throws, and says which type. No command
  of coredcc returns one before V4. A host's C++ command that does is not for scripts until then.
- **Script-defined inputs and parameters of the three kinds** wait for the script-inputs plan's way of
  describing an input (§8). Until then a script takes and returns them through inputs that C++ defines.

### 3.7 The datapath
- **A struct member may be of the three kinds,** through an accessor that gives and takes the whole value.
  `addField` maps `Vector<double>`, `Vector<float>`, `Vector<int64_t>`, `Vector<int32_t>`, `Vector<bool>`
  and `Vector<string>` fields to lists, and a `Vector<uint8_t>` field to bytes.
  - **Such a member builds its value at each read:** a watcher's re-read, a write of one item and an undo
    each allocate the whole list. A member that is read often keeps a `PropValue` and gives that.
- **Inside a value by path:** `ramp.stops[2]` is a list's item, `ramp.stops[2].position` a struct value's
  field, `ramp.stops.length` a list's count. A component or an enum key may come last:
  `ramp.stops[2].color[0]`.
  - This is new machinery, beside a vector's one trailing component: `ResolvedPath` gains a kind with the
    steps taken inside the value.
  - `resolve` checks the steps against the def (a field's name, that a step fits the kind) and reads
    nothing. A step past a list's end is found when the value is read: `getValue` and `setValue` answer
    OutOfRange.
  - **The metadata of such a path is its item's or field's def:** `getMeta`, the path's kind name, and the
    keys of an enum item come from it. `.length` is a list's only; a struct value's field may be called
    `length`.
  - **An undo handler of a member is called with the whole member,** as it is for a component: the path it
    gets is the canonical one. Those that exist (`scene/active_attributes.cc`, graph parameters,
    UberTopo's `complex_set_undo`) are checked in V5.
  - Writing reads the whole value, replaces the item, and writes the whole value. Undo keeps the whole
    member, as it does for a component, so it stays right when the list's length changes in between.
  - A watcher of such a path compares the item, and hears OutOfRange once when the list shrinks past it.
  - **An index is a place, not an identity.** After an insert, `stops[2]` is another stop. A gesture that
    writes `stops[2].position` while something inserts a stop writes to the stop that is third now.
- **Three commands edit a list member by path,** each a whole-value write with undo: `core.list.insert(path,
  index, from)`, `core.list.remove(path, index)`, `core.list.move(path, from, to)`. A layout can then add
  a stop without a script.
  - **`insert` takes no value.** A literal is converted by its input's def before the command runs
    (`command/executor/invoke.cc:28-31`), and no def can say "an item of that path's list". It inserts the
    item def's default, or a copy of the item at `from`; the caller then sets fields by path, in the same
    gesture.

### 3.8 Undo
- A set by path keeps the old and the new value, which the shared payload makes two counts. `byteSize`
  counts a payload once for each record that holds it.

### 3.9 Pointers inside values (stage P1, after the optional-properties plan's O2)
Rewritten 2026-12-06 against master `5665be7`, which has O1 and O2, and split in two after its pressure
test (§13). Paths are under `source/coredcc/`.

**The split**
- **P1a is a list of pointers as a value that nothing stores:** a command's input or output, and a member
  that is computed and read-only. It is all that P2 needs, and it is pushed with O3 and P2.
  - `validate` stops refusing a def that holds a pointer inside (`props/def_compound.cc:383`).
  - **Text:** an item of a list of pointers in an invocation is resolved as a Pointer argument is, by ref
    text or a path, with the Context, and narrowed to the item def's target. `""` is an absent item.
    `listLiteral` and `literalValue` take no Context today (`command/literal.cc:208`, `:358`), and
    `inputsFromInvocation` routes only a top-level Pointer to `parsePointer` (`command/invoke.cc:29`).
  - **A layout's validation** of such an argument checks each item (`layout/validate.cc:313`).
  - **Scripts:** an array of Refs each way, with `undefined` for an absent item, and the nested path reader.
  - **Narrowing:** `parseLiteral` and `inputsFromInvocation` coerce with the Runtime, so a Ref typed as its
    real struct goes into a list whose items target a base struct (`coredcc.SceneObject` into
    `coredcc.Object`). Script run inputs and `copyEntry` already do.
  - **Where such a value can't be kept, it is refused,** since nothing would hold its cells:
    - `ApiRegistry::add`, for a member that can be set and whose def holds a pointer inside
      (`api/struct.cc:168`). A read-only member computes its Refs at each read, as a Pointer member's
      `get` does, and is allowed. `addField` for a kept `PropValue` or `Vector` is refused, being settable.
    - `BagRefs::setAt`, with Unsupported, and the file writer, as today (`props/value_io.cc:287`).
    - A node type's parameter (`graph/node_type.cc:484`), and a graph's stored extras, on a set
      (`graph/def_edit.cc:279`) and on a read (`graph/def_io.cc:234`, which tests only the top type).
  - **A path into a value may end at a pointer place** of a read-only member: the read gives the Ref, or
    `Undefined` for an absent item, as `resolve_inside.cc` does today. A step after it stays
    InvalidArgument, and a pointer argument can't be such a path (`literal.cc:424`).
  - Command inputs hold their pointers without cells, pins or remapping, as a Pointer input does today.
- **P1b is a list of pointers that a block keeps:** cells, the file form, the two views and undo. Everything
  below this list is P1b's design.
  - **It is not built with P1a.** Nothing uses it: P2 changes only inputs and outputs, and neither host
    keeps a list of pointers in a block. Every break the pressure test found is in it.
  - It doesn't break hosts, so it needn't be in the window with O3. It is built when a block type needs
    it, after a pressure test of its own, with the changes §13 lists.

**What exists**
- **`lib/bag_refs.h`:** `BagRefs` keeps one `RefCell` for each Pointer property of a bag, by name. The cell is
  the truth for the target: `value()` rebuilds the pointer from it, and `forEachRef` reports it to the
  collector, duplicate and append, which rewrite cells in place.
- **A cell keeps the id of a block that isn't Live** (a deleted block still in the history, a placeholder for
  a missing one). `Library::resolveRef` answers null for it, so a Pointer member reads `Undefined`, and reads
  the block again when it is back.
- **`lib/block_io.cc`:** an entry is a name, a tag, its reference rows, and a body. A Pointer's body names
  "the entry's first row" (`EntryCodec::writeBlockId` writes 0). `BlockReader::bag` takes an entry only with
  at most one row.
- **`command/set_property.cc`:** undo of a Pointer member with a `PointerAccessor::cell` writes the cell when
  the old target isn't Live, since the value that was read there is `Undefined`. Pins are a vector searched
  for each pin.
- **O2 has the rules** (plan 13 §4.5): `validate` refuses a Pointer item or field def that isn't Optional
  (`props/def_compound.cc:343`, `:361`); an absent item is `Undefined` in its place and an absent field is
  left out; `coerce(rt, …)` narrows at every depth; `sameTarget` is in `props/ref.h`.
  - `validate` still refuses every def that holds a pointer inside (`def_compound.cc:383`). P1 removes that.

**The two views of a value that holds pointers**
- **The live view is what `get` gives:** an item whose target isn't Live is `Undefined` in its place, and a
  field is left out. The list keeps its length. This is what scripts, layouts and commands read.
- **The stored view has every link,** also to a block that isn't Live. It is what a file is written from,
  and what undo keeps.
- **A write takes either.** A pointer to a block that isn't Live is stored, and reads as absent until the
  block is back.
- **Why two:** with the live view alone, a write of one item, or `core.list.insert`, would read the list,
  change it and write it back without the links it couldn't see. A file opened without a library it links
  to would lose those items at the first edit of the list.
  - So everything in coredcc that reads a member to write it back reads the stored view: a write through a
    path into the value (`widen` in `api/resolve.cc`), the three list commands, and `SetProperty`'s old and
    new values.
  - A script that reads the list and sets a changed copy does lose the hidden links, and undo brings them
    back. `docs/values.md` says to use the list commands.
- **`ValueAccessor::getStored`** is the new optional accessor: the stored view, for a member whose `get`
  hides links. `getStoredValue(ctx, rp)` in `api/resolve.h` reads it, and falls back to `get`.
  - `ValueAccessor::save` stays what it is. A member with `getStored` doesn't need it for its links.

**Cells**
- **`BagRefs` keeps a sequence of cells for a List or Struct property that holds pointers,** beside the one
  cell of a Pointer property.
  - **One cell for each pointer place,** in the order a walk of the def over the value meets them: a list's
    items in order, a struct's fields in the def's order. A place that is absent has a cell with no target.
    An Optional list or struct field that is absent has no places.
  - **`setAt` makes them from the value** it stored: the block a pointer names, or no target for an absent
    place and for a pointer that isn't into a block.
  - **`value()` is the stored view.** It walks the def over the bag's value and the cells: where a cell has
    another target than the value, the pointer is rebuilt, with the def's target type when the value had
    none; where a cell has no target and the value has a block, the place is absent. If nothing differs the
    bag's value is returned as it is, sharing its payload.
  - **`liveValue(lib, bag, index)` is the live view:** the same walk, with `Library::resolveRef` for each
    cell.
  - **`forEachRef` visits them all,** so the collector sees them, and duplicate and append remap them.
  - If the cells and the places ever disagree in number, the value's own pointers are used. Nothing should
    make that happen; it isn't a check, because a foreign provider may write cells.
- **A host member that holds pointers in a value keeps it in a bag with a `BagRefs`,** and gives `get` as
  `liveValue`, `getStored` as `value`, and `set` as `setAt` followed by `Library::noteRefsChanged`.
  - `addField` for a kept `PropValue` or a `Vector` refuses a def that holds a pointer (a check, where the
    member is declared): such a field has no cells, so the collector would free its targets.
- **Cost:** a cell is 40 bytes, so a list of 100,000 pointers has 4 MB of cells beside its 4.8 MB of items.
  `value()` and `liveValue` are one pass with no allocation unless something differs.

**Files**
- **A pointer inside a value has tag 16.** Its body is one byte, 0 or 1, and for 1 the body a Pointer has.
  An absent item is tag 16 with 0. So a list of pointers holds a tag 16 whatever its items are, and a build
  from V3 to O2 keeps the entry whole, as it does for any item tag it doesn't know.
  - An absent Pointer field is left out, as every absent field is. A struct with nothing else unknown is
    then parsed by an older build, which loses nothing: there was no reference.
  - Tag 12 inside a value stays an error to read, and tag 16 outside one is an error.
- **Rows:** the entry has one row for each pointer into a block, in the order they are written, and
  `EntryCodec` gives out 0, 1, 2 and so on, in place of always 0. An absent place has no row.
- **`BlockWriter::bag`** writes the stored view, with enums as keys, and takes the rows from the cells.
  `BlockReader::bag` takes a List or Struct entry whose rows are as many as its pointers into blocks, and
  sets it with `BagRefs::setAt`, which makes the cells.
  - A row whose target wasn't saved comes back null, and the item reads absent: the first save after a
    delete writes it so (`lib/io/library_io.h`).
- **`keptValue` compares pointers with `sameTarget`.**
- The plain codec (`ValueCodec`, ids by client name) writes tag 16 too. Nothing stores such a value through
  it today.

**Undo**
- **`SetProperty` keeps the stored view** as its old and new values, when the member has `getStored`. A
  write of the old one puts back every link, since a write takes pointers to blocks that aren't Live.
- **It pins every block either value names,** at any depth. The pins become a set, found by handle, so
  100,000 are linear.

**Paths, in P1b**
- A write through a path that ends at a pointer place sets that one item through the stored view.

**Refused in both**
- **Graph parameters:** a Pointer parameter stays the one way for a node to refer to a block.
- **Tool settings and remembered inputs** don't take the three kinds (§3.4), so no pointer inside reaches
  them.

**What P1b's design must change, from its pressure test (§13)**
- **Rows in files.** A save writes the row of a deleted target null, and the value read back then has one
  pointer fewer than the entry has rows.
  - The reader counts rows by the codec's reads, and takes an entry whose indices are 0, 1, 2 in order,
    each once. A null row gives an absent item.
  - An entry with a pointer inside that no bag takes is kept as bytes with its rows, never as a parsed
    value: written from a parsed value, the pointers after an absent one would take the wrong rows. This
    holds for `BlockReader::entries` too, which scene objects, the driver list and graph extras use.
  - A presence byte other than 0 or 1 is Unsupported, so the entry is kept whole.
- **Narrowing on every write path:** `setValue`, `insideSet`, and a `BagRefs::setAt` that takes the Runtime,
  which `BlockReader::bag` uses with `sameTarget` in `keptValue`.
- **The stored view outside `SetProperty`:** a script command's own `undo`, and a C++ undo handler, read with
  `get` and write back. Scripts get a stored read, or such a write is refused; `ApiRegistry::add` refuses a
  settable member that holds pointers and has no `getStored`.
- **Costs.** The items of 100,000 pointers are about 26 MB, not 4.8: each holds a 216-byte ref. `listItem`
  copies the item, so the walk needs a reader in `props/` that doesn't. After a duplicate the cells differ
  from the bag's value for good, so the stored view is written back or cached. Ids are compared canonical.
  One edit of a large list keeps two whole lists in the history.
- **`BagRefs` for a list property:** what `reset`, `isSet`, `find` and `cell(name)` mean. A pointer into a
  block with no cell fails the write, as today.
- **A write checks a Live target** (it resolves, and is of the item's struct), as `setPointer` does.
- **A member on an owner that isn't a block** (a tool, the context) has no provider: say that its list is
  weak, not remapped, and filtered by its getter.

### 3.10 Commands that take sets of blocks (stage P2)
Refreshed on 2026-12-06 against the code after O3 (`optional-o3`) and P1a, and changed by its pressure
test (§14).

- **The defs that change.** Each item is a Pointer to any block (`StructId()`), Optional as every item
  Pointer must be, which is what the commands' singular `object` and `block` inputs already are.
  - `objects`, the input of the scene and object commands (`objectsInput()`): a List, still Optional and
    NotRemembered. Not given means "the selection" (or `object`), as now. An empty list is what empty text
    was: "objects: no object is named" where a command needs one.
  - `objects` of `core.object.setWorld`: a required List. `matrices`: a required List of Mat4, one for
    each object.
  - `blocks`, the input of `core.block.delete` and `core.block.duplicate`: a List whose default is the
    empty list.
  - The outputs `blocks` of `core.block.duplicate` and `objects` of `core.object.duplicate`: Lists, always set.
- **Why the item target is "any block" and not the object struct:** the commands check membership and
  liveness themselves and name the block in their errors; a typed item would move those refusals into
  `coerce` with other codes and messages, and would make every caller's refs need narrowing. With "any",
  no ref ever needs retyping, so nothing narrows and plain `PropertyBag::set` takes whatever ref a host has.
- **Helpers, in a new `lib/block_list.h`:**
  - `PropValue blockList(std::span<const BlockId>)` and `blockList(const Library &, std::span<const
    BlockHandle>)`: a list of refs, each to a block and untyped. A null id, and a handle that names no
    block, give an absent item, which the commands refuse.
  - `Result<Vector<BlockId>> blockIdsOf(const PropValue &list, std::string_view name)`: the ids in order,
    twice for one given twice.
    - An absent item is InvalidArgument and names its place: "objects[2]: no block is given".
    - So is a ref whose owner isn't a block: "objects[2]: not a block".
    - A ref to a place inside a block gives that block, as the singular `object` and `block` inputs do.
  - **Each reader keeps its own checks,** since they differ today and tests hold them:
    - `blocksNamed` (`objects`): each block once, in the order given; a block that isn't Live is NotFound,
      "objects: there is no block <id>".
    - `blocksInput` (`blocks`): each block once; a block the library doesn't have is FailedPrecondition,
      "blocks: no such block <id>". It has no Live check: block delete takes detached and placeholder
      blocks, and says itself what it refuses.
    - `setWorld`: refuses a block given twice, a count of matrices that differs from the objects', and no
      objects, each as InvalidArgument as now.
  - **A command that doesn't read `objects` doesn't check it:** `core.scene.select` with ALL or NONE.
- **Behaviour that changes besides the type:**
  - **`blocks` is no longer remembered.** As a String with a default it was kept as a last-used input, so
    an invocation by text of `core.block.delete` without `blocks` got the last run's ids. No List is
    remembered (`storable` in `command/last_used.cc`), so that stops, the `commandDefaults` member for it
    goes, and a saved `blocks="…"` line of preferences is dropped at load as an unknown one is.
  - **A NaN in `matrices` is OutOfRange from the set,** where the command said InvalidArgument: a Mat4 item
    is coerced as any Mat4 is.
  - **`lastCommand().inputs.objects` and the two outputs read in scripts as arrays of Refs,** where they
    were strings.
- **This breaks hosts, with no grace in C++ or for scripts that pass values.** A host that sets `objects`
  to `formatBlockIds(…)` text gets a type mismatch from the set, and one that reads an output with
  `asString()` fails a check. A script's `run(id, {objects: blockIdText(…)})` is a type mismatch too: it
  passes the Refs.
  - `blockList(…)` makes the value, so the change at each call is one line. forgedcc has one such call in
    its kit (`kits/renderkit/src/look_at.cc:153`).
  - **In text, the old form still works for one release:** a quoted string given for a List whose items are
    Pointers is read as `formatBlockIds` text, where literals are converted (`listLiteral` in
    `command/literal.cc`, which invocations, layout validation and remembered inputs all reach). Agents,
    scripts that invoke by text, and saved layouts keep working.
    - It covers every such List, a host's own too: the alternative is a mark on the def for one release.
    - Text that isn't ids is InvalidArgument, starts with the input's name, and says both forms.
    - `matrices` has no grace: only `setWorld` takes it, and its one caller by text is coredcc's own
      script wrapper.
    - It is removed by a task-list row of its own, a release after the push.
  - **An invocation by text carries fewer blocks than before:** an item is a quoted reference, 53 to 75
    bytes by whether it names its type, against 39 for an id in the old text, and an invocation is at most
    1 MiB. That is 14,000 to 20,000 blocks, down from about 27,000. A larger set is given as a value
    (`run`), or is the selection.
  - **coredcc's own callers change with it:** `tool/select_tool.cc`, `scene/transform_commands.cc` (the
    delete of objects), `scene/duplicate_commands.cc`, `command/library_commands.cc`, and the script
    wrapper `setWorld` in `bind/ts/scene.ts`, which goes from an invocation's text to `run` with values.
    `blockIdText` stays, as the way to get a block's id as text.
    - **Two spikes that no gate builds** set `objects` as text and change by hand:
      `apps/ubertopo-spike/test_ubertopo_spike_adapter.cc` and `apps/unreal-spike/…/SpikeDoc.cpp`.
    - Comments that say "text": `bind/ts/scene.ts`, `bind/ts/library.ts`, `scene/commands.h`,
      `command/block_commands.h`.
- Hosts are told a stage ahead, when O2 lands. P2 is pushed with P1a and the optional-properties plan's
  O3, once forgedcc and UberTopo each have a commit ready for all three (§8).
  - **Both were told on 2026-12-06.** UberTopo has no caller to change. forgedcc has one C++ set and three
    test invocations by text, which keep working.
- **P2 is built on O3, not before it.** It edits the same command registrations and scene tests as O3, about
  130 call sites in tests, and P1a showed that building early buys a rebase of each.
- **What P1a's times ask of P2** (§12): a set of 100,000 objects must not cost more as a list than as text.
  - **Where the time goes now:** copying a Pointer value allocates its ref (216 bytes), and `listItem`,
    `coerceList` (it coerces each item into a new value to compare) and `narrowed` (it rebuilds every list
    that could hold a pointer) each copy every item.
  - **`PropValue::listEach(f)` visits the items by reference.** It is a visit and not a span, which §3.1
    rules out so that a flat payload can come later: such a payload would hand the visit a temporary.
    `listItem` by value stays for callers.
  - **`coerceList` doesn't copy an item that conforms:** an Undefined item of an Optional item def, and a
    Pointer whose type the item def takes, are passed over without a call to `coerce`. A list that conforms
    comes back as the value given, sharing its payload, as now.
  - **`coerce` with the Runtime looks before it rebuilds:** it visits for a ref that needs retyping, and
    returns the value given when there is none.
  - **Then it is measured again,** on the values benchmark and on `bench_scene_commands`, which runs the
    bulk commands, against programs kept from before P2. The bar, for 100,000:
    - made, set in a bag and read, together, under what the text costs to format and parse (46 ms in §12);
    - coerced and set under 10 ms each, since a list that conforms is only looked at;
    - no bulk command slower than with text.
    - Making it stays near 17 ms, an allocation for each ref, which only the smaller ref below removes.
      Formatting the text was 24 ms.
  - **The size is not fixed in P2.** 264 bytes a pointer is the ref's inline room for two key segments,
    which a pointer to a block doesn't use. A smaller ref, or a flat payload for a list of block pointers,
    is a change to `props/value` of its own.
    - **A record's inputs and outputs count toward the history's budget from P2 on.** `CommandRecord::
      byteSize` left them out, so the budget saw neither the old text nor these lists. With them counted,
      a history of bulk commands on 100,000 objects (26 MB each, and `core.object.duplicate` keeps about
      three such lists in its sub-records) drops old records sooner, which is what would show that the
      smaller ref is needed.
- **Tests:** the fixtures' helpers that made id text make lists; invocations in script tests write
  `objects=["ref", "ref"]`; the grace has its own test in C++ and one in script, and so has each new
  refusal (an absent item, a ref that isn't to a block, a matrix count that differs).
  - `tests/bind/optional_inventory.txt` changes: the 16 `objects` inputs, `setWorld`'s two and the two
    outputs become `List`, with an `item …[] Pointer->* optional` line for each list of pointers.
    `docs/optional-audit.md` says what they are.
- **Not measured, and without a bar:** the script wrapper `setWorld` with 100,000 objects by value, and
  `lastCommand()` turning such an input into script values.

### 3.11 Graphs
- **Parameters may be of the three kinds,** since they are defs: a color ramp's stops are a list of structs.
  Enum items inside are stored as keys.
- **Sockets and literals don't carry them.** `GraphValue` has tables and opaque payloads for bulk data, and
  `fromProp` keeps refusing a List.

## 4. Edge cases
- **A list of lists, a struct in a struct:** allowed, to the depth limit.
- **An empty list of pointers:** a List with no items. Not the same as an absent input.
- **A struct value with two fields of one name,** or a name with a NUL: can't be made. From a file, text or
  a script it is an error (`makeStruct`), and never a failed check.
- **A value from a file that breaks its def** beyond what §3.3 forgives (too many items, an item of the
  wrong type, a field the def lacks, a number out of range): the entry is kept unread, as a value of the
  wrong type is today.
- **Bytes in text** double in size, and are never remembered.
- **Two values that share a payload, on two threads:** reading and dropping are safe. Nothing writes a
  payload.
- **`toString` of a huge value:** cut, with the count.
- **A block with a property of the three kinds, between stages V1 and V3:** a save fails and names the
  kind, and so do a duplicate and an undo that snapshots the block, which write the same payload
  (`lib/duplicate.cc:132`, `command/block_snapshot.cc:170`). No def in coredcc is of the three kinds before
  V3, so only a host that adopts V1 early sees it. Hosts are told to wait for V3.

## 5. Stages
| Stage | What | Tests |
|---|---|---|
| V0 | The heap part split by type. No change of behaviour. **Built** | The existing tests; what a String, a Pointer and a Mat4 allocate, by litestl's memory counter |
| V1 | **Built.** The three types and kinds in memory: payloads, the makers and their checked forms, readers, equality, hash, `toString`, depth, `deepBytes`, the def metas and makers, `validate`, `sameAs`, `coerce`, the bag, `holdsPointer`, `holdsEnum`. Every switch exhaustive. The TS `PropKind` and `PathKind` unions; `toJs` refuses the three by name. Defs that hold a pointer inside are refused. The three kinds are not remembered (`storable`, the `CommandDefaults` members), not tool settings, and not saved (`valueTag` has none: Unsupported, naming the kind) | Each type made, copied, compared and hashed; a copy shares its payload; `sizeof` is 48; coerce of each kind, with errors that name the index or field; a conforming list comes back with its own payload; a Vec3 into a list of numbers, of enums and not into a list of Vec3; keys and the empty list into Flags and Enum; depth 32 and 33; a struct with two fields of one name is an error from `makeStruct`; a bag with all three; a def with a pointer inside refused; a list input isn't remembered |
| V2 | **Built.** Text: the parser's value as a tree, with a depth count; sequences by def, structs, bytes; `formatLiteral`, `literalValue`, `formatValue`; layout arguments | Every form parses and prints back; `[1, 2, 3]` for a Vec3 and `(1, 2, 3)` for a list still work; `[A, B]` for flags; a nested sequence for a Vec is an error; hostile and deep text through the fuzzer. `tests/parse/test_invocation.cc`'s flat tuple and "tuples can't nest" change |
| V3 | **Built.** Files, without pointers: tags 13 to 15, the nested bodies, the general charge, `keptValue` for the three kinds, enum keys inside a value, graph definitions and their stored coerced parameters | Golden bytes; a round trip of every shape; a block entry of an unknown tag kept and written back; an unknown tag inside a list, tag 16 too, leaves the whole entry unread and written back the same bytes; a struct def that gained a field (kept), one that lost one and an item out of range (unread); a graph parameter whose def changed; a file that claims a huge count refused within the budget; duplicate and block-snapshot undo of a block with the three kinds |
| V4 | **Built.** Scripts: the builders and facades, `toJs` and `fromJs`, the types, `PathReader`'s nested form, the catalog's item and field defs | On N-API and WASM: each kind there and back; the six writing rules and each listed change; an object from another realm, on the test app; a struct with a `__proto__` field; a list of 100,000 Floats and one of 100,000 Ints in one call each way, Ints past 2^53 exact; `get` then `set` of a list of enums at lengths 3 and 5; a command with a list input and a struct output, added to the test app's module and run from a script. `tests/wasm/spike.test.ts:152` and `:156` change |
| V5a | **Built.** The datapath, whole values: members of the three kinds, `addField` for a kept `PropValue` and for vectors, undo and watchers of the whole member; such members on the test app, and the path reader's nested form read by a script | A member read and written whole, by C++ and by a script; a refused write leaves it; an Int too wide for the field; undo and redo; a watcher that hears a change and not an equal set; the path reader's list, struct and bytes |
| V5b | **Built.** The datapath, inside a value: paths into a value and their metadata, watchers of them, the three list commands | `stops[2].position` and `stops[2].color[0]` read, written with undo and redo, and watched; OutOfRange at read time; a write of one item keeps the others; the metadata and kind name of a path into a value; a write into a value on a member with an undo handler of its own; insert (default, and a copy), remove and move with undo; static resolve and the typed TS paths |
| P1a | **Built** (`801afeb`). Pointers inside a value that nothing stores (§3.9). Pushed with O3 and P2 on 2026-12-06 | A def with a pointer inside validates, and a Pointer item def that isn't Optional doesn't; an invocation with a list of refs and of paths, an absent item, a ref of a subtype, and one of another type refused; a layout argument with such a list, good and bad; a command with a list-of-pointers input and output run from C++ and from a script, with `undefined` in the array; a read-only member that gives a list of Refs, read whole and by index from C++ and a script; a settable member, `addField`, `BagRefs::setAt`, a node parameter and a graph extra with a pointer inside refused; the file writer still refuses one |
| P1b | Pointers inside a value that a block keeps (§3.9): cells, files, the two views, undo. Built on 2026-12-08 from [its own plan](2026-12-07-a2-p1b-kept-pointers.md), after its own pressure test | Cells for a list of pointers; duplicate with targets inside and outside the set; append; the collector; a target deleted and brought back, with the item absent and then there again, the list's length unchanged; a save while it is deleted, loaded and saved again, for an entry a bag takes and one it doesn't; undo of a whole-list write over an absent item; a write of one item, and `core.list.insert`, with another item's target deleted, which is there again after the undo of its delete; pins of 100,000 blocks in linear time; a file read by a build without P1b |
| P2 | **Built** (`ef97608`). Commands that take sets of blocks (§3.10). Built on P1a; pushed with O3 and P1a on 2026-12-06 | Each changed command by list, and by the old text in an invocation; outputs are lists; undo and redo; forgedcc's and UberTopo's callers, by their sessions |
| V7 | Times, and the feature review | Lists of 100,000 Ints and of 100,000 pointers: made, coerced, set in a bag, watched, saved, loaded, passed to a command from a script. What decides whether a list of numbers gets a flat payload (§7): more than 10 ms for any of those on the Int list |

- Each V stage is gated and pushed on its own. V1 and V3 land close together, and hosts take V3.
- P1a and P2 are each gated, and pushed in one window with O3 (§8). P1b is pushed on its own.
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
13. An older build's last-used reader loses nothing it had when it meets what §3.4 lets through.
    **Survived, and no longer needed:** draft 3 remembers none of the three kinds.
14. Splitting the heap part changes no behaviour. **Survived,** and V0's tests and CI agree.
15. `keptValue` can be lenient for the three kinds without making a loaded value differ between two loads
    of one file. **Survived as worded; broke in what it allowed:** a load and a save by an older build lost
    fields and items. Draft 3 forgives two things only (§3.3).
16. An index checked at read time is enough for every caller of `resolve` that today trusts a resolved
    path to be readable. **Survived** for the callers there are.
17. (new) An undo handler of a member needs no change for a write into the member's value, since it gets
    the canonical path.
18. (new) A build from V3 to V5 that meets tag 16 inside a list keeps the entry's bytes and references
    exactly, through a save.
19. (new) Coercing a graph definition's parameters once at load leaves no reader that depended on the
    coerce at each read, for a def that changes after the load (a node type registered again).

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
- **Plan 13's v5 answers the four** (2026-12-05, its §4.5, all in its O2):
  - A Pointer item def must be Optional, and no other item def may be. A Pointer field must be Optional too.
  - An absent field is left out of the struct, never held as `Undefined`: `makeStruct`, `ofStruct` and
    `coerce` drop it. This changes what V1 built, in O2.
  - A struct input's field is required unless it is Optional or has an explicit default. The bag records
    the first required field the given value lacked, at any depth, and `start` refuses the run on it. Until
    O3 a missing field still gets its default.
  - `coerce(rt, …)` narrows at every depth, and the inventory walks item and field defs.
- **O3, P1 and P2 are pushed together** (the owner, 2026-12-05, plan 13's OQ-O13). Each breaks hosts, so they
  change once. The three are built in order, O3, then P1, then P2, each gated, and pushed in one window once
  forgedcc and UberTopo each have a commit ready for all three.
  - So O3 stays off `origin/master` while P1 and P2 are built on it. They are built on O3's local branch,
    which a worktree can read without a push.
- **Plan 14** defines how a script describes an input. Script-defined inputs of the three kinds follow its
  form, and aren't in V4.

## 9. Questions for the owner
**Answered 2026-12-04: "Yes to all", each as recommended.** So: V0 to V5 start before the optional-properties
plan, which then rebases and covers three more kinds; the type is `Struct`, "struct value" in prose; P2
changes the id-text inputs and outputs to lists, with the hosts told a stage ahead and landing together; an
array of strings from a script becomes a list, and a `Uint8Array` becomes bytes at every length.

**One thing the second pressure test changed in an answer:** the property kind is `PropKind::StructValue`,
since `Struct` is already what a script is told for a path to a struct instance (§3.2). The value type, its
makers and the def maker keep the name the owner chose: `PropValue::Type::Struct`, `ofStruct`, `structProp`.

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

## 11. Second pressure test
One test, 2026-12-04, of draft 2, by a fresh agent given the plan and the repositories, and not the author's
reasoning. It read code and compiled one file for sizes: `Heap` 400 bytes, `StableRef` 216, a litestl string
56, `PropValue` 48, `PropertyDef` 624.

### Survived
- Claims 13, 14 and 16; claim 15 as worded.
- A sequence read by its def: every literal is converted with a def, and neither host uses the parser's
  values directly. `{` and `x"` are free.
- A payload's identity implies equality, NaN included.
- The threading the plan assumes: the API is single-threaded and kernels run on the main thread.
- N-API can't take a vector of bound values, and spans work on both backends.
- The hosts compile through V1: neither switches over a kind or a value type.
- forgedcc's id-text callers are the four the plan names. UberTopo has none.
- Hostile counts are bounded by the bytes left and by the load's budget.

### Broke, and what changed
- **A kind named `Struct` is the same word a script gets for a struct instance.** → `PropKind::StructValue`
  (§3.2, §9).
- **V1 couldn't pass the pre-commit gate** without the TS unions. → They are in V1 (§3.6).
- **`bytesRead` is a library's facade.** → The facades start with `value` (§3.6).
- **A plain object by its prototype fails across NW.js's realms.** → By tag (§3.6).
- **More scripts change meaning than question 4 listed.** → Bigints and booleans stay vectors at the vector
  lengths; the rest is listed (§3.6).
- **`set(path, get(path))` failed for a list of enums at lengths 2, 3, 4 and 16.** → A vector goes into a
  list of any item that takes a number (§3.3).
- **The lenient rule lost data through an older build,** and didn't reach graph parameters. → Two things
  forgiven and the rest unread; graph parameters stored as coerced (§3.3).
- **An unknown item tag, skipped, shifted every later index.** → The whole entry is unread (§3.5).
- **A build between V3 and P1 would have written every pointer of a list back as the first.** → Tag 16
  (§3.5, §3.9).
- **`core.list.insert` had no def for its value.** → It takes none (§3.7).
- **A remembered set would be given to a later run.** → The three kinds aren't remembered (§3.4).
- **Duplicate and snapshot undo fail between V1 and V3 too.** → Said, and the two stages land together
  (§4, §5).
- **`addField` members allocate at each read.** → Said, with the way out (§3.7).
- **"Affordable" overstated the split.** → The numbers (§3.1).
- **A struct with duplicate names from a file would have been a failed check.** → Checked makers (§3.1).
- **The grace period for id text missed layout validation.** → It is where literals are converted (§3.10).

### Added from what it found undefined
- What `keptValue` forgives; what a dynamic def may change; struct names, equality and hash; the empty
  list; `[A, B]` for flags; numbers and bigints in an array; the nested packed form; `parseValue`; the
  `addField` mappings; a field called `length`; the metadata of a path into a value.
- Unlisted work, now in the stage table: `deepBytes`, `valueTag`, `storable`, the parser's depth count,
  enum keys inside a value at save, an Int read facade, the test command, coredcc's own id-text callers.

### Still unverified
- Claims 17 to 19, which this revision added.
- That tag 16 is kept by a V3 build: a reading of today's codec against the stage order.
- litestl: an `int64_t` span from a JS array on each backend; `Vector<bool>`.
- Plans 13 and 14 against this plan, line by line; whether the re-run plan's stage C2 hashes inputs.
- The test app's script hosts and its bus, for how values cross them.
- Every time: nothing has been measured.

## 12. What building it found
- **V0** (`aaab2b2`, 2026-12-04): the heap part is three parts, chosen by the value's type.
  - `heapBytes()` is new: what a value keeps outside itself. The test also reads litestl's memory counter,
    so an allocation larger than the part fails it.
  - Three deliberate faults were each caught: a Mat4 not freed, a Pointer copied as null, a String copied
    as empty.
- **V1** (`028713c`, 2026-12-04): the three types and kinds in memory. Twelve deliberate faults were each
  caught by its tests.
  - **New files:** `props/value_compound.cc` (payloads, makers, readers) and `props/def_compound.cc` (the
    def makers, `validate` and `coerce` for the three kinds), so that `value.cc` and `def.cc` stay small.
  - **Payload sizes:** a list's is 224 bytes and a struct's 448, since litestl's `Vector` keeps four
    elements inline. V7 measures whether lists of one or two items want a smaller one.
  - **A list item is read by value, so `coerce` of a conforming list still copies each item once** to look
    at it: free for numbers, an allocation for a String, Mat4 or Pointer item. The list that comes back is
    the one given, with its payload, as planned. A reference to an item would rule out the flat payload of
    §7.
  - **An item def's UI name becomes "Item"** with its API name, unless one was given: two list defs that
    differ only in the name their item def was made with are `sameAs`.
  - **A literal for the three kinds is refused before the tuple test,** since `[1, 2]` is a tuple to
    today's parser and the error would have been about tuples.
  - **`holdsPointer()` exists and nothing asks it yet but `validate`.** The fifteen top-level "is it a
    Pointer" tests stay as they are until P1, since no def can hold a pointer inside before then.
  - **Built ahead of its stage, in C++ only:** the metadata JSON of the three kinds (values and defs) and
    the path reader's nested packed form. The first is tested; the second has no test until V4, where
    the TS reader decodes it, because no datapath member can be of the three kinds before V5.
  - **Not tested:** a struct name with a NUL (coredcc's own string maker refuses to make one), the limits
    of 2^24 items, 2^16 fields and 64 MiB, and `toJs`'s refusal, which needs a script to be handed such a
    value.
  - **Switches:** the compiler found four that had to change (`value_io.cc` twice, `api/format.cc`,
    `command/literal.cc`). Of those with a `default:`, the ones that would have done something wrong for
    the new types lost it (`bind/meta.cc`, `bind/path_reader.cc`, `layout/layout.cc`, `command/literal.cc`,
    `props/value.cc`). Those whose default refuses or answers "none" keep it: the graph's conversions, a
    script's property def, and the animation channels.
- **V2** (`c10e3ac`, 2026-12-04): text. Eleven deliberate faults: nine caught at first, and two gaps
  closed (below).
  - **`RawValue` is a tree:** a scalar, a sequence, a struct or bytes. Its only users were
    `command/literal.cc`, `layout/validate.cc` and the parser's tests.
  - **Brackets don't count in equality or in `Invocation::toString`,** which prints every sequence as
    `(…)`: the raw value has no def to say which it is. `formatLiteral`, which has the def, prints a list
    as `[…]`.
  - **A struct's names are checked by the parser** (not empty, not twice), so `makeStruct` can't fail on
    them for text.
  - **`x` followed at once by a quote is bytes;** `x`, `xy` and `x "ab"` are what they were.
  - **An Enum def doesn't take `[B]` in text,** though `coerce` takes a list of one key: the literal layer
    turns a sequence into keys for Flags only.
  - **The depth limit is the parser's,** 32, checked before it recurses: 200,000 open brackets are refused
    at the 33rd. A static check ties it to the value's limit.
  - **The fuzzer** has two inputs with the new forms and `{`, `}` and `x` among its bytes.
  - **Nothing is remembered,** so there is no "older build's reading" to test: draft 3 dropped it.
  - **`formatLiteral` writes a struct's names bare.** A def's field names are identifiers, so the quoting
    that §3.4 describes is only ever read, never written, for a value that fits a def. The mutation run
    showed the quoting branch was dead, and it is gone.
  - **The parser's equality ignored a struct's names** until the mutation run showed it.
  - **V1 failed CI on both MSVC jobs** (C4456: a name declared in an `if`'s condition and again in its
    `else if`), which the clang gate can't see. Fixed in this commit; `docs/debugging.md` has it, with the
    rule to build what changed with MSVC before pushing new files.
- **V3** (`d687486`, 2026-12-04): files.
  - **Items have no length prefix.** §3.5 gave each item one so that a reader could skip an item it didn't
    know; draft 3 then made such an entry unread as a whole, and the entry's own length is what finds
    its end. An item is its tag and its body, which saves four bytes an item.
  - **The top-level Pointer's tag, 12, inside a list is treated as unknown,** like 16: nothing writes it,
    and parsing it would give every pointer the entry's first reference.
  - **`readValueBody` answers Unsupported for an unknown item, and for nothing else.** The block reader
    keeps the entry whole on that code alone; a body that is short, has bytes left over, repeats a field
    name or nests past 32 levels still fails the read.
  - **An entry kept whole carries the List's or Struct's own tag** in `unknownTag`, with its bytes in `raw`.
    The writer takes raw bytes under those two tags and still refuses them under the tag of a type it
    reads whole.
  - **Graph parameters keep the rule they had,** and §3.3's "stored as coerced" is not built. A parameter
    is coerced at each read; one that doesn't coerce reads as its default, stays in the node as it was
    loaded, and is written back, so nothing is lost. What that costs for a list that holds enum keys,
    which is rebuilt at each read, is for V7 to measure. Claim 19 goes with it.
  - **`keptValue` needs no def:** in a struct it asks about each field the file has, so a field the def
    gained is no loss, and a field the def lost never gets there, since `coerce` refuses it.
  - **Sixteen deliberate faults:** thirteen caught at first. Two gaps closed: the block reader's budget
    for these values, and the charge for bytes. The third fault removed a check for a NUL in a field's
    name, which the byte reader already refuses for every string; the check was redundant and is gone.
  - **Two existing tests said tag 13 was unknown,** and now say 16.
  - **Not built:** an issues channel for `BlockReader::bag`. Nothing is dropped any more, so there is
    nothing to report. The budget for preferences bags, which has no caller outside tests.
- **V4** (`7102b5e`, 2026-12-04): scripts. Six deliberate faults: five caught at first, and the sixth, a
  facade's own check that the TS layer never trips, has a direct test now. CI ran the suite on WASM too.
  - **One builder, `ValueParts`,** for a list's items and a struct's fields, in place of §3.6's two: an
    item is a part with no name. `valueListMake` and `valueStructMake` take what was added.
  - **No `int64` span is needed.** Whole numbers within 2^53 go and come as doubles in one call
    (`valueListOfInts`, `valueListNumbers`); `valueListNumberKind` says when that loses nothing. A list
    with an Int past 2^53 goes item by item, and keeps every digit.
  - **A number in an array is what it would be alone:** whole, an Int; otherwise a Float. An array that
    mixes the two goes item by item.
  - **`list(x)`** makes a list at a vector's lengths, and of items that would make a vector.
  - **The test app has a native command, `testapp.echo`,** with a list of Ints, a list of struct values,
    bytes and a list of enums as inputs and outputs, since script-defined inputs of these kinds wait
    for plan 14.
  - **Another realm is tested with `node:vm`,** not in NW.js: the tags are what is tested.
  - **Four existing script tests changed,** each a case §3.6 lists: `['']` and `['A|B']` for flags, `[1]`
    for a vector, and `{}` for a Float input, twice, are ScriptErrors now. One test said every command's
    kit is `core`, and now allows the test app's.
  - **Not built, and written in `docs/values.md`:** `{names: true}` inside a value, and typed item and
    field types for the typed paths. The metadata they need has been there since V1.
  - **Still without a test:** the path reader's nested form and its TS decoder, until a datapath member
    can hold one of these values (V5).
- **V5a** (`1935864`, 2026-12-04): members of the three kinds, whole. Three deliberate faults, all caught. V5 is split: paths into a value and the list
  commands are V5b.
  - **`addField` takes a `PropValue` field,** which keeps the value its def coerced, and litestl Vectors of
    numbers, bools and strings, and of bytes. A struct value has no field type of its own but `PropValue`.
  - **Nothing else had to change:** `setValue`, `setValueUndo`, the change bus and the path reader already
    carry whole values, whatever their type.
  - **The path reader's nested form and its TS decoder have their test now,** through members on the test
    app (`stops`, `weights`, `blob`).
- **V5b** (`0d89e52`, 2026-12-04): paths into a value, and the list commands.
  - **`ResolvedPath::Kind::Inside`,** with the steps from the member (`api/resolve_inside.h`). The walk,
    `getValue`, `getMeta` and the widening of a write each gained one branch; the static resolver runs
    the same check, since the check reads no instance.
  - **Claim 16 held:** every caller that resolves and then reads passes the read's Status on, and the
    watcher of a place that the list no longer reaches is told once.
  - **Claim 17 was not tested against a member with an undo handler of its own.** The handlers that exist
    (`scene/active_attributes.cc`, graph parameters, UberTopo's `complex_set_undo`) are on members that
    aren't lists or struct values, so no path into a value reaches one today. A handler on such a member
    gets the path as given, as it does for a component.
  - **Thirteen deliberate faults:** eleven caught at first. One removed a coerce of a vector after a
    component write, which the coerce of the whole member repeats with the same message; the first is
    gone. The other showed that no test read the metadata of a place in a read-only member, or wrote
    there; the fixture has such a member now.
  - **The list commands are in `command/list_commands.cc`** and registered with the block commands. Each
    runs `setValueUndo` from its exec, so the undo step is the sub-command's.
  - **Not built:** typed TS paths into a value. A path into a list or struct member is not checked by
    the type-level checker; it resolves at run time.
- **V7, the times** (2026-12-04): `tests/bench/bench_values.cc`, run by `node tools/bench.mjs values`. The
  table is in `docs/values.md`, "What it costs".
  - **The criterion for a flat payload, more than 10 ms on the Int list, was not met** for making,
    coercing, setting in a bag, comparing, writing or reading: the slowest is reading back, 7.9 ms. Through
    a script and a command it is 16 ms for the round trip, of which the values are a part. So a list of
    numbers stays a list of values. What a flat payload would save is memory: 4.8 MB against 0.8 MB.
  - **Text is over it:** 34 ms to parse 763 KB. A set that large isn't meant to go by text.
  - **A struct value is about 700 bytes for two fields:** its payload has litestl Vector's four fields
    inline, and each value holds its names. Not changed now; the ways out are a smaller inline count, and
    names shared through the def.
  - **Graph parameters:** a parameter that holds enum keys is rebuilt at each read (V3's note). Not
    measured apart: its cost is the "coerce" line when items change, and no kernel reads such a
    parameter yet.
- **V7, the feature review** (2026-12-04, `docs/reports/feature-report-values-2026-12-04.md`; fixes `70abbb9`): no defect in
  the value types or in the file reader's bounds, and sixteen findings at the edges. What changed in the
  design:
  - **§3.8 was not built until the review said so:** an undo record now counts what its values hold.
  - **A value has a limit on its parts in all, 2^26,** counted where they are held. Sharing made it
    possible to build a value that is small in memory and vast when written; §3.1 had no such limit.
  - **§3.6's rule 4 is narrower:** a bigint makes an array a vector only while a number holds it exactly.
    Draft 3 kept bigints as vectors to break no script, and that lost digits in a list of Ints.
  - **The list commands refuse a NoUndo member.** Their record would undo nothing and redo the edit again.
  - **A read past a list's end has a message without the list's length,** so that a watcher is told once.
  - **`keptValue` no longer vouches for a change between a compound type and another,** but for a vector
    into a list, compared component by item.
  - **`addField` checks the field's type against the def's kind** where the member is declared.

- **P1a** (`801afeb`, 2026-12-06; pushed with O3 and P2 that day): a list or struct that
  holds pointers, as a command's input or output, an invocation's argument and a read-only member.
  - **What changed in code is small.** O2 had built the rules and the script side already. P1a removed
    `validate`'s refusal, taught the invocation's literals to read a pointer inside as `parsePointer` does
    (`parseArgument`), made a layout's check of an argument recursive, and added the four refusals.
  - **A script needed no change.** An array of Refs with `undefined` in it goes through `run` and back, and
    the path reader reads a computed list, on N-API. The WASM run is CI's.
  - **A node type with such a parameter was refused already,** by `ApiRegistry::add`, since a parameter
    is a settable member. The check in `graph/node_type.cc` gives the message that says what to use.
  - **A blank pointer literal needed no code:** `parseRef` of blank text is the null ref, which is
    `Undefined`. A check written for it was dead, and a deliberate fault showed it.
  - **`parseArgument` coerces without the Runtime:** each pointer comes from `parsePointer`, narrowed.
    `parseLiteral`, which has no Context, coerces with the Runtime.
  - **A C++ caller of a command narrows the list itself,** with `coerce(rt, def, value)`, or gives refs
    with no type: `PropertyBag::set` has no Runtime. P2's `blockList` must do one of the two.
  - **Found on the way, fixed on master (`aa6f522`):** `test_optional_inventory` had its golden file's path
    in a compile definition, and the shared build cache gave this worktree an object file with a removed
    worktree's path. The path is in the test's environment now (`docs/debugging.md`, "Build cache and
    worktrees").
  - **A mistake in the worktree, undone before any commit:** the new test file was written over an existing
    one of the same name, `tests/command/test_command_pointers.cc`. It was restored from git, and the new
    file is `test_command_pointer_lists.cc`.
  - **Tests:** `tests/command/test_command_pointer_lists.cc` (defs and coerce, invocations, a run from
    C++, members and refusals), and additions to the layout validation, graph API, props and script
    suites. The test app's `testapp.echo` takes and gives `targets`, and its root has a computed
    `sceneObjects`; the optional inventory has three new lines for them.
  - **Nine deliberate faults:** eight caught. The ninth was the dead check above, which was removed. One
    was caught only after a test's assertion was made to name the right message.
  - **Results:** native-clang-debug 203 of 203; `native-msvc-debug` builds the changed targets with no
    warnings; the pre-commit gate is in the commit's message.
- **A list of 100,000 pointers to blocks, timed** (2026-12-06, `node tools/bench.mjs values`, RelWithDebInfo,
  a busy machine), beside the text of the same ids, which is what P2 replaces:

  | | A list of pointers | The ids as text |
  |---|---|---|
  | Made | 17 ms | 24 ms |
  | Held | 26.4 MB, 264 bytes a pointer | 3.9 MB, 39 bytes an id |
  | `coerce` with the Runtime, each ref retyped | 45 ms | |
  | `coerce` of a list that conforms | 18 ms | |
  | Set in a bag | 18 ms | |
  | Each one's block id read | 9 ms | 22 ms to parse them all |
  | As a literal | 63 ms, 6.4 MB | |

  - **As built, a list is slower than the text and seven times its size.** A C++ caller that makes the
    list, narrows it and sets it, and a command that reads it, take about 90 ms for 100,000 objects where
    the text takes 46 ms.
  - **Most of that is copying.** `listItem` gives an item by value, and a Pointer item's copy allocates its
    216-byte ref. `coerce` of a conforming list, the bag's set and the read each walk the list that way.
  - **A literal holds about 16,000 pointers** before an invocation's 1 MiB. The text of ids held about
    27,000.
  - What P2 does about it is in §3.10.
- **P2** (`ef97608`, 2026-12-06; pushed with O3 and P1a that day, after both hosts had built against it): the sixteen `objects`
  inputs, `setWorld`'s `objects` and `matrices`, the `blocks` input and the two outputs are lists.
  - **The helpers are in `lib/block_list.h`,** not `scene/commands.h`: `command/` has the `blocks` input and
    is below `scene/`.
  - **Each reader kept its own checks and messages,** as §14 said it must: `blocksNamed`, `blocksInput` and
    `setWorld` read the ids with `blockIdsOf` and do the rest themselves.
  - **A dead branch went.** `blocksInput` could not reach "block, blocks: no block is named": with neither
    given it asks for `block`, which refuses first.
  - **`setWorld` reads its numbers from Mat4 values,** so `parseNumbers` went, and a NaN is refused when the
    input is set.
  - **A record counts what its inputs and outputs hold** (`CommandRecord::byteSize`). `test_command_groups`
    checks exact byte counts, and they grew by the group label's string.
  - **Last-used inputs reach the tests.** A test that runs `select` by text after one that ran it with
    `mode: 'REMOVE'` gets that mode. The new tests give `mode`, and the grace's native tests run after the
    assertions on what is remembered.
  - **The fixtures `DriveDoc` and `Many` have a `list()` of their own,** so the tests' helpers are `refsTo`
    and `refsOut`.
  - **The two spikes are changed by hand, and no gate builds them:** `apps/ubertopo-spike`'s adapter test and
    `apps/unreal-spike`'s `SpikeDoc`.
    - **The UberTopo spike was built once after the commit,** with its pin moved for the run to UberTopo's
      commit for this window (`46b16a7`). The change to lists compiles and passes.
    - **It showed one assertion that P2 broke:** the history's bytes were equal to the journal's, and each
      record now also counts its `complex` pointer. The test says so now.
    - **The spike was stale before P2,** in its pin and in two assertions about a failed undo. It was
      retired on 2026-12-06 (the owner's decision); `9349aa1` is the last commit that has it.
    - **The Unreal spike is not built at all.**
  - **The same 100,000 blocks, timed again** (`node tools/bench.mjs values`, RelWithDebInfo):

    | | As a list | As text |
    |---|---|---|
    | Made | 14.2 ms (`blockList`) | 24.9 ms to format |
    | `coerce` with the Runtime | 0.4 ms | |
    | Set in a bag | 0.3 ms | |
    | The ids read | 2.0 ms (`blockIdsOf`) | 24.2 ms to parse |
    | As a literal | 5.1 MB | 3.9 MB |
    | Held | 26.4 MB | 3.9 MB |

    - **The whole path is about 17 ms where the text's is about 49 ms,** and before P2 a list's was about
      90 ms. That is §3.10's bar.
    - **A list whose items are retyped** costs 31.6 ms to coerce, from 59.6 ms, and one that conforms
      1.6 ms, from 22.7 ms. Setting it in a bag is 1.3 ms, from 25.2 ms.
    - **Making stays an allocation for each ref,** and the size stays. A smaller pointer for these lists is
      in the task list.
  - **The scene commands, timed against the commit before** (`node tools/bench.mjs scene_commands`, 100,000
    objects): none is slower. `--against` waited an hour for an idle machine and gave up, so this is two
    plain runs of each on a busy one, and it can show only a large change.
  - **Still not measured:** the cost through scripts for 100,000 objects, and the parse time of a 1 MiB
    literal of refs.
  - **Tests:** every changed command by list in the scene, tool, drive and bind suites; `test_block_lists`
    and `test_id_text` in `tests/command/test_command_pointer_lists.cc` (the helpers, the grace and its
    refusals, the record's count); `test_scene_objects`'s table of refusals (an absent item, a ref that
    isn't to a block, an unknown id, a deleted block); `test_scene_locks` for `setWorld`; the script suites
    with `refList`, values, `Ref[]` outputs and `lastCommand().inputs.objects`; the optional inventory, with
    seventeen new item lines.
  - **Eighteen deliberate faults, all caught:** in `blockIdsOf` (a ref that isn't to a block passes, an
    absent item is skipped), the item def without Optional, each reader's checks (one given twice kept, a
    block that isn't Live taken, neither `block` nor `blocks` given), `setWorld`'s three refusals, the
    grace taken out, `coerceList`'s and `coerce`'s two shortcuts made wrong, the record's count without its
    inputs and without its outputs, and `listEach` with a wrong index and without its stop.
  - **Results, run here because CI doesn't see the branch until the push:** `native-clang-release` 205 of
    205, `native-msvc-debug` 202 of 202, `wasm-st-debug` 199 of 199, with the script suites and the test
    app; `native-clang-debug` 204 of 205 and then 205, see below. The pre-commit gate is in the commit's
    message. After the push CI passed on all six presets (`8f6be7a`).
  - **Found on the way:** the test app's `close` deleted its artifacts folder with one try, and a run on a
    busy machine failed with EPERM. It tries again now (`docs/debugging.md`); it is a commit of its own.

## 13. Third pressure test: stage P1 (2026-12-06)
A fresh agent had §3.9 as rewritten that day, the P1 row, plan 13's §4.5 and §10, and the code at master
`20d0420`, and not the author's reasoning. It read code, and both hosts' uses of bags; it built and ran
nothing.

**Survived**
- What §3.9 says exists: `BagRefs`, a cell keeping the id of a block that isn't Live, the entry's rows,
  `SetProperty`'s cell and pins, and O2's rules.
- **The stored view through undo:** a list `[A, B]` with B deleted, then a write of item 0, the three list
  commands, each undone, then the undo of B's delete, has every link where the design says, and writes of
  two items in one gesture fold into one record. The same with B a placeholder, across a save and a load.
- **Cells after duplicate and append** line up with the places, also for a struct with an absent pointer
  field between two present ones.
- **A build from V3 to O2 keeps an entry with tag 16 whole,** with its rows, and an all-absent list too. A
  struct with only an absent pointer field loses nothing when such a build parses it.
- A def that changes between a save and a load drops nothing silently: the entry goes unread.
- Tool settings, remembered inputs and graph extras don't take a pointer inside. Block snapshot undo needs
  nothing new.

**Broke**
- **A list saved while a target is deleted was unread on load.** The save writes that row null, the value
  read back has one pointer fewer than the entry has rows, and the reader's rule (as many rows as pointers)
  refuses it. → The reader counts rows by the codec's reads (§3.9, "What P1b's design must change").
- **An entry kept as a parsed value lost a link when written again:** an absent item takes no row, so the
  pointers after it took the rows before theirs. → Such an entry is kept as bytes.
- **No write path narrowed.** `setValue`, `insideSet`, `BagRefs::setAt`, `parseLiteral` and
  `inputsFromInvocation` use the plain `coerce`, which refuses a Ref typed as its real struct for an item
  that targets a base struct. coredcc's own scene objects are that case. → P1a narrows in the two that
  commands use; P1b in the rest.
- **The stored view didn't reach every reader that writes back:** a script command's own `undo` and a C++
  undo handler read the live view. → Listed for P1b.
- **`addField` wasn't the guard it was said to be:** a member with a hand-written accessor takes any def.
  → The guard is in `ApiRegistry::add`.
- **The costs were wrong.** 100,000 pointer items are about 26 MB, the walk allocates for each item it
  reads, and after a duplicate every read rebuilt the list. → Listed for P1b.

**Changed**
- **P1 is split.** P1a is a list of pointers that nothing stores, which is all P2 needs. P1b is a list of
  pointers that a block keeps; every break above but narrowing is in it, and nothing uses it yet, so it is
  not built now and gets a pressure test of its own first.
- **A path that ends at a pointer place** reads `Undefined` for an absent item, and a step after it is
  InvalidArgument, as the code does. The rewrite had said NotFound and Unsupported.
- **Not decided here:** whether a write should check that a target is Live and of the item's struct (P1b),
  and what a list of pointers on an owner that isn't a block is (P1b).

## 14. Fourth pressure test: stage P2 (2026-12-06)
A fresh agent had §3.10 as refreshed for O3, and the code with O3 and P1a, without the author's reasoning.
It read the code and the two hosts; it built and ran nothing, since a benchmark build held the tree.

### Survived
- **Every text path reaches `listLiteral`:** invocations (`parseArgument`), layout validation (`inside()`
  leaves a string to `checkLiteral`), and remembered inputs and tool settings (`parseLiteral`).
- **"Any block" as the item target:** `coerce` takes any ref for a null target, so a plain bag set takes
  typed, untyped and keyed refs, and nothing narrows.
- **The two shortcuts can't give a wrong value:** for a Pointer item `coerce` gives the value back or fails,
  and `narrowed` is the identity when nothing is retyped.
- **Optional:** a List that isn't given, or is given as unset, reads Undefined, so "the selection" holds.
- **The outputs are always set,** and last-used leaves out every List.
- **The hosts:** forgedcc has the one C++ set and three invocations by text; UberTopo only `block`.
- **`setWorld` by `run`:** it has the slot gate that `invoke` has.
- **Undo, redo and rerun after a block is deleted:** inputs are ids without pins, as text and as refs.

### Broke, and what changed
- **`blocksInput` isn't `blocksNamed`.** It has no Live check and answers FailedPrecondition; block delete
  takes detached and placeholder blocks through it. *Changed:* the shared helper only gives the ids, and
  each reader keeps its checks.
- **`blocks` is remembered today,** so "nothing remembers these lists" hid a change. *Changed:* §3.10 says
  it stops, and what goes with it.
- **Two spikes in `apps/` set `objects` as text and no gate builds them.** *Changed:* they are named.
- **The inventory golden and the audit weren't in the tests' list.** *Changed:* they are.
- **A span of items contradicts §3.1.** *Changed:* a visit by reference, `listEach`.
- **"Made under 10 ms" had no change behind it:** making is an allocation for each ref. *Changed:* the bar
  is the whole path against the text's, and making is said to stay.
- **The history's budget doesn't see a record's inputs,** so "a history would show it" was false.
  *Changed:* P2 counts a record's inputs and outputs.
- **"About 16,000 blocks" was the benchmark's ref.** *Changed:* 14,000 to 20,000, by how a ref is written.
- **A NaN in `matrices` changes code,** to OutOfRange from the set. *Changed:* said.

### Added from what it found undefined
- The codes and messages of an absent item and of a ref that isn't to a block; a ref into a block gives
  the block; a null id or stale handle given to `blockList`.
- What the grace covers, what bad text gives, and how the grace goes.
- Scripts that pass values get no grace, and what scripts read back changes.
- `select` with ALL or NONE doesn't check `objects`; `setWorld`'s refusals keep their code.
- The comments that say "text".

### Still unverified
- **All times,** until P2 is built and measured. *Since measured:* §12's P2 entry has them, and the bar is met.
- **The cost through scripts** for 100,000 objects, which has no bar.
- **The parse time of a 1 MiB literal of refs.**
- **forgedcc's copy of coredcc in `extern/`,** and scripts of hosts outside the two repos.
