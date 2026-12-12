# A5: the serializer in litestl, schemas in library files, and custom properties (2026-12-11)

- **Status:** draft 4, after three pressure tests (§11). The owner answered every question of §10 on
  2026-12-11. F0, L1, U1 and F1 are done, each with a results section at the end, and L2 is merged in litestl (PR #47).
  L3 is merged too (PR #49; "L3 results"). F2 is done and met §8's bar ("F2 results"). F3, F4, U2 and U3 are done ("F3 results", "F4 results", "U2 results", "U3 results").
  **Done and reviewed.** The feature review's fixes are in ("Feature review fixes"), and its report is [here](../reports/feature-report-schemas-custom-props-2026-12-11.md). F5 measured every row of §8 again and reported on `coredcc.Object` with a
  schema: see "F5 results" at the end. What was built differs from §4 in places, listed in "What was built
  differs from §4 here", before the results.
- **Part of:** the [DCC host integration strategy](2026-12-01-dcc-host-integration-strategy.md), Track A step 5
  (§6, "Schemas in files" and "Custom data"; §14). It gates milestone 2, "durable files".
- **Depends on:** the optional-properties plan's O3 and block snapshot undo's S1, which are on master. List,
  struct and bytes values (A2) and pointers a block keeps (P1b) are on master too, and this plan builds on both.
- **Breaks:** no host's code. A file that holds a payload with a schema can't be opened by a build from before
  this plan (§4.3).
- **Checked against:** coredcc master `a4a36d4`, litestl master `ffbdeb7`.

**Words.** "Record" already means a block's entry in the Library and in a file (`lib/block.h`,
`lib/io/format.h`). So in coredcc this plan says **schema** for the list of fields a payload has, and **a
payload with a schema** for one written that way. Only litestl's serializer, which knows nothing of blocks,
calls the thing it writes a record.

## 1. Goal

Three things, in the order the strategy gives them:

1. **A general serializer in litestl:** a record type says what fields a record has, and records are written
   packed, without names. It replaces the schema half of `io/binfile.h`, which is a prototype.
2. **Schemas in library files:** a block or an attachment can write its data as fields of a schema. The file
   holds each schema once. This is a third payload shape, beside free bytes and named entries, and it is
   opt-in.
3. **Custom properties:** a built-in attachment that holds properties the user defines at run time, reached
   through the datapath, saved with their definitions.

What a schema gives:

- **Definitions are written once for all the blocks that share them.** Custom properties need this: their
  definitions exist nowhere in code, and 100,000 objects with the same five must not write them 100,000 times.
- **Names are written once per type,** not once per block. A save compresses each payload on its own
  (`lib/io/save.cc:360-371`), so today's names repeat in every block.
- **A block whose kit is missing can be read,** with its fields' names, kinds and units, also the fields that
  weren't set. Today such a block is a placeholder that keeps opaque bytes.
- **Migration has a place to run.** A kit registers a function per type and version that rewrites a block's
  fields before the type reads them. Today each provider reads `in.version()` and branches by hand.

§4.1 says which of these a smaller change would also give, and §10 asks the owner about it.

## 2. Non-goals

- **Moving coredcc's own block types to schemas.** `coredcc.Object`, `coredcc.Scene`, `coredcc.GraphDef` and
  `coredcc.DriverList` keep their payloads (the strategy, §6). Stage F5 measures what moving
  `coredcc.Object` would save, and the owner decides then.
- **A payload that is fields and something else.** A payload with a schema holds nothing but its fields. A
  type that also writes free bytes (`coredcc.GraphDef`) keeps its shape, and migrators don't reach it.
- **Data above 64 MiB in a field.** A Bytes value stops there (`props/value.h:36`). UberTopo's complex stays a
  payload of free bytes (§10, OQ7).
- **Binding C++ structs by offset,** as `BinFile`'s `defineSchema` does. sculptcore may want it later; it is a
  layer on top of what L1 builds.
- **Changing `BinFile`'s header and primitive half,** which sculptcore calls. Its schema half is deleted, in
  a PR of its own (L3; §10, OQ3).
- **Editing a block whose kit is missing.** It can be read, not written.
- **Migrators written in TypeScript.** Providers can't be written in TS either.
- **Custom properties that are struct values, lists of lists, or lists of enums** (§4.9).
- **`fromContext` bound to a custom property.** A static check can't tell its kind (§4.8).
- **Animating or driving a custom property.**
- **`attachments` on the datapath of `coredcc.Object`, `coredcc.Scene` and `coredcc.ObjectData`.** It stays a
  tracked item of the task list. Custom properties get their own member (§4.8).

## 3. What exists

### 3.1 litestl (`extern/litestl`, master `ffbdeb7`)

- **`io/binfile.h`** is in namespace `sculptcore::io`, and includes the binding headers.
  - Its header and primitive half (`writeUint32`, `readString`, `writeHeader` and the like) is what sculptcore
    uses, in `vdm/vdm_store.cc`, `mesh/mesh_serialize.cc` and `subdiv/grids.cc`.
  - **Nothing outside `tests/test_binfile.cc` uses its schema half** (`IOStructDef`, `StructSchema`,
    `StructData`, `writeSchema`, `readStructData`): not sculptcore, UberTopo, forgedcc or coredcc.
  - The schema half binds C++ fields by `offsetof`, stores each name in 508 bytes, writes a pointer as its
    address, and aborts on a dynamic array (`:1314`, `:1371`, `:1458`).
  - It checks no read. Counts from the file are trusted, an unknown field type is dereferenced as null
    (`:1070`), and recursion is unbounded. Nothing compares a file's schema with the program's.
- **`io/bytes.h`** is in namespace `litestl::io` and is header-only: `ByteWriter`, and a bounds-checked
  `ByteReader` with a sticky failure. `attr/` and UberTopo use it.
  - `ByteWriter` can't refuse a write: `put` resizes with no check (`bytes.h:27-35`).
- **The `io` target** links `util`, `math`, `binding` and `lz4`. coredcc's `coredcc_lib` links it already, for
  `compress.h` (`lib/CMakeLists.txt:27`).
- **Errors:** litestl has no general status type. `attr/` returns `bool` and a `const char **err`.
- **Bounding a load:** `attr/read_budget.h` has a budget whose core is one `function<bool(uint64_t)>`. `io`
  doesn't link `attr`.
- **`attr/schema.h` has an `attr::Schema`** already, for attribute columns.
- **Hostile-input tests to copy:** `test_read_failures_and_fuzz` in `tests/test_attr_group.cc:426`.
- **Rules a new component follows** (litestl's `CLAUDE.md`): `util::` containers only, allocation through
  `litestl::alloc`, `tryAlloc` for sizes from untrusted input, includes by relative path, and a test per
  component registered in `tests/CMakeLists.txt`.

### 3.2 coredcc files (`lib/io/`, `lib/block_io.*`)

- **The library section is `CDCCLIB` version 1** (`lib/io/format.h`): chunks `NAME`, `BLCK` and `DATA`.
  - A reader refuses a file whose `minReader` is above its own version (`parse.cc:112`). A file of a newer
    version whose `minReader` it meets loads, with leniency for what it doesn't know (`:229-248`).
  - An unknown chunk with the critical flag fails the load. One without it is an issue and is **dropped**
    (`parse.cc:159-171`): nothing keeps it for the next save.
  - A block's record has an extension of tagged fields, which a build keeps (`fileExtension_`) and writes
    back when it doesn't know them. A field with the top bit set is critical.
  - The kept extension travels: a duplicate copies it (`duplicate.cc:162`), an adopt moves it
    (`adopt.cc:45`), and a critical field blocks a fill (`fill.cc:270`).
- **`BlockPayload`** (`lib/block.h:115`) is a version, the bytes and the reference table. Every carrier of a
  block's data holds one:
  - a save and a load (`lib/io/save.cc`, `parse.cc`, `fill.cc`, `load.cc:81`);
  - a duplicate and an adopt;
  - a placeholder (`placeholderData_`, `Datablock::Missing::data`) and an `OpaqueAttachment`, also the one an
    undo step holds (`command/attachment_commands.cc:43`);
  - a block snapshot, which keeps the version, the reference rows and a chunk of the bytes, and compares
    those three to tell whether a block changed (`command/block_snapshot.cc:120-192`).
- **A payload is free bytes** that the provider writes. It may hold named entries (`BlockWriter::entries`),
  each a name, a tag, its reference rows and a length-prefixed body.
  - An entry's pointers are numbered within the entry, and the entry's header lists its rows
    (`block_io.cc:46-53`, `:121-124`). So an entry that is kept as bytes can be written into another payload.
  - `BlockWriter::bag` writes a `PropertyBag`'s set entries this way, and `BlockReader::bag` reads them by
    name. Entries that no def takes go to `unread`. The provider writes them back, before the bag's own, so
    that the bag's value wins on the next read (`block_io.cc:153`).
  - Nothing in a payload says which of these shapes it has. Only the provider knows.
- **`BlockReader` knows the payload and the Library,** and not the type it reads for, nor that type's
  registered version (`fill.cc:235`, `assign.cc:153`).
- **Who writes what today:**

  | Provider | Shape |
  |---|---|
  | `coredcc.Object`, `coredcc.Scene`, `coredcc.DriverList` | `entries` |
  | `coredcc.GraphDef` | a mix of `bytes`, `entries` and `ref` |
  | `coredcc.ActiveAttributes` (attachment) | `bytes` |
  | forgedcc's render kit (`kits/renderkit/src/fields.cc`, `material.cc`) | `bag`, and nothing else |
  | UberTopo's complex (`dcc/complex_block.h:332`) | one blob in `bytes` |

- **Versions:** a type has a `payloadVersion`. A payload newer than the registered type stays a placeholder
  (`fill.cc:273`), and an older one is passed to `deserialize`, which reads `in.version()`. There is no
  migration hook above the provider.
- **Renamed types:** `TypeAliases` (`lib/type_names.h`), applied on load, per kind of name (block,
  attachment and others). There is nothing for a renamed field.
- **A placeholder isn't on the datapath.** `blockPointer` answers null for a block that isn't Live
  (`api/resolve.cc:465-483`). Nothing lists a library's placeholders for a script.
- **A file doesn't say which kits its types came from.** `docs/kits.md` ("Not there yet") gives that to
  this step.
- **`LoadLimits`** bound a load. A provider's entries are charged through `BlockReader::charge`.

### 3.3 Values and definitions (`props/`)

- **A `PropValue` is a tree since A2:** lists, struct values and bytes, with a text form, a script form and
  paths into it. Its file form (`props/value_io.*`) is self-describing: each item carries a tag, and each
  field its name.
  - An enum or flags value is written as its keys, so an item that is renumbered still loads. A dynamic def's
    keys come from the instance (`value_io.cc:520`).
  - A pointer's body is its owner (a block, or a Runtime name), its key segments and its struct type
    (`value_io.cc:61-100`). The type's name is written in full with every pointer. A name the Runtime doesn't
    know is written as its raw id.
  - Values nest at most 32 deep (`kValueMaxDepth`).
- **A `PropertyDef`** (`props/def.h:367-388`) is data, but for one callback (`dynamic_`): the kind, the API
  and UI names, the description, the icon, the subtype, the access flags, the UI hints (`PropUi`), the
  default and whether it was given, a context path, and by kind:
  - numeric: hard and soft range, step, precision, unit and display unit;
  - enum and flags: items, each a key, a value, a UI name, a description and an icon;
  - string: a maximum length;
  - pointer: the target struct, as an id. Its name comes from the Runtime's or the Library's names;
  - list: the item def and a count range;
  - struct value: the field defs;
  - bytes: a maximum size and a format.
- **Nothing writes a def to bytes or builds one from data.** `bind/meta.h` writes a def's metadata as JSON,
  one way. There is no equality of defs; `sameAs` (`def.cc:438`) compares most of one.
- **Command literals** (`command/literal.h`) parse a value of a def from text.

### 3.4 The datapath, undo and attachments

- **A struct's members are fixed when it is registered.** Registries can't remove a struct.
- **A member's def can be patched per instance** (`ApiMember::dynamic`, `effectiveDef` in
  `api/resolve.cc:208`): its range, items and flags. A path into a list or struct value is checked against
  the static def, and so are several readers after it (`bind/meta.cc:262`, `layout/validate.cc:52`,
  `api/static_resolve.cc:224`).
- **A collection's items can be of different structs.** An item's own type wins over the collection's
  (`api/struct.h:130`), and a static check tries every struct of the family (`static_resolve.cc:150-170`).
  Tool settings are such a collection (`tool/settings.cc:207`).
- **A read tests Optional on the member's static def** (`resolve.cc:685`), and a hook can add access flags
  but not take one away (`props/def.cc:247`). `validate` refuses an Enum def without items (`def.cc:506`).
- **A Pointer member's accepted target is its accessor's static `target` or `candidates`**
  (`resolve.cc:896-907`). The def isn't asked, so a hook can't change it, and `ApiRegistry::add` refuses a
  pointer member that has neither (`struct.cc:201`). Block structs share no base.
- **A settable value member that holds pointers** needs `getStored` (P1b). A script's `writeValue` refuses
  such a member (`bind/facades.cc:499`); `setValue` from a script command's exec works. `keepsPointers` asks
  only whether the accessor exists (`resolve.cc:783`). The item target of a list of pointers is checked
  against the effective def (`resolve.cc:982-1010`).
- **`setValueUndo` gives a write to the block type's `setUndo`** when the type has one, unless the member has
  its own handler (`command/set_property.cc:386-391`). UberTopo's complex has one
  (`dcc/complex_block.h:464`), and its struct inherits from `coredcc.ObjectData`.
  - `core.property.set`'s own command is private to `set_property.cc`: a member's handler has no way to
    run it.
- **A write posts the block with the member's name** (`resolve.cc:1017`): `value`, for a member of that name
  in a collection's item.
- **The Library has no call that replaces an attachment's data.** A detach and an attach each move the
  epoch (`library.cc:692`, `:708`), and an attach fails when the block holds an opaque attachment of the
  type.
- **Object structs:** `coredcc.Object` and script-defined object types inherit from `coredcc.SceneObject`
  (`scene/object.h:58-68`, `bind/foreign_object.cc:339`).
- **`core.property.set` keeps the member's whole old and new value** (`set_property.cc:25-28`).
- **A `BlockSnapshot` needs `assign`** on the block's type and on each of its persistent attachments' types
  (`lib/assign.cc:112-137`). No host's provider has it: forgedcc's camera, light, material and material
  slot, and UberTopo's complex.
- **Attach and detach are undone by keeping the data itself** (`AttachmentEdit`,
  `command/attachment_commands.cc:55-159`), with pins on the blocks it references.
- **A sub-command with a `redo` slot runs under a script command only when it is `RerunSafe`**
  (`command/command.h:180-199`). `tests/scene/test_scene_rerun.cc` holds a decision for each built-in.
  `core.block.attach` isn't, because a provider may give its data ids.
- **`BagRefs` and `PropertyBag` can't remove or rename an entry.** `BagRefs` keeps cells by name.
- **A watcher of a member with a dynamic hook is read again at every flush** that has a change
  (`api/change_bus.cc:365`).

## 4. Design

### 4.1 Two layers, and where each type system ends

The owner decided on 2026-12-01 that the serializer is litestl's and that two type systems result: litestl's
field types for storage, and coredcc's `PropValue` for the API. This plan keeps that, and draws the line here:

- **litestl knows record types, records and references as a count.** It knows nothing of blocks, property
  definitions or `PropValue`.
- **coredcc maps a list of `PropertyDef`s onto a record type, and a `PropValue` onto a field, in one file**
  (`lib/field_map.cc`). Nothing else in coredcc names a litestl field type.
- **coredcc's generic tree is a `PropValue`.** A migrator, a tool and an agent all see a payload's fields as a
  struct value. litestl has a small tree of its own (L2) for clients without coredcc.

**What has moved since that decision.** A2 made `PropValue`'s file form self-describing. A smaller change is
now possible: mark a payload as "named entries only", and then a tool can read it without its kit and a
migrator can run on it, with no schema and nothing new in litestl. That change would not write names or
definitions once: each block would repeat them, and custom definitions shared by many blocks would still
need a table in the file. This plan goes on with the decision, and F0 and F2 measure the sizes (§8). The
owner is asked in §10, OQ1.

### 4.2 The serializer in litestl (`io/record.h`, namespace `litestl::io`)

The file is named for what it writes, since `attr/schema.h` is taken.

**A record type** is a name and an ordered list of fields. A field is a name, a field type, and bytes of the
client's that litestl keeps and doesn't read (`meta`).

**Field types:**

| Type | In a record |
|---|---|
| `Bool`, `I8` to `I64`, `U8` to `U64`, `F32`, `F64` | the value, little-endian |
| `String`, `Bytes` | a length and the bytes |
| `Array` of a type, of a fixed count | that many items |
| `Array` of a type, of any count | a count and the items |
| `Struct`, holding its own fields | a record |
| `Ref` | nothing: the reader and the writer count them |
| `Enum`, with its items' names | a number: 0 and then a value that has no item, or an item's index plus 1 |
| `Flags`, with its items' names | two numbers: a mask over the items, and the bits that have no item |

- **A record type is self-contained.** A `Struct` field holds its fields inline, and names no other type. So
  a type's bytes can be copied from one file to another unchanged, a type can't hold itself, and reading a
  record always ends.
- **A `Ref` is positional.** The n-th `Ref` of a record is the n-th row of a table that the client keeps
  beside the record. A record's bytes hold no index, so a field's bytes can be moved into another record
  with its rows.
- **An array's items can be absent** when its type says so. Such an array has a presence bit per item.
- **An array's item takes at least one byte,** or one bit when it can be absent. A type whose item could take
  none (a `Struct` without fields, an array of count 0, a bare `Ref`) is refused when the type is read. Every
  other type of the table takes a byte or more. So a count from a file never exceeds eight times the bytes
  that remain, and what it makes the reader allocate is charged first.

**A record** is a presence bit per field, then the fields that are present, in order. It holds no names, tags
or lengths of its own.

**A field type this build doesn't know** stays readable around:
- Every type added after the first version is written, in a type's bytes, with its length; and in a record,
  with its length and the number of `Ref`s it holds.
- So an older reader skips it, keeps it, and writes it back, without knowing what it is.

**Reading and writing:**
- `RecordWriter` writes one record against a type, field by field, into a sink the client gives. The sink
  can refuse, and the writer then fails. coredcc's `BytesWriter` is the sink, with its own size limit.
- `RecordReader` reads one from a span. The client asks for each present field in turn, or skips it. A skip
  answers the field's bytes and how many `Ref`s it held, so the client can keep both.
- `RecordWriter::raw` writes a field that was kept that way.
- **No `abort`.** A reader has a sticky failure and a message, as `ByteReader` has.
- **Hostile input is bounded.** No count is trusted beyond the bytes that remain. A type's nesting is limited
  when its bytes are read. The reader charges what it is about to allocate to a callback the client gives.

**Comparing types** (`matchFields`): given a file's type, the program's, and the program's aliases for
renamed fields, it answers for each field of the file which field of the program takes it, or none. A type
may hold a name twice (§4.5 says why), and each such field gets the same answer.

**The generic tree** (`io::Value`): any record, read by its type with no program type at all, and written
back. litestl's own tests compare against it, and a client without a `PropValue` migrates on it.

**What stays:** `compress.*` and `bytes.h` don't change. `binfile.h` keeps its header and primitive half and
its includes; L3 deletes the rest.

### 4.3 The file: `CDCCLIB` version 2

- **A new chunk, `SCHM`,** holds the file's schemas: a count, then each record type's bytes with their
  length. It is critical. Schemas are written in the order they are first used, by blocks in file order, so
  equal libraries still give equal bytes.
- **A block's record gets one extension field** that says which schema the block's payload has, and which
  each of its attachments' payloads has. It is critical.
  - The loader reads it into the payloads and **never leaves it in `fileExtension_`**, which a duplicate and
    an adopt copy.
  - `format.h` says an extension field holds no indices into the file, because a build that doesn't know a
    field writes it back unchanged. Every build that can open the file knows this field. The comment is
    changed to say so.
- **A new chunk, `KITS`,** says which kit registered each block and attachment type in the file. It isn't
  critical: a build that doesn't know it drops it. A placeholder then says which kit it needs.
- **Versions:**
  - A file without a schema is written as version 2 with `minReader` 1 and no `SCHM` chunk. A build from
    before this plan opens it, and reports the `KITS` chunk as one it doesn't know.
  - A file with a schema has `minReader` 2. A build from before this plan refuses it, with "needs a newer
    build". It would drop the chunk, so it must not rewrite the file (§10, OQ2).
  - Version 1 files load.
- **A load charges the schemas** to `LoadLimits`.

### 4.4 The carrier: `BlockPayload::schema`

- **`BlockPayload` gets a member, `schema`:** a shared pointer to a `PayloadSchema`, or null. It is the one
  thing that says a payload has a schema.
- **A `PayloadSchema`** is the record type and its bytes. It doesn't change once made. It lives as long as a
  payload or a layout holds it, so nothing collects schemas and nothing grows with a session's length.
  - A load makes one for each schema of the file, and every payload that names it shares it.
  - A save gathers the schemas of the payloads it writes, by their bytes.
- **Every carrier of §3.2 keeps the pointer with the payload.** Three need a change beyond a copy:
  - `load.cc:81` and `block_snapshot.cc:188-192` rebuild a payload from its parts;
  - a snapshot's "did this block change" also compares the schema, or a change of definitions that leaves
    the bytes alike is missed.

### 4.5 Writing and reading fields (`lib/field_layout.h`, `lib/block_fields.cc`)

**A `FieldLayout`** is made once from a Runtime, a type's name and a list of defs. It holds the
`PayloadSchema` the defs map onto, and the aliases of renamed fields. A provider keeps one as a member. It
isn't a C++ static: it needs the Runtime for the names of pointer targets, and a provider belongs to one
Runtime.

**A provider moves from named entries by changing two calls,** keeping a layout, and raising its
`payloadVersion`:

    out.bag(bag, refs, unread)      becomes   out.fields(layout, bag, refs, unread)
    in.bag(bag, refs, unread)       becomes   in.fields(layout, bag, refs, unread)

- **`BlockWriter::fields`** writes the bag's set entries. It is the payload's only content: a provider that
  also calls `bytes()`, `ref()` or `entries()` gets Internal from the write.
- **`BlockReader::fields`** reads either shape. A payload without a schema is read as `bag` reads it today,
  so files from before the move load, and the provider has no branch.
- **Both also take a view in place of a bag:** a count, and for each field whether it is set, its stored
  value and its cells. Custom properties don't keep a bag (§4.9), and a host's table of C++ fields
  (forgedcc's `Fields`) then needs no bag per block either.
- **The strategy said a bag payload would get a schema "with no change to its provider".** The provider does
  change, by this much (§10, OQ4).

**How a def maps onto a field** (`lib/field_map.cc`):

| Def kind | Field type |
|---|---|
| Bool | `Bool` |
| Int | `I64` |
| Float | `F64` |
| String | `String` |
| Vec2, Vec3, Vec4, Quat, Mat4 | a fixed `Array` of `F64` |
| Enum, Flags, with static items | `Enum`, `Flags`, with the def's keys as the items |
| Enum, Flags, with a dynamic def | `String`: the keys, as they are stored today |
| Bytes | `Bytes` |
| List | an `Array` of the item def's type, whose items can be absent |
| StructValue | a `Struct` of the field defs' types |
| Pointer | a `Struct`, the same for every pointer |
| Collection | refused: a bag can't hold one |

- **A pointer's `Struct`** has the parts a pointer's body has today: the block, as a `Ref`; or the Runtime
  owner, by name or by raw id; the key segments; and the struct type, by name or by raw id.
  - **The type is left out when it is the def's target,** which is the common case. A pointer to a whole
    block is then one presence byte: the `Ref` takes none.
  - A pointer that was set and whose cell is null is a pointer with no parts. One that wasn't set is a
    field that isn't present.
- **A field's `meta` is its def, as data** (§4.7). So a reader without the kit knows that a field is a color
  and not three numbers, and so the schema of a type changes when a def's target or range does.

**What a read forgives** stays what `docs/values.md` ("In files") says for entries:
- a field the program has gained is at its default;
- a field the program no longer has, or whose stored value the def wouldn't take as it is, goes to `unread`,
  and is written back as it was;
- an enum key is matched by name.

**`unread` with a schema.** An unread field is kept as its field type's bytes, its body's bytes and its rows.
`fields` writes it back with `RecordWriter::raw`. No index has to change, because a `Ref` holds none (§4.2).
- The schema that is written is the unread fields and then the layout's, as entries are ordered today.
- **A name can appear twice,** as it can among entries today. That happens when a newer build changed a
  field's type: this build keeps the newer value unread, and the user then sets the field here. Both are
  written. Each reader tries every field of a name against its def, in order:
  - the last one the def takes is the value, and an earlier one it also took is dropped, as today
    (`lib/block_io.cc:443-465`);
  - the ones it couldn't take stay unread. So the newer build gets its value back.
- A payload of named entries that holds a name twice reads through `fields` by the same rule.
- **A struct value holds a name once** (`props/value.h:115`). So where fields are shown as one (`readFields`,
  a migrator), a name that appears twice shows its last field. The earlier ones stay beside the value as
  unread fields, which a migrator doesn't see and which are written back.

**Reading fast.** When the payload's schema is the layout's own, fields are found by index. Otherwise
`matchFields` gives the mapping. Each value is still coerced by its def in both cases.
- The mapping is kept for the length of one load or one append, in the Library, by the two schemas, which it
  holds. Nothing static caches it.
- **A schema includes its defs' text,** so a file from a build whose UI names or ranges differ takes the
  `matchFields` path for that type. §8 measures that path too.

### 4.6 Migration

The strategy's four levels, and where each lives:

1. **By name, with no code.** §4.5.
2. **Aliases for renamed fields.** A layout lists them: `layout.formerly("roughness", "rough")`. They apply
   to top-level fields, and to both payload shapes. A renamed field inside a struct value needs a migrator.
3. **Migrators, per type and version.** A Runtime extension, `PayloadMigrators`:
   `add(kind, type, fromVersion, fn)`, where `kind` says block or attachment, as `TypeAliases` does.
   - `fn` gets the fields as a struct value, and may add, remove, rename and change them. It makes no blocks.
   - **The library tells the reader what it reads for:** the kind, the type and its registered version
     (`fill.cc`, `assign.cc`). A reader made without that, as tests make one, runs no migrators.
   - `BlockReader::fields` runs the chain from the payload's version to the registered one, before the bag
     sees anything. It runs for a payload of named entries too, when `fields` reads it.
   - `in.version()` answers the stored version until `fields` has run, and the registered one after. A type
     that registers migrators doesn't branch on it.
   - After the chain, the references are taken again from the pointers the value holds.
   - A kit registers its own, and owns them as it does its other registrations (`docs/kits.md`).
4. **A missing type** is a placeholder that keeps its payload and its schema (§4.4), and can be read (§4.7).

Migrators reach only a payload that is read through `fields`. A type that writes anything else migrates by
hand, as today.

### 4.7 Definitions as data, and reading without the kit

**`props/def_data.h`:**
- `defToValue(def, names)` gives a struct value with everything §3.3 lists, the default and whether it was
  given among them. `names` are the Runtime's and the Library's, for a pointer's target.
- `defFromValue(value, names)` builds the def and validates it. A def's `dynamic` hook isn't data and isn't
  written.
- A target whose struct isn't registered keeps its name through the Library's names.
- **A def from a newer build:** a part of the value this build doesn't know is ignored when the def is
  built. The value it was read from is kept beside the def, and written back until the def is edited here.
- A def nested more than 12 levels is refused by `FieldLayout`: its value would pass `kValueMaxDepth`.
- A field's `meta` is at most 64 KiB. A custom definition's default is bounded by that.

**Reading without the kit:**
- `readFields(lib, block)` answers a placeholder's fields as a struct value, when its payload has a schema.
  `readAttachmentFields(lib, block, typeName)` does the same for an opaque attachment.
  - A pointer in it names the block that the payload's reference table names.
  - Unsupported for a payload without a schema.
- `fieldDefs(lib, block)` answers the defs, from the schema's `meta`. `BlockReader::fieldDefs()` gives a
  provider the same for the payload it is reading, before it calls `fields`.
- **From TypeScript,** on the Context's library functions (`bind/library_facades.h`, `bind/ts/library.ts`):
  `listPlaceholders`, with each one's type and the kit it needs, and `readFields`.
- The datapath is not changed for placeholders: a path still doesn't resolve to one.

### 4.8 The datapath: a collection with an item per property

Custom properties need members that code doesn't know. Draft 1 made them fields of one struct value whose def
a hook filled per instance. Its pressure test broke that (§11): every write became a write of the whole set,
a script couldn't write any of them once one held a pointer, and several readers saw a struct with no fields.

The code already has what fits: **a collection, keyed by name, whose items are of a struct per kind.**

- **`custom` is a collection member** of a block's struct. `addCustomProperties(ApiStruct &)` adds it.
  - `objects["Cube"].custom["radius"].value` reads and writes one property.
  - coredcc calls it for `coredcc.SceneObject`, `coredcc.Scene` and `coredcc.ObjectData`. The first is the
    base of `coredcc.Object` and of script-defined object types. A host calls it for its own block structs.
- **The items' base struct, `coredcc.CustomProperty`,** has read-only members that show the definition:
  `name`, `kind`, `uiName`, `description`.
- **One struct per kind inherits from it** and adds `value`: `coredcc.CustomBool`, `CustomInt`,
  `CustomFloat`, `CustomString`, `CustomVec2`, `CustomVec3`, `CustomVec4`, `CustomQuat`, `CustomMat4`,
  `CustomEnum`, `CustomFlags`, `CustomBytes`, `CustomPointer`, and for lists `CustomBoolList`,
  `CustomIntList`, `CustomFloatList`, `CustomStringList`, `CustomVec2List`, `CustomVec3List`,
  `CustomVec4List` and `CustomPointerList`. They are registered once, by coredcc's `core` kit.
- **`value`'s static def has the kind and is Optional.** Its `dynamic` hook assigns the definition's own
  def, whole: the range, step, unit, subtype, items, default, UI name and access. Writes, coercion, undo,
  the text form, a script's metadata and watchers all take the def from the hook (`effectiveDef`).
  - **The static def is Optional only so that an unset slot can be read:** a read tests Optional on the
    static def. A definition that isn't Optional has an effective def that isn't, so it reports and
    coerces as such, refuses `Undefined`, and always holds a value.
  - **An Optional definition has no default,** as for any Optional def. `add` refuses the two together.
  - **`CustomEnum.value` has no static items.** `validate` refuses that today, and also checks the kind's
    default (item 0) against the items. It can't see the member's hook, so the def itself carries a mark
    that its items come at run time, and `validate` skips both checks for a def with the mark. A static
    check of an enum key then answers "can't tell", as it does for a key a hook adds.
  - A list's static item def has the item kind only. A path into the list is checked against it, and a
    write against the effective one.
  - The catalog shows the static def: the kind, and no range or items. A script reads a property's own
    metadata by its path.
- **A property's name is an identifier,** as a def's API name must be (`props/def.cc:469`). Its UI name is
  free text.
- **A property that is unset and Optional reads as `Undefined`,** as any Optional member does.
- **A write is `core.property.set`** of that one value: its own undo step, its own bytes in the history, its
  own watchers. Gestures and folds of consecutive writes work as for any member.
  - `value` has its own undo handler. Without it a block type's `setUndo` would take the write, and
    UberTopo's complex has one that takes any member under its block.
  - `set_property.cc` gets a public entry that runs `core.property.set` without asking for a handler, which
    the handler calls.
  - **The entry takes a flag: the member may not exist when the step is checked.** A record checks all its
    steps before any of them acts, and `core.property.set`'s check answers `HistoryLost` for a path that
    doesn't resolve on a live block (`set_property.cc:152-163`). So a group that adds `x` and sets it would
    lose its redo, and one that sets `x` and renames it would lose the history at undo. With the flag, the
    check passes a path that isn't found on a live block, and the step fails when it acts if the property
    still isn't there.
  - A write posts the block with `value`, as any member's does. The member's `update` function also posts
    `custom`, so a listener of the collection hears it. A write costs what any datapath write costs
    listeners today (the task list's row 12c).
- **Only `CustomPointerList.value` has `getStored`,** so a script's `writeValue` works for every other kind.
  For a list of pointers it is refused, which is P1b's limit, unchanged. The list's item target comes from
  the definition, through the hook.
- **`CustomPointer.value` needs a kind of Pointer member the datapath doesn't have:** one that takes any
  block's struct and checks the target against its effective def (§3.4). U3 adds it, in `api/struct.cc`,
  `api/resolve.cc` and `api/static_resolve.cc`, and splits `api/resolve.cc` first.
- **A static check** of `custom["x"].value` finds `value` in each of the 21 structs, with 21 kinds. So:
  - a layout that names a custom property isn't checked for its kind until it is resolved;
  - `fromContext` can't be bound to one (`bind/input_spec.cc:584`);
  - the TS type of the path is the union of the kinds.

### 4.9 Custom properties (`coredcc.CustomProperties`)

**The attachment's data:**
- a shared, unchanging **set of definitions**. Attachments with the same definitions share one object, found
  through a table of weak pointers in a Runtime extension. 100,000 objects with the same five definitions
  hold one set;
- per property, a slot at a stable address: the value, whether it is set, and the cells of its pointers;
- the unread fields of a newer build.

It doesn't keep a `PropertyBag`, which holds a def per entry. The cells of a list of pointers come from a
helper taken out of `BagRefs` (`lib/ref_cells.h`), so both keep them the same way.

**In a file** its payload has a schema: the definitions are the fields' `meta`, and the values are the
fields. Blocks with the same definitions share one schema, so the definitions are written once.
- `deserialize` and `assign` take the definitions from `BlockReader::fieldDefs()`.
- It has `serialize`, `deserialize`, `assign` and `forEachRef`, and `copy` from U1 on: an attachment
  without one is dropped by a duplicate.

**Commands:**
- `core.customProperty.add(block, name, kind, …)`: adds a definition, and attaches the attachment when the
  block has none.
  - A rule between inputs (a range only for a numeric kind, no default with optional) is checked in
    `canRun`, since inputs are conformed one by one.
  - The default is text, parsed as a literal of the definition; that needs a small entry that parses one
    literal. The range is given as Floats, so an Int's range isn't exact above 2^53. Its other inputs are flat and aren't remembered: the UI name, the description, the
  subtype, whether it is optional, the range, the step, the unit, the items of an enum or flags, a pointer's
  target struct, a list's item kind, and the default as a literal (`command/literal.h`).
- `core.customProperty.remove(block, name)`: removes a definition and its value. It detaches the attachment
  when no definition and no unread field is left.
- `core.customProperty.rename(block, name, to)`.
- **Each is refused** for a block whose struct has no `custom` member, and for a block that holds an opaque
  `coredcc.CustomProperties` of a newer build.
- **Undo keeps what the command changed, and no more.** The sets of definitions are shared and never
  change, so a record keeps the set before and the set after by pointer, and beside them:
  - `add`: nothing;
  - `remove`: the one slot it took out, with pins on the blocks its pointers name;
  - `rename`: nothing.
  - Undo and redo put a set and that one slot into the attachment in place. The other properties' values
    aren't touched, so a write made to one of them outside the history stays, as
    `core.attribute.setActive` keeps only the slots it changed.
  - It needs no `assign` on the block's type or on its other attachments, so it works on a host's blocks.
  - The data object is attached when the first definition is added and detached when the last goes.
    Redo of the first `add` makes a new one. Nothing keeps its address: undo steps and watchers keep paths.
  - **Their checks ask only that the block is live,** for the reason a write's does (§4.8). A step that
    finds the attachment or the definition it expects missing fails when it acts: `core.block.detach` can
    take the attachment off, and its undo puts it back before an earlier step runs.
- **All three are `RerunSafe`.** They make no blocks and no ids, and the discard of an undone run destroys
  no attachment data. `core.attribute.setActive`, which attaches too, is
  `RerunSafe` the same way. A script command can call them. `tests/scene/test_scene_rerun.cc` gets their
  decisions and a test.
- **From C++:** `CustomProperties::add(lib, block, def)` and the like, for a host that sets blocks up. They aren't
  undoable, and like any edit outside the history they are for a library whose history is clear: an earlier
  step's undo would otherwise meet definitions it wasn't made for.

**Kinds in the first version:** the structs of §4.8. No struct values, no lists of lists, no lists of enums.

**What a change tells listeners:** a write posts the block with `value` and with `custom` (§4.8); the three
commands post `custom` and, when they attach or detach, `attachments`.

## 5. Edge cases

- **Two blocks of one type whose unread fields differ** (appended from files of two newer builds). Each
  payload has its own schema, so the file holds two schemas with the type's name.
- **A file with a schema that no payload names.** It loads. It isn't written again.
- **A payload whose bytes don't fit its schema,** or a count past the bytes that remain, or fewer rows in its
  table than its `Ref`s. The read fails, and the block stays a placeholder with an issue, as for any damaged
  payload.
- **A record's extension field with no `SCHM` chunk,** or naming a schema the file doesn't have. Damaged.
- **A migrator that fails.** The block stays a placeholder that keeps the payload as it was read.
- **A migrator that adds a field no def takes.** It goes to `unread` and is written back, with a type made
  from the value.
- **A type that moved to a schema, opened by a build from before its move** but after this plan. The payload
  is of a newer version than that build's type, so the block stays a placeholder, as for any newer payload.
  `in.bag` on a payload with a schema fails with Unsupported.
- **A custom definition whose kind this build doesn't know.** `defFromValue` fails for that one field, which
  goes to the unread fields and is written back.
- **Two custom definitions with one name.** Refused by `add`. In a file, the last that builds a def is the
  property and the others stay unread, as §4.5 has it for any field.
- **Blocks whose custom definitions differ only in a default.** Each has its own set and its own schema.
  §8 measures a library where every block's differ.
- **A custom pointer whose target struct isn't registered.** The definition is kept with the target's name,
  the value reads as absent, and a write is refused until the type is there.
- **`remove` of a property that a driver, a layout or a watcher names.** The path stops resolving, as for any
  item that leaves a collection. Nothing tracks who names a custom property.
- **A `BlockSnapshot` taken by another command under one set of definitions and restored under another.**
  `assign` puts back the definitions with the values, since the schema is part of the payload.
- **A block of a host that is Transient or Detached.** Its attachments are saved with a record without data,
  as today, so its custom properties survive.

## 6. Stages

| Stage | What | Needs |
|---|---|---|
| F0 | Measure today: a library of 100,000 blocks of a 12-field bag type, as named entries. File bytes raw and compressed, save and load times, a snapshot's bytes. Check in a version 1 file as a test fixture. | — |
| L1 | litestl PR: record types and their bytes, `RecordWriter`, `RecordReader`, skip and `raw`, limits. | — |
| L2 | litestl PR: `io::Value`, `matchFields` with aliases, `documentation/serialization.md`. | L1 |
| L3 | litestl PR: delete the schema half of `io/binfile.h` and its tests. The header keeps its includes, so no user's compile changes. Then sculptcore's three users are compiled against it, native and WASM. | L2 |
| F1 | The carrier: `PayloadSchema`, `BlockPayload::schema`, format version 2 with `SCHM`, and every carrier of a payload (§4.4). No provider writes fields yet; tests put a payload in by hand. | L1 |
| F2 | `FieldLayout`, `field_map`, `BlockWriter::fields` and `BlockReader::fields` for a bag and for a view, `unread`, reading fast. **Then the sizes and times against F0 are reported.** | F1, L2 |
| F3 | Migration: aliases, `PayloadMigrators`, the reader's subject, the version chain, for both shapes. | F2 |
| F4 | `defToValue` and `defFromValue`; `meta`; `readFields`, `readAttachmentFields`, `fieldDefs`; the `KITS` chunk; the TS functions. | F2 |
| U1 | Custom properties in memory: the attachment as Transient, shared definitions, the `custom` collection and its structs, the three commands and their undo, `copy`, the public entry in `set_property.cc` with its flag, `validate`'s change for an Enum whose items come at run time. Every kind but pointers. Until U2 a save doesn't keep custom properties, so hosts aren't told of U1. | — |
| U2 | Custom properties in files: the payload with a schema and `assign`; the type becomes persistent. | F4, U1 |
| U3 | `CustomPointerList`, with `lib/ref_cells.h` taken out of `BagRefs`. Then `CustomPointer`: `api/resolve.cc` split along its parts, and a Pointer member that takes any block's struct (§4.8). | U2 |
| F5 | Times, sizes and memory (§8); `docs/values.md`, `docs/embedding.md`, `docs/kits.md`, a new `docs/schemas.md`; the feature review; the hosts are told. | all |

- **F0, L1 and U1 can start now,** side by side.
- **Each coredcc stage ends** with the pre-commit gate, the MSVC release preset, and a pass of planted faults
  over its new code, as P1b's stages did.
- **New code goes in new files.** `lib/block_io.cc` is 21 KB, and `api/resolve.cc` is past the 35 KB rule
  already. Only U3 touches `resolve.cc`, and it splits the file first.
- **The litestl PRs** are made from coredcc's `extern/litestl` checkout. coredcc's pin moves to litestl master
  after each merges.
- **forgedcc builds UberTopo's litestl.** Before forgedcc can pin a coredcc with F1, in order: litestl has L2;
  UberTopo's litestl pin passes it; forgedcc's UberTopo pin passes that; forgedcc pins coredcc. The session
  that merges L2 tells both.
- **Files this plan shares with work in progress:** `lib/block.h` with the relations index, and `scene/`
  (U1 adds `custom` to three structs). Whoever merges second rebases.

## 7. Tests

Beyond each stage's own unit tests:

- **L1:** every field type round-trips. A truncation at every byte, bit flips, counts past the end, a type
  nested past the limit, an array whose item takes no bytes, a `Flags` without items, an array of absent
  items with a count of eight times the bytes left and one more, a sink that refuses. A field of a type
  "from a later version" is skipped, kept and written back, with its `Ref`s: alone, as an array's item, in a
  `Struct`, and as an item that can be absent. Random bytes as a type and as a record never crash or pass a
  budget.
- **L2:** a random type and value round-trip through the tree. Every case of `matchFields`.
- **F1:** the version 1 fixture loads, and saves as version 2 with the same blocks. A file without a schema
  has `minReader` 1. Equal libraries give equal bytes. Hostile cases, in `tests/lib/test_library_hostile.cc`'s
  manner: a damaged `SCHM`; the extension field with no `SCHM`; a schema index past the table. A duplicate
  and an adopt of a loaded block don't carry the field in `fileExtension_`. A snapshot sees a change of
  schema with equal bytes.
- **F2:** a bag of every kind round-trips, with unset entries, absent list items, nested struct values, an
  enum by number, flags with bits that have no item, a pointer with a Runtime owner and key segments, and a
  pointer that was set to null. A payload of named entries reads through `fields`. Each line of "what a read
  forgives". An unread field with references survives two saves, a duplicate and an append with new ids. A
  field that a "newer build" changed from a Float to a struct, set here as a Float, is read back by that
  build as its struct. A `Ref` whose row a save nulled. A list of 1,000 pointers keeps its targets.
- **F3:** a renamed field loads by its alias from both shapes. A chain of two migrators, for a block type
  and for an attachment type. A migrator that fails. A migrator that moves a pointer between fields. A
  reader without a subject runs none.
- **F4:** `defFromValue(defToValue(d))` gives back every part of `d` that §3.3 lists, checked part by part,
  for a def of every kind. A file saved with a test kit loads without it; `listPlaceholders` names the kit;
  `readFields` and `fieldDefs` give the fields, values and defs; registering the kit and
  `resolvePlaceholders` then gives the blocks.
- **U1:** add, set, undo and redo of each kind, from C++ and from TS. A block of a type without `assign`,
  with another persistent attachment without it. A block type with `setUndo`. A script command that adds a
  property to a block without the attachment, undone and redone. Remove, then undo, then undo of an earlier
  write. Rename, undo, then undo of an earlier write. One group that adds a property and sets it, undone
  and redone; one that sets a property and renames it, and one that sets and removes it, undone: the
  history survives each. A write outside the history to another property stays through an undo of `add`. A
  duplicate keeps custom properties. `core.block.detach` of the attachment, undone, then undo of an
  earlier `add`. A name that isn't an identifier is refused. A watcher of one property isn't told of a write to
  another, and a listener of `custom` is told of both. A definition that isn't Optional refuses `Undefined`.
  An enum property with its items from the definition. A script-defined object type has `custom`. `add` on a
  block that holds an opaque `coredcc.CustomProperties`. Two blocks with the same definitions share one set, and
  the set goes when both do.
- **U2 and U3:** save and load; duplicate; append; a snapshot restored under other definitions; two blocks
  with the same definitions share one schema in the file; every case of §5 that names custom properties; a
  pointer whose target is deleted and restored; a property removed and added again as another kind.

## 8. What to measure

RelWithDebInfo, with `tools/bench.mjs`. F0 gives the numbers to compare with.

| What | Bar |
|---|---|
| File bytes of 100,000 blocks of a 12-field type, raw and compressed | below named entries, both |
| Save and load of the same | no slower than named entries |
| A load of the same file by a build whose defs differ in a UI name | reported: the `matchFields` path |
| A snapshot of one such block | no larger |
| A save of 100,000 objects that each have the same 5 custom properties | the definitions are written once |
| The same, with a default that differs in every object | reported: file bytes and memory |
| A load of that file | reported, with the time to find the shared definitions |
| Memory of one attachment with 5 scalar properties | under 512 bytes |
| Live `PayloadSchema` objects after 10,000 edits of definitions, history cleared | as many as distinct sets in use |
| A flush with 50 watchers of custom properties | reported, against 50 watchers of fixed members |
| `coredcc.Object` with a schema, in a branch that isn't merged | reported, for the owner's decision (§2) |

**The gate:** F2 reports the first three rows. If a payload with a schema is larger or slower than named
entries, the owner decides whether F3 and after go on as planned or as the smaller change of §4.1.

## 9. Claims this plan depends on

Numbered as in draft 1 where they remain; §11 says what happened to each.

1. Nothing outside `tests/test_binfile.cc` uses the schema half of `binfile.h`.
2. The `io` target can take the new files, and everything that builds coredcc links it already.
3. A build from before this plan refuses a file whose `minReader` is 2, drops a chunk it doesn't know, and
   opens a version 2 file whose `minReader` is 1.
4. `BlockPayload` is the only carrier of a block's or an attachment's stored data, and §3.2 lists every
   place that holds or rebuilds one.
5. A block's record can take a new extension field, read by a version 2 build.
6. Schemas written in first-use order keep "equal libraries give equal bytes".
7. Every def kind a bag can hold maps onto a field type (§4.5), and every value round-trips.
8. Everything `BlockReader::bag` forgives and refuses can be kept by `fields`, in both shapes.
9. A presence bit, with an empty pointer for "set to null", says what "the entry was set" says today.
10. Positional `Ref`s, counted on read against the table, are enough for the collector, a remap and
    `checkPayloadRefs`; and a kept field moves between payloads with its rows.
11. A `PropertyDef` is data but for `dynamic_`, and each part of §3.3 can be written and read back.
12. *(new)* A `dynamic` hook on `value` may set the range, step, unit, subtype, items, default and UI name,
    and writes, undo, the text form, a script's metadata and watchers take them from the effective def.
    Optional stays static.
13. *(new)* The cells of a list of pointers can be taken out of `BagRefs` into a helper without changing what
    `BagRefs` does.
14. *(new)* Keeping the sets of definitions before and after and the one slot a command took out, and
    putting them back in place, undoes a change of definitions on any block, and the three commands then
    meet `RerunSafe`'s contract.
15. A payload with a schema is smaller and no slower than named entries (§8).
16. forgedcc's render kit can move as §4.5 says.
17. *(new)* A collection's items can be of a struct per kind, resolved per item, with a static check that
    finds `value` in the family.
19. *(new, U3)* A Pointer member that takes any block's struct and checks its target against the effective
    def can be added to the datapath without changing what other pointer members do.
18. *(new)* An unchanging set of definitions shared through weak pointers needs no lock: loads, edits and
    reads of definitions happen on the thread that owns the document.

## 10. Open questions

- **OQ1 (answered 2026-12-11: yes). Go on with the serializer in litestl,** though a smaller change is now possible (§4.1).
  Recommended: yes. Custom definitions shared by many blocks need a table in the file in either case, and
  F2's gate reports the sizes before most of the work is done.
- **OQ2 (answered 2026-12-11: yes). A build from before this plan refuses a file that has a schema.** Recommended: yes. The strategy
  says files saved before milestone 2 are test data.
- **OQ3 (answered 2026-12-11: delete it). `BinFile`'s schema half.** Stage L3.
  - **The check (2026-12-11, by reading `C:\dev\webgl-app-framework`, nothing built):** sculptcore pins
    litestl `ffbdeb7`, the same header. Its three users (`mesh/mesh_serialize.cc`, `subdiv/grids.cc`,
    `vdm/vdm_store.cc`) call the header and primitive half only. No script, build file or saved format there
    uses a schema written by `writeSchema`. The primitive half calls nothing of the schema half.
  - **What deleting it takes:** trimming litestl's `tests/test_binfile.cc`; and one compile of sculptcore's
    three files, native and WASM, since they may get `util/map.h`, `<functional>` or the binding headers
    through `binfile.h` without including them.
- **OQ4 (answered 2026-12-11: accepted). A provider changes two calls, keeps a layout and raises its version** to write fields (§4.5), where
  the strategy said it would change nothing. Recommended: accept it.
- **OQ5 (answered 2026-12-11: `custom` it is). The names:** the member `custom`, the commands
  `core.customProperty.add`, `.remove` and `.rename`, and the attachment `coredcc.CustomProperties` (it was
  `coredcc.CustomProps` until the owner's answer; the command's noun isn't shortened, so the type isn't).
- **OQ6 (answered 2026-12-11: yes, in this plan). Custom pointers in this plan** (U3), or tracked for later. A list of pointers fits what exists. A
  single pointer needs a new kind of Pointer member in the datapath (§4.8), which is the one part of this
  plan that changes `api/resolve.cc`. Recommended: keep U3 as the last stage, and let it be dropped without
  loss to the rest if that change proves larger than it looks.
- **OQ7 (answered 2026-12-11: keep the limit for now). A field holds at most 64 MiB,** so UberTopo's complex keeps a payload of free bytes and stays opaque
  without its kit. Recommended: accept it for now. A payload that is fields and then free bytes is the way
  out if a type needs both.
- **OQ8 (answered 2026-12-11). Who builds it.** Opus agents that the forge-planner session starts, which
  reads their work, merges it and moves the litestl pin. L1 and F0 started on 2026-12-11.

## 11. Pressure test record

### Test 1 (2026-12-11, of draft 1)

Two fresh agents, each with the plan and the repositories and not the author's reasoning: one on litestl and
files, one on the datapath and custom properties. Both read code and built nothing.

**Survived:**
- Claims 1, 2, 3, 5 and 6, as written. For 3 the reviewer also confirmed that today's reader opens a
  version 2 file with `minReader` 1.
- Claim 4, with two more holders (`Datablock::Missing::data`, the `OpaqueAttachment` of an undo step) and
  two places that rebuild a payload from parts. §3.2 and §4.4 now list them.
- Claim 9, but for a pointer set to null, which §4.5 now gives a form.
- Claim 11 in the part that matters to files: a def's default can't hold a pointer into a block, so `meta`
  needs no reference table.
- The "who writes what" table. No forgedcc provider reads `in.version()` or uses a dynamic def, and forgedcc's
  material writes a bag and nothing else.
- `io` needs nothing from `attr` for a budget.
- A command's undo and redo run its sub-commands in an order that keeps the attachments right at each
  restore.
- The relations index holds no addresses of cells, so data that is rebuilt stays right when the owner is
  reported.
- No host has a member named `custom`.

**Broke, and what changed:**
- **Undo of a change of definitions by `BlockSnapshot`.** It needs `assign` on the block's type and on every
  persistent attachment, and no host type has it: adding a property to an object with a forgedcc material
  would have failed. A snapshot also saw no change when only the schema changed. Draft 2 had the commands
  keep the data itself, and test 2 changed that to states (§4.9). The snapshot compares schemas (§4.4).
- **One struct-valued member for all properties** (draft 1's §4.8). Each write kept the whole set twice in
  the history; a 100,000-pointer list made every write to another property cost 46 ms; `getStored` on the
  member stopped scripts from writing any property; an unset Optional field read as an error; and
  `bind/meta.cc`, `layout/validate.cc`, `bind/input_spec.cc` and `static_resolve.cc` read the static def.
  Now a collection with an item per property (§4.8), which the reviewer found the code already supports.
  Draft 1's claim 12 is gone with it.
- **A block type's `setUndo` took the write.** `value` now has its own undo handler.
- **A script command couldn't add a property to a block without the attachment,** since its attach
  sub-command isn't `RerunSafe`. The commands no longer use it, and are `RerunSafe` themselves.
- **`BagRefs` can't remove or rename an entry** (draft 1's claim 13). Custom properties no longer keep a bag.
- **A schema kept as unreadable bytes held indices of its file,** which is what `format.h` forbids. A record
  type is now self-contained, and a later field type is skippable (§4.2).
- **An unread field with references couldn't be written back:** a `Ref` was an index into the table.
  `Ref`s are now positional. The order of unread fields is settled in §4.5; draft 2's rule for a name
  that appears twice was changed by test 2.
- **Items of no bytes defeated the bound on counts.** §4.2 refuses such an array type.
- **`ByteWriter` can't refuse a write.** The writer now takes a sink.
- **A UTCX complex as a `Bytes` field** is false at size. Now a non-goal and OQ7.
- **Schema identity left out `meta`,** and litestl's 128-bit hash isn't collision resistant. A schema is now
  compared by its bytes.
- **The reader didn't know the type or its registered version,** `PayloadMigrators` didn't say block or
  attachment, and `in.version()` after a migration was unsaid. §4.6.
- **Custom properties had no way to read their definitions** before the layout existed.
  `BlockReader::fieldDefs()`.
- **A schema store from which nothing was removed** would have grown by about 100 MB over 10,000 edits of 50
  properties, and a save would have written to a `const Library`. A payload now shares its schema by
  pointer, and nothing keeps a schema that nothing uses (§4.4).
- **The extension field could reach `fileExtension_`,** which a duplicate copies. §4.3.
- **Mapping gaps:** Collection, a dynamic def's enum, a raw id for an unknown name. §4.5.
- **`defToValue` left out parts of a def,** and promised to keep unknown ones without a way to. §4.7.
- **Naming:** "record" has a meaning already; `io/schema.h` would sit beside `attr/schema.h`; the commands
  didn't follow `core.<noun>.<verb>`; placeholders belong on the Context's library functions.
- **Omitted:** `docs/kits.md` gives this step "which kits a file's blocks came from" (the `KITS` chunk);
  `api/resolve.cc` is past 35 KB; the C++ edits outside the history break earlier steps; `remove` would have
  dropped unread fields; `add` on a block without `custom` would have made unreachable data; remembered
  inputs of `add`; the order of pins from litestl to forgedcc.
- **§1 overstated what only a schema gives.** §1 and §4.1 now say what a smaller change would also give, and
  OQ1 asks.

**Could not be checked by reading:** claim 15 (F0 and F2 measure it); whether the new `io` sources build
under sculptcore's Emscripten flags.

### Test 2 (2026-12-11, of draft 2)

One fresh agent, on what draft 2 had added: the collection, the undo of definitions, positional references,
the litestl rules and the shared schema. It read code and built nothing.

**Survived:**
- Claim 10. Rows are written and loaded by position, a save nulls a deleted target in place
  (`lib/io/save.cc:333-357`), and nothing maps bytes to a row.
- Claim 13. `compare` and `withCells` in `lib/bag_refs.cc:38-79` are free functions over a value and cells
  already, and `api/` needs only `getStored` and a def.
- Claim 17. Items of a struct per kind, keyed by a string, resolve as tool settings do
  (`api/resolve.cc:418-433`); graph sockets already have a struct per type with a `value`.
- Claim 18. The API is single-threaded and the task pool runs only BVH work. `std::weak_ptr` and
  `std::shared_ptr` are in use.
- The canonical address is the block, `custom`, the name, `value`. Undo keeps that and resolves it each
  time, watchers keep paths, and nothing keeps a pointer to a slot between calls.
- An item inherits its block as owner. A member's undo handler wins over a block type's.
- §4.4: `BlockPayload` isn't bound to scripts, and a snapshot's chunk key is the bytes only, so a schema
  pointer beside it is enough.
- The skip rule for later field types holds on paper, inside an array, a `Struct` and an item that can be
  absent. Only L1's fuzzing can settle it.

**Broke, and what changed:**
- **`CustomPointer.value` can't take its target per instance.** `setPointer` checks the accessor's static
  target and never the def. A single custom pointer needs a new kind of Pointer member (§4.8, U3, claim 19,
  OQ6). A list of pointers is unaffected.
- **The undo handler had no way to run `core.property.set`.** Its command is private to its file. U1 adds a
  public entry.
- **Optional can't come from the hook,** since a read tests the static def, and **an Enum def needs an
  item.** `value` is now statically Optional, and `validate` lets a dynamic Enum have no items (§4.8).
- **Keeping the data object didn't meet `RerunSafe`** ("its discard of an undone run destroys nothing"), and
  a swap is a detach and an attach, each moving the epoch. The commands now keep states and write them in
  place (§4.9), as `core.attribute.setActive` does.
- **A write posted `value`, not `custom`.** The member's `update` posts `custom` too.
- **Dropping an unread field when the bag sets its name lost a newer build's value.** A name may now appear
  twice, as among entries today (§4.2, §4.5).
- **"A count never exceeds the bytes that remain"** was wrong for arrays of absent items. It is eight times
  that; and `Enum` and `Flags` now have their encodings (§4.2).
- **A schema includes its defs' text,** so files between builds take the slower path; the mapping needed a
  home that isn't static; and a layout needs the Runtime. §4.5, and two rows in §8.
- **Script-defined object types had no `custom`.** It goes on `coredcc.SceneObject`.
- **`add` on a block with an opaque `coredcc.CustomProperties`** is now refused (§4.9).

**Limits it found, now stated:** a layout isn't checked for a custom property's kind until resolved,
`fromContext` can't bind to one, and the TS type is a union (§4.8).

### Test 3 (2026-12-11, of draft 3's changes for U1)

One fresh agent, on what test 2's answers had changed and U1 builds on. It read code and built nothing.

**Survived:**
- `core.attribute.setActive` as the model: it makes new data on redo, and its discard only unpins.
- The data object's address isn't observable. No resolved path or item pointer is kept beyond one call;
  watchers and undo steps keep paths.
- A script command that adds a property and sets it, undone, re-run and discarded.
- `update` can post `custom`: it gets the block as owner and runs on write and on undo.
- The public entry in `set_property.cc` is the tail of `setValueUndo`; gestures and folds work through it.
- `addCustomProperties` on the three structs: `coredcc.SceneObject`'s members already reach the block, and
  `coredcc.ObjectData` already carries a member that reaches an attachment. Script object types, forgedcc's
  camera and light and UberTopo's complex inherit.
- TS typing and the readers of enum items cope with an Enum without items.
- The inputs of `add` can be expressed.

**Broke, and what changed:**
- **A group that changes a property's existence and writes its value lost its history.** A record checks
  every step before any acts, and `core.property.set`'s check answers `HistoryLost` for a path that doesn't
  resolve. The write's entry now takes a flag, and the three commands' checks ask only for a live block
  (§4.8, §4.9). Graph nodes look to have the same hole; it is tracked in the task list, not fixed here.
- **"The state before and after" rolled back writes made outside the history,** and kept every value twice
  per command. A record now keeps the shared sets by pointer and the one slot it took out (§4.9).
- **`validate` can't see a member's hook,** and also checks an Enum's default against its items. The def
  carries a mark (§4.8).
- **Every custom property would have reported Optional.** The hook now assigns the definition's whole def
  (§4.8).
- **A name twice can't be held by a struct value,** and §5 said "first" where §4.5 said "last". §4.5 now
  says what a struct value shows, and both say "last".
- **Omitted:** a duplicate would have dropped custom properties until U2 (`copy` is now U1's); a property's
  name must be an identifier; a save in U1 doesn't keep them (§6); `core.block.detach` can take the
  attachment off; the default as text needs an entry that parses one literal.

**Not tested by a fresh agent:** the flag on the write's entry and the delta form of undo, which answer this
test; the Pointer member of U3 (claim 19). Claim 15 waits for F0 and F2.

## What was built differs from §4 here

§4 is the design as it was approved. Where the built behaviour differs, this list says how, and which
results section explains it. [docs/schemas.md](../schemas.md) describes what was built.

- **§4.2, litestl:**
  - The writer takes a level's presence up front, so a reader also answers `levelCount()` and `isPresent(i)`;
    `skip()` answers the bytes, the `Ref` count and the first `Ref`'s ordinal ("L1 results").
  - Limits: nesting 32, a name 1 to 1,024 bytes, a `meta` 64 KiB, 64 `Flags` items. An array of bare `Ref`s
    is refused even when its items can be absent; an `Enum` or `Flags` without items is accepted ("L1
    results").
  - `matchFields` matches top-level fields only, a name beats an alias, and a name the program holds twice
    resolves to the last ("L2 results").
- **§4.3, the file:**
  - The record's field is `kFieldSchemas`: one u32 per payload, exactly; anything more per payload needs a
    new field. `SCHM` may be in any position, empty, or hold unused schemas ("F1 results").
  - `KITS` names only types whose owner isn't `core`, so a file of core types has none and is byte for
    byte as before. A damaged `KITS` is an issue and the load goes on; a file's entry can't relabel a
    registered type ("F4 results").
  - `KITS` starts with a layout byte (0) and holds sections, each a kind and a length; a section of a kind
    this build doesn't know is kept and written back. F4's layout, without the byte, is skipped with an
    issue ("Feature review fixes", A3).
  - [docs/file-format.md](../file-format.md) gives the whole file byte for byte ("Feature review fixes", A5).
- **§4.4, the carrier:** `BlockWriter::take` is a carrier too. `PayloadSchema` is made only by `of` and
  `read`. `BlockSnapshot::same` compares schemas by bytes. `Library::byteSize` and
  `BlockSnapshot::byteSize` count a schema as a pointer ("F1 results").
- **§4.5, fields:**
  - An unread field is a `BlockEntry` of tag 0xFF whose value is Bool true; an unread entry from a payload
    of entries is written as a field typed from its value, or under tag 0xFE ("F2 results"). A provider
    keeps them in an `UnreadFields`, which only lib/ fills ("Feature review fixes", C1).
  - Tag 0xFE is in litestl's client range, 0xF0 to 0xFF ("Feature review fixes", A4).
  - A pointer's type is left out when it is the *writer's* target, which the schema names in the meta of
    the pointer struct's `type` field; a reader never fills it from its own def ("F2 results", "Review").
  - A pointer set to null is read as not set by any pointer def, and never goes to unread ("F2 results").
  - A name twice: an earlier field the def takes is dropped, not kept unread; only those it can't take
    stay unread ("F3 results", review finding 2).
  - A payload whose schema has the layout's bytes is read by index; the plan for any pair of schemas is
    kept in the Library during a load, keyed by both schemas and the former names ("F2 results", "F3
    results").
  - Meta is written for top-level fields only; a struct value's fields carry none ("F4 results").
  - `FieldView` has `unset(i)` ("F3 results").
- **§4.6, migration:**
  - Former names apply after the chain, so a type with migrators renames in a migrator ("F3 results").
  - The gap rule: once a type has a migrator, every version from its lowest migrator up needs one; an older
    payload, version 0 included, enters the chain at the lowest. F3 had every version need one and version
    0 always a gap ("F3 results", "Feature review fixes", B3).
  - A migrator's input is read from the file alone, by the stored field types and defs, never by the
    current layout ("Feature review fixes", B1).
  - A type with migrators can't have former names: `fields()` fails with FailedPrecondition ("Feature
    review fixes", B2).
  - `in.version()` answers the registered version only when a chain ran and the read succeeded ("F3
    results", review finding 4).
  - A field the chain didn't change keeps its stored bytes, type and rows; references are not "taken again
    from the pointers" for it. A changed one keeps its rows' kinds by position ("F3 results", "Review").
- **§4.7, defs as data:** `defFromValue` takes a `DefUse`; the byte forms are `defToBytes` and
  `defValueFromBytes`. A newer build's def data is written back only when the caller hands it to
  `FieldLayout::make`'s `data` overload. `readFields` returns `FieldValues` (`fields`, `typed`, `names`)
  and reads into names of its own; TS also has `fieldDefs`, and `listPlaceholders` gives
  `{entries, truncated}` ("F4 results", "Review"). `FieldValues::byField` joins `fieldDefs` by position
  ("Feature review fixes", C6).
  - Def data's spellings are UPPER_SNAKE (`FLOAT`, `COLOR_GAMMA`), a part is left out when it equals a
    stated format constant, and `uiName` only when it equals the name ("Feature review fixes", A1, A2).
- **§4.8, the datapath:** the flag is `SetPropertyFlags::MemberMayBeMissing` on `runSetProperty`; the
  Enum mark is a flag of `PropertyDef` (`itemsAtRunTime`), not of `EnumMeta`; `value` has `save`; the
  attachment has no `dataStruct`; detach posts `custom` through `AttachmentTypeInfo::affectsMembers`
  ("U1 results"). `CustomPointerList.value` has `save` beside `getStored`, which the registry now takes
  ("U3 results", "Review").
- **§4.9, custom properties:**
  - A set owns a `FieldLayout`; sets are interned in `DefSets` by a hash, and a load finds them through a
    second weak table keyed by schema ("U2 results").
  - The cells of pointers sit beside the slots (`Data::cells`), and a list's live view is kept
    (`Data::liveViews`) ("U3 results").
  - Undo steps act only on the very set they expect ("U1 results"). `add` and `rename` refuse a name an
    unread field holds ("U2 results", "Review"). A pointer definition is always Optional, has no default,
    and must name a target that a block's struct is ("U3 results").
  - No migrator and no former names: payload version 1, and a rename is saved as it is ("U2 results").
  - `CustomProperties::def` and `find` return shared ownership of the definition; the add command's range
    inputs are `hardMin` and `hardMax` ("Feature review fixes", C7, A2).

## F0 results

Measured 2026-12-11 at `1111356` (branch `a5-f0`, on master `67d8678`; litestl `ffbdeb7`), native-clang
RelWithDebInfo (clang-cl 22.1.3), 64-bit, Windows 11, other sessions' builds possibly running:
`node tools/bench.mjs files` (`tests/bench/bench_files.cc`; defaults `--count 100000 --reps 7 --seed 20261211`).

**The library:** 100,000 blocks of `bench.Widget`, each Root, whose payload is a `PropertyBag` of 12 fields
written with `BlockWriter::bag`: four Floats, an Int, a Bool, an Enum of three items, a String, a Vec3, a
color Vec4, a Pointer to another Widget, and a List of 2 to 5 Floats. All 12 set, from a seeded generator.
Ids are random-looking but fixed by the seed.

| What | Named entries (today) |
|---|---|
| File, as stored | 48,141,575 bytes |
| File, with nothing compressed | 52,678,521 bytes |
| Payloads (DATA), stored = raw | 41,789,482 bytes; 0 of 100,000 compressed |
| Records (BLCK), stored / raw | 4,651,948 / 9,188,894 bytes |
| One payload, mean | 418 bytes: names 117, entry framing 116, values 185 |
| `saveLibrary`, median / best of 7 | 1,853 / 1,279 ms |
| `loadLibrary` into a new library, median / best of 7 | 4,466 / 4,138 ms |
| litestl heap a loaded library holds | 2,427,658,200 bytes, 24,277 per block |
| of it, one bag of the 12 defs with nothing set | 16,792 bytes |
| `BlockSnapshot::byteSize`, one block's before image | 6,135 bytes alone; 1,836 per block of 1,000 |
| of it, the chunk (`SnapshotStore::sizeOf`) | 480 bytes: the 416-byte payload, uncompressed, and 64 |

The byte counts don't depend on the machine; the times and the save's spread (1.3 to 1.9 s) do.

**What dominates:**
- **No payload is compressed.** A blob is compressed only from 512 bytes (`lib/io/pack.h`, `kCompressFrom`),
  and each payload is about 418. So every block writes its 12 names in full: names and framing are 233 of
  its 418 bytes (56%), and 23 MB of the 42 MB of payloads. Only BLCK, compressed as one chunk, shrinks
  (to 51%).
- **Inside the values,** the pointer is 26 of the 185 bytes, 17 of them the target's struct name, as §3.3
  says; the enum is written as its key.
- **Memory is the bag's defs, not the data.** A `PropertyBag` holds a `PropertyDef` per entry: 16.8 KB of
  the 24.3 KB a loaded block takes. §4.5's "view" in place of a bag, and §4.9's shared definitions, address
  this; F2 can report the same column for a provider that keeps a view.

**Decisions where the plan was silent:**
- **"Compression off"** isn't an option of the save. The benchmark takes the file apart (`lib/io/format.h`)
  and adds the raw sizes of the chunks and blobs instead.
- **A snapshot's bytes** are `BlockSnapshot::byteSize()` after `willChange` on one block, which counts the
  snapshot's own structures, and the mean `SnapshotStore::sizeOf` of 1,000 blocks' chunks.
- **Memory** is the change in `litestl::alloc::getMemorySize()` over a load. It leaves out what doesn't go
  through litestl's allocator (`std::` containers); no benchmark reports peak memory today.
- **The version 1 fixture** is `tests/fixtures/library_v1.cdcclib` (`tests/fixtures/README.md`), checked
  by `tests/lib/test_library_v1.cc`. It is compiled in as bytes (`tests/CMakeLists.txt`), because the WASM
  tests can't read the source tree and a path in a compile definition would differ between checkouts that
  share the build cache. It holds everything F0 asked for, the unknown extension field included.

## L1 results

litestl PR #46, merged 2026-12-11 (`b82601f` to `687fe3f` on litestl master). `io/record.h` is the API and the
specification of the byte format; the sources are `io/record/`.

**Where L1 filled in or departed from §4.2:**
- **The writer takes a level's presence up front,** since presence comes first in the bytes. So the reader
  answers `levelCount()` and `isPresent(i)`, which a writer of the same element needs.
- **`skip()` answers the element's bytes, its `Ref` count and its first `Ref`'s ordinal.** After a read or a
  skip, the reader still answers the element's field, type and index until it moves on.
- **A record type is one shared block** with a reference count. A copy allocates nothing, and views of its
  fields stay valid while any copy lives. A reader and a writer keep a share.
- **Integers of lengths and counts are minimal LEB128,** so one value has one byte form. A `Flags` value is a
  mask over the items by index and the client's bits that have no item; keeping the second part canonical is
  the client's.
- **Limits:** nesting 32, a name 1 to 1,024 bytes, a `meta` 64 KiB, 64 `Flags` items, an array's count below
  2^31, a record's `Ref`s below 2^32, a type's bytes 256 MiB.
- **An array whose item is a bare `Ref` is refused** also when its items can be absent. coredcc's pointer is
  a `Struct`, so nothing of §4.5 needs it.
- **An `Enum` or `Flags` without items is accepted,** and repeated item names aren't checked.
- **A later field type** is any tag from 20 up: a length and a body in a type, and a length, a `Ref` count and
  bytes in a record.

**Review:** the PR's automatic review posted nothing on two runs, so a fresh agent reviewed the code. It found
no bug reachable from input, and five in the API (views that went stale when a type moved, a skipped field
that lost its name and index, a copy that could abort), all fixed with tests before the merge. One check has
no test: the block size against a 32-bit `size_t`, which a 64-bit build can't reach.

**Not verified:** litestl's `wasm` preset with the WASI sysroot, and sanitizer runs.

## U1 results

Branch `a5-u1`. Code in `scene/custom_properties.h` and `scene/custom/`; the guide is
[custom-properties.md](../custom-properties.md).

**Where U1 filled in or departed from §4.8 and §4.9:**
- **The flag** is `SetPropertyFlags::MemberMayBeMissing` on a new `runSetProperty` (the tail of
  `setValueUndo`). `api/resolve.cc` and the executor are unchanged.
- **The mark for an Enum** is a flag in `PropertyDef` (`itemsAtRunTime()`, `hasItemsAtRunTime()`), not in
  `EnumMeta`: there it grew every def by 8 bytes, which was enough to crash `testapp_napi`'s nesting test in
  Debug (`docs/debugging.md`, "Nested script commands"). A new
  `PropertyDef::apiName()` setter renames a def (rename, and the hook keeps the API name `value`).
- **`kind`** takes `BOOL` … `BYTES`, or `LIST` with a separate `itemKind`. An Enum's or Flags' `items` are keys,
  valued by their order. The numeric inputs and the subtype of a list apply to its items.
- **Delta undo is strict:** a step acts only when the block holds the very set it expects (before or after),
  and fails otherwise with a sticky error. So a C++ edit made under a history breaks that history's steps on
  the block, as §4.9 warns; a test shows it.
- **`value` has `save`,** so an undo restores "unset" and not the default.
- **The attachment has no `dataStruct`,** so it isn't in a block's `attachments` collection.
- **A default outside the hard range** is refused by `add`, not clamped. A rename to the same name is refused.
- **`core.block.detach` posts `custom` too:** `AttachmentTypeInfo::affectsMembers` names the members of a
  block's struct that depend on an attachment, and the attach and detach commands post them. Measured without it:
  watchers of a custom value and of `custom.length` already heard a detach, its undo and redo (the bus
  re-reads a dynamic member at every flush with changes; why it re-read `length` I didn't trace), but a
  change listener of `custom` heard nothing.
- **The refusal of an opaque attachment of a newer build** can't arise while the type is Transient; U2 tests it.

**Measured:**
- One attachment with 5 scalar properties: 376 bytes by `byteSize`; 472 bytes a block as the debug allocator
  sees it, with the block's list of attachments. Bar: under 512.
- One write and a flush (`node tools/bench.mjs custom`, best and median of 2,000, µs): 50 watchers of
  `transform.location` 4.2 and 4.8; 50 watchers of custom properties 45.5 and 67.5. A dynamic member is
  re-read by every watcher at each flush with changes, so the custom case pays 50 reads where the fixed one
  pays one.

**Found:** litestl's `Vector::contract()` move-assigns into unconstructed memory, which crashes on
`PropValue` in release builds. U1 doesn't call it (`docs/debugging.md`); litestl needs the fix.

## F1 results

**Where F1 filled in or departed from §4.3 and §4.4:**
- **The field:** `kFieldSchemas` (critical) in a record's extension. Its body is u32s: the block's schema,
  then one per attachment in the record's order. 0 means none, any other value is an index into `SCHM` plus 1.
  `SCHM` sits between `NAME` and `BLCK`.
- **A file without a schema** is written as version 2 with `minReader` 1 and no `SCHM`. Its bytes are a
  version 1 file's except for the version and the checksum (the golden in `test_library_save` shows it).
- **A load strips the field** before `setExtension`, so `fileExtension_` never holds it. A duplicate or an adopt
  can't carry a stale field, and a save writes the field again from the payloads.
- **A carrier §4.4 missed:** `BlockWriter::take` (`lib/block_io.cc`) builds the payload, and now moves the
  writer's schema into it. The other carriers copy the whole `BlockPayload`, so they keep the schema with
  no change.
- **`Library::byteSize` doesn't count schemas.** Only the undo history uses it (`CreatedBlocks` and the
  delete command, for the history's budget). Schemas are shared and immutable. A placeholder holds a
  pointer (16 bytes, counted in `sizeof`), and loaded payloads share the file's table. Counting a schema's
  bytes per block would count it once per user.
  - Many distinct schemas could under-count, but only by each schema's bytes, typically tens to hundreds.
  - A file's schemas are charged to the load's budget in full. `SaveReport::loadBytes` counts them too.

**Tests:** `test_payload_schema`, `test_payload_schema_hostile` (cut at every byte, bit flips, the load's
limit, 4,000 random files) and `test_command_schemas`. `test_library_v1`, `test_library_hostile`,
`test_io_review` and the golden were changed for version 2. No expected behaviour changed, only which
version counts as newer.

**Planted faults:** the tests caught all 13:
- `take` drops the schema;
- the snapshot's `same()` ignores schemas;
- the snapshot's restore drops schemas;
- an index check off by one;
- `SCHM`, or the field, allowed in a `minReader` 1 file;
- the field's size checked only from below;
- a schema allowed on a record without a payload;
- the field not stripped on load;
- `minReader` always 2;
- attachments' schemas dropped on save;
- no sharing of equal schemas;
- schemas left out of `loadBytes`.

**Not run locally:** `wasm-st-debug` and `wasm-mt-debug` (disk space). By reading, the new tests use no
file system, no threads, and only small in-memory files.

**After the review of F1:**
- **A bug, fixed:** a `PayloadSchema` of an invalid record type could be made with `make_shared`. A save wrote
  it as 0 bytes with `minReader` 2, and a load then refused the whole file.
  - Now `of` and `read` are the only ways to make one: the constructor takes a private key. The
    `payload_schema_unchecked` compile-fail test checks this.
  - `SchemaTable::index` now reads each new schema back before the save uses it. A schema that doesn't
    read back fails the save with InvalidArgument, naming the block or attachment.
  - The read also gives the load cost, which `loadCost()` used to compute in a second pass.
- **Tests added:**
  - an append of a file with schemas: schemas kept, rows remapped, and a MissingBlock filled with its
    schema; a save after it writes each schema once;
  - `SCHM` after `BLCK` and after `DATA`;
  - a `SCHM` of no schemas.
  - A `SCHM` with schemas that no payload names was already tested (`test_unused_schema`).
- **`SCHM` in any position is intended.** The reader has always found chunks by their tags, `NAME`,
  `BLCK` and `DATA` included. `format.h` now says so, and that a reader also takes an empty `SCHM`, or
  one with unused schemas, and a save writes neither.
- **Every file this build writes is version 2.** So a build from before F1 reads all of them through its
  "newer than me" path. There it is lenient: trailing bytes are allowed, and unknown codes are Unsupported
  where it would say InvalidArgument. It still checks the checksum. Files without a schema have
  `minReader` 1, so it reads them; files with one it refuses.
- **The extension field is exactly one u32 per payload.** A reader refuses any other size, so to add
  anything per payload later, a new field is needed.
- **`BlockSnapshot::same` compares schemas by their bytes** (`sameSchema`), not by pointer. A change that
  makes a new schema object with equal bytes is not a change.
- **`BlockSnapshot::byteSize` doesn't count schemas,** and that is right:
  - a Part holds a share of the schema the block's data already holds, so it is counted in
    `sizeof(Part)` as a pointer;
  - counting the bytes in each Part would count one schema once per snapshot of each block that uses it;
  - a schema outlives its block's data only while a snapshot holds it, and it is small beside the payload
    chunks that the snapshot does count.
- **MSVC and both WASM presets were not built locally for this stage.** Their build trees are 5 to 10 GB
  each, and C: was close to full while other worktrees built. A `native-msvc-release` run was stopped at
  1 GB free and its tree deleted. CI builds all of them on the merge.

## L2 results

litestl PR #47, merged 2026-12-11. `io/record_value.h` has the tree and `matchFields`;
`documentation/serialization.md` describes the format's use.

**Where L2 filled in §4.2:**
- **`io::Value`** reads and writes back the same bytes for every kind, with a field of a later type kept as
  its bytes, its `Ref` count and its first `Ref`. `writeValue` refuses a tree that doesn't fit the type, a
  value out of its kind's range among them.
- **References when a tree is written:** the writer calls back with each run of `Ref`s, by the ordinals the
  tree holds, in write order. A client that edited the tree builds its new table from those calls. A `Ref`
  the client added carries a handle from 2^32 up, which no old row has. The calls come before the write is
  known to succeed, so a failed write's table is thrown away.
- **`matchFields`** answers, per field of the file: the program's field, whether an alias matched, whether
  the two field types are the same bytes, and whether their `meta` is. A name beats an alias; the first
  alias given wins; a name the program holds twice resolves to the last. It matches top-level fields only:
  a client calls it again for the fields of a `Struct`. Two fields of the file with different names can map
  to one field of the program (a name and its former name), which §4.5's rule for a name twice must cover.
- **Memory:** `readValue` charges what it allocates before allocating, without the allocator's own headers,
  so real use can reach about twice the budget for many small items. An input byte can ask for about 650
  bytes at most.

**Review:** the automatic review found nothing. A fresh agent found that the writer truncated out-of-range
values silently, that moving a child into its parent read freed memory, and that `matchFields` was quadratic
in a hostile type's fields. All were fixed with tests before the merge.

**Also merged, litestl PR #48:** `Vector::contract()` assigned into memory that held no objects, and copy
assignment destroyed its elements twice when it had to grow. U1 met the first in a release build and works
around it (`docs/debugging.md`); the workaround can go once the pin has the fix.

## L3 results

litestl PR #49, merged 2026-12-11 as `1e467a4`; coredcc pins it.

- **Deleted:** `io/binfile.h`'s schema layer, 1,481 lines down to 320, and its tests. Nothing used it: not
  litestl, not coredcc, not sculptcore, not the faberforge tree around sculptcore.
- **Kept:** the primitives, `writeUint32Array`, the header, and every `#include`. A diff shows the kept code
  unchanged. `tests/test_binfile.cc` now pins the bytes of both byte orders, which no test did before.
- **sculptcore** (`mesh_serialize.cc`, `grids.cc`, `vdm_store.cc`): each compiles to an object file against
  the change, native and with em++, with sculptcore's own compile commands and only the litestl root
  swapped. They compile against litestl master without the change as well, so sculptcore's older pin
  (`ffbdeb7`) can move to today's litestl as far as these three files go. Not linked, not run.
- **Not verified:** litestl's `wasm` preset with a WASI sysroot.

## F2 results

Branch `a5-f2`. Code: `lib/field_layout.h`, `lib/field_map.h`, `lib/field_map/` (`types.cc`, `write.cc`,
`read.cc`; split because one file passed 35 KB), `lib/block_fields.cc`; small changes to `lib/block_io.*`,
`lib/library.h` and `lib/io/fill.cc`.

**Numbers** (`node tools/bench.mjs files`: 100,000 blocks, 7 runs, clang RelWithDebInfo, 64-bit). Bytes are the
same in every run. Times are three runs, median / best in ms; the machine was not idle (14 to 25% CPU from
other programs), and two medians are outliers (marked *).

| | Named entries | Fields, a bag | Fields, a FieldView |
|---|---|---|---|
| File as stored | 48,141,575 | 20,939,596 (-56.5%) | 20,939,596 |
| File with nothing compressed | 52,678,521 | 26,563,435 (-49.6%) | 26,563,435 |
| `SCHM` chunk | 0 | 246 | 246 |
| `BLCK` chunk, raw | 9,188,894 | 10,388,894 (+12 per record) | 10,388,894 |
| `DATA` payloads, raw | 41,789,482 | 14,474,126 (-65.4%) | 14,474,126 |
| One payload, mean | 418 | 145 | 145 |
| Save, run 1 / 2 / 3 | 994 / 917 / 904; best 972 / 897 / 897 | 837 / 848 / 1,368*; best 770 / 823 / 849 | 1,302 / 587 / 589; best 1,245 / 582 / 581 |
| Load, run 1 / 2 / 3 | 2,008 / 1,839 / 1,844; best 1,956 / 1,762 / 1,742 | 1,691 / 1,846 / 4,283*; best 1,584 / 1,778 / 1,749 | 889 / 409 / 404; best 829 / 403 / 395 |
| Load by defs with `label` renamed (`matchFields`) | — | 1,898 / 5,406* / 1,809; best 1,647 / 1,902 / 1,743 | 437 / 421 / 420; best 423 / 413 / 417 |
| litestl heap per loaded block | 24,293 | 24,293 | 3,369 |
| `BlockSnapshot::byteSize`, one block | 6,311 | 6,035 | 6,035 |
| Snapshot chunk, mean | 480 | 207 | 207 |

**Against §8's bar:**
- **Bytes: below named entries, both raw and compressed.** The payloads lose the names (117 bytes a block)
  and most framing (116). The record in `BLCK` gains 12 bytes, F1's field that names the schema.
- **Save: no slower.** Faster in every run's best, by 5 to 21%.
- **Load: no slower, but not faster either.** Run 1's best was 19% faster; runs 2 and 3 were level, within
  1% of named entries. Decoding the payload is a small part of a load with a bag: the same bytes load in
  about 400 ms when the provider keeps C++ members (the FieldView column). The rest is making a
  `PropertyBag` and its `BagRefs` per block (an empty bag of the 12 defs is 16,792 bytes).
- **The `matchFields` path** costs at most about 7% over the fast path with a bag (bests), and 5.6% with a view
  (run 3's bests, 417 against 395 ms).
  The renamed field goes to unread, so each block also keeps its bytes.
- **Snapshot: no larger.**

**Where F2 filled in or departed from §4.5:**
- **Unread uses the `Vector<BlockEntry>` providers already keep,** so a provider changes only its two calls.
  An unread field read from a schema is an entry of tag `kKeptFieldTag` (0xFF): its `raw` is the field's
  one-field type (a u32 length and its bytes) and then the value's bytes, and its `refs` are its rows. Its
  value is Bool true, which no entry read from named entries has (see "Review" below).
- **An unread entry from a payload of entries** (a provider's first save after its move) is written as a
  field typed from its value. When no type fits (an item of a later tag, a list whose items differ in
  type), it is written as a field of litestl's later-type tag 0xFE, whose body is the entry's tag and whose
  bytes are the entry's. A reader offers such a field to the defs as an entry.
- **Aliases are stored, not applied:** `formerly()` keeps them and `matchFields` gets none. Applying them
  needs the entries shape too and the rule for a name and its alias, which are F3's.
- **A pointer set and then nulled** is written as a pointer with no parts, as §4.5 says. Any pointer def,
  Optional or not, reads it as not set, and it never goes to unread. `BagRefs` can't hold "set to null",
  so a bag reads an Optional one as it reads a null entry: Undefined, given unset. A required one stays
  unset. A payload of named entries now reads a pointer whose row a save nulled the same way; it went to
  unread before, for any def.
- **A dynamic def's Enum or Flags value with no item** is written as its number in decimal text, and read
  back as a number.
- **Rows must equal the record's `Ref`s exactly;** more or fewer is InvalidArgument.
- **`in.entries` refuses a schema payload too** (Unsupported), as `in.bag` does.
- **The bag must hold the layout's defs in order,** and the layout must be of the library's Runtime;
  otherwise Internal.
- **Refused at `FieldLayout::make`:** a Collection; two defs of one name; a list of struct values without
  fields (litestl refuses an array whose item takes no bytes); Flags of more than 64 items.
- **A schema with a NUL in a name** (litestl allows one; coredcc strings don't) fails the read,
  InvalidArgument. It is checked once per schema, with the mapping.
- **The mapping** is kept in `Library::fieldMatches_`, keyed by the two schemas it holds, made only while a
  `LibraryFiller::Scope` is open and dropped by the outermost one. Outside a load, a read that needs one
  makes it for itself.
- **`FieldView::set`** gets the value coerced by the def; the view derives its own cells from the
  pointers, as `BagRefs` does. Row kinds are not given to it, as they aren't to a bag.
- **The writer and reader of a record are on the heap** (1.5 and 1.6 KB), since a command's undo can save
  and read payloads.
- **A pointer's target is in the schema:** the meta of the pointer struct's `type` field holds the
  writer's target (tag 1 and the name, when the Runtime knows it; tag 2 and the id in 8 bytes; empty for no
  target). Two defs of different targets give two field types.
- **Not done:** a field's own `meta` is empty (F4). So a def's UI name or range doesn't change the schema
  yet, and §8's third row was measured with a renamed field instead.

**Tests:** `test_lib_fields` (every kind through both forms and both readers; entries read through fields;
each line of what a read forgives; coercion on both paths; the `matchFields` path in a load; what the writer
and `FieldLayout` refuse), `test_lib_fields_unread` (unread fields with references through two saves, a
duplicate and an append; the newer build's Float-to-struct field; a row a save nulled; 1,000 pointers; two
schemas of one type), `test_lib_fields_hostile` (a cut at every byte and every bit flipped, a budget, flips in
a saved file leaving placeholders with issues, NUL names). No existing test changed. The review's tests
are listed under "Review".

**Planted faults:** 14, one at a time; all caught. Four were caught only after a test was added for them:
- the Int mapping written as F64;
- a static enum written by number, not item;
- flags losing their bits without an item (added: a view writes such bits, a newer def reads them);
- every pointer of a field taking its first cell (the `Ref` ordinal);
- key segments' member and string key swapped;
- an unread field's rows taken from the table's start;
- the only-content check removed;
- the fast path reading field i into def i+1;
- coercion skipped on the fast path;
- the mapping cache keyed by the layout alone (added: two schemas of one type with set fields at other
  indices);
- a dynamic enum written as its number (added: a def whose run-time item is renumbered);
- a pointer's type left out when it isn't the target (added: a def with no target reads it);
- absent list items written as present;
- fewer rows than `Ref`s accepted.

**Review.** An independent review found four bugs, and the fixes are in their own commits:
- **A retargeted pointer def read a pointer as the wrong type.** The writer left the type out when it was the
  def's target, and the reader filled in its own def's target. The schema bytes were equal, so the fast path
  took it. Now the meta of the pointer struct's `type` field names the writer's target, so two targets give
  two field types. The reader fills a left-out type from that meta, and a bare `Ref` gets no type.
  `isPointer` compares the struct's shape and ignores the meta. Per value, nothing changed; `SCHM` grew by
  13 bytes (the bench's numbers above are the new ones; payloads are byte for byte the same).
- **A second `in.fields` succeeded and duplicated `unread`.** Now `fields` fails with Internal if anything
  was read first, if it is called twice, or if anything is read after it (`bytes`, `ref`, `entries`, `bag`).
- **A file could make a block unsaveable.** An entry of named entries with tag 0xFF loaded as a kept field,
  and every save after the provider's move failed. A kept field is now marked by its value (Bool true), so
  such an entry is one of an unknown tag. A kept field damaged in memory fails the save with
  InvalidArgument, naming it.
- **A nulled required pointer became a permanent unread field.** Any pointer def now reads a pointer with no
  parts, or one whose row a save nulled, as not set. Named entries had the same flaw, for Optional pointers
  too: a nulled row made the entry "not plain". The same small fix applies there, and no existing test
  changed. Required pointers can't be list items or struct fields, so only a top-level one can be required.

The review also asked for checks. What they found:
- **A dynamic def's List or StructValue of an Enum or Flags** is written by key. A hook can't change a
  nested item def, so the static items apply.
- **Names a pointer added to the Library's name table** weren't charged to the load, in either form.
  They are now.

Tests added: a retargeted def in every shape, plus a def of no target and a Runtime that doesn't know the
target; the order of reads; reserved tags; nested enums; nulled pointers in every pair of shapes; a damaged
kept field; damaged schema bytes against a fixed payload; a file's ref table with fewer or more rows; new
names charged. The nulled-row test grew to six rows and every pair of shapes, and the fixture gained a
required pointer `need`. Thirteen more planted faults were all caught; two (`isPointer` with the meta, and
a second `fields` call) were caught only after a test was added for them.

**Found by the hostile test:** a pointer's key segment with a NUL was built after the read had noted the
damage, which tripped coredcc's string assertion. Fixed, and schemas with NUL names are refused
(`docs/debugging.md`).

## F3 results

F3 built §4.6's levels 2 and 3: former names (`FieldLayout::formerly`) and `PayloadMigrators`, for both
payload shapes and for attachments as well as blocks. It needed no change to the file format, no change to
an existing test's expectation, and nothing kept per block beyond what a provider already keeps.

**What was built**
- `lib/field_alias.cc`: `formerly`, now checked, and `FieldLayout::takerOf(name)` (a def's own name
  first, then a former name). `planFields` hands the former names to litestl's `matchFields` as
  `io::FieldAlias` groups, and the match cache is keyed by the layout's aliases as well.
- `lib/payload_migrators.h/.cc`: `PayloadMigrators` (a Runtime extension, `add(kind, type, fromVersion,
  fn)`), with `setField`, `removeField` and `renameField` for editing a struct value in place (named
  `withField`, `withoutField` and `renamedField`, returning values, before the review).
- `lib/payload_migrate.cc`: `BlockReader`'s chain: which migrators run, the struct value they get from
  either shape, and how the result goes to the target and to unread.
- `PayloadAccess::setSubject` tells a reader which type and registered version it reads for. `io/fill.cc`
  (blocks and attachments, so load, append and `resolvePlaceholders`) and `assign.cc` (both kinds) set it.
  A reader without a subject runs no migrator.
- `BlockReader` grew from 112 to 128 bytes (x64 clang): the subject's kind, type and version, and
  whether a chain ran (in padding).

**Decisions where the plan was silent or had to be read one way**
- **Former names apply after the chain.** A migrator sees each field by the name it was stored under.
  Since a former name has no version, a later migrator doesn't see a renamed field by its new name
  either: if v2 renamed `a` to `b` with `formerly("b", "a")` and v3's migrator doubles `b`, a v1 payload
  ends with `b` undoubled. So **a type that has migrators renames in a migrator** (`renameField`) at the
  version of the rename, and `formerly()` is for a type without migrators (`docs/values.md`;
  `test_former_name_and_chain` pins it).
- **A name and its former name are two fields of one def,** under §4.5's rule for a name twice, in the
  payload's order. litestl's `matchFields` prefers a name to an alias, but a read never needs that
  preference: both fields are tried.
- **`formerly` keeps its chaining signature** (an F2 test calls it as a statement). It refuses an unknown
  def, an empty name or one with a NUL, a former name already given, and the name of another def. A
  refusal isn't added; the first is kept in `layout.status()`, and `fields()` with the layout fails with
  Internal, so a provider that ignores it finds out on its first read.
- **The gap rule:** a type without migrators reads every older version by names and former names only.
  Once it has one, every step from the payload's version to the registered one needs a migrator, or the
  read fails with FailedPrecondition before any migrator runs. Version 0 is always a gap then: `add`
  refuses 0 and UINT32_MAX.
- **A newer payload than the subject's version** fails with Unsupported. The library's callers already
  refuse it before the read; the check is for a hand-made subject.
- **A migrator's error** fails the read with its own code and the message "migrating the block type 'T'
  from version v: ...". A migrator that leaves anything but a struct value fails with Internal. Both
  leave a placeholder (or an opaque attachment) with its payload, as §5 says.
- **What a migrator isn't shown:** a field of a type this build can't read and an entry kept whole
  (both kept unread as stored), and a value nested 32 deep, a pointer set to null and the earlier fields
  of a name stored twice (offered to their def in their place, as without migration).
- **A field the chain didn't change reads as it would without migration** (after the review): the same
  value, order against its def, and, kept unread, the same bytes, field type and rows. A field the chain
  changed or added that no def takes is kept as its value, so a save writes it with a type made from
  the value (§5); its references keep the kinds of its field's rows by position, OptStrong past them.
- **A null pointer stored under a name no def has** stays unread as stored. A migrator doesn't see it,
  so one that renames that field can't rename the null; it is written back under its old name. Not
  fixed: a struct value can't hold a null field, and the harm is a dead entry.
- **Kit owner names** of migrators are `block:<type>:<v>` and `attachment:<type>:<v>`.
- **`FieldView` gained a pure virtual `unset(i)`.** F4's views need it too.

**The name-twice loose end** (from F2's results): a later pointer with no parts now unsets an earlier
value of its name. `setExactly` resets the bag's cell when a required pointer is nulled after it was
set in the same read, and `ViewTarget` calls `view.unset`. An Optional pointer already read it as a null
entry. Tested with an alias and its def's name in both orders.

**Found on the way:** `readPointer` (`field_map/read.cc`) made a key segment from a handle before it
checked the sign, so a damaged payload of fields tripped `KeySegment::ofHandle`'s assertion. F3's damage
test, which runs each payload at both versions, found it. Fixed; `docs/debugging.md` has it.

**Tests:** `test_lib_fields_alias` (each shape, both names in each order, a field renamed twice, every
refusal, a null after a pointer) and `test_lib_fields_migrate` (a chain of two, its start, a gap, a
failing migrator, an added field, no subject, names twice in both shapes, hostile versions, a damaged
payload cut and bit-flipped through a migrator, nulled pointers with and without a chain, an attachment's
chain through load and `assign`, and the registry's refusals and kit owners).

**Planted faults,** each built and run alone, then reverted: 22, all caught. Three were caught only after
a test was added: the first of two named entries winning in the migration path, the registry ignoring the
kind, and a null of a pointer def kept unread. One planted fault (nulled pointer defs not unset after a
chain) seemed to show dead code, which was removed; the review showed it wasn't (below).

**Review.** An independent review of the branch found five bugs, each confirmed by a scratch program,
and four smaller faults. What changed:
- **The principle,** now stated and tested: a field the chain didn't change comes out of a migrated read
  exactly as from a read without migration. `test_lib_fields_migrate_keep` reads payloads of every kind,
  in both shapes, into both targets, under three layouts, with and without an identity chain, and
  compares each def and each unread entry byte for byte. The migration path was rebuilt on it: every
  field is collected in the payload's order, the chain sees the last readable field of each name, and
  the target then gets every field in the payload's order (shown ones with the chain's value of their
  name), then what the chain added.
- **1. A later null pointer was lost when a chain ran:** an earlier field under a former name set a
  required pointer and the null after it was dropped before the chain. The code removed as dead was not
  dead. A null is now offered in its place.
- **2. An earlier field of a name was kept unread after a chain** and came back after one save. It is
  now offered to its def in its place, as §4.5 says; one the def takes is dropped. **This narrows
  §4.5's sentence** "the earlier ones stay beside the value as unread fields ... written back" to the
  earlier ones the def can't take. `test_name_twice`'s expectation did not need to change: its earlier
  `rough` has no def at version 2, so it stays unread; `test_earlier_dropped` covers a def that takes it.
- **3. Weak and strong references were swapped,** and fields no def takes lost their stored type (I32
  read back as I64): unread values were rebuilt from the value, with kinds looked up by target block. A
  field the chain left as it was is now kept as stored; a changed one takes kinds by position.
- **4. `in.version()` answered the registered version for a type without migrators.** It now does so
  only when a chain ran and the read succeeded. **This narrows §4.6's sentence** "`in.version()`
  answers the stored version until `fields` has run, and the registered one after" to reads that
  migrated.
- **5. A former name hid a field from later migrators.** Kept as designed, and made a stated rule (above,
  "Former names apply after the chain"). A check is cheap (when a chain runs, refuse a layout with former
  names for a type with migrators: one test per read, no allocation), but it would also refuse a harmless
  setup, a former name for a field no migrator touches, so it wasn't added.
- **Also:** migrators' input is untrusted, since a file states its own version (docs, the `Fn` doc
  comment, `test_hostile_versions` re-commented, `test_wrong_shape`); the struct helpers became
  `setField`, `removeField` and `renameField`, which answer an error for a bad name, too many fields or a
  value that isn't a struct, where `lsString` and `ofStruct` asserted; the match cache is keyed by the
  two schemas (which it holds) and the former names by content, where it used the aliases' address,
  which a layout assigned over another of the same schema could reuse (`test_plans_by_former_names`);
  and `test_negative_handle` tests the handle fix in each shape, with and without a chain.
- **Planted faults** for the review: nine, one at a time, all caught (a null not offered, an earlier field
  not offered, unchanged fields rebuilt from values, kinds by the first row, the old `version()`, former
  names before the chain, the cache key without former names, the helpers without a name check, the
  handle checked late). Kinds by position was caught only after `test_changed_keeps_kinds` gained a list
  with a weak and a strong item.

## F4 results

**What was built:**
- `props/def_data.{h,cc}`: `defToValue`, `defFromValue` (validates; untrusted input), and their byte forms
  `defToBytes` and `defValueFromBytes` (value_io's binary form, a charging codec). The header has the table
  of parts. A part holding what its kind holds when nothing was said is left out.
- Field meta: `buildLayout` writes each top-level def's bytes as its field's meta (`lib/field_map/meta.cc`).
  A struct value's fields carry none: their defs are inside their struct's. `FieldLayout::make` refuses
  a def nested past 12 levels, or whose data passes litestl's `kMaxMetaBytes` (64 KiB), naming the def.
  A new overload takes a value per def to write as its meta in place of the def's own data.
- `lib/read_fields.{h,cc}`: `fieldDefs`, `attachmentFieldDefs`, `readFields`, `readAttachmentFields`,
  their payload forms, and `BlockReader::fieldDefs()`. Values come from a new `readRecordValues`,
  appended to `field_map/read.cc`, which reads with no type trusted.
- KITS: `lib/file_kits.{h,cc}` (`FileKits`, kept by the Library as `fileKits()`; `kitOfType`; `withKit`)
  and `lib/io/kits.{h,cc}` (the chunk's writer and reader). Small edits in `parse.cc`, `load.cc`,
  `fill.cc` and `save.cc`.
- TS: `listPlaceholders`, `readFields` and `fieldDefs` (`bind/field_facades.{h,cc}`, `bind/ts/library.ts`).
  The test app's kit gained a block type of fields, `testapp.Fields` (`testapp/fields.{h,cc}`), and
  `testapp::addFieldsBlock`.

**What doesn't travel as data, and what stands in for it:**
- A `dynamic` hook is code. The data says only `dynamic: true`. The def read back has no hook, and an Enum
  or Flags is marked `itemsAtRunTime`, so it validates without the hook's items and its field stays a
  String of keys. `readFields` gives such a value as its key (a String) when the static items lack it.
- Every other part of §3.3 round-trips, checked part by part: `defFromValue(defToValue(d))` is `sameAs`
  `d`, with the same `hasExplicitDefault`, and its data is equal to the first.

**Decisions:**
- Meta at the top level only. litestl gives every field a meta, but a struct value's field defs are
  already in their struct's data; writing them twice would double SCHM for nothing.
- A pointer's target is written by name when the Runtime knows it, or the names table given to
  `FieldLayout::make` does (and the name hashes to the id), else by its raw id. (Before the review this
  said "the Runtime or the Library's names", but `make` was given no names, so only the Runtime's
  counted.) A name the reader doesn't know goes into the read's own table, not `fileNames()`.
- `defFromValue` takes a `DefUse`, so a command input's `fromContext` validates (Any refuses it).
- A newer build's data: unknown parts, access bits, subtypes, units and slider names are ignored and
  reported through `ignored`; an unknown kind fails. Writing the newer data back is the caller's, through
  the new `FieldLayout::make` overload. No provider keeps it yet.
- `readFields` coerces a value by its def only when `keptValue` says coercion didn't change it; otherwise
  it gives the stored value. Repeated names: the last wins. Named-entry fields (tag 0xFE) and later types
  are left out.
- KITS is written only when some written type is owned by a kit other than `core`, so files of core
  types are byte for byte as before (the save golden is unchanged). It sits after SCHM, before BLCK,
  not critical, lz4 when that is smaller. A save writes the entries of placeholders from `fileKits()`.
- A damaged KITS is an issue and the load goes on without it; only a budget overrun fails the load.
- A load doesn't compare kit versions: the type's payload version already decides what it can read.
- Placeholders' messages name the kit: "(from the kit 'acme', version 3, which isn't loaded)" or ", of
  which version 1 is loaded".

**How a version 2 reader without F4 treats KITS:** as any chunk it doesn't know that isn't critical:
the file loads, with the issue "a chunk 'KITS' this build doesn't know". `test_lib_kits_chunk` checks
this by renaming the chunk's tag (and that a critical unknown chunk fails).

**Numbers** (`node tools/bench.mjs files` once, then the kept master build of `bench_files` and this one
run in turns, twice; 100,000 blocks, clang RelWithDebInfo; the machine was shared with another agent's
builds, so the busy-wait of `--against` never ended and was not used):
- SCHM: 246 bytes raw and stored before; 1,235 raw, 639 stored after (12 defs). The file grows by 393 bytes.
- Per block: unchanged. Payload mean 145 bytes, record 104, DATA 14,474,126 bytes, in both builds.
- Times, best of 7, master / F4 (round 1; round 2):
  - fields, a bag: save 999 / 2,079* (a busy run); 785 / 830. Load 1,989 / 1,855; 1,785 / 1,784.
  - fields, a FieldView: save 691 / 656; 586 / 597. Load 470 / 450; 408 / 413.
  - `matchFields` load (a view): 484 / 442; 421 / 422.
  - Within the run-to-run spread: no change to per-block bytes or load time.

**Tests:** `test_props_def_data` (every part of every kind round-trips, an Enum of 1,000 items, nested
Lists and struct values to the limit and past it, targets by name and by id, malformed data, items that
repeat a key or a value, a newer build's parts, the bytes cut at every length and every bit flipped, a
count that lies against the budget), `test_lib_field_meta` (meta is the def; other meta reads the same
through `matchFields` with `sameMeta` false; the depth and 64 KiB refusals; newer data written back),
`test_lib_read_fields` (a file saved with kit `acme` loads without it; the issue names the kit;
`fieldDefs` and `readFields` give every kind as written; saved again, the payload is byte for byte the
same; the kit added, `resolvePlaceholders` gives the block; payloads without a schema, bare
placeholders, missing attachments; a schema by hand with empty, malformed and misnamed meta and a later
type), `test_lib_kits_chunk` (written, not critical, absent for core types; a reader that doesn't know
it; truncated at every byte, every bit flipped, entries out of order or repeated, an unknown kind, counts
that lie, trailing bytes; kept through a save without the kit; the budget), and `tests/wasm/fields.test.ts`
(the test app's file loaded into `openDocument()`: `listPlaceholders`, `readFields`, `fieldDefs`, saved
again byte for byte). No existing test changed.

**Planted faults:** 16, one at a time, each reverted and checked with `git status`; all caught:
- `description` dropped by `defToValue`, `icon` dropped by `defFromValue` (`test_props_def_data`);
- an enum item's value off by one (`test_props_def_data`, `test_lib_read_fields`);
- the nesting check on read removed (`test_props_def_data`);
- the 64 KiB meta check removed (`test_lib_field_meta`);
- `planFields` taking `sameMeta` as `sameType` (`test_lib_field_meta`);
- a placeholder's field coerced, or read, by its neighbour's def (two faults; `test_lib_read_fields`);
- `readFields` changing the placeholder's payload, and a save writing a placeholder's bytes changed
  (two faults; `test_lib_read_fields`);
- a KITS entry's version off by one (`test_lib_kits_chunk`, `test_lib_read_fields`);
- `withKit` not naming a missing kit (both);
- KITS's order check removed, and KITS written as critical (`test_lib_kits_chunk`);
- `defFromValue` not validating (`test_props_def_data`);
- `laterType` never set (`test_lib_read_fields`);
- newer data not written back (`test_lib_field_meta`);
- the TS `readFields` changing a field (`fields.test.ts`, through `spike_napi`).
- Not a fault: skipping `readRecordValues`'s later-type check reads the same, since `readValue` already
  gives Undefined for such a type. Two faults crashed `test_lib_read_fields` after its first failed check
  (a null def, a block that stayed a placeholder); the test now stops at those points.

**Seen, not caused here:** `testapp_napi` (NW.js) failed once with A1's renderer crash at the nesting cap
and once with a foreign handle left over from it, then passed twice in a row unchanged. Its stack margin
is thin (`docs/debugging.md`); F4 adds no members to defs, bags or the executor's frames.

**Files F3 is also likely to change:** `lib/field_map/types.cc` (`buildLayout`, `planFields`),
`lib/field_map/read.cc` (F4 appended `readRecordValues` at the end), `lib/field_map.h`,
`lib/block_fields.cc` (`FieldLayout::make`), `lib/field_layout.h`, `lib/io/load.cc`, `lib/io/fill.cc`,
`lib/io/save.cc`, `lib/io/parse.{h,cc}`, `lib/library.h`, `lib/CMakeLists.txt`, `tests/CMakeLists.txt`,
and this plan file.

**What a provider's save writes, for stage U2:** a provider's save writes the program's def data, from
the defs it made the layout with. A client whose defs are themselves data read from a file (custom
properties, stage U2) must keep the def data it read (from `fieldDefs`, or `defValueFromBytes`) and hand
it to `FieldLayout::make`'s `data` overload, with the read's `names`. Otherwise the parts a newer build
wrote, which this build ignored, are lost on the next save.

**Review.** The review found six problems and several smaller ones; each fix has a test that failed
before it.
- KITS could relabel a registered type. A file's entry is now used only for a type this Runtime doesn't
  register, or for one whose registering kit is the one the file names (for its newer version in a
  message). `fileKitOf` is the one place that decides; `withKit`, `kitOfType` and `listPlaceholders` go
  through it. A core or host type listed under another kit saves without KITS, byte for byte.
- A damaged compressed KITS (a chunk size with a high bit, a truncated or flipped lz4 body) failed the
  load through `unpack`'s OutOfRange. Only `readKits`'s own budget refusal is fatal now.
- `fieldDefs` checks that a def's field type is the field's (`detail::defFieldType` and `io::sameType`,
  by name and then by id for a pointer's `type` meta); `make`'s `data` must be def data of the def's
  kind and name.
- `fieldDefs` and `readFields` added names to `fileNames()`. They now read into a table of their own,
  returned as `FieldDefInfo::names` and `FieldValues::names`. `readFields` returns `FieldValues`
  (`fields`, `typed`, `names`) instead of a bare struct value, and TS's `{fields, typed}`.
- `make` takes an optional names table, used for each field's meta and its pointers' `type` meta. A
  target with no name in either is still written by id: a legitimate program makes one (a
  `StructId::of` never registered, as the F2 and F4 fixtures and script-made pointer defs do, or a
  layout made before its target's kit registers it), so refusing it is left to the coordinator.
- `laterType` was set for named entries too; they have `namedEntry` now.
- Smaller: `listPlaceholders` gives `{entries, truncated}`; `FileKits` is cleared by `loadLibrary`; a
  type under two kits in one file is an issue and the first kit is kept; truncated and flipped meta of
  three fields go through a real load, `fieldDefs` and `readFields`. In the test app, `deserialize`
  freed its data on a failed `add`; `own` already frees a provider it refuses, so that path didn't leak.
- `io::sameType` compares a field type's bytes, which hold a struct's sub-field meta, so F2's
  retargeted-pointer test stays meaningful (`test_lib_field_meta` checks by-name against by-id).
- Stack: reading and validating a def nested 12 deep (`defValueFromBytes` and `defFromValue`) takes
  about 60 KB in a clang Debug build (`test_props_def_data` prints it and bounds it at 128 KB). A
  script's call to `fieldDefs` adds that to its own stack, against V8's ~984 KB.
- Expectations that changed: `test_lib_read_fields`'s kept entry is `namedEntry`, not `laterType`;
  its `readFields` calls read `FieldValues`; `fields.test.ts` reads `{fields, typed}` and
  `{entries, truncated}`. `kit_fields_fixture.h` took `split` and `chunkOf` from `test_lib_kits_chunk`.

## U2 results

Branch `a5-u2`. Code in `scene/custom/` (`io.cc` is new; `defs.cc`, `data.cc`, `commands.cc` and
`internal.h` changed); the guide's "In files" section in [custom-properties.md](../custom-properties.md).
Tests: `test_scene_custom_io`, `test_scene_custom_newer`, `test_scene_custom_hostile` and a script test in
`tests/wasm/custom.test.ts`.

**Where U2 filled in or departed from §4.9:**
- **Layout and schema live in the shared set.** A `DefSet` now owns a `FieldLayout`, which holds the
  definitions (the slots point into it), so the set's schema is the layout's. A set also keeps a def-data
  value per definition (empty when none has any) and the names table that data needs.
- **Sharing:** sets are interned in `DefSets` (a Runtime extension) by a hash of the definitions and the
  kept def data, compared with `sameAs` and `==`, and held weakly. A save's `SchemaTable` dedups by
  pointer, so blocks that share a set write one schema.
- **Reading** goes through a second weak table keyed by the payload's schema pointer (`forSchema`), so a
  load reads the definitions from the meta once per schema in the file: 100,000 blocks of one set take one
  read. An entry counts only while its schema is alive (the pointer can be reused).
- **Unread versus opaque:**
  - Kept unread, beside the properties read: a field with no meta, meta that isn't a def or doesn't fit
    the field's type, a kind custom properties don't offer (a pointer, struct value, list of enums), a
    later type, a named entry, a def that `add` would refuse (hook, ReadOnly, Optional with a default, a
    name that isn't an identifier).
  - Two fields of one name (corrected in the review): the definition is the last of them that custom
    properties take; every field of the name is offered to it in order, and one whose value it takes sets
    it (the last such stands) and is dropped, while one whose value it can't take stays unread. With no
    field that gives a definition, all stay unread.
  - Opaque, with an issue: a later payload version, no schema, bytes that don't fit the schema, the load's
    limit passed, or no field at all.
  - An attachment with only unread fields stays when the last property is removed (`install`).
- **A newer build's def data:** when `fieldDefs` says `ignored`, the meta is read again with
  `defValueFromBytes` into the read's own `NameTable`, kept in the set, and handed to `FieldLayout::make`'s
  `data` overload with that table. A rename keeps it with its name part rewritten (since the review).
  The names source is the read's table, not `Library::fileNames()`, since sets belong to the Runtime.
- **The three commands and the C++ calls** build the new set before they act (the commands in `plan`,
  shared by `canRun` and `exec`), so a definition a save would refuse (data past 64 KiB) can't be added.
- **`assign`** reads into a new `Data` and moves it in, so a failed read changes nothing. A BlockSnapshot
  restores under the snapshot's own set; with the same Runtime the set is the very one it had.
- **Persistence:** the storage line was removed (the type is saved); payload version 1; no migrator (names
  are the user's, so `formerly()` and migrators don't apply; a rename is just saved). Core kit, so no
  KITS entry.
- **A build before U2** (version 2 reader, type Transient): `test_before_u2` emulates it with a Transient
  provider. The file loads, the attachment stays opaque with "isn't read from files", edits are refused,
  and a save writes the same bytes.
- **Load limits:** see the review below: a schema's read and a new set are charged what they cost.

**Measured** (`node tools/bench.mjs custom`, RelWithDebInfo, 100,000 objects with 5 definitions):

| What | One default for all | A default per object |
|---|---|---|
| File bytes, more than without custom properties | 32.3 a object | 42.8 a object |
| Schemas in the file | 1 | 100,000 |
| Save | 710 ms | 1,137 ms |
| Load (without custom properties) | 480 ms (365) | 2,550 ms (370) |
| Time finding the sets in that load | 4 ms; 1 schema read | 1,975 ms; 100,000 read |
| litestl heap a object, after the load | 480 bytes | 8,909 bytes |

- One attachment with 5 scalar properties: 384 bytes by `byteSize` (U1: 376; the pointer to unread
  fields); 480 a block as the allocator sees it. Bar: under 512, met. With a default per object each block
  has its own set, about 8.5 KB: the layout's 5 defs (680 bytes each), its schema and tables. §8 asks
  only to report it. (Numbers since the review; before it, 9.6 KB and a load of 2.96 s.)
- 10,000 definition edits through the commands on ten objects, history cleared: 1 set alive, 1 in use;
  1 payload schema alive of the 9,170 written. Since the review the pointer-type schema is one per
  Runtime, so the PayloadSchema objects alive are one per set in use, plus that one.
- 50 watchers of custom properties: 46.2 µs best, 49.6 median (U1: 45.5 and 67.5). An earlier run gave
  75 µs on a busy machine.
- Fields in one attachment, a load: 20,000 in 70 ms, 160,000 in 590 ms (before the review 377 ms and
  44.6 s).

**Tests that changed:** no U1 expectation changed. Every kind round-trips (set, unset, set to its
default, optional, with and without defaults), in the same Runtime (same set pointer) and another.

**Planted faults** (one at a time, reverted): a String's value on write, a Vec3's on read, the set flag
(a value at its default written unset), a default dropped on read, the set lookup matching by kind with a
weak hash, sets never shared, def data not handed back, the names source dropped, unread fields dropped on
save, the opaque refusal removed, `assign` keeping the old set, a snapshot restored under the block's own
set, a clone without its unread fields, `copy` dropping an attachment with only unread fields, and both
tables never swept. Each was caught. Three needed a new test: the set flag, `copy`, and sets held while
their schemas are gone.
- **Not caught:** removing the check that a `forSchema` entry's schema is still alive. A stale entry hits
  only when a new schema reuses a freed one's address, and on Windows the heap didn't reuse it in the test
  that tries (`test_a_set_per_block`, a library holding 500 sets whose schemas are gone).

**Not done:**
- Pointer kinds (U3).
- Per-object sets cost about 8.5 KB and 20 µs each to read. The docs now say to keep data that differs
  per block in the value, not the default.

**Review** (an independent review of `a5-u2`, each finding confirmed by a scratch program):
- **Found:**
  - `add` or `rename` could take a name an unread field held; the next load gave that field's value to
    the new property and dropped the field. Now refused in the calls and the commands' `plan` (so
    `canRun` too), AlreadyExists, naming the newer build.
  - A load was quadratic in a schema's fields (160,000 fields: 44.8 s): `readSet`'s dedupe by name,
    `FieldLayout::make`'s duplicate check and the linear `takerOf`. Now a hash map in `readSet` and, in a
    layout of 16 defs or more, a sorted table of name hashes shared by copies (former names included;
    `formerly()` gives the layout its own). A 12-def layout is unchanged but for 16 bytes (3,320 to 3,336
    inline); 1,000 defs take about 15 KB more heap.
  - The load's limit undercharged a set about four times (1.9 KB charged against 5 KB used for a set of
    one Int definition). Now a schema met the first time is charged the defs its read makes, before they
    are made, and a new set `DefSets::setCost` (the set, its layout and table entries): 5.1 KB charged
    against 4.2 KB used.
  - The docs' sentence on two fields of one name was wrong; corrected above, with the §5 test
    (`test_two_fields_one_name`, every combination of a definition taken or not).
- **Changed besides:** one pointer-type schema per Runtime (an extension in `field_map/types.cc`); a
  rename keeps a newer build's def data; `forSchema` times and counts only into a caller's `Stats`
  (`countInto`); a written set's own schema is remembered (`DefSets::wrote`), so a snapshot's restore finds
  its set without reading the meta; `checkSaveable` is gone, since making the set checks the same; docs say
  to keep per-block data out of defaults.
- **Tests added:** unread names refused, two fields of one name, a load's cost on two sizes eight times
  apart and 160,000 fields, the charge against the heap (with a counting `operator new`), a large layout's
  lookups against a scan, and U1's records beside `core.block.detach` with a save and load at each state.
- **Expectations that changed:** `test_newer_def_data` (a rename now keeps the newer parts);
  `test_one_schema` reads its counts through `countInto`.
- **Planted:** the refusal removed (caught by `test_scene_custom_newer`); `readSet`'s dedupe a scan and
  `make`'s duplicate check a scan (`test_scene_custom_hostile`, the cost test); the index never built
  (`test_lib_fields_alias`, the lookup cost); the old charge (`test_scene_custom_hostile`, the charge test).
  The cost test doesn't see a linear `takerOf`: a custom-properties load reads its own schema by index, or
  through `matchFields`, not through `takerOf`.
## U3 results

- **Done:** both parts. `coredcc.CustomPointerList` (a list of pointers) and `coredcc.CustomPointer` (one
  pointer), with `add`'s `target` input; the any-block Pointer member on the datapath; `api/resolve.cc`
  split. Commits on `a5-u3`: `c9bbc21` (RefCells), `7e728e7` (lists of pointers), `e9a5fed` (the resolve
  split), `d5418fa` (one pointer, the any-block member), `1849f52` (tests, bench), `d169d27` (docs).
- **Decisions:**
  - The cells sit beside the slots (`Data::cells`, one `unique_ptr<RefCells>` per slot that holds
    pointers), not in `Slot`: a slot stays 56 bytes and U1's memory test (5 scalars) is unchanged.
  - A single pointer's slot value stays Undefined: its one cell (`RefCells::single`) is the whole truth,
    and `Data::isSet`, `stored` and `live` read it.
  - `value` of `CustomPointer` is a Pointer member with `PointerAccessor::anyBlock` (`api/struct.h`): no
    static target; the effective def's `TargetMeta` is checked at run time (`checkAnyBlock`, which makes
    the def on the heap) in a walk, a StableRef resolve, a read and a write. A path through it restarts at
    the target block, also the holder's own (a self-pointer needs no `address`). A write refuses a struct
    that isn't a block's root.
  - Static check: "can't tell" (`StaticResolution::unknown`) through it; a layout through it is valid.
    Catalog: `targets: []`; TS: target `unknown`. `fromContext`: an input can't be derived from it
    (refused with a message of its own).
  - Pointer definitions are always Optional and take no default. `add` refuses a target that isn't
    registered (NotFound), and one that no block type's data struct is or inherits from
    (InvalidArgument, "a custom pointer names a block"). A file may keep either: the property reads
    null and refuses writes.
  - `kind` keys: LIST 12, POINTER 13 (`kPointerKindKey`); `itemKind` POINTER 7.
  - The live view drops a target that isn't Live or isn't of the target struct (checked lazily, so a file
    naming a wrong struct loads and reads null); the stored view keeps it, and a save writes it.
  - "A target in another library" is tested two ways: an append (ids remapped) and a write naming a block
    the Library doesn't have (refused).
  - A path doesn't continue past a pointer inside a list (`value[0].name`, InvalidArgument): the
    datapath's existing rule for values. Only the single pointer is walked through.
  - A list's undo goes through `save`, which keeps the stored view or "unset", so a first write undone
    leaves the list unset, as other lists. The registry now takes `getStored` and `save` together (it
    refused both before; see "Review" below).
  - `remove` keeps the slot's cells in the step and pins the blocks they name (`DefsCommand::pins`).
- **Sizes (clang Debug):** `PointerAccessor` 360 → 368 and `ApiMember` 2000 → 2008 (heap, one per
  member); `custom::Data` 8 bytes more (`liveViews`, after the review). Unchanged: `PropertyDef` 680,
  `PropertyBag` 3200, `ResolvedPath` 936, `Context` 496.
- **Frames** (bytes; clang-cl `/Od` with `/clang:-fstack-usage`, the Debug flags, see `docs/debugging.md`).
  The first version of U3 grew five of them, which the review found; the any-block work now sits in
  helpers that are never inlined (`Walk::enterBlock` 488, `addressOfBlock` 776, `setBlockPointer` 280,
  `checkAnyBlock` 280), called only for an any-block pointer:

  | Function | master `ed46752` | U3 before the review | now |
  |---|---|---|---|
  | `walkPath` | 13,144 | 13,160 | 13,144 |
  | `resolve(Context&, const StableRef&)` | 4,760 | 4,776 | 4,760 |
  | `Walk::enter` | 920 | 1,096 | 920 |
  | `setPointer` | 1,624 | 1,784 | 1,624 |
  | `valueAt` | 1,752 | 1,784 | 1,752 |
- **Numbers** (`node tools/bench.mjs custom -- --only pointers`, 10,000 objects, 2,000 reps, release):
  - heap a object (litestl heap; `CustomProperties::byteSize` in brackets): one pointer 311 (496), a list
    of 8 pointers 3,679 (3,352); for scale one Float 311 (112), a list of 8 Floats 1,119 (728). The
    litestl heap doesn't count the std-heap parts (`Data::cells`, the `RefCells` object).
  - a write: custom pointer 1.8-1.9 us, `parent` 1.2-1.3 us (median).
  - a resolve: `custom["p"].value.transform.location` 1.1-1.2 us, `parent.transform.location` 0.5-0.6 us.
  - a read of `xs[0]` and of `xs.length` on a list of 100,000 pointers: 6,350 us each before the
    review, 0.8 and 0.7 us after (the kept live view). The heap figures above are from before; after,
    each attachment is 8 bytes more (one pointer 319 (504), a list of 8 3,687 (3,360)).
  - 100,000 items in a list written, saved, loaded, removed and put back: about 0.47 s (Debug); 100,000
    writes of one pointer: about 1.5 s (Debug).
- **Tests changed:** `test_scene_custom` (a pointer was Unsupported; now a pointer that isn't Optional is
  refused); `test_scene_custom_newer` (its unread pointer now names no target struct: one that does is a
  property since U3); `optional_inventory.txt` regenerated (the new input, item and member).
- **Not done:** the any-block member has one user (`CustomPointer`); a list's items can't be walked
  through.
- **Planted (19, one at a time, each reverted):** each caught by `test_scene_custom_pointer` (P),
  `_pointer_io` (IO), `_pointer_list` (L) or `test_scene_custom` (C): a self-pointer path not restarting
  (P); `checkAnyBlock` accepting any struct (P, IO); the live view keeping a wrong-struct target (IO); `set`
  writing a null cell (P, IO); `put` leaving the cell (IO); `isSet` reading the value (IO); no cell for a
  pointer slot (P, IO); POINTER's kind key (P); POINTER mapping to no kind (P, IO); a non-Optional pointer
  accepted (P, C); static resolve walking on (P); `cell` giving none (P); a duplicate without its cells (P,
  L); saved rows dropped (IO); the getter giving no owner (P, IO); `add` making a non-Optional pointer (P,
  IO); a list's live view keeping wrong-struct items (IO); `remove` pinning nothing (P, L); a write taking a
  struct that isn't a block's root (P, after a test was added for it). A live view keeping a deleted
  single target isn't observable: the getter's `blockRootOf` also needs the block Live.
- **Review.** An independent review found a bug, a false claim and a regression. Each fix's test was
  written first and seen to fail against the code before it.
  - A list of pointers took a target that no block's struct is (`coredcc.CustomProperty`), took items that
    weren't a block's root, and read them back as absent. Now `checkTarget` (`add`, C++ and command)
    refuses such a target for both kinds, and a list's write refuses an item that isn't a block's root,
    as the single pointer does. Such a definition from a file stays a property: it reads absent and
    refuses every write (`test_non_block_target`).
  - "No resolver frame grew" was false; the table above replaces it. Not checked by a test: measuring
    needs clang's `-fstack-usage`; `docs/debugging.md` says how.
  - A list's first write, undone, left it set to `[]`. Now the member gives `save` beside `getStored`,
    and the registry takes both: undo uses `save`'s restore (the stored view, or unset), and
    `getStored` still names the blocks undo pins. No other member had both, so no other undo changed.
    `test_command_kept_pointers` expected "both" refused and now expects it taken.
  - Design point: `Data::live` checked every item's struct on each read. A list's live view is now
    kept (`Data::liveViews`, 8 bytes an attachment) until the Library's epoch moves or the slot is
    written. `xs[0]` and `xs.length` on 100,000 items took 6.3 ms; now 0.8 and 0.7 us. The first read
    after any change to the Library is still O(items). An absent item keeps its place, so `length`
    counts it and an index reads it as absent. Truly per-item reads would need an item accessor on
    `ValueAccessor`; not done.
  - Tests the review asked for:
    - single pointers' payload damage (27 payloads, all refused cleanly);
    - both damage tests now call `noteRefsChanged` after an assign, and include a payload that reads
      and changes a cell;
    - `rename`, `add` and `remove` beside a definition whose target is unknown;
    - 10,000 undo steps undone (`test_pointer_many`'s comment had promised 100,000 without a history);
    - a watcher through a pointer whose holder is deleted: it hears one failure and no value, and reads
      again after the undo;
    - a snapshot across a swap of the definition set, for a single pointer.
  - Expectation changed: `test_many_items` and the list's undo test now expect "unset" after the first
    write's undo, not `[]`.
  - Planted, each caught then reverted:
    - `checkTarget` taking a non-block struct (P, L);
    - a list taking a non-root item (IO);
    - a list's undo putting back `[]` (IO, L);
    - a kept live view ignoring the epoch (L);
    - a write keeping the kept view (L, after `test_kept_live_view` was added);
    - `setBlockPointer` inlined back into `setPointer`: the frame measurement shows 1,624 → 1,784.

## F5 results

### §8, measured again

**How:** branch `a5-f5` at `193b0d7`, which is `25fa28d` once rebased on master's `8477a68` (documentation only) (master `17d5f3a` and one commit that lets `bench_files` load by defs that
differ only in a UI name; litestl `1e467a4`), native-clang RelWithDebInfo (clang-cl 22.1.3), 64-bit,
Windows 11, 16 logical processors. `node tools/bench.mjs files` three times, then `node tools/bench.mjs custom`
three times, each with its defaults (100,000 blocks or objects; `files` 7 repetitions a run, `custom` 2,000
writes and 3 loads a run). No build or test ran meanwhile (checked before the first run). Average CPU load,
read over 5 s before and after each run: 5 to 13% (about 1 to 2 of 16 processors busy with other programs).
The memory row comes from `test_scene_custom`'s `test_memory` in the release build, which prints it.

A time is the median of the three runs' medians, with the range of those medians; "best" is the best single
repetition. Bytes didn't change between runs (custom properties' files vary by a few hundred bytes with their
random ids; the per-object figures didn't).

| §8 row | Bar | Measured now | Verdict | The owning stage reported |
|---|---|---|---|---|
| File bytes, 100,000 blocks of a 12-field type, raw and stored | below named entries, both | Stored 20,939,989 against 48,141,575 (-56.5%); raw 26,564,424 against 52,678,521 (-49.6%) | met | F2: 20,939,596 and 26,563,435. F4's meta made `SCHM` 393 bytes larger stored and 989 raw; per block unchanged. The feature review's fixes (below) write UI names: 20,940,101 and 26,564,693. |
| Save and load of the same | no slower than named entries | Save: entries 884 ms (856-886), fields with a bag 780 (778-804), fields with a view 570 (568-578). Load: entries 1,711 (1,668-1,718), bag 1,665 (1,636-1,702), view 404 (398-406) | met: saves 12% and 36% faster; a load with a bag is level (3% faster, within the spread), with a view 4.2 times faster | F2: the same picture. F0's entries load of 4,466 ms was on a busy machine; F2 got 1.8 to 2.0 s, now 1.7 s. |
| A load by a build whose defs differ in a UI name (`matchFields`) | reported | Bag 1,782 ms (1,755-1,819): 7% over the bag's own load. View 401 ms (400-407): level with its own load. For comparison, a field renamed: bag 1,743 (1,667-1,765, +5%), view 414 (409-421, +2%) | reported | F2 measured only a renamed field (no `meta` then): at most 7% (bag) and 6% (view). Now measured as §8 words it. |
| A snapshot of one such block | no larger | `BlockSnapshot::byteSize` 6,035 bytes against 6,311; per block of 1,000, 1,611 against 1,884; the chunk 207 against 480 | met | F2: the same bytes. |
| A save of 100,000 objects with the same 5 custom properties | the definitions are written once | 1 schema in the file; 32.3 bytes an object more than without custom properties | met | U2: the same. |
| The same, with a default that differs in every object | reported: file bytes and memory | 100,000 schemas; 42.8 bytes an object more in the file; litestl heap 8,459 bytes an object as made, 8,925 after a load | reported | U2: 42.8 bytes, 8,909 bytes after a load. |
| A load of that file | reported, with the time to find the shared definitions | One default: 510 ms (483-524; 389 without custom properties), finding the sets 3.8 ms (3.7-3.9), 1 schema read. A default each: 2,645 ms (2,549-2,705), finding the sets 2,081 ms (1,968-2,109), 100,000 read | reported | U2: 480 ms and 4 ms; 2,550 ms and 1,975 ms. Within the spread. |
| Memory of one attachment with 5 scalar properties | under 512 bytes | `byteSize` 400 bytes; 496 bytes a block as the allocator sees it, with the block's list of attachments | met, with 16 bytes to spare on the allocator's figure | U1: 376 and 472. U2: 384 and 480. U3 added `Data::cells` and `Data::liveViews` (16 bytes) after U2 measured. |
| Live `PayloadSchema` objects after 10,000 edits of definitions, history cleared | as many as distinct sets in use | 1 set alive and 1 in use; 1 payload schema alive of 9,170 payloads written, besides the Runtime's one pointer-type schema | met | U2: the same. |
| A flush with 50 watchers of custom properties | reported, against 50 watchers of fixed members | Custom: best 44.2 µs (43.4-44.3), median 48.3 (48.2-48.5). Fixed: best 2.6 (2.5-2.7), median 3.0 (3.0-3.1) | reported: 16 times the fixed case | U1: 45.5 and 67.5 against 4.2 and 4.8; U2: 46.2 and 49.6. The fixed case and U1's custom median moved: both were measured on a busier machine. |
| `coredcc.Object` with a schema, in a branch that isn't merged | reported, for the owner's decision | below | reported | — |

- **What moved by more than noise:** U1's 67.5 µs median for custom watchers (now 48.3) and its 4.2 µs fixed
  case (now 2.6), F0's 4.5 s load of named entries (now 1.7 s): each was measured while other builds ran. The
  attachment's memory grew by 16 bytes since U2 measured it, from U3's two members; it is now 16 bytes under
  §8's bar on the allocator's count.
- **The UI-name row with a bag costs 7%, the renamed-field row 5%:** a payload read through `matchFields`
  with a bag takes the plan's path for every field, where the fast path reads by index. With a view the
  difference is in the noise. Nothing here was tuned.
- **Pointers** (`custom -- --only pointers` is part of the default run): unchanged from U3's numbers after
  its review: one pointer 319 bytes of litestl heap an object (`byteSize` 504), a list of 8 3,687 (3,360); a
  write 1.8 µs against `parent`'s 1.3; a resolve 1.1 against 0.5-0.6; `xs[0]` and `xs.length` on 100,000
  items 0.8 and 0.7 µs.

### `coredcc.Object` with a schema: a report for the owner's decision

**In short:** moving `coredcc.Object` to fields would make an object's payload about 58% smaller and a file of
objects about half the size, but its load and memory stay the same, and the move is not the two-call change
§4.5 describes. It needs more than a day even as an experiment, so it wasn't done; a stand-in measured what it
would write. **Recommendation: don't move it now.** Details follow.

**Why the move itself wasn't made.** `Object::write` (`scene/object_io.cc`) doesn't fit one `FieldLayout`:
- **The fields depend on each object's transform type and its version.** After the object's own six fields
  (`transformType`, `transformVersion`, `flags`, `locks`, `parent`, `data`) come the transform type's channels,
  by their defs' names. A provider holds one layout in §4.5's model; objects need one per transform type and
  version, picked when a payload is read, before its fields are (by the schema's record type name, say).
- **The payload is two lists of named entries,** the object's fields and the channels, each with its own unread
  list (`unreadFields()` and `unread()`). `in.fields` reads one list, so the old form needs `Object::readFrom`
  kept as it is, beside the new reader, for every file written before the move.
- **Objects whose transform type isn't there, or is of another version,** keep their channels as named entries
  until the type registers (`resolve()`), and `TransformModel::upgrade` rewrites them by name through
  `ChannelEntries`. That is public API for hosts and for scripts (`defineTransformType`'s `upgrade`). From a
  payload with a schema, fields no def takes are kept as raw bytes (tag 0xFF), not values, so that path needs
  new code to decode them (through `BlockReader::fieldDefs` and a layout made from them), and a rule for
  writing such an object back.
- **Channels of a type whose count differs** are written as numbered entries (`#0`, `#1`, …), another form a
  layout doesn't have.
- **`PayloadMigrators` don't help:** they are per block type, and channel changes are per transform type.
- **Estimate:** two to three days for an engineer: about one for the write and read paths with a layout per
  transform type and version, one for pending objects, upgrades and the unread lists, and half a day to a
  day for the tests and fixtures below. The two-list payload and `TransformModel::upgrade` are what make it
  more than a day.

**What was measured instead.** Branch `a5-f5-object-schema` (from `a5-f5`), head ``8d2e46e``, adds
`tests/bench/bench_objects.cc` (`node tools/bench.mjs objects`). It builds two libraries of 100,000 objects with
the same ids, names, channels and parents (chains of four, TRS channels random, no data blocks): one of real
`coredcc.Object` blocks, and one of a stand-in type whose provider writes exactly the fields the move would
write for an object whose transform type is registered at its version, through a `FieldView`, with the TRS
type's channel defs. It doesn't model the other cases above. The branch changes nothing in `source/`, so
`a5-f5` would measure the same: the two columns are the two "branches" of the question.

Three runs of `node tools/bench.mjs objects` on `8d2e46e` (100,000 objects, 7 repetitions a run), CPU load 6 to
12% around them. Times: the median of the runs' medians, with their range. Stored sizes vary by about 1.6 KB
between runs (the random ids compress differently); the rest is identical.

| | `coredcc.Object` today (named entries) | The stand-in (fields of a schema) | Change |
|---|---|---|---|
| File, stored | 36,431,360 bytes | 18,694,747 bytes | -48.7% |
| File, raw | 40,889,041 bytes | 24,240,544 bytes | -40.7% |
| `SCHM` chunk, stored and raw | none | 724 and 1,475 bytes | |
| One payload, mean | 305 bytes | 127 bytes | -58% |
| Save | 545 ms (542-565) | 506 ms (506-508) | -7% |
| Load | 365 ms (361-367) | 375 ms (370-376) | +3%, about the spread |
| litestl heap a loaded block holds | 2,537 bytes | 3,433 bytes | not comparable: the stand-in's own object, not `Object`'s |
| `BlockSnapshot::byteSize`, one object | 6,072 bytes | 5,910 bytes | -162 bytes |
| Its chunk (`SnapshotStore::sizeOf`, mean of 1,000) | 369 bytes | 191 bytes | -48% |

- **Memory:** a real `Object` reads its payload into its own C++ members in both forms, so a move wouldn't
  change its memory; the stand-in keeps a heavier object of its own (strings and a vector of unread fields),
  which is what its row measures.
- **Payloads aren't compressed** in either form: each is under 512 bytes, F0's threshold, so the saving is the
  names that fields don't repeat.

**What the move would cost besides the numbers:**
- **Files.** Every file with an object would get `minReader` 2, so no build from before F1 could open any
  scene. Today only custom properties force that. A build from F1 up to the move would see objects of a newer
  payload version and keep them as placeholders: kept and written back, but not shown or editable.
- **Old files keep loading only if `Object::readFrom` stays.** Version 1 files and today's version 2 files
  hold objects in the old form; `tests/fixtures/library_v1.cdcclib` has four. With the old reader kept they
  load; without it they don't.
- **Tests that pin the payload's form,** and would need their expectations changed:
  - `test_library_v1`: a save of the fixture is the fixture with its version set to 2, byte for byte. Its
    four objects would be written as fields, and the file would need `minReader` 2.
  - `test_scene_formats`: `testObjectFields` and `testOldNullPointerField` read a written payload back with
    `BlockReader::entries`; `testVersions`, `testLittleOfAFile` and `testFailedUpgrade` check saves byte for
    byte against older ones and look for entries by name (`hasEntry`); `testLoadCost` bounds a load's budget
    for objects.
  - `test_scene_io`: `testAliases`, `testMissingType`, `testNumbers`, `testOtherVersion` and `testUnread`
    (entries by name, numbered channels, a save that equals the file it loaded).
  - `test_scene_locks`: `testFiles` (locks by name in the payload).
  - Tests that build an object's payload by hand in the entries form would still pass, through the kept old
    reader.
- **forgedcc and UberTopo** don't read or write an object's payload. forgedcc names `coredcc.Object` as a
  type and a pointer target (`kits/renderkit/src/{slot,look_at,camera}.cc`, its tests), and saves and loads
  libraries through coredcc (`tests/renderkit/test_renderkit.cc`, `tests/node/smoke.test.ts`) without
  comparing bytes. UberTopo names it only in a note in its `docs/debugging.md`. Neither's code would change;
  their files would change form.
- **A migration path,** if the owner wants the move: keep `readFrom` for payloads without a schema; write
  fields only for objects whose transform type is registered at the file's version, with a layout per type
  and version kept in a Runtime extension and named in the schema; keep writing the old form for pending
  objects, or decode their kept fields through their schema's defs; raise the payload version to 2 with no
  migrators; and change the tests above.

**Recommendation: keep `coredcc.Object`'s payload as it is, for now.** The saving is in bytes only, and only
because a payload under 512 bytes isn't compressed (F0): an object's 305 bytes are written raw, names and all.
A load doesn't get faster, since `Object` already keeps C++ members and reads no bag, and memory per object
doesn't change. Against that, the move needs a second reader kept for good, a second scheme beside
`TransformModel::upgrade` for the same channels, and every scene file then refuses builds before F1. Worth
revisiting if scene files' size starts to matter; then also weigh compressing small payloads together, which
would shrink every type's names without a format change per type (not measured). The branch stays unmerged
whatever the owner decides.

### What F5 ran

- `node tools/gate.mjs pre-commit` before `193b0d7` (242 tests passed) and before the experiment branch's
  `8d2e46e` (242 passed); `node tools/gate.mjs ci --only native-clang-debug` on `8d2e46e` (244 passed, none
  skipped). The other commits of F5 are documentation.
- `node tools/bench.mjs files` and `custom`, three times each, at `193b0d7`; `node tools/bench.mjs objects`
  three times at `8d2e46e`. `ctest --preset native-clang-release -R ^test_scene_custom$ -V` for the memory row.
- **Not part of this work:** F5's feature review (a separate task) and telling the hosts.
- Not run: the full CI gate (master's CI runs it on the merge), the MSVC and WASM presets, and any benchmark
  on MSVC or in WASM.
- **Problems seen, not fixed** (code comments, left for a gated commit): `lib/field_map.h` has a literal tab
  in "the \type field's meta"; `lib/io/format.h`'s layout comment doesn't list `KITS`;
  `lib/payload_migrators.h` and `lib/field_layout.h` send readers to values.md "In files" for what now lives
  in [schemas.md](../schemas.md).

## Feature review fixes

F5's feature review (2026-12-11) found the points below. They were fixed on branch `a5-review-fixes`, cut
from master `512464f`, against litestl `1e467a4`. Each was confirmed first; each change of behaviour got a
failing test first, and a planted fault afterwards.

### What changed, by finding
- **A1, def data's format constants.** `props/def_data.h` states every value a reader puts in for a
  left-out part (`defdata::kHardMin` … `kMaxSize`, `kPrecision` 3 and `kIntPrecision` 0) and the access
  bits as a format mapping of their own (`kAccessBits`), so a change of `PropertyDef`'s defaults or of
  `PropAccess` no longer changes the file. `test_format_constants` pins each by value. `uiName` is left out
  only when it equals the name; before, a UI name derived from the name was left out too, and a reader
  derived it again.
- **A2, spellings.** Def data's kind, subtype, unit and slider keys are UPPER_SNAKE (naming.md), in a table
  of their own: `FLOAT`, `COLOR_GAMMA`, `FILE_PATH`, `STRUCT_VALUE`, `NUMBER` and so on, where F4 wrote
  `Float`, `ColorGamma`. The custom-property add command's `min` and `max` inputs are `hardMin` and
  `hardMax`.
- **A3, `KITS` can grow.** The chunk starts with a layout byte (0) and holds sections, kinds ascending,
  each a `u8` kind and a `u32` length. Kinds 0 and 1 are block and attachment types. A section of another
  kind is kept in `FileKits` and written back unchanged. F4's layout (no layout byte) is skipped with an
  issue and not written back.
- **A4, tag spaces.** litestl PR #50 reserves field-type tags 0xF0 to 0xFF for clients
  (`kFirstClientTag`, `kLastClientTag`); it is merged as litestl `319ba7d`, which coredcc master `ac492bf`
  pins. coredcc keeps its own `kEntryFieldTag` (0xFE), part of its format, with a `static_assert` that it
  is in litestl's range.
- **A5, the format document.** [docs/file-format.md](../file-format.md) gives the file byte for byte
  without citing code for meaning. Its hex dump is written by `test_file_format_doc`, which fails when the
  bytes change. The three stale comments F5 listed are fixed.
- **B1, a migrator's input depends only on the file.** The chain is shown each field as `readFields`
  reads it, by the stored field type and def, never by the current layout; a field the chain leaves
  unchanged reaches the type as a read without migration gives it. `payload_migrators.h` states what a
  migrator sees per kind. `test_input_from_file_alone` checks every kind against `readPayloadFields`, and
  that dropping, retyping or renumbering a field in the layout changes nothing a migrator sees.
- **B2, former names with migrators.** `fields()` fails with FailedPrecondition, naming the field, when
  the layout has former names and the type has migrators. `test_former_names_with_migrators`; the keep
  tests that pinned the old order now expect the refusal.
- **B3, the gap rule eases at the low end.** A payload older than the lowest migrator, version 0 included,
  enters the chain at the lowest one; only a missing version above it is a gap. Tested with version 0, a
  version a file states falsely, `in.version()`, the lowest migrator at the registered version minus 1, and
  B2 with B3.
- **C1, `UnreadFields`.** An opaque type in `lib/block_io.h` replaces `Vector<BlockEntry>` in `fields()`.
  Only lib/ fills it (`detail::UnreadAccess`). Custom properties, the test app and the benchmark use it;
  file bytes are unchanged. The loose end about a kept field after going back to `bag()` is explained in
  schemas.md and pinned by `test_back_to_bag`. `BlockEntry`, `BlockPayload`, `PropertyBag` and
  `PropertyDef` didn't grow.
- **C2.** `BlockWriter::setSchema` is private, reached through `detail::PayloadAccess::setSchema`.
- **C3.** `FieldView::owner()` returns null by default.
- **C4.** `PayloadKind` (`lib/payload_kind.h`: Block, Attachment) replaces `FileTypeKind`, and
  `TypeNameKind` where only payload kinds make sense (`PayloadMigrators`, `FileKits`, `kitOfType`).
- **C5.** The field helpers are `coredcc::fieldedit::setField`, `removeField` and `renameField`. forgedcc
  has its own `renderkit::detail::setField` and no `fieldedit`: no collision.
- **C6.** `FieldValues::byField` (TS `byField`) has one `{value, typed}` per field of the schema, so it
  joins `fieldDefs` by position; tested with a name stored twice.
- **C7.** `CustomProperties::def` and `find` return `std::shared_ptr<const PropertyDef>` sharing the set.
- **C8.** C++ `withKit` is `annotateWithKit`; `CustomProperties::count` is `propertyCount`;
  `liveDefinitionSets` is `liveDefinitionSetCount`; `laterType` and `namedEntry` are `isLaterType` and
  `isNamedEntry` (C++, JSON and TS). The doc comment of `custom_properties.h` says `target` is needed for a
  single POINTER too.
- **D.** schemas.md, custom-properties.md (which cites no internals now), embedding.md and debugging.md
  follow the above. schemas.md's walkthroughs are each a test in `test_schema_walkthroughs.cc`.

### Measured again
`node tools/bench.mjs files`, three runs, native-clang RelWithDebInfo, at `b06ddbb`:
- **`SCHM` of the 12-field type:** 751 bytes stored and 1,504 raw, against F5's 639 and 1,235. The UI
  names are now written (A1): 112 bytes stored and 269 raw for 12 fields. The whole file: 20,940,101 stored
  and 26,564,693 raw. Per block nothing changed (payload 145 bytes, record 104).
- **Times** didn't move beyond F5's spread: a save with a bag 770 ms (762-778), with a view 563 (562-566);
  a load with a bag 1,674 (1,668-1,682), with a view 401 (398-405); the UI-name read with a bag 1,803
  (1,766-1,811), with a view 398 (397-403).

### Planted faults
Each was planted after its commit, one at a time, and reverted; `git status` was clean after each.

| Item | Fault | Caught by |
|---|---|---|
| A1 | the writer derives a left-out `uiName`; the reader doesn't fill it; Optional as bit 16; the reader takes the builder's precision | `test_props_def_data` |
| A2 | kind key `Float` | `test_props_def_data` |
| A3 | kept sections not written; layout byte ignored; kept section not charged; `clear` keeps sections; trailing bytes in a section accepted | `test_lib_kits_chunk` |
| B1 | no file-only view; an unchanged field given the chain's value | `test_lib_fields_migrate_keep` |
| B2 | no check | `test_lib_fields_migrate_keep`, `test_lib_fields_migrate` |
| B3 | no easing; no gap check | `test_lib_fields_migrate`, `_hostile` |
| C1 | `==` ignores the kept bytes; `forEachCell` visits nothing | `test_lib_fields_unread` (first missed, test strengthened), `test_lib_fields` |
| C3 | `owner()` returns the view | `test_lib_fields` |
| C6 | `byField` not filled | `test_lib_read_fields` |
| C7 | a non-owning `shared_ptr` from `def`, then from `find` | missed at first; with `use_count` checks added, `test_scene_custom` |
| A5 | a byte of the dump changed | `test_file_format_doc` |

### Review
An independent review of the branch (2026-12-11) found one bug, gaps in the format about to be frozen, and
three design objections. Each was fixed on the branch, a failing test first where behaviour changed:
- **1, a migrator's enum and flags (a bug).** The chain was given the stored def's item numbers, which the
  current def then read as its own: a rename that renumbered items swapped them. The chain now sees a
  static item as its key (`A`, `A|B`); a value no item names, Flags 0, and a def whose items come at run
  time (stored as keys already) keep what they have. `test_enum_renamed_renumbered` covers renumbering,
  numbers that don't overlap, Flags, and an enum in a list and in a struct.
- **2, ids.** file-format.md gives the hash (FNV-1a 64 over a prefix and the name), which prefix applies
  where, a worked example per prefix, and an Int's two's complement; `test_file_format_doc` pins the
  examples with its own FNV.
- **3, `default`'s format constant.** `defdata::formatDefault` gives each kind's, by literal value; the
  writer leaves `default` out only when it equals it, and the reader fills it in. Pinned in
  `test_format_constants`. No file's bytes moved: every code default equals its format constant today.
- **4, tags 0xFF and 0xFE in named entries** are reserved in the document. `fields()` reads an 0xFF entry
  whose bytes are a kept field as that field, so going back from `fields()` to `bag()` and forward again
  loses nothing; `test_back_to_bag` pins the round trip, and the task-list bullet is gone. A read with
  migrators still keeps such an entry as an entry.
- **5.** `field_map.h` cites `kFirstClientTag`..`kLastClientTag` by name, not the PR. Once the pin moved to
  litestl `319ba7d` (master `ac492bf`), a `static_assert` ties `kEntryFieldTag` to that range.
- **6.** The document says a record may hold two top-level fields of one name, the later stands, and a
  writer writes its kept fields before its own.
- **7, KITS.** A known section damaged inside an intact frame drops only itself, with an issue; the other
  sections, kept ones included, stand. A kept section of a kind already kept is replaced by the later
  file's, the rule known kinds follow. The document says kept sections are never pruned and only a fresh
  load clears them, and that a layout byte other than 0 drops the chunk with an issue.
- **8, def data round trip:** stated as rules, not changed. `dynamic` means something only on ENUM and
  FLAGS; an empty `uiName` reads as the name. COLLECTION has a field-type row saying a field never is one.
- **9.** `kEveryPropAccess` and two `static_assert`s fail the build for a `PropAccess` flag without a bit in
  `kAccessBits`. The document says a reader drops an unknown bit and says so.
- **10 and 11, one check for read and write.** `detail::checkMigrators` refuses former names with migrators,
  and a lowest migrator at or above the registered version (which would never run), with
  FailedPrecondition naming the type and versions. `BlockReader::fields` and `BlockWriter::fields` both
  call it; the writer learns its subject through `PayloadAccess::setSubject`, as the reader does.
- **12.** `detail::UnreadAccess` is in the internal `lib/unread_access.h`; tests and the benchmark include
  it by name. No public conversion was needed.
- **Nits.** The orphaned comment in `file_kits.h` is gone; a test's comment and signature are on two lines.
- **Checked:** `UnreadFields` copied, moved and assigned over a non-empty one in live blocks, with
  `usersOf` and `auditRelations` (`test_lib_fields_unread`); `byField` for an attachment
  (`test_lib_read_fields_checks`). `FieldView::owner()` reaches a hook as null: no coredcc hook reads an
  owner through a view, `PropDynamicFn`'s comment no longer says "never null", and the test app's one
  hook that dereferenced its owner now checks.

| Item | Fault | Caught by |
|---|---|---|
| 1 | the chain given numbers again | `test_lib_fields_migrate` |
| 3 | the writer compares with the code default, and the format's QUAT default 0, 0, 0, 0 | `test_props_def_data` |
| 4 | `fields()` doesn't read 0xFF entries as kept fields | `test_lib_schema_walkthroughs` |
| 7 | a damaged known section drops the chunk again; a kept section stays first-file-wins | `test_lib_kits_chunk` |
| 10 | the writer doesn't call `checkMigrators` | `test_lib_fields_migrate` |
| 11 | `checkMigrators` lets a lowest migrator at or above the version pass | `test_lib_fields_migrate` |
