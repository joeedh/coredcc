# List, struct and bytes values

What a property value can hold beyond scalars, vectors and a pointer, and how far that has been built. The
plan, with its two pressure tests and what building found, is
[A2](plans/2026-12-04-a2-list-struct-bytes-values.md).

## The three types
| Type | Holds | Made with | Read with |
|---|---|---|---|
| `List` | values, in order | `PropValue::ofList(vector)`, `ofNumbers(span)`, `ofInts(span)` | `listSize()`, `listItem(i)`, `listNumbers(out)`, `listInts(out)` |
| `Struct` | named values, in order | `PropValue::ofStruct(fields)` | `structSize()`, `structName(i)`, `structValue(i)`, `fieldIndex(name)`, `field(name)` |
| `Bytes` | bytes coredcc doesn't look into | `PropValue::ofBytes(span)` | `asBytes()`, `tryBytes()` |

- **A struct value is not a struct of the datapath.** A registered struct (`ApiStruct`) has members and is
  reached by a pointer or a path. A struct value is data with named fields, held by value.
- **A value is immutable.** There is no `append`: build a `Vector` and make the value from it.
- **A copy shares the payload,** so copying a list of a million items costs a count. Two values with one
  payload are equal without looking at the items (`sharesPayload`).
- **For input from outside** (a file, text, a script) use `makeList`, `makeStruct` and `makeBytes`, which
  return an error where the `of` forms fail a check.
- **Limits:** 2^24 items in a list, 2^16 fields in a struct, 64 MiB of bytes, 32 levels of nesting, and
  2^26 items and fields in one value at all depths together. A struct's names are unique, not empty and
  without a NUL; they need not be identifiers.
  - The last is counted where a part is held: a list that ten lists share counts ten times, as it does
    when the value is written, coerced or compared. So no value is small in memory and vast in a file.
- **Equality:** lists are equal item by item; struct values when they have the same names in the same
  order with equal values; bytes byte by byte.

## The three kinds of def
```cpp
PropertyDef::listProp("faces", PropertyDef::intProp("face"))        // a list of Ints
    .countRange(0, 64);     // a range that starts above 0 needs a default that fits it
PropertyDef::structProp("stop", fields);                            // fields: a Vector<PropertyDef>
PropertyDef::listProp("stops", PropertyDef::structProp("stop", fields));
PropertyDef::bytesProp("thumbnail").maxSize(1 << 20).format("image/png");
```
- **The kinds are `PropKind::List`, `StructValue` and `Bytes`.** The second isn't called `Struct` because
  that is what a script is told for a path to a struct instance.
- **An item def's own name is `item`,** whatever it was made with.
- **Item and field defs** may be of any kind but Collection, a list's and a struct's included. They can't be
  dynamic. One may be a Pointer, which nothing can store yet: see "Pointers inside a value".
- **Optional** (plan 13, `plans/2026-12-02-optional-props.md` §4.5): a field of any kind may be Optional, and a
  Pointer field must be. Only a Pointer item def may be Optional, and it must be: an absent item is `Undefined`
  in its place, which only a pointer whose target can go away needs.
- **An absent field is left out of the struct,** never held as `Undefined`: `makeStruct` and `ofStruct` drop a
  field given as `Undefined`, so a struct with an absent field equals, and hashes as, the one made without it.
- **Defaults:** the empty list, a struct of its fields' defaults without its Optional fields, no bytes.
- **Use a Collection for things that are edited in place and referred to; a list value for data.** A
  Collection's items are structs with identity, reached by path and key. A list's items are values, and an
  index is a place, not an identity.

## What `coerce` takes
- **A List def** takes a List whose items its item def takes, within the count range. A list that already
  conforms comes back as it is, with its payload.
  - It also takes a Vec2, Vec3, Vec4 or Mat4 when the item def is Int, Float, Bool, Enum or Flags, since a
    script's short array of numbers arrives as one of those.
- **A StructValue def** takes a Struct. A field the value lacks gets the field's default, or stays absent when
  it is Optional; a field the def lacks is an error that names it. The result has the def's fields in the def's
  order.
- **`Undefined`** is taken by an Optional def, and refused by any other (InvalidArgument, "needs a value"),
  inside a value too: `faces[1]: needs a value (it isn't Optional)`.
- **A Bytes def** takes Bytes within `maxSize`.
- **A Flags def also takes a List of Strings,** its keys, and the empty list as no flags. An Enum def takes
  a List of one String.
- **An error inside names the place:** `stops[3].position: NaN is not a value`.

## In text
| Form | Is | Example |
|---|---|---|
| `[a, b, c]` or `(a, b, c)` | a sequence | `faces=[3, 7, 12]`, `offset=(0, 0, 1)` |
| `{name=value name=value}` | a struct | `stop={position=0.5 color=(1, 0, 0, 1)}` |
| `x"…"` | bytes, as hex digits in pairs | `key=x"00ff10"` |

- **A sequence is what the input's def makes of it:** a vector for a Vec, Quat or Mat4 input, a list for a
  List input, and keys for a Flags input (`modes=[A, B]`). Both brackets mean the same, so `offset=[0, 0, 1]`
  and `faces=(3, 7, 12)` work too.
