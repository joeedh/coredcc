# Schemas in library files

How a block's or an attachment's payload is written as fields of a schema, and everything around it: the
file, the provider's side, what a read forgives, renames and migrators, defs as data, reading a block
without its kit, and what older and newer builds make of each other's files. This is the one place for the
file side. [values.md](values.md) has the values themselves, [custom-properties.md](custom-properties.md)
the user's own properties, and [kits.md](kits.md) the kits. [file-format.md](file-format.md) has the
file's bytes, for a reader written without coredcc's code.

The plan is A5. Its §4 is the design. Where the build
differs, its section "What was built differs from §4 here" lists it, and this document follows the code.

## Words
- **A payload** is what a block's or an attachment's provider writes in `serialize` (`BlockPayload`):
  bytes, a table of references (rows), a version, and since file format 2 a schema.
- **A schema** is the list of fields a payload has: a litestl record type (`litestl/io/record.h`), held as
  a `PayloadSchema` (`lib/payload_schema.h`). "Record" means a block's entry elsewhere in coredcc, so
  coredcc says schema; litestl's own documentation calls the same thing a record type.
- **A payload with a schema,** or **a payload of fields**, is one written as one litestl record against
  its schema. It holds no names: they are in the schema, once per file.
- **A layout** (`FieldLayout`, `lib/field_layout.h`) is what a provider keeps to write and read fields:
  its defs, and the schema they map onto.

## Where to start in the code
| File | What it is |
|---|---|
| `extern/litestl/io/record.h` | litestl's record types, records, and their bytes (`documentation/serialization.md` in litestl) |
| `extern/litestl/io/record_value.h` | litestl's generic tree (`io::Value`) and `matchFields` |
| `lib/payload_schema.h` | `PayloadSchema`: an immutable, shared record type and its bytes |
| `lib/field_layout.h` | `FieldLayout`, `formerly()`, `FieldView` |
| `lib/block_io.h` | `BlockWriter::fields`, `BlockReader::fields`, `BlockReader::fieldDefs`, `UnreadFields` |
| `lib/field_map.h`, `lib/field_map/` | how a def maps onto a field type; the only code that names litestl field types |
| `lib/block_fields.cc`, `lib/field_alias.cc` | `fields()` itself; former names |
| `lib/payload_migrators.h`, `lib/payload_migrate.cc` | `PayloadMigrators` and the chain a read runs |
| `props/def_data.h` | `defToValue`, `defFromValue`: a def as data, which a field's meta holds |
| `lib/read_fields.h` | `fieldDefs`, `readFields`: a payload read without its provider |
| `lib/file_kits.h`, `lib/io/kits.h` | the `KITS` chunk |
| `lib/io/format.h` | the file's layout, `SCHM` and the record field `kFieldSchemas` |
| `scene/custom/io.cc` | custom properties' payload: the largest user of all of the above |

## In a file
The bytes of each chunk and field are in [file-format.md](file-format.md); this section says what they are for.

- **`SCHM`** is a chunk that holds the file's schemas: a count, then each schema's bytes with their length.
  - Each distinct schema is written once, by its bytes, in the order payloads first use it (a block's
    payload, then its attachments'). So 100,000 blocks of one type with the same defs write their field
    names and types once, and equal libraries give equal bytes.
  - It is critical, and only in a file that has a payload with a schema. A save writes no empty `SCHM`
    and no schema that no payload names; a load takes both, and any chunk order.
- **`kFieldSchemas`** is a field of a block's record's extension (critical): one u32 for the block's
  payload, then one for each attachment in the record's order. 0 is no schema; any other value is an
  index into `SCHM` plus 1. It is exactly one u32 per payload: anything more per payload later needs a new
  field.
  - A load strips it from the record's extension, so a duplicate or an adopt never carries a stale one; a
    save writes it again from the payloads.
- **In memory** the schema rides with the payload (`BlockPayload::schema`, a shared pointer). Every copy of
  a payload keeps it: placeholders, opaque attachments, snapshots, a duplicate. Payloads loaded from one
  file share the file's `PayloadSchema` objects; nothing collects them, and one lives as long as a payload
  or a layout holds it.
  - `BlockSnapshot::same` compares schemas by their bytes, so a change of defs that leaves the payload's
    bytes equal is still a change.
  - `Library::byteSize` and `BlockSnapshot::byteSize` count a schema as a pointer, not its bytes: it is
    shared, and counting it per block would count it once per user.
- **`KITS`** is a chunk that names, for each block and attachment type the file writes whose owner isn't
  `core`, that kit's id and version (`lib/io/kits.h`).
  - It isn't critical: a build that doesn't know it loads the file with the issue "a chunk 'KITS' this
    build doesn't know". A damaged one is an issue too, and the load goes on without it. Only passing the
    load's limit while reading it fails the load.
  - A file of `core` types alone (or of types no kit registered) has no `KITS`, so it is byte for byte what
    a build before it wrote.
  - A load keeps it in `Library::fileKits()`, and a save writes the entries of placeholders again, so a
    file passed through a build without the kit still names it. An entry is used only for a type this
    Runtime doesn't register, or one whose registering kit is the kit the file names (for a message about
    its version): a file can't relabel a registered type.
  - A placeholder's message names the kit: "(from the kit 'acme', version 3, which isn't loaded)", or
    "..., of which version 1 is loaded". A load doesn't compare kit versions otherwise: the type's
    `payloadVersion` already says what it can read.
- **Versions** (`lib/io/format.h`): a file without a schema is version 2 with `minReader` 1, and is a
  version 1 file's bytes but for the version and the checksum. A file with a schema has `minReader` 2. A
  file whose `minReader` is 1 but has `SCHM` or `kFieldSchemas` is damaged.

## Three payload shapes, and which to use
| Shape | Written with | Read with | Names | Use it for |
|---|---|---|---|---|
| Free bytes | `bytes()`, `ref()` | `bytes()`, `ref()` | none | data with its own format: a mesh, UberTopo's complex. The provider versions it by hand. |
| Named entries | `entries()`, `bag()` | `entries()`, `bag()` | in every block | small or one-off blocks; a payload that is entries and something else |
| Fields of a schema | `fields()` | `fields()` | once per file | a type with many blocks, or one that wants migrators or to be readable without its kit |

- **Fields are the payload's only content.** A provider that writes `fields()` and also `bytes()`,
  `ref()`, `entries()` or `bag()` gets Internal from the write, as does a schema set by hand
  (`detail::PayloadAccess::setSchema`, which only lib/ and its tests use). `in.fields` must be the
  payload's only read: after another read, a second time, or followed by any read, it fails with
  Internal.
- **`in.fields` reads both named entries and fields,** so a provider that moves from `bag()` to
  `fields()` still reads its older files with no branch. `in.bag` and `in.entries` refuse a payload with
  a schema (Unsupported).
- **coredcc's own types:** `coredcc.CustomProperties` and `coredcc.Object` (since 2026-12-12, a layout
  per transform type: "Objects", below) write fields. `coredcc.Scene`, `coredcc.GraphDef` and
  `coredcc.DriverList` keep their payloads.