- **Printed** (`formatLiteral`), a vector is `(…)` and a list `[…]`.
- **Sequences and structs nest,** to 32 levels.
- **A struct's field** is named bare when the name is an identifier and quoted otherwise: `{"my name"=1}`. A
  field that isn't given gets its default; one the def doesn't have is an error with a suggestion.
- **An error names the place:** `stops[1].position: expected a number, got 'x'`.
- **An invocation is still at most 1 MiB,** and bytes take two characters each. A script that passes a
  large set passes a value.

## In files
- **Tags:** 13 List, 14 Struct, 15 Bytes. A list is a count and then each item as its tag and body; a
  struct is a count and then each field as its name, tag and body; bytes are a length and the bytes.
- **Enums and flags inside a value are written as keys,** as top-level ones are, so an item that is
  renumbered still loads.
- **What a load forgives** when a def has changed since the save:
  - a field the struct def has gained: the value is kept, with the field at its default;
  - a key in place of an enum's value, which is the stored form.
- **Anything else leaves the entry unread, whole:** a field the def no longer has, more items than the
  count range allows, a number outside its hard range, an item of the wrong type. The property is at its
  default, and the entry is written back as it was, so a build that doesn't fit it loses nothing.
  - So a host that removes a field from a struct def hides the saved values until it migrates them.
- **An item of a tag this build doesn't know,** inside a list or struct, leaves the whole entry as bytes
  with its references, written back the same. Dropping the one item would shift every later index.
  - A pointer inside a value has a tag of its own, 16 ("Pointers a block keeps" below). A build from
    before it keeps such an entry whole.
- **A graph definition with such a parameter** becomes a placeholder, as it does for any value of an
  unknown type, and is kept and written back.
- **A pointer inside a list or struct** is written under tag 16 with a Pointer's body. An absent item beside
  it is written under tag 0, as in any list.
- **A load's budget is charged** for a list's items, a struct's fields and bytes before they are made, so
  a file can't make a load allocate far more than its size.
- **A build from before these tags** keeps a block entry of them as bytes and writes it back, and can't
  open a graph definition that has a parameter of these kinds: the graph is a placeholder there.
- **Payload schemas:** since file format version 2, a payload may carry a schema, the record type of its
  bytes (`embedding.md`, "Files"). The entries above don't use one.
- **Fields of a schema** (`lib/field_layout.h`, A5 stage F2): a provider that writes with
  `BlockWriter::fields` writes its bag as one litestl record, with the names and types once per file in
  the schema rather than once per block. How each def kind maps onto a field type is in
  `lib/field_map.h`.
  - Enums and flags of static items are written by item, so a renumbered item still loads; their
    values without an item are written beside the items and kept. A dynamic def's are written as keys.
  - A pointer is a struct of its parts. Its block is a litestl `Ref`, an index into the record's
    rows; its type is left out when it is the def's target.
  - **The schema names the writer's target,** in the meta of the pointer struct's `type` field. A
    reader fills a left-out type from it, never from its own def, so a def retargeted between builds
    doesn't retype a pointer: a Mesh pointer read under a Light def goes to unread, as it does from
    named entries. A target the reading Runtime doesn't know keeps its id.
  - A pointer that was set and whose cell is null is written with no parts. Any pointer def reads it
    as not set, Optional or not, and it never goes to unread. So does a payload of named entries,
    for a pointer whose row a save nulled.
- **What a read of fields forgives** is what it forgives for entries: a field the program has gained is
  at its default; one it no longer has, or whose value its def wouldn't take as it is, goes to unread,
  and is written back as it was; an enum key is matched by name.
  - **An unread field is kept as bytes:** its one-field type, its value's bytes and its rows, under
    `kKeptFieldTag` (`lib/block_io.h`), with the value Bool true to mark it. A provider keeps it as it
    keeps any unread entry. An entry of named entries with that tag (or 0xFE) has no value, and is
    kept as one of an unknown tag: no file can make an entry the writer takes for a kept field. A kept
    field whose bytes were damaged in memory fails the save with InvalidArgument, naming it.
  - **A name can appear twice** in a payload: the newer value a build kept unread, and the one the user
    then set. Each reader takes the last field its def takes, and keeps the others unread.
  - An unread entry from a payload of entries is written as a field whose type is made from its value,
    or, when no type fits (an item of a later tag, a list whose items differ in type), as a field of
    litestl's later-type tag 0xFE that holds the entry.
- `in.fields` reads a payload of named entries too. `in.bag` and `in.entries` refuse a payload with a
  schema (Unsupported).
- `in.fields` reads the whole payload, and must be its only read: called after another read or a
  second time, it fails the reader with Internal, and so does any read after it.
- A name of a Runtime owner or a struct that a pointer gives, and that neither the Runtime nor the
  Library's table of file names has, is charged to the load's budget as it is added to the table, in
  both forms.