- **What it buys** (the plan's "F5 results", 100,000 blocks of a 12-field type): the file is 43% of the
  size of named entries as stored, and a payload 145 bytes against 418. Saves are faster. A load is as fast
  with a bag per block, and about four times faster from a provider that keeps C++ members and a
  `FieldView`: making a `PropertyBag` per block is most of a load's time.

## Writing and reading fields
A provider keeps a `FieldLayout`, made once from its Runtime, a type name and its defs, as a member (not a
static: the layout belongs to one Runtime, whose names a pointer's parts use).

```cpp
Result<FieldLayout> made = FieldLayout::make(rt, "acme.Light", lightDefs());
// serialize
out.fields(layout, data->bag, data->refs, data->unread);   // was out.bag(data->bag, data->refs, unread)
// deserialize and assign
in.fields(layout, data->bag, data->refs, data->unread);    // was in.bag(...)
```
`data->unread` is an `UnreadFields` (below), where `bag()` kept a `Vector<BlockEntry>`.
- **Raise the type's `payloadVersion`** when it moves. A build from before the move then sees a newer
  payload and keeps the block a placeholder, where its `in.bag` would refuse the payload anyway.
- **The bag must hold the layout's defs, in order,** and the layout must be of the library's Runtime;
  otherwise Internal.
- **A `FieldView`** stands in for a bag and its `BagRefs` when the provider keeps its values another way
  (C++ members, custom properties' slots): `count`, `isSet`, `stored`, `cells`, `set` and `unset` per
  field. `set` gets the value already coerced by the def, and returns false to send it to unread. `unset`
  is called for a required pointer the payload holds as set to null. `owner()` is what a dynamic def's
  hook gets as its owner, and is null unless the view overrides it, so such a hook must take null (no
  hook in coredcc reads one through a view; the test app's checks).
- **`FieldLayout::make` refuses** (InvalidArgument, naming the def): a def that doesn't validate, a
  Collection, two defs of one name, a list of struct values without fields, Flags of more than 64 items,
  a type name litestl refuses, a def nested deeper than 12 levels, and a def whose data passes the 64 KiB
  a meta holds.
- **How each def kind maps onto a field type** (`lib/field_map.h`):

  | Def | Field type |
  |---|---|
  | Bool, Int, Float, String, Bytes | `Bool`, `I64`, `F64`, `String`, `Bytes` |
  | Vec2, Vec3, Vec4, Quat, Mat4 | a fixed `Array` of `F64` |
  | Enum, Flags with static items | `Enum`, `Flags`, with the keys as items: a renumbered item still loads, and a value with no item is kept beside them |
  | Enum, Flags of a dynamic def, or whose items come at run time | `String`: the keys, or the number in decimal for a value with no item |
  | List | an `Array` of the item's type, whose items can be absent |
  | StructValue | a `Struct` of the fields' types |
  | Pointer | a `Struct` of the pointer's parts: the block as a litestl `Ref` (a row of the payload's table), or a Runtime owner; key segments; the struct type |
  | Collection | refused |

- **A pointer's type is left out when it is the writer's target,** which the meta of the pointer struct's
  `type` field names. A reader fills a left-out type from that meta, never from its own def, so a def
  retargeted between builds doesn't retype a pointer: a Mesh pointer read under a Light def goes to unread.
  Two targets give two field types.
- **A pointer set and then nulled** is written with no parts. Every pointer def reads such a pointer as not set,
  so coredcc never puts such a pointer in `unread`. A payload of named entries reads a pointer whose row a save
  nulled the same way.
- **A record's `Ref`s and the payload's rows must be equal in number;** more or fewer is InvalidArgument.
- coredcc reads a payload quickly, by index, when the payload's schema is the layout's own schema (or has the
  same bytes). Any other schema (an older build's, a newer build's, one whose defs differ in a UI name) goes
  through litestl's `matchFields`. During a load or an append the answer, either one, is worked out once per
  pair of schemas and kept in `Library::fieldMatches_`, keyed by the two schemas (which it holds) and the
  layout's former names. Outside a load, a read with another schema makes its own. Values are coerced by the def
  on both paths.
  - In F5's runs the `matchFields` path cost 5 to 7% more than the fast path with a bag per block, and
    nothing measurable with a `FieldView`.

## What a read forgives
The same as for named entries ([values.md](values.md), "In files"):
- **A field that the program has added** since the save takes its default value.
- **A field the program no longer has, or whose value its def wouldn't take as it is** (out of its hard
  range, of another type, a pointer to another target), goes to `unread`. The provider keeps it, reports
  its references from `forEachRef`, and gives it back to `fields()`, which writes it as it was.
- **An enum or flags item** is matched by its key.
- **Unread fields are an `UnreadFields`** (`lib/block_io.h`), which the provider keeps with its data and
  hands back to `fields()`. It can be made empty, copied, moved and compared (`==`), and has `empty()`,
  `size()`, `byteSize()`, read-only iteration over its `BlockEntry`s, and `forEachCell` for `forEachRef`.
  Only lib/ adds to it, through `detail::UnreadAccess` in the internal `lib/unread_access.h`, so no provider
  can make an entry that breaks the conventions below.
  - A copy holds the same references as the original, so a provider that copies its data reports both
    copies' cells from `forEachRef`, as for any other reference it copies. The Library tracks users by
    those reports, not by the object.
  - Each is a `BlockEntry`. One kept whole has tag `kKeptFieldTag` (0xFF): its `raw` is the field's
    one-field type (a u32 length and its bytes) and then the value's bytes; its `refs` are its rows; its
    value is Bool true, which marks it.
  - An entry of named entries with tag 0xFF or 0xFE has no value. `bag()` and `entries()` keep it as an
    entry of an unknown tag. `fields()` reads an 0xFF entry whose bytes are a kept field as that field
    (below); any other is kept as an unknown tag, so no file can make an entry that a save takes for a kept
    field. A kept field damaged in memory fails the save with InvalidArgument, naming it.
  - **The schema that is written** is the unread fields, then the layout's. So a block with unread fields
    has a schema of its own (shared with blocks whose unread fields have the same types).
  - **An unread entry read from named entries** (a provider's first save after its move) is written as a
    field typed from its value. When no type fits (an item of a later tag, a list whose items differ in
    type) it is written under litestl's later-type tag 0xFE, holding the entry's tag and bytes; a reader
    offers it to the defs as an entry.
- **Going back from `fields()` to `bag()`** loses nothing. `bag()` takes no `UnreadFields`, but a provider
  that copies the entries into `bag()`'s unread list writes a kept field as an entry of tag 0xFF. `fields()`
  reads that entry as the field again: a def of its name takes it, and a save of fields writes it as the
  field it was (`test_back_to_bag`). A read with migrators keeps it as an entry, unseen by the chain.
- **A name that appears twice** in a payload: a newer build changed a field's type, this build kept the
  newer value unread, and the user then set the field here. Both are written. A reader offers each field
  of the name to the def in the payload's order:
  - one the def takes sets it, and the last such stands; an earlier one the def took is then dropped;
  - one the def can't take stays unread, so the newer build gets its value back.
  - A payload of named entries that holds a name twice reads the same way.

## Renames and migrators
Four levels, cheapest first:
1. **By name, with no code:** a read already handles the changes that "What a read forgives" (above) lists.
2. **A former name,** for a type without migrators: `layout.formerly("roughness", "rough")`, after
   `make`. A top-level field or named entry stored as `rough` then goes to `roughness`, from either
   payload shape, and a save writes `roughness`. A field renamed twice gets both former names.
   - A name and its former name are two fields of one def, under the rule for a name twice.
   - `formerly` refuses a field that isn't a def, an empty name or one with a NUL, a name that is already
     a former name, and another def's name. The first refusal is kept in `layout.status()`, and `fields()`
     with that layout then fails with Internal: check `status()` once after the calls.
   - A field inside a struct value can't be renamed this way: use a migrator.
3. **Migrators** (`lib/payload_migrators.h`), per type and payload version, a Runtime extension:
   `rt.ext<PayloadMigrators>().add(PayloadKind::Block, "acme.Light", 1, fn)` (or `Attachment`), in the
   kit's registration function. A kit owns them as `block:acme.Light:1`.
   - **When they run:** in `in.fields`, when the library reads a payload older than the type's registered
     `payloadVersion`: a load, an append, `resolvePlaceholders`, `readPayload`, and a snapshot's `assign`.
     Each version's migrator runs once, in order. A reader made by hand runs none.
   - **What `fn` gets depends on the file alone:** the payload's fields as a struct value, each read by
     its own field type and the def its schema stores, as `readFields` reads them, never by the type's
     current layout. So a migrator gives the same result after a later version drops, retypes or
     renumbers a field it reads (`test_input_from_file_alone`). Per kind:
     - Bool, Int, Float, String, Bytes: the value; an integer field is an Int whatever its width.
     - Enum, Flags: the keys as a String (`B`, `A|B`), never the stored numbers, so a def numbered
       otherwise takes them by key after a rename. A value no item names, and Flags 0, is the number.
       A migrator that writes one writes its key; a number is taken as the current def's.
       (Named entries store only numbers: there the number is all a migrator sees.)
     - Vec2, Vec3, Vec4, Quat, Mat4: the components.
     - Pointer: a pointer naming the block its row holds, or its runtime owner and key.
     - List, struct value: its items or fields, each by these rules.
     - A payload of named entries: each entry's value as stored.
     - Not shown: a field of a type this build can't read, an entry kept whole, a pointer set to null, a
       value nested 32 deep, and the earlier fields of a name stored twice.
   - It may add, remove, rename and change fields with `fieldedit::setField`, `fieldedit::removeField` and
     `fieldedit::renameField`, and makes no blocks.
   - **Its input is untrusted:** a file states its own payload version, so a migrator can meet fields it
     wasn't written for. It checks what it reads and returns an error, never assumes a shape.
   - **A field the chain didn't change reads exactly as without migration:** the same value, and, kept
     unread, the same bytes, field type and rows. A field the chain changed or added that no def takes is
     kept unread as its value; a save writes it with a type made from the value, and its references keep
     the kinds of its field's rows by position. So a migrator can move a pointer between fields.
   - **The chain starts at the payload's version, or at the lowest migrator when that is later.** A
     payload older than the type's lowest migrator, version 0 included, enters the chain there, so the
     lowest migrator reads every older payload too. A type that adds its first migrator at version 5
     writes that migrator to take payloads of versions 0 to 5.
   - **A lowest migrator at or above the registered version** would never run, so `fields()` refuses it
     with FailedPrecondition, naming the type and both versions, on read and on write.
   - **A gap above the lowest migrator fails the read.** Every version from there to the registered one
     needs a migrator, even one that returns ok and changes nothing. The whole chain is checked before any
     migrator runs. A failed read (a gap, an error, a result that isn't a struct value) leaves the block a
     placeholder, or the attachment opaque, with its payload as it was and the error as its issue.
   - **`in.version()`** answers the registered version after a chain ran and the read succeeded, and the
     stored version otherwise, so a provider that fixes old values by hand can still tell old from new.
   - Migrators reach only payloads read with `in.fields`, of either shape. A provider that reads anything
     else branches on `in.version()`.
4. When no kit has registered **a block's type**, coredcc keeps the block as a placeholder. A placeholder keeps
   the block's payload and schema, and you can read the block without the kit (see below).

**A type that has migrators renames in a migrator,** at the version that renamed the field
(`fieldedit::renameField`), or in its lowest migrator when the rename came before it. `fields()` with a
layout that has former names, for a type that has migrators, fails with FailedPrecondition, at any payload
version and on write as well as read, so a save can't write what no read takes: "fields: the block type 'T'
has migrators and its layout has former names (...): rename the field
in the migrator of the version that renamed it, with fieldedit::renameField, and drop formerly()". Former
names would apply after the whole chain and have no version, so a later migrator wouldn't see the field by
its new name (`test_former_names_with_migrators`).

## Definitions as data, and `meta`
- **Each top-level field of a schema carries its def** in its `meta`: `defToValue` (`props/def_data.h`)
  as a struct value, in value_io's binary form (`defToBytes`). A part that holds what a def of its kind
  holds when nothing was said is left out. A struct value's fields carry no meta: their defs are inside
  their struct's.
- **So a schema changes when a def's parts change** (a UI name, a range, a target), not only its type.
  Such a payload is read through `matchFields`, with `sameMeta` false, and its values read as before.
- **`defFromValue` treats the data as hostile:** a part of the wrong type or of another kind's, a kind
  this build doesn't know, nesting past 12 levels, items that repeat a key or a value are
  InvalidArgument. A def from it is validated, for the use the caller names (`DefUse`).
- **What isn't data:** a `dynamic` hook. The data says only that the def had one; the def read back has no
  hook, and its Enum or Flags is marked `itemsAtRunTime`, so it validates without the hook's items.
- **A newer build's def data:** parts, access bits, subtypes, units and slider names this build doesn't
  know are ignored, and `ignored` says so. To write them back, keep the data that was read and give it to
  `FieldLayout::make`'s `data` overload with the read's `names`. Custom properties do; a provider whose
  defs are code doesn't need to.
- **A pointer's target** is written by its name when the Runtime knows it, or the names table given to
  `make` does, and by its raw id otherwise (a struct id never registered, or registered after the layout
  was made).

## Reading without the kit
A block whose type isn't registered stays a placeholder that keeps its payload and schema. When the
payload has a schema, its fields can be read with their names, kinds and defs:
- **C++** (`lib/read_fields.h`): `fieldDefs(lib, block)` gives each field's name and def, or why there is
  none; `readFields(lib, block)` gives `FieldValues`: `fields` (a struct value), `typed` (which fields were
  coerced by their def; the others are as stored), and `names` (target names the Runtime doesn't know).
  `attachmentFieldDefs` and `readAttachmentFields` do the same for an attachment, and
  `BlockReader::fieldDefs()` for the payload a provider is reading.
  - **Joined by position:** `FieldValues::byField` has one `{value, typed}` per field of the schema, in
    the order and of the length of `fieldDefs`' list, so `byField[i]` is the field `fieldDefs(...)[i]`
    describes. A name stored twice has an entry at each place (`fields` keeps only the last); a field
    `readFields` leaves out has an Undefined value.
  - Why a field has no def: NotFound for no meta (a schema from before F4, or a kept unread field);
    InvalidArgument for meta that isn't a def or whose field type isn't the field's. `isLaterType` (a later
    litestl type) and `isNamedEntry` (an entry kept whole) fields are left out of `fields`.
  - A pointer names the block its ref-table row holds. A name twice gives the last.
  - Unsupported for a payload of named entries; FailedPrecondition for a block with no payload.
  - None of them changes the block, the Library or the Runtime: a placeholder is written back byte for
    byte.
- **TypeScript** (`bind/ts/library.ts`): `listPlaceholders(ctx)` gives the blocks whose type, or an
  attachment's, isn't registered, with the kit each needs (`{entries, truncated}`, the first 10,000);
  `readFields(ctx, block, attachment?)` gives `{fields, typed, byField}`; `fieldDefs(ctx, block,
  attachment?)` the defs, which `byField` joins by index. A static Enum arrives as its number, a dynamic
  one as its key.
- **Then:** add the kit and call `resolvePlaceholders` to read the blocks for real.
- The datapath doesn't reach a placeholder, and nothing edits one.

## Custom properties
`coredcc.CustomProperties` ([custom-properties.md](custom-properties.md)) uses all of the above:
- Its payload is fields, written through a `FieldView` over its slots. The definitions are the fields'
  meta, so they are data in the file and not code.
- Blocks with equal definitions share one set (`DefSets`), which owns a `FieldLayout`. A save writes that
  set's schema once, so 100,000 objects with the same five properties write the five definitions once.
- A load reads each schema's definitions once (`BlockReader::fieldDefs`), through a weak table keyed by the
  schema, and finds the equal set.
- A newer build's def data is kept in the set and handed back to `FieldLayout::make`. Fields it can't take
  stay unread; an attachment it can't read at all stays opaque.
- Its names are the user's, so it registers no migrator and no former names: a rename is saved as it is.

## What older and newer builds see of each other's files
The readers: a build from before F1 (format version 1), one from F1 to before F4 (version 2, without
`KITS`), and today's. "With `KITS`" applies to any file with the chunk; the cells assume no schema unless the
row says so.

| File | A build before F1 | F1 to before F4 | Today |
|---|---|---|---|
| Version 1 | loads | loads | loads (`tests/fixtures/library_v1.cdcclib`, `test_library_v1`) |
| Version 2, no schema (`minReader` 1) | loads, as a file newer than itself: lenient about trailing bytes and unknown codes (Unsupported where its own version would say InvalidArgument), still checks the checksum | loads | loads |
| Version 2 with schemas (`minReader` 2) | refused: Unsupported, "the library section needs a newer build (format 2)" | loads | loads |
| Version 2 with `KITS` | loads, with the issue "a chunk 'KITS' this build doesn't know" (refused if it also has schemas) | the same | loads, and keeps the kits in `fileKits()` |

- **A type that moved to fields,** read by a build from before its move: the payload's version is newer
  than that build's type, so the block stays a placeholder and is written back as it was.
- **Custom properties** always have a schema, so a build before F1 refuses a file that has any. A build
  from before U2, which registered the type Transient, loads the file and keeps the attachment opaque
  ("isn't read from files"), refuses to edit it, and writes it back unchanged. A build before U3 keeps a
  pointer property's field unread, with its rows, and writes it back.
- **A build without a kit** keeps that kit's blocks as placeholders, readable as above, and writes them
  back byte for byte with their `KITS` entries.
- **Every file today's build writes is version 2.** One without a schema and without `KITS` is a version 1
  file but for the version number and checksum.

## Limits and budgets
| Limit | Value | Where |
|---|---|---|
| A field's `meta` | 64 KiB, so a custom definition's default too | litestl `kMaxMetaBytes`; `FieldLayout::make` refuses a def past it |
| A def's nesting | 12 levels of List and StructValue | `kDefMaxNesting`, `props/def_data.h` |
| A record type's nesting | 32 | litestl `kMaxTypeDepth` |
| A name in a schema | 1 to 1,024 bytes, no NUL (coredcc refuses a schema with one) | litestl `kMaxNameBytes` |
| Items of a `Flags` field | 64 | litestl `kMaxFlagsItems` |
| A Bytes value, so a field of one | 64 MiB; the owner chose to keep it (the plan's OQ7), so UberTopo's complex stays free bytes | `kBytesMaxSize`, `props/value.h` |
| A load | `LoadLimits`: 2 GiB and 1,048,576 blocks by default, 128 MiB in a 32-bit process | `lib/io/library_io.h` |

- **What a load charges to `LoadLimits`:** every schema of `SCHM` (used or not), the `KITS` chunk, a
  pointer's owner or struct name added to the Library's names table, each value's items and fields before
  they are made, and, for custom properties, a schema's definitions the first time it is met and a new
  set's cost (`DefSets::setCost`). `SaveReport::loadBytes` counts schemas too.
- **What isn't charged:** a migrated read copies each value it shows the chain, to compare afterwards; that
  copy isn't charged, so a migrated payload can use about twice its budget (tracked).
- **Stack:** reading and validating a def nested 12 deep takes about 60 KB in a clang Debug build
  (`test_props_def_data` prints it and fails past 128 KB).

## Known open points
Each is in the task list's "Tracked, without a plan yet" ([implementation-tasklist.md](implementation-tasklist.md)):
- A migrated read's copies aren't charged to the load limit; a null pointer under a name no def has can't
  be renamed by a migrator.
- A pointer target with no name is written to a schema by its id.
- Reading a def from a script costs about 60 KB of stack at the nesting limit.
- `canRun` of the custom-property commands builds a definition set on every call.
- Objects saved before 2026-12-12 stay placeholders; a file with both forms isn't read whole by any build.
- A channel value no channel took is kept whole, with the def it came with ("Objects", below).

## Objects: a layout per transform type
`coredcc.Object` is the worked case of one block type with several layouts. Its channels are those of its
transform type, so a single layout can't name them; each transform type and version gets a layout of its
own, and the record type name says which (plan: `retired plan 2026-12-12-object-schema`; code:
`scene/object_layouts.{h,cc}` and `scene/object_io.cc`).

- **The layouts.** The object's six own fields are `transformType` (String), `transformVersion` (Int,
  absent for 0), `flags` (Int, 32 bits), `locks` (String), `parent` and `data` (Optional pointers to
  `coredcc.SceneObject` and `coredcc.ObjectData`).
  - **Typed:** the channel defs of transform type T at version v, ranges and UI names included, then the
    six own fields. Record type name `coredcc.Object:<T>:<v>`, T canonical, v in decimal without leading
    zeros (`coredcc.Object:core.transform.trs:0`).
  - **Numbered:** the six own fields, then one field `channels`, a List of Float. Record type name
    `coredcc.Object`. Used when the type isn't registered, the channel count isn't the type's, a channel is
    named like an own field, or the record name would pass litestl's 1,024 bytes.
- **The record name decides the transform type and version.** A reader parses the record name before it reads
  any field (it parses from the right, because T may hold `:`). A typed payload whose `transformType` or
  `transformVersion` field disagrees with it fails to read, so every write keeps the two in step: an object
  waiting for its type writes the name its record had, not the name an alias of this Runtime gives it. A reader
  treats a numbered payload as damaged if its `transformType` is missing (or empty).
- **Reading picks a plan per record name** (`ObjectLayouts::planFor`):
  - T registered at version v: this build's typed layout, whatever the file's channels are. lib matches
    the file's fields to it by name; a field no def takes is kept whole.
  - Otherwise a *waiting plan*: the own fields alone, under the file's record name. Every other field is
    kept whole. The plan is held by the objects that wait (`FileData::plan`, a `shared_ptr`); a per-Runtime
    table of weak pointers finds it for the next object of that name, and drops dead entries as it grows
    (`pendingPlans()`, `pendingEntries()`). Nothing is kept once the Library and history that held the
    objects are gone.
  - No definition is ever made for a field that had none.
- **Channel values are read as stored** (`FieldView::takesStored`): NaN with its bits, infinities, −0.0 and
  values outside a def's range come back exactly. Which the object takes is the transform type's rule
  (`detail::takeValue`), the same whether the type registered before the load or after it. Bool, Int and
  Enum channels hold doubles their kinds don't (0.5, 2.5, an Enum number no item has): a save writes them
  by the kind, as before this change.
- **Different builds exchange fields by the same rule that the master branch uses.** Before coredcc added the
  schema, it saved objects as named entries, and named entries followed this rule:
  - **Write:** the kept fields first, in file order, each as it came; then the layout's own fields. A
    record may hold two fields of one name. An own field (`transformVersion`, `flags`, `locks`, `parent`,
    `data`, or a numbered object's `channels`) that a kept field is named like is written present, its
    default too (a null pointer, flags 0), so that it is the last of its name.
  - **Read by position** when the payload's schema ends in exactly the layout this build writes for its
    record (`FieldView::byPosition`, `tailIsLayout`: the same record name, and each field's name, def and
    type): those last fields are the object's own, and every field before them is kept whole, offered to
    no definition or channel. That is every undo, redo, snapshot, copy and reload within one build, so a
    kept field stays kept although this build would take it by its name (2026-12-12, the fifth review).
  - **Read by name** otherwise (another build's layout, another version, a waiting object's type arriving
    in place). Own fields and channels take fields by two rules (2026-12-12, the sixth review):
    - **An own field** (and a numbered object's `channels`) takes only the last field of its name
      (`FieldView::lastOfName`). Since the writer writes its own field present whenever it keeps one of
      that name, the last is the writer's own. Every earlier field of the name is kept whole, though the
      own field would take it, and no upgrade sees it. If the last one is absent (a writer older than the
      fifth review left a default out, or a hand-built file), the own field keeps its default and the
      earlier ones are still kept. Before this, the own field consumed each field of its name it
      accepted, so a kept `flags` or `parent` was lost in another build, and its reference with it.
    - **A channel** takes each field of its name in turn (`detail::takeValue`): each one it accepts is
      consumed, and the last accepted stands. Only those it refuses are kept. Master did the same: its
      channel section's entries were offered to the channels by name.
    - Every field no definition takes is kept whole, whatever its kind.
  - So build A's value that build B's channel refuses (2.5 for B's Int `size`) is kept by B and written
    before B's own `size`. A then reads B's value if A accepts it (0 if B never changed it), or its own 2.5
    if A refuses B's kind. Nothing grows over rounds.
- **What the object keeps.** `unreadFields()` is every field of the file that nothing took, each kept whole
  as it came: its type, its def or none, its bytes and its references, absent or present, in the file's
  order. A field the record left out (its presence bit clear) is kept as left out, so the schema is
  written back with it.
  - **Nothing drops a kept field:** not an edit of the channels, a change of transform type, a save, a
    snapshot, a copy or an undo. Const paths (a save, a snapshot, `readPayloadFields`) change nothing.
  - **Every write writes them, whatever the transform type** (2026-12-12, the fourth review). After a
    change to another type they are shown and written as before, the new type's channels after them, and
    their references are reported. A load in this build reads them back by position, so they stay kept,
    one named like the new type's channel too (it is consumed only by a build of another layout, which
    reads by name, and then the type's own value, written last, stands). An undo (`assign`) takes the file
    data the payload holds, so a payload without kept fields leaves none.
    - Master had two lists: its object-level unknown fields, written whatever the type, and the channel
      section's unread entries, hidden while another type was set and lost by a save in that state. This
      build keeps both, which is better than master for the channel section's entries.
  - **Kept pointer fields keep their targets alive for the object's life,** whatever its type. Before
    2026-12-12 such a field was an entry of `unread()`, whose references a change of type stopped
    reporting, so its target could be collected.
  - `unread()` holds only what an upgrade added or rewrote that no channel takes.
- **When the type arrives** (an object that waited for it, or a type at another version):
  - At the file's version, each plain kept field is offered to the channel of its name, which consumes the
    ones it accepts. A field the record left out that is named like a channel is consumed too: it has no
    value, and a typed read doesn't keep one either.
  - The two ways a waiting object meets its type differ in one case. **Saved while it waits** and loaded
    where the type exists, its payload ends in the type's channels (kept in order) and its own fields:
    that is this build's layout, so the load reads by position, and a kept field before them stays kept.
    **Registered while it waits** (`readObject` then), its kept fields are read by name and the channels
    consume what they accept. Example: an `io.type` object keeps a Float `size` 2.5 before its channel
    `size` 1, and waits in a build without `io.type`. Loaded where `io.type` exists, it keeps `size:2.5`;
    when `io.type` is registered in place, the channel consumes the 2.5 and then the 1, which stands. No
    value differs: the channel is 1 both ways.
  - From another version, the upgrade (`TransformModel::upgrade`, through `ChannelEntries`) sees every
    kept field, as master offered its entries: a plain one as its value, any other whole (`get` gives None
    for it, but it can be removed). Then the channels consume what they accept. A field the upgrade left
    as it was stays kept whole, def and type intact; one it added or rewrote is in `unread()`, written
    plain. A field kept whole that the upgrade renames is kept whole under the new name: its type, bytes
    and references as they were, and its def, when it has one, renamed too (`UnreadFields::rename`), so
    a reader without the type sees a field and a def of the new name.
  - An upgrade that removes a field holding references changes what the object reports. `readObject`
    tells the Library (`noteRefsChanged`); `read()`, which is const, doesn't resolve such an object.
- **A save of what a load gave changes no byte,** schema included: a typed object, one that waits for its
  type, one whose type arrived after the load, and one with fields kept whole. A write whose kept fields
  are the same set reuses its schema: lib keeps it with the `UnreadFields`, and interns it per Library by
  layout and kept types. An interned schema and its key go with the last object that holds them, and
  `byteSize()` counts the whole schema for each object that holds it, so one object's size doesn't
  depend on others.
- **The load limit covers the peak.** A kept field is charged its entry three times over (a `Vector`
  growing by half holds 2.5 times its count while it moves), its bytes, name and references, and the type
  made for it. A read plan the Object provider shares between the objects of a load (one per waiting
  record name) is charged once per load (`BlockReader::chargeOnce`), whether or not another Library
  holds it; lib charges each new field plan the same way. `testLoadCost`
  (`tests/scene/test_scene_object_load_cost.cc`) measures charge, held and peak for names of 8, 100 and
  1,000 bytes, with the Scene record before its objects and after them, and checks that a limit under
  the peak refuses the load and that the charge isn't more than a quarter over what was measured.
- **Payload version 2.** Version 1 was named entries; this build doesn't read it. Such an object stays a
  `MissingType` placeholder holding its payload, with the issue "this object was saved before objects had
  a schema, and only a build from before that change can read it: ...", and is saved unchanged. A reader treats
  a version 0 payload (or a version 1 payload that has a schema) as damaged and returns InvalidArgument. A file
  opened here with old objects, given new objects and saved, holds objects that no single build reads all of
  (`docs/debugging.md`).
- **Rejected for the layout:** one List of Float for all channels (it loses the names that `upgrade` and a reader
  without the kit need); one nested struct field for the channels (a struct value per object to make on each save and
  load); choosing the layout by a field's value (the payload is read once, so the layout comes first); `flags` as a
  Flags def (`coerceFlags` refuses bits no item names, so a newer build's flag would be lost); reading through the
  current layout with coercion (it refused NaN, clamped out-of-range values, and put refused values in different
  lists depending on when the type registered).
- **Measured** (`node tools/bench.mjs objects`, 100,000 objects, before and after): a payload 305 to 127 bytes; the
  stored file 36.4 MB to 18.7 MB; a snapshot chunk 369 to 191 bytes; a loaded object's litestl heap unchanged at 2,537
  bytes. Load (345 to 347 ms) and save (about 540 ms) came in at or under the old times (362 ms and 561 ms). The bars
  were a file at most 110% of the stand-in layout and a load within 5% of today.
- **Tracked, not fixed:** after the target of a kept pointer is deleted, the first re-save differs from the first save:
  the row the save nulled is written as a null, and the bytes are stable from the second save on. Master does the same.

## Measured

Measured on Windows 11, 16 logical processors, native-clang RelWithDebInfo, 64-bit, 2026-12-11 and 12-12
(`node tools/bench.mjs files` and `custom`). Byte counts repeat exactly between runs; times vary by about 10%.

- **File size, 100,000 blocks of a 12-field type:** named entries 48.1 MB stored (52.7 MB raw); fields 20.9 MB
  stored (26.6 MB raw). A payload averages 418 bytes as entries and 145 as fields. The `SCHM` of the 12 fields is
  about 750 bytes stored, UI names included.
- **Why fields are smaller:** a payload under 512 bytes is not compressed (`kCompressFrom`, `lib/io/pack.h`), so
  named entries repeat every name in every block. Fields write each name once per schema.
- **Save and load, the same blocks:** save 884 ms as entries, 780 ms as fields in a bag, 570 ms with a
  `FieldView`; load 1,711, 1,665 and 404 ms. The bar was "no slower than named entries": met.
- **Custom properties, 100,000 objects with one shared set of five definitions:** one schema in the file, 32 bytes
  more per object than without custom properties. Load 510 ms (389 without them), 4 ms of it finding the sets.
- **Custom properties, a default that differs per object:** 100,000 schemas, 43 bytes more per object in the file,
  about 8.5 KB of litestl heap per object, load about 2.6 s, 2.1 s of it finding the sets. Keep per-object data
  in values, not in defaults.
- **One attachment with five scalar custom properties:** about 400 bytes by `byteSize`, 496 bytes a block as the
  allocator sees it. The bar was under 512 bytes: met, with 16 to spare.
- **Watchers of a custom property:** 50 watchers cost about 45 µs per flush, against about 3 µs for 50 watchers of
  a fixed member. A dynamic member is re-read by each watcher at each flush.
- **Custom pointers:** one pointer about 320 bytes of heap per object, a list of 8 about 3.7 KB. On a list of
  100,000, `xs[0]` took 6.3 ms before the kept live view and 0.8 µs after.
- **Object payload as fields (a stand-in, on an unmerged branch, before the move was built):** 49% fewer stored
  file bytes and 58% fewer per payload; save and load within the run-to-run spread. Only the file size gained,
  which is why that measurement advised waiting. The move was built later (see Objects, below).

## Walkthroughs
Each walkthrough is a test in `tests/lib/test_schema_walkthroughs.cc`, named after it. The test saves a file
with one build of a type and loads it into the next, so the snippets below show only the provider's side.
They aren't compiled from this file.

**1. Moving a provider from `bag()` to `fields()`** (`test_bag_to_fields`). Keep the bag, swap the calls,
and raise the type's `payloadVersion` (here from 1 to 2). `in.fields` reads the old named entries too.
```cpp
struct Light {
  PropertyBag bag;
  BagRefs refs{RefKind::OptStrong};
  UnreadFields unread;         // fields this build doesn't take; written back as they were
};

struct LightProvider {
  FieldLayout layout;          // made once, at registration: FieldLayout::make(rt, kLight, lightDefs())

  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    const Light *l = static_cast<const Light *>(b.clientData());
    out.fields(layout, l->bag, l->refs, l->unread);
    return Status();           // the writer's failure, if any, is the save's
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Light *l = litestl::alloc::New<Light>("Light");
    l->bag = bagOf(layout);    // the layout's defs, in order
    in.setData(l);
    in.fields(layout, l->bag, l->refs, l->unread);   // reads named entries too
    return Status();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    Light *l = static_cast<Light *>(b.clientData());
    l->refs.forEachRef(v);
    l->unread.forEachCell([&](RefCell &c) { v.visit(c); });
  }
  // assign reads into a fresh Light the same way, checks in.finished(), and moves it in.
};
```

**2. Adding a field** (`test_adding_a_field`). Add the def to the layout; no version change or migrator is
needed. A file without the field reads it at its default.

**3. Renaming a field, in a type without migrators** (`test_rename_without_migrators`). Version 2 calls
`rough` `roughness`:
```cpp
Result<FieldLayout> made = FieldLayout::make(rt, kLight, lightDefs());   // has "roughness"
CDCC_TRY(made.status());
FieldLayout layout = std::move(made).value();
layout.formerly("roughness", "rough");
CDCC_TRY(layout.status());     // a refused former name would fail every fields() call
```

**4. The same rename, in a type that has migrators** (`test_rename_with_migrators`). Register a migrator at
the version that renamed the field, and give the layout no former names:
```cpp
rt.ext<PayloadMigrators>().add(PayloadKind::Block, kLight, 1,
    [](PropValue &fields, const Library &) {
      return fieldedit::renameField(fields, "rough", "roughness");   // nothing changes without `rough`
    });
```

**5. Changing a field's type** (`test_changing_a_type`), here `count` from Int to String.
- Without a migrator, the def doesn't take the old Int: the field stays unread, and a save writes it back,
  so a build of the old version still reads 3.
- With a migrator, the value is converted. The migrator checks the shape it is given, since its input is
  the file's:
```cpp
[](PropValue &fields, const Library &) {
  const std::optional<PropValue> c = fields.field("count");
  if (!c) {
    return Status();
  }
  const std::optional<int64_t> n = c->tryInt();
  if (!n) {
    return Status::error(StatusCode::InvalidArgument, "count isn't an Int");
  }
  return fieldedit::setField(fields, "count", PropValue::ofString(std::to_string(*n).c_str()));
}
```

**6. Splitting a field** (`test_splitting_a_field`). Version 1's Vec2 `size` becomes `width` and `height`:
```cpp
[](PropValue &fields, const Library &) {
  const std::optional<PropValue> s = fields.field("size");
  if (!s) {
    return Status();
  }
  if (s->type() != PropValue::Type::Vec2) {
    return Status::error(StatusCode::InvalidArgument, "size isn't a Vec2");
  }
  CDCC_TRY(fieldedit::setField(fields, "width", PropValue::ofFloat(s->component(0))));
  CDCC_TRY(fieldedit::setField(fields, "height", PropValue::ofFloat(s->component(1))));
  return fieldedit::removeField(fields, "size");
}
```

**7. A host listing a placeholder's fields** (`test_listing_a_placeholder`). A build without the type
lists each field's name, kind and value, joining `fieldDefs` and `readFields` by position:
```cpp
lib.forEach([&](BlockHandle h, const Datablock &b) {
  if (b.state() != BlockState::Placeholder || b.placeholderReason() != PlaceholderReason::MissingType) {
    return;
  }
  Result<Vector<FieldDefInfo>> defs = fieldDefs(lib, h);
  Result<FieldValues> values = readFields(lib, h);
  if (!defs.ok() || !values.ok()) {
    return;                    // named entries, or no payload: nothing to list
  }
  for (int i = 0; i < int(defs->size()); i++) {
    const FieldDefInfo &d = (*defs)[i];
    const FieldValues::Field &v = values->byField[i];   // the same field as d
    show(d.name, d.def ? propKindName(d.def->kind()) : "?", v.value);   // Undefined: not set
  }
});
```
In TypeScript, `listPlaceholders(ctx)` gives the blocks, and `readFields(ctx, block).byField[i]` joins
`fieldDefs(ctx, block)[i]` the same way.