- **A renamed field** (A5 stage F3): `layout.formerly("roughness", "rough")` makes `in.fields` give a
  top-level field or named entry stored as `rough` to the def `roughness`, from either payload shape.
  A save then writes `roughness` only. A field renamed twice gets both former names. A field inside a
  struct value needs a migrator.
  - **A name and its former name are two fields of one def,** under the rule for a name twice: each is
    tried in the payload's order, the last the def takes is the value, and one it can't take stays
    unread and is written back under its own name.
  - **`formerly` refuses** a field that isn't a def, an empty name or one with a NUL, a name that is
    already a former name, and the name of another def (that def's own field would go elsewhere). The
    first refusal is kept in `layout.status()`, and `fields()` with the layout fails with Internal.
  - **A pointer set to null after an earlier field of its name** leaves a required pointer def not
    set (Optional ones read it as a null entry, as before). A `FieldView` gets `unset(i)` for it.
- **Migrators** (`lib/payload_migrators.h`, A5 stage F3) rewrite a payload's fields between versions of
  a type, before the provider's bag or view sees them:
  ```cpp
  // acme.Light's payload version 1 had `power`; version 2 calls it `watts` and doubles it.
  rt.ext<PayloadMigrators>().add(TypeNameKind::Block, "acme.Light", 1,
      [](PropValue &fields, const Library &) {
        const std::optional<PropValue> p = fields.field("power");
        if (!p) {
          return Status();
        }
        const std::optional<double> w = p->tryFloat();
        if (!w) {
          return Status::error(StatusCode::InvalidArgument, "power isn't a number");
        }
        CDCC_TRY(removeField(fields, "power"));
        return setField(fields, "watts", PropValue::ofFloat(*w * 2));
      });
  ```
  - **When they run:** in `in.fields`, when the library reads a payload older than the type's
    registered `payloadVersion`: a load, an append, `resolvePlaceholders`, `readPayload`, and a
    snapshot's `assign`. Each from-version runs once, in order, up to the registered one. A reader made
    by hand (as tests make one) runs none.
  - **`in.version()`** answers the registered version after `in.fields` ran a chain and read its
    result, so a provider doesn't branch on it. Without a chain (a type with no migrators, a payload
    of the current version, a failed read) it answers the stored version, so a provider that fixes
    old values by hand can still tell old from new.
  - **A migrator's input is untrusted.** A file states its own payload version, and its checksum is
    no secret, so a migrator can meet fields it wasn't written for: missing, of another kind, out of
    range, a later version's. It checks what it reads and returns an error rather than assume a
    shape. `setField`, `removeField` and `renameField` edit the struct in place and answer an error
    (never an assertion) for a name that is empty or holds a NUL, too many fields, or a value that
    isn't a struct.
  - **What a migrator sees:** a struct value of the last field of each name that this build reads as a
    value, by the name it was stored under. Not shown: a field of a type this build can't read, an
    entry kept whole, a pointer set to null, a value nested 32 deep, and the earlier fields of a name
    stored twice.
  - **A migrator sees no former name.** `FieldLayout::formerly` applies only after the whole chain, and
    a former name has no version. So a later migrator doesn't see a renamed field by its new name: if
    version 2 renamed `a` to `b` with `formerly("b", "a")` and version 3's migrator doubles `b`, a
    version 1 payload ends with `b` undoubled. **A type that has migrators renames a field in the
    migrator of the version that renamed it** (`renameField(fields, "a", "b")`), and `formerly()` is
    for a type without migrators.
  - **What it may do:** add, remove, rename and change fields, and leave a struct value. It makes no
    blocks.
  - **After the chain, a field the chain didn't change reads as it would without migration:** the
    same value, in the same order against its def, and, kept unread, the same bytes, field type and
    reference rows. Fields go to the target in the payload's order, each shown one with the chain's
    value of its name, then the fields the chain added or renamed, in its order.
    - **An earlier field of a name** is offered to its def in its place, as without migration. One
      the def takes is dropped when a later one replaces it; one it can't take stays unread as stored.
    - **A null pointer** of a pointer def unsets the def in its place, also after an earlier field
      under a former name set it.
    - **A field the chain changed or added** that no def takes is kept unread as its value, and a
      save writes it with a type made from the value. Its references keep the kinds of the rows its
      field had before the chain, by position, and are OptStrong past them. Pointers name their
      blocks, so a migrator can move a pointer from one field to another.
    - A null pointer stored under a name no def has stays unread as stored: a migrator doesn't see
      it, so it can't rename it.
  - **Both payload shapes** migrate the same way, so a provider that moves from `bag` to `fields` and
    has migrators also migrates its files of named entries.
  - **A gap fails the read.** Once a type has a migrator, a payload needs one for every version from
    its own to the registered one. A version that changed nothing a migrator sees needs one that
    returns ok. A type without migrators reads every version by name and former names only.
  - **A failed read** (a gap, a migrator's error, a migrator that leaves something other than a struct
    value) leaves the block a placeholder, or the attachment opaque, with the error as its issue and
    its payload as it was. No migrator runs before the whole chain is known to exist.
  - `kind` is Block or Attachment; an attachment type's migrators are its own. A migrator belongs to the
    kit in scope when it is added (`docs/kits.md`).
  - Migrators reach only payloads read with `in.fields`. A provider that reads anything else branches
    on `in.version()` as before.

### Defs as data (A5 stage F4)
- **Each top-level field of a schema carries its def** in its `meta`: `defToValue` (`props/def_data.h`)
  as a struct value, in value_io's binary form. The header has the table of parts. A part that holds
  what a def of its kind holds when nothing was said is left out, so a plain Int's def is its kind and
  name.
- **A struct value's fields have no meta of their own:** their defs are inside their struct's.
- **`defFromValue` reads it back** and treats it as hostile: a part of the wrong type, a part of
  another kind's, a kind this build doesn't know, nesting past 12 levels, or items that repeat a key
  or a value are InvalidArgument. A def from it is validated.
  - A part a newer build added, and an access bit, subtype, unit or slider this build doesn't know,
    is ignored, and `ignored` says so. `FieldLayout::make` takes the value read as a field's meta in
    place of the def's, so a def rebuilt from it writes back what it was given.
- **What isn't data:** a `dynamic` hook. The data says only that the def had one. The def read back has
  no hook, and an Enum or Flags of one is marked `itemsAtRunTime`.
- **A pointer's target** is written by its name when the Runtime knows it, or the table of names given
  to `FieldLayout::make` does (a Library's `fileNames()`, or the `names` a read of defs gave), and by its
  raw id otherwise: in the def's data and in its pointers' `type` meta alike. A target named only by
  `StructId::of` and never registered, or registered after the layout was made, has no name to write.
- **A schema's bytes now differ when a def's parts differ** (a UI name, a range), not only its type:
  such a payload is read through `matchFields`, whose `sameMeta` is then false, and its values are
  read as before. `FieldLayout::make` refuses a def nested deeper than 12 levels, or one whose data
  passes the 64 KiB a meta holds, naming it.
- **Reading fields without the provider** (`lib/read_fields.h`): `fieldDefs(lib, block)` gives each
  field's name and def, or why there is none: NotFound for no meta (a schema from before F4),
  InvalidArgument for meta that isn't a def, or for a def whose field type isn't the field's.
  `readFields(lib, block)` gives the fields as a struct value, each coerced by its def when that keeps
  it, and as stored otherwise; `typed` marks which. A pointer names the block its ref-table row holds.
  Fields of a later type (`laterType`) and named entries kept whole (`namedEntry`) are left out. A
  payload of named entries is Unsupported.
  - `readAttachmentFields` and `attachmentFieldDefs` do the same for an attachment, and
    `BlockReader::fieldDefs()` for the payload a provider is reading.
  - None of them changes the block, the Library or the Runtime: a placeholder is written back byte for
    byte, and names the Runtime doesn't know come back in the result's own `names` table.
  - `FieldLayout::make`'s `data` must be def data of each def's kind and name; else InvalidArgument.
- **Custom properties use this** (A5 stage U2): a load makes each property's def from its field's meta,
  through `BlockReader::fieldDefs()`. Def data with parts this build ignored is kept beside the def and
  handed back to `FieldLayout::make` with the read's `names`, so a save writes it as it was read.
  `docs/custom-properties.md` ("In files") has the rest.

## From a script
- **Read,** a list is an array, a struct value an object without a prototype, and bytes a `Uint8Array`
  that is a copy. Items are what they would be alone: an Int past 2^53 is a bigint, a pointer a `Ref`,
  an enum its number.
- **Written,** in this order:
  1. a `Ref`, `float()`, `quat()` and a bound value: as before;
  2. `list(x)`: a list of `x`'s items, whatever its length;
  3. a `Uint8Array`, a Node `Buffer` among them: bytes, at any length;
  4. an array or typed array of 2, 3, 4 or 16 numbers, booleans, or bigints that a number holds exactly:
     a vector or a matrix, as before. A List property of numbers, enums or booleans takes those, so
     `faces: [3, 7, 12]` works. With a bigint past 2^53 in it the array is a list of Ints, which keeps
     every digit;
  5. any other array, the empty one too: a list of its items, each made as it would be alone, and
     `undefined` as an absent item;
  6. a plain object: a struct value of its own enumerable properties, without those that are undefined.
- **Read,** an absent item is `undefined` in its place, and an absent field isn't a property of the object, so
  a value read and written back unchanged is the same value.
- **A Flags property takes a list of its keys,** so `set(ctx, 'flags', ['SELECT', 'HIDE'])` and `[]` work as
  they did. An Enum property takes a list of one key.
- **What changed for scripts that worked:**
  - An array of strings is a list. Written to a String property it is refused; it used to be the text
    `"A|B"`.
  - A `Uint8Array` of 2, 3, 4 or 16 bytes is bytes, where it was a vector.
  - `[1, '2']` and `[null, 0]` at a vector's lengths are lists, where they were vectors.
  - What isn't a key of a Flags property (`['']`, `['A|B']`), an array of another length given to a vector,
    and a plain object given to a scalar are refused by the property with a ScriptError; they were
    TypeErrors from the conversion.
- **Arrays, typed arrays and plain objects are told by their tag,** not by `instanceof`, so one made in
  NW.js's other realm is taken. An object of a class isn't a value.
- **Lists of numbers cross in one call each way:** 100,000 take about 13 ms on N-API. A list whose items
  are all Floats, or all Ints that a number holds exactly, is read into a `Float64Array`; an array whose
  numbers are all whole, or none whole, is written from one. Anything else goes item by item.
- **Script commands take and give them:** `listOf`, `structOf` and `bytes`, or a default of the kind
  (`script-hosts.md`, "Inputs of script commands").
- **Not yet:** `{names: true}` for enums inside a value (they read as numbers), and typed item and field
  types in the typed paths.

## On the datapath
- **A struct member may be of the three kinds.** It is read and written whole: `getValue(ctx, "tool.stops")`
  gives the list, and `setValue` takes one, which the member's def coerces first.
- **`addField` takes these field types:**
  | Field | For a def of | Reads |
  |---|---|---|
  | `PropValue` | a List, a StructValue or Bytes | give the value the member keeps: a count, no copy |
  | `Vector<double>`, `Vector<float>` | a List of Floats | make a list at each read |
  | `Vector<int64_t>`, `Vector<int32_t>` and other integers, but not `uint8_t` | a List of Ints | make a list at each read |
  | `Vector<bool>`, `Vector<string>` | a List of Bools, of Strings | make a list at each read |
  | `Vector<uint8_t>` | Bytes | copy the bytes at each read |
  - **A field type that the def's kind doesn't go with fails a check where the member is declared.**
  - **A member that is read often keeps a `PropValue`.** A watcher re-reads its path at each flush, and a
    vector field allocates the whole list each time.
  - An Int that the field's item type can't hold (2^40 into a `Vector<int32_t>`) is refused, and the field
    keeps what it had.
  - A vector field that the host has grown past a value's limits (2^24 items, 64 MiB) reads as an error.
  - A `PropValue` field should start as its def's default (`PropValue::ofList({})`), since a read gives
    what the field holds.
- **Any other storage** goes through `ApiStruct::add` with a `ValueAccessor`, which gets and takes the whole
  value.
- **With undo** (`setValueUndo`, a script's `set`), a write is one step that keeps the old and the new
  value, which for these kinds are two counts. The step counts what the values hold toward the history's
  memory budget, also when it shares them with other steps.
- **A watcher** of such a member hears a change of the whole value, and not a set of an equal one.

## Paths into a value
| Path | Is |
|---|---|
| `ramp.stops[2]` | the list's third item |
| `ramp.stops[2].position` | a field of that struct value |
| `ramp.stops[2].color[0]` | a component of a vector in it |
| `ramp.stops[2].mode[KEEP]` | whether its enum is `KEEP`, as a Bool |
| `ramp.stops.length` | how many items the list has, read-only |

- **Resolving checks the path against the member's def and reads nothing:** a field's name, that a step
  fits the kind. A field that isn't there is an error with a suggestion.
- **An index is checked when the value is read or written.** A path past a list's end resolves; `getValue`
  and `setValue` then answer OutOfRange, and say how long the list is.
- **A write goes to the whole member:** the value is read, the place is replaced by what its def makes of
  the new value, and the member is set. The other items are the ones the list had.
  - With undo it is one step that keeps the whole member, so it stays right when the list's length
    changes before the undo.
- **A watcher of such a path** hears a change at its place, however the member was written, and not a
  change elsewhere in the list. When the list no longer reaches the place it is told once, with
  OutOfRange.
- **The metadata of such a path is its place's def:** the item def, the field's def, a Float for a
  component, a Bool for a key, a read-only Int for a length. Its kind name is that def's, or `Component`,
  `EnumKey` or `Length`. A script's `meta` says for a component and a key what it says for a member's:
  which one, of what kind, and the item's name.
- **A layout's condition** (`visibleIf`) takes a list or bytes, which hold when they aren't empty, a list's
  length, and a key inside a value.
- **Its address is the member's,** as a component's is: two paths into one member have one canonical
  address.
- **An index is a place, not an identity.** After an insert, `stops[2]` is another stop. A gesture that
  writes `stops[2].position` while something inserts a stop writes to the stop that is third now.
- **A struct value's field may be called `length`:** `.length` means the count only on a list.
- **A place that has no value:** a path into an `Undefined` value (an unset Optional list's `stops.length` or
  `stops[0]`), an absent field, or a component or key of an `Undefined` member reads NotFound. A write into one
  is FailedPrecondition, "'stops' has no value to change a part of", except that a write to an absent Optional
  field adds it, in the def's order. Writing `null` to an Optional field takes it out again.

## Editing a list
| Command | Does | Inputs |
|---|---|---|
| `core.list.insert` | adds an item: the item def's default, or a copy of the item at `from` | `path`; `index`, where (the end by default); `from` |
| `core.list.remove` | takes an item out | `path`; `index` (the last by default) |
| `core.list.move` | puts the item at `from` at place `to` | `path`, `from`, `to` |

- **`path` is a datapath to a list,** a member or a list inside a value, resolved with the Context's prefix
  as a layout's commands are. The output `index` is where the item is afterwards.
- **Each is one undo step,** a write of the whole list through `setValueUndo`, so the member's count range
  and its own undo apply.
- **A list member that is written without undo** (the NoUndo flag) is refused: set the whole list. The
  command's own record would undo nothing and redo the edit again.
- **`insert` takes no value.** A literal is converted by its input's def before the command runs, and no
  def can say "an item of that path's list". Insert, then set the new item's fields by path.
- **An Optional list that is `Undefined` is refused** (FailedPrecondition): set an empty list first. An absent
  item moves as any item does, and an inserted item is the item def's default, without its Optional fields.
- They are registered with the block commands (`registerBlockCommands`), or alone with
  `registerListCommands`.

## Pointers inside a value
A list or struct may hold pointers: as a command's input or output, an invocation's argument, a member that
computes its value at each read, and a property that a block keeps ("Pointers a block keeps" below).

```cpp
PropertyDef::listProp("objects",
                      PropertyDef::pointerProp("object", StructId::of(kSceneObjectStruct))
                          .access(PropAccess::Optional))
```
- **A Pointer item or field def must be Optional.** An absent item is `Undefined` in its place, and the list
  keeps its length. An absent field is left out of the struct.
- **In an invocation** an item is what a Pointer argument is: a datapath, a reference's text, or `""` for an
  absent item. `inputsFromInvocation` reads it with `parseArgument` (`command/literal.h`).
  ```
  mesh.join(objects=['scene.objects["Cube"]', 'scene.active', ''])
  ```
  - `parseLiteral`, which has no Context, takes a reference's text or `""`, and never a path.
  - A layout's validation checks each item as it checks a Pointer argument, and names the place:
    `objects[1]: 'tool' isn't a SceneObject`.
- **A ref typed as a struct that inherits from the item's target** is taken, typed as the target, wherever
  the Runtime is at hand: an invocation, a script's `run`, `coerce(rt, def, value)`.
  - **A `PropertyBag` has no Runtime.** A C++ caller that sets such a list on a command's inputs narrows it
    first with `coerce(rt, def, value)`, or gives refs with no type. `PropertyBag::set` of a ref typed as a
    subtype is TypeMismatch.
- **From a script** it is an array of `Ref`s, with `undefined` for an absent item, each way.
- **A read-only member may compute such a list.** It has a getter and no setter, and its Refs are made at
  each read, as a Pointer member's target is.
  - A path may end at an item: `sceneObjects[0]` reads the Ref, or `Undefined` for an absent item. Nothing
    can follow it: read the Ref and use it.
- **What would keep such a value without a reference cell for each pointer refuses it,** because the
  collector wouldn't see the pointer and a duplicate wouldn't remap it:
  - `ApiRegistry::add`, for a member with a setter and no `getStored` (InvalidArgument), `addField` for a
    kept field included;
  - a graph node type's parameter, a graph's stored extras, a layout's input, tool settings and remembered
    inputs;
  - a def's default value (`validate`): an unset property has no cells.
- A command's inputs hold their pointers as a Pointer input does: with no cell, pin or remapping.

## Pointers a block keeps
A block may keep a list or struct with pointers inside: a mesh's materials, the objects a constraint reads.
The value is a property of a `PropertyBag`, and a `BagRefs` beside the bag holds the references
(`lib/bag_refs.h`). `BagRefs` keeps each value's cells in a `RefCells` (`lib/ref_cells.h`), which custom
properties use too, for their pointers and lists of pointers ([custom-properties.md](custom-properties.md),
"Pointers"): the cells are the truth, `RefCells::value` gives the stored view and `liveValue` the live one.

```cpp
struct Palette {
  PropertyBag bag;   // listProp("materials", pointerProp("material", kMaterial).access(Optional))
  BagRefs refs;      // the provider's forEachRef calls refs.forEachRef(visitor)
};

ValueAccessor materials;
materials.get = [](const PointerRef &self, Context &ctx) {       // the live view
  const Palette *p = static_cast<const Palette *>(self.data);
  return p->refs.liveValue(*ctx.library(), p->bag, kMaterials);
};
materials.getStored = [](const PointerRef &self, Context &) {    // the stored view
  const Palette *p = static_cast<const Palette *>(self.data);
  return p->refs.value(p->bag, kMaterials);
};
materials.set = [](const PointerRef &self, Context &ctx, const PropValue &v) {
  Palette *p = static_cast<Palette *>(self.data);
  return p->refs.setAt(ctx.runtime(), p->bag, kMaterials, v);
};
```
- **`BagRefs` has a cell for each pointer into a block that the value holds.** Through them the collector
  keeps the targets, a duplicate and an append point the copy at the copies, and a save writes the links.
  - **Set such a property only through `BagRefs`** (`setAt`, `set`, `reset`). `PropertyBag::setAt` leaves the
    cells out of step with the value: the collector doesn't see the new targets, and `BlockWriter::bag`
    fails with Internal.
- **The value has two views.**
  - **The stored view** (`BagRefs::value`, `getStoredValue`) has every link, also one to a block that isn't
    Live: one that was deleted and that the history keeps. Files are written from it, and undo keeps it.
  - **The live view** (`BagRefs::liveValue`, `getValue`, a script's read) leaves those out. An item of a
    list is `Undefined` in its place, so the list keeps its length, and a struct's field is left out. When
    the delete is undone the link is back where it was.
  - A watcher of the member isn't told when a target's delete changes the live view, as a watcher of a
    Pointer member isn't.
- **A settable member that holds pointers must have a `getStored`** (`ApiRegistry::add` refuses it without),
  and it can't have a `save` as well.
- **`setValue` checks each pointer it is given:** it must resolve to a struct of its place's target, as a
  Pointer member's new target must. The error names the place: `materials[3]: ...`.
  - A pointer that the stored view already has passes without resolving. So a write of one item, or a list
    command, works on a list with a deleted target.
  - A pointer typed as a struct that inherits from the target is taken, and typed as the target.
  - `setStoredValue` makes no such check. It is for putting back what `getStoredValue` gave.
- **A write of a part** (`materials[2]`, `link.target`) and the three list commands start from the stored
  view, so the links that a read doesn't show stay where they are.
- **Undo** (`setValueUndo`) keeps the stored view of the old and of the new value, and pins every block that
  either names. One edit of a long list keeps two lists in the history. Writes of one gesture fold into one
  step, with one pin for each block.
  - **A host's own undo handler** (`ApiMember::undoHandler`, `BlockTypeInfo::setUndo`) that keeps a value
    reads it with `getStoredValue` and puts it back with `setStoredValue`.
- **From a script** a read gives the live view, and `set` takes a whole value or a part.
  - A script that reads a list and sets a changed copy drops the links it couldn't see, and undo brings
    them back. Use `core.list.insert`, `core.list.remove` and `core.list.move`, or set one item by its path.
  - `writeValue` is refused for such a member (Unsupported): a script has no stored read, so what it wrote
    back in its own undo could have lost links. `writeInteractive` is refused the same way when the open
    command has no `writeInteractive` slot, for C++ callers too.
- **In a file,** each pointer into a block has one of the entry's references, in the order the pointers are
  written.
  - A link to a block that the save left out (a deleted one) is null in the file, and the item loads
    absent.
  - An entry that no def takes is kept whole as bytes, with its references, and written back the same. So
    is one whose references aren't one for each pointer, in order. `BlockReader::entries` hands out every
    entry with pointers inside that way: a host reads such a value with `BlockReader::bag`.
- **A host that keeps typed `RefCell`s of its own,** and not a bag, writes them with `BlockWriter::ref` and
  makes the two views with `mapPointers` (`props/pointer_walk.h`).
- **An owner that isn't a block** (a tool, the context) may have such a member. Nothing collects or remaps
  for it: its links are weak, and its getter leaves out what doesn't resolve.

**What a kept list of 100,000 pointers costs,** measured with `node tools/bench.mjs values` on 2026-12-08: one
run of a release build, on a machine that other sessions may have been building on, so read the numbers as
rough upper bounds:

| | |
|---|---|
| Held | 26.4 MB for the list, and 4 MB for its cells |
| `BagRefs::setAt` | 9 ms |
| The stored view, while the cells name what the value names | 1.5 ms, nothing allocated |
| The live view, while every target is Live | 11 ms, nothing allocated |
| The live view with a target deleted, and a read of one item by its path then | 33 ms each: the list is built at each read |
| `setValue` of a whole list whose pointers are all new to the member | 27 ms: each one is resolved |
| `setValue` of the list the member has | 13 ms: none is resolved |
| `setValue` of one item by its path | 46 ms: the list is made again around the item |
| `core.list.insert` at the front, and its undo | 68 ms, 6 ms |
| What that one step holds in the history | 58 MB: the list before and the list after |
| The block's entry in a file | 26 ms to write, 2.9 MB |
| The first stored view of a duplicated block, and the next | 39 ms, 1.6 ms |

- **A list this long is costly to edit an item at a time:** each edit makes the list again, and each undo
  step holds two of them. A host that edits such a list often keeps typed cells of its own.
- **A block whose targets were remapped holds its list twice:** the bag's value, and the stored view that was
  built from the cells at the first read after a duplicate or an append.

## Sets of blocks
A command that works on several blocks takes them as a list of pointers: `objects` of the scene and object
commands, `blocks` of `core.block.delete` and `core.block.duplicate`. `core.block.duplicate` and
`core.object.duplicate` give their copies back the same way.

```cpp
#include "coredcc/lib/block_list.h"

CDCC_TRY(in.set("objects", blockList(lib, handles)));   // or blockList(ids)
Result<Vector<BlockId>> copies = blockIdsOf(*out.get("objects"), "objects");
```
- **The items point to any block** (`blockListProp(name)` is the def), as the singular `object` and `block`
  inputs do. So a ref of any type, or of none, is taken as it is, by a plain `PropertyBag::set` too, and the
  command says what is wrong with a block: "objects: there is no block ...", "'Cube': isn't in the scene".
- **`blockIdsOf` reads one:** the ids in order. An absent item, and a ref that isn't into a block, are
  InvalidArgument with the place: "objects[2]: no block is given". A ref to a place inside a block gives
  the block.
- **From a script** it is an array of `Ref`s: `run(ctx, 'core.scene.select', {objects: [a, b]})`. The
  outputs, and `lastCommand().inputs.objects`, read as arrays of `Ref`s.
- **In an invocation** it is a list of references or paths: `core.scene.select(objects=["...", "..."])`.
  - An invocation is at most 1 MiB, which is 14,000 to 20,000 blocks by how long a reference is. A larger
    set is given as a value, or is the selection.
- **`core.object.setWorld`'s `matrices`** is a list with a Mat4 for each object:
  `matrices=[(1, 0, 0, 0, ...), (...)]`, and from a script an array of arrays of 16 numbers.
- **Not given isn't empty.** `objects` is Optional: left out, the command works on the selection. An empty
  list is "no object": a command that needs one refuses it.
- **Until A2's stage P2 these inputs were text,** the blocks' ids with `;` between them
  (`formatBlockIds`), and the outputs too.
  - **An invocation's text may still give the ids so, for one release:** `objects="id;id"`, for any list
    of pointers. Layouts and agents' invocations keep working until they are changed.
  - **A value may not:** `PropertyBag::set` of a String, and a script's `run` with one, are TypeMismatch.
    `blockList` and an array of Refs take their place. `setWorld`'s `matrices` as text of numbers is gone.
  - **`blocks` isn't remembered any more.** It was a last-used input, so `core.block.delete()` by text
    without it took the last run's blocks. No list is remembered.
- **What it costs:** a pointer in a list is 264 bytes, where an id in the text was 39. For 100,000 blocks:
  14 ms to make the list, under 1 ms to set it on the inputs, 2 ms to read the ids, and 26 MB while the
  command's record is in the history. The history's memory budget counts a record's inputs and outputs.

## What it costs
Measured with `node tools/bench.mjs values` on 2026-12-04, a release build on a machine that was busy with
other builds, so the numbers are upper bounds.

| | A list of 100,000 Ints | A list of 10,000 struct values of two fields |
|---|---|---|
| Held in memory | 4.8 MB | 7.2 MB |
| Made | 4.9 ms from a span | 2.5 ms, a struct at a time |
| Copied | under a microsecond | under a microsecond |
| Compared with a copy | 2 microseconds | under a microsecond |
| Compared with an equal value made apart | 0.25 ms | 0.02 ms |
| Hashed | 0.7 ms | 0.4 ms |
| Coerced, when it conforms | 1.4 ms | 1.2 ms |
| Set in a bag | 1.7 ms | 1.2 ms |
| Written to a file | 1.8 ms, 900 KB | 7.6 ms, 440 KB |
| Read back | 7.9 ms | 10.2 ms |
| As text | 2.0 ms, 763 KB | 2.8 ms, 299 KB |
| Text parsed, then converted by the def | 34 ms, 9.4 ms | 11.9 ms, 10.2 ms |
| From a script and back (N-API) | 13 ms for Floats; 16 ms for Ints through a command | not measured |

- **A value is 48 bytes, so a list of numbers takes six times what an array of them would.** Nothing about
  the API rules out keeping such a list as an array later: items are read by index, by value, or all at
  once as numbers.
- **A struct value is heavy: about 700 bytes for two fields.** Each holds its field names, and its payload
  has room for four fields inline. That is nothing for a ramp's stops and a great deal for 100,000 of
  them: for bulk data use a list of numbers for each field, or bytes.
- **Text is the slow way in.** A list that large belongs in a value passed by a script or by C++, not in an
  invocation's text.

## What works today, and what doesn't yet
| Where | State |
|---|---|
| In memory: values, defs, `coerce`, a `PropertyBag`, command inputs and outputs from C++ | works |
| Display (`formatValue`) | a list as `[a, b, c]`, a struct as `{name: value}`, bytes as their size, cut after 64 parts |
| A property's metadata JSON | the item def, the fields, the limits, and the default (a list as an array, a struct as an object, bytes as hex) |
| Text: an invocation, a layout argument | works: see "In text" below |
| Files: a block's properties and entries, a graph definition's parameters, custom properties, a duplicate, a block snapshot | works: see "In files" below |
| Scripts: reading and writing the values | works: see "From a script" below |
| The datapath: a struct member of these kinds, read and written whole, with undo and watchers | works: see "On the datapath" below |
| The datapath: a path into a value (`stops[2].position`), and commands that insert, remove and move a list's items | works: see "Paths into a value" below |
| A pointer inside a list or struct, as a command's input or output and as a computed member | works: see "Pointers inside a value" below |
| A set of blocks as a command's input or output | a list of pointers: see "Sets of blocks" below |
| A pointer inside a list or struct that a block keeps | works, in a bag with its `BagRefs`: see "Pointers a block keeps" |
| The same as a graph parameter, a layout's input, a tool setting or a remembered input | refused |
| Remembered inputs and tool settings | never: a list, struct or bytes input starts each run at its default |

- **An input of these kinds isn't remembered** because the next run without one would get the last set
  again: `mesh.extrude(faces=[3, 7, 12])` and then `mesh.extrude()`.
