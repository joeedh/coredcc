# `coredcc.Object` with a schema

Status: plan, not built. Branch `object-schema`. Pressure test pending (the last section).

## Goal and non-goals

The owner, 2026-12-12: "Add a schema for coredcc.object don't worry about migration code for old files".

- **Goal:** `coredcc.Object` writes its payload as fields of a schema (`BlockWriter::fields`), as
  `coredcc.CustomProperties` does, and reads only that form.
- **"No migration code for old files" covers:** reading the old form at all. No reader for the two lists of
  named entries is kept. Every file saved before this change holds its objects in the old form, including
  `tests/fixtures/library_v1.cdcclib`. Such an object doesn't load as an object.
- **It doesn't cover, so these keep working in the new form:**
  - transform types of another version (`TransformModel::upgrade`, `ChannelEntries`, the TS `upgrade`);
  - objects whose transform type isn't registered (yet, or ever);
  - channels without names (numbered), and what a newer build wrote that this one doesn't know.
- **Old files must not crash, hang, or lose data:** their objects become placeholders that are kept and
  saved unchanged (design point 5).
- **Out of scope:** `coredcc.Scene`, `coredcc.GraphDef` and `coredcc.DriverList` keep their payloads.
  Nothing in `lib/` changes but one small addition to `UnreadFields` (design point 3).

## What exists

Read from the code at `d17f76e`, not from the earlier report.

- **Provider** (`scene/object.cc`, `ObjectProvider`): `serialize` calls `Object::write`; `deserialize` makes an
  `Object` and calls `Object::readFrom`; `assign` calls `Object::assign`; `duplicate` copies the `Object`.
  `kObjectPayload = 1`. No migrators.
- **The payload** (`scene/object_io.cc`, `Object::write`) is two `BlockWriter::entries` lists:
  1. The object's fields: first the unread ones (`unreadFields()`), then `transformType` (String, always),
     `transformVersion` (Int, when not 0), `flags` (Flags value, when not None), `locks` (String of channel
     names, when any), `parent` and `data` (a ref each, when the target isn't null).
  2. The channels: first the unread ones (`unread()`, when the object is of their type), then either one
     entry per channel def by its API name (`detail::appendChannels`; an Enum as its key) or, when the type
     isn't registered or the channel count differs from the type's, one Float entry per channel named `#0`,
     `#1`, and so on.
  - Named channels are written only when the type is registered, the object isn't pending, and the count
    matches (`named`). Locks are written as names (`detail::lockNames`) when named, else as `#i`.
- **Reading** (`Object::readFrom`): the six fields by name (`detail::isValueField`, `detail::takeRef`); the rest
  stays in `FileData::fields`. The type name is canonicalized (`canonicalTypeName`). If the type is
  registered at the stored version, channels start at its defaults and named entries are taken by
  `detail::takeChannel`; `#i` entries become the channels in order; everything else stays in
  `FileData::unread`. With no numbered channels and no usable type the object is **pending**: `unread` holds
  all of the file's channel entries.
- **In memory** (`scene/object.h`): `Object` holds `type_`, `locks_`, `file_` (`OwnCopy<FileData>`, a pointer),
  `flags`, `parent` and `data` (`OptRef`, kind OptStrong), `channels`, `rt_`, `typeName_`.
  `static_assert(sizeof(Object) <= 384)`. `FileData` holds `fields` and `unread` (`Vector<BlockEntry>`), `type`
  (the transform type the rest belongs to), `locks` (names this build doesn't know), `version`, `pending`,
  `upgradeFailed`. `dropFileData` frees it when it holds nothing.
- **Pending objects resolve** on `read()` (with `keepRefs`) and on `readObject` (`resolve()`):
  `Object::upgrade` copies the entries, runs `TransformModel::upgrade(from, ChannelEntries)` when the versions
  differ, then `detail::takeChannels`. A failed upgrade sets a sticky error once and leaves the object
  pending. `resolve()` returns true when the upgrade changed the refs of `unread()`.
- **Type changes:** `FileData::type` scopes `unread` and the locks to one transform type. After a change to
  another type they aren't written (`fileOfType()` is null) but are kept, so an undo back finds them.
  `assign` keeps them when the restored payload has no file data of its own.
- **`ChannelEntries`** (`scene/channel_entries.h`) is a view over a `Vector<BlockEntry>`: get, set, remove,
  rename by name. It is bound for scripts; `bind/ts/scene.ts` wraps it for `defineTransformType`'s `upgrade`.
- **Size today** (`node tools/bench.mjs objects` at `1a87688`, one run, 100,000 TRS objects): a payload is
  305 bytes; the file 36,432,440 bytes stored and 40,889,041 raw; save 561 ms, load 362 ms (medians); a
  loaded block holds 2,537 bytes of litestl heap; a snapshot's chunk is 369 bytes. The stand-in (fields of a
  schema): 127 bytes, 18,696,139 and 24,240,820, 499 ms, 377 ms, chunk 191 bytes.
- **The stand-in** (`tests/bench/bench_objects.cc`, from `8d2e46e`, ported to `UnreadFields` in `1a87688`)
  writes, through a `FieldView`, the six own fields (`transformType` String, `transformVersion` Int, `flags`
  Int, `locks` String, `parent` and `data` Optional pointers to `coredcc.SceneObject` and
  `coredcc.ObjectData`), then the TRS channel defs. Set only when set, channels always.
- **Hosts:** forgedcc names `coredcc.Object` as a type and as a pointer target in its own payloads
  (`kits/renderkit/src/{camera,look_at,slot}.cc`), and registers no transform type. It reads no object payload
  and has no library files. UberTopo names it only in a plan. Neither changes.

## The design

### 1. One layout per transform type and version, named in the schema's record type name

- **Layouts.** Every layout has the six own fields first, with the stand-in's defs (`flags` is an Int).
  Then:
  - **Typed:** the channel defs of transform type T at version v, by their API names. Record type name
    `coredcc.Object:<T>:<v>`: T as the Runtime's canonical name, v in decimal.
  - **Numbered:** one field `channels`, a List of Float. Record type name `coredcc.Object`.
- **Picking on read:** the provider reads `in.schema()->type().name()` before `in.fields`. The schema isn't a
  read, and every payload this design writes has a schema whose record name is the writing layout's, also
  with unread fields before it.
  - `coredcc.Object` → the numbered layout.
  - `coredcc.Object:<T>:<v>`: T is everything between the first and the last `:`. v is 1 to 10 digits below
    2^31. T is canonicalized as today. Then:
    - T registered at v → T's current layout (the fast path when the schema is this build's own).
    - Otherwise → a **stored layout** made from the payload's own defs (point 3).
  - Any other name → the read fails ("not an object payload this build knows"), so the object stays a
    placeholder with its payload.
  - The `transformType` field must name the same canonical type as the record name; otherwise the read
    fails the same way.
- **Writing:** typed when the type is registered, the object isn't pending, and the channel count matches;
  numbered otherwise (today's `named` rule). Also numbered when T's typed layout can't be made: a channel
  named like one of the six own fields (`FieldLayout::make` refuses two defs of one name), or a record name
  past 1,024 bytes.
- **Where layouts live:** a Runtime extension `ObjectLayouts` (`scene/object_layouts.{h,cc}`): T's current
  layout by `TypeId`, made on first use; the numbered layout; stored layouts held weakly by schema; and the
  decision per schema met, so a load of 100,000 objects of one file decides once (payloads of one file share
  their `PayloadSchema` objects).
- **Why:**
  - Size: the names and defs are in `SCHM` once per type and version; the payload is the stand-in's.
  - Without the scene kit, `readFields` shows `transformType` and every channel by name, kind and value.
  - A transform type that registers later needs nothing new: its objects were read through stored layouts
    and resolve as today.
  - The version is in the record name because the reader must pick a layout before it reads any field.
    `transformType` and `transformVersion` stay fields too: the stand-in has them, the numbered layout needs
    them, and a placeholder panel shows them.
- **Rejected:**
  - Channels as one List of Float in a single layout: it loses the names, which `upgrade` and a reader
    without the kit need.
  - Channels as one nested StructValue field: no collision with own names, but a struct value per object to
    make and coerce on every save and load, against a bar of "no slower".
  - Picking by the first field's value: `in.fields` is the payload's only read, so nothing can be read
    before the layout is chosen.
  - `flags` as a Flags def with items: `coerceFlags` refuses bits no item names, so a newer build's flag
    would go unread and then be overwritten by this build's own `flags` field. An Int keeps every bit, as
    today.

### 2. The two unread lists stay two

- **`unreadFields()`** becomes `const UnreadFields &` (it was a span of `BlockEntry`; `UnreadFields` has
  `size`, `empty`, `[]` and iteration, so callers compile). It holds every field the read's layout didn't
  take, kept whole with its rows and their kinds, and lib writes each back as it was. It belongs to the
  object, not to a transform type.
  - With the typed layout this includes channel fields whose value the current def refuses. Today those
    were in `unread()` and so tied to the type. Now they survive a type change and are written under the
    new type's layout. That is safe: they come first, and a field of the same name from this build's layout
    comes later and wins on read.
- **`unread()`** stays `std::span<const BlockEntry>`, tied to `FileData::type`, and holds plain decoded
  values (no unknown tags):
  - while pending: the file's channels, by name, waiting for the type or an upgrade;
  - after a resolve: what the upgrade, or a by-name read, left that no channel takes.
- **Writing:**
  - The typed and numbered layouts get `fields` combined with `unread()` (while the object is of that type)
    through a new `UnreadFields::withPlain(std::span<const BlockEntry>)`. It returns a copy followed by the
    given entries, and refuses (InvalidArgument) an entry with a nonzero `unknownTag`. lib already writes a
    plain entry as a field typed from its value; that is what a provider's first save after moving from
    `bag()` does. Refusing tags keeps `UnreadFields`' rule that no provider can make a kept field.
  - A pending object writes its channels through the stored layout (point 3), with `fields` as the unread.
- **Rejected:** one `UnreadFields` for both, because a pending object's channels must be values that
  `ChannelEntries` can read, and type changes and undo need them scoped to a type. Also rejected: keeping
  pending channels as kept fields and decoding them at resolve, which needs a lib decoder for kept bytes;
  the stored layout reads them as values directly.

### 3. Missing types, other versions, and upgrades

- **Stored layout:** made from the payload's own schema: `fieldDefs(rt, schema)` (`lib/read_fields.h`), then
  `FieldLayout::make(rt, recordName, defs, data, names)` with each field's def data, so meta and field types
  come out as stored. It takes:
  - the six own fields, if their stored defs are of the kinds this build writes;
  - every other field that has a def and holds no pointer, the last of a name winning.
  - Fields without a def, earlier fields of a repeated name, and pointer-holding fields other than `parent`
    and `data` go to `unreadFields()`. They keep their rows and row kinds, which a view would lose (a
    `FieldView::set` gets a value, not a row kind).
  - It is charged to the load like `DefSets::setCost`. A stored layout that can't be made fails the read,
    and the object stays a placeholder with its payload.
  - With all fields taken and no repeated names, the stored layout's schema equals the payload's, so a
    pending object written back gives the bytes it was read from.
- **What the object holds:** `pending`, the stored layout (a `shared_ptr` in `FileData`, shared by copies;
  layouts are immutable), and in `unread()` one entry per channel field, by name. A static Enum is decoded by
  its stored def and turned into its key, as `appendChannels` does today. So `ChannelEntries` and every
  upgrade see the same shapes as before: Bool, Int, Float, vectors and Quat as values, Enum as a key String.
- **Resolve and upgrade:** unchanged. `Object::upgrade` runs `TransformModel::upgrade` on a copy of the
  entries, then `detail::takeChannels` with today's rules. On success the stored layout is dropped, and the
  leftovers stay in `unread()` and are written through `withPlain`.
  - In the new form no entry in `unread()` holds a reference (channel kinds hold none, and pointer fields
    go to `unreadFields()`), so `resolve()` returns false. Its signature stays.
- **Never registered, or a newer version than this build's:** the object stays pending and is written back
  through its stored layout, as today.
- **Hand-made payloads** use the typed layout's record name with defs that differ from this build's. They are
  read by the current layout (`matchFields`) when the version matches, and by a stored layout otherwise.
- **Values the current defs take differently from today:** with the typed layout a channel's value is coerced
  by its def and checked by `keptValue`, not by `detail::takeChannel`. The view keeps today's bound of
  ±2^53 for Int and Enum channels. The other differences only occur when a channel changed its kind without
  a version bump:
  - a scalar now fills a vector channel (coercion broadcasts it);
  - an Int 0 or 1 is taken by a Bool channel;
  - an Int past 2^53 that a double holds exactly is taken by a Float channel.
  - Accepted and documented. A type that changes a channel's kind should raise its version.
- **Rejected:** reading other versions through the current layout and upgrading from `unreadFields()`. Renamed
  channels would then land in kept bytes that nothing in `scene/` can decode.

### 4. Numbered channels

- **The form:** the numbered layout's field `channels`, a List of Float, in channel order. `#0` and so on
  can't be field names: a def's API name must be an identifier (`props/def.cc`).
- **Locks** of a numbered object stay `#i` names in the `locks` String, as today.
- **Reading:** a non-empty list becomes the channels (not pending), as `#i` entries do today. An empty or
  absent list with no usable type makes the object pending with no entries (today's "no channels at all,
  until the type is there"). When the type registers, the channels resolve to its defaults or its upgrade.

### 5. Files in the old form: placeholders, kept and saved unchanged

- **Payload version 2** (`kObjectPayload`). The provider's `deserialize` and `assign` fail when
  `in.version() < 2`, before reading anything, with: "'coredcc.Object' payload of version 1: this object was
  saved before objects had a schema, and this build doesn't read that form. It is kept and saved
  unchanged." A version-2 payload without a schema fails as damaged.
- **What happens:** the load goes on. Each such object stays a `MissingType` placeholder holding its payload,
  with that issue in the `LoadReport` (`LibraryFiller::fill`). It is a GC root, isn't in the scene's
  evaluation, isn't on the datapath, and isn't editable. Its attachments load or stay opaque as for any
  placeholder. References to it (a scene's collection, children's `parent`) point at a block that isn't Live.
- **What a user sees:** the file opens with one issue per old object, and those objects are missing from
  the viewport and the outliner. `listPlaceholders` lists them with type `coredcc.Object`. `readFields`
  answers Unsupported (named entries).
- **What a save writes:** those payloads byte for byte (version 1, no schema), beside new objects in the new
  form. A file holding only old objects and no other schema keeps `minReader` 1.
- **Why:** it needs no lib change, loses nothing, and keeps the rest of the file usable. Failing the whole
  load would need a new lib path and would lock the user out of the file's other blocks.

### 6. `minReader` and other builds

- **Every file with a new-form object has a schema, so it is format 2 with `minReader` 2.**
- **A build before F1** refuses the file: Unsupported, "the library section needs a newer build (format 2)".
  Today only custom properties do that.
- **A build from F1 up to this change** registers `coredcc.Object` with payload version 1. It keeps each new
  object as a placeholder ("written by a newer version of its type") and saves it unchanged. Its scenes
  show no objects. Once saved there, the file still opens here.

### 7. The fixture and the tests

- **`library_v1.cdcclib` stays as it is.** It is the only version-1 file, so it keeps testing version-1
  framing for scenes, bags, attachments, placeholders and extension fields. Its four objects are now
  expected as placeholders.
  - `checkFixture` takes whether objects are Live. From the fixture: `missingType` 5 (with `Lost`), issues 6,
    the four objects placeholders with the old-form issue, the scene's cells still naming them, `Lost`'s
    reference to `Root`, and `fixture.Tag` on `Child`.
  - `test_save_and_load_again`: unchanged. The save is still the fixture with version 2 and `minReader` 1.
  - `test_generator`: the generator now writes new-form objects, so the expectation becomes version 2 with
    `minReader` 2 and Live objects.
  - `tests/fixtures/README.md` says so.
- **`tests/scene/io_doc.h`:** `Fields` writes a new-form payload, with a typed or numbered record name, the
  given own fields, channels and extra fields (defs of "a newer build", including a field of a type this
  build can't read, from the lib schema fixtures). `readInto` stays. `hasEntry` (in `test_scene_formats.cc`)
  reads the fields a written payload sets through `readPayloadFields`.
- **Rewritten for the new form, with their purpose kept:**
  - `test_scene_formats`:
    - `testObjectFields`: odd fields of a newer build, names twice, refused values, and references in kept
      fields; they round-trip, are duplicated and saved.
    - `testOldNullPointerField` becomes "a `parent` pointer with no parts is not set and not unread".
    - `testLittleOfAFile` (numbered via `channels`).
    - `testWriteDropsWaitingRefs` and `testResolveRewritesRefs` become "a pointer field in a pending
      payload is kept in `unreadFields()`, survives `writeChannels` and a resolve, and `resolve()` returns
      false".
    - The 3,000-entry part of `testLoadCost` becomes 3,000 unread fields.
  - `test_scene_io`:
    - `testOtherVersion`: refused values move from `unread()` to `unreadFields()`; the part made by hand
      takes point 3's coercion rules.
    - `testUnread`: counts move to `unreadFields()`. Kept references now survive a change to the matrix
      type, the documented change in point 2.
    - `testHostile`: fuzzes new-form payloads. Its last part, an old-form payload, still fails and leaves no
      name.
  - `test_drive_assign` `testObject`: `objectOfType` writes the new form; same expectations.
- **Expected to pass unchanged** (made by this build, compared with themselves):
  - `test_scene_formats`: `testVersions`, `testFailedUpgrade`, `testEntries`, `testSceneFields`.
  - `test_scene_io`: `testMissingType`, `testNumbers`, `testTypeAlias`, `testRoundTrip`, `testDuplicate`,
    `testAppend`, `testMemory`, `testAliases` (a Scene payload; the earlier report listed it by mistake).
  - `test_scene_locks` `testFiles`, `test_bind_scene_bulk`'s upgrade, and `tests/wasm/scene.test.ts`.
  - They depend on claims 15 and 18 below.
- **Deleted:** none outright. Every test of the old form either becomes the new form's equivalent or keeps
  checking that the old form is refused.
- **New** (`tests/scene/test_scene_object_schema.cc`, since `test_scene_formats.cc` is 29 KB):
  - record names, hostile: a bad prefix, no version, leading zeros past 10 digits, 2^31, a type that
    disagrees with the field;
  - an old-form object in a file: a placeholder with the issue, saved unchanged, `minReader` unchanged;
  - a transform type whose channel is named `flags`: written numbered, read back;
  - a pending object saved by a build without its type equals the file byte for byte, also with a newer
    build's extra fields;
  - a Runtime without `registerSceneTypes` lists an object's fields by name through `readFields`;
  - a file of objects has `minReader` 2;
  - snapshot, undo, duplicate and append of typed, numbered and pending objects.
  - `UnreadFields::withPlain` gets its tests in `tests/lib/test_fields_unread.cc`.

### 8. Pointers, locks, custom properties, attachments

- **`parent` and `data`** are Optional pointer defs targeting `coredcc.SceneObject` and `coredcc.ObjectData`.
  The view writes each pointer's `type` as the def's target, so that part is left out of the bytes, and a
  reader accepts it whatever the target block's own struct is (pointer coercion compares only the stored
  type with the target).
  - Cells keep kind OptStrong (`OptRef`); a `FieldView`'s cells give the rows' kinds; a read sets the
    target and the cell keeps its kind, as `takeRef` does.
- **A target a save nulled** reads as not set, so null, as today.
- **A target missing from the file:** an OptStrong row, so the load makes a `MissingBlock` placeholder for
  it, as today.
- **Append, duplicate, snapshot restore:**
  - Append reads through `deserialize`.
  - Duplicate copies the `Object` (`OwnCopy` copies `FileData`; the stored layout is shared).
  - Restore goes through `assign` with a payload this build wrote, so always the new form. The rule that
    keeps another type's file data for an undo stays as it is.
- **Locks:** the `locks` String of names, as today.
- **Custom properties and other attachments** are payloads of their own and don't change.

### 9. Stack and size

- **`Object` doesn't grow:** the new members are in `FileData`, behind a pointer. `FileData::fields` becomes
  an `UnreadFields`, which is one `Vector<BlockEntry>` as before. `FileData` gains a `shared_ptr` (16 bytes),
  only in objects that have file data. A TRS object loaded with nothing unread has none, as today.
- **No growth** of `PropertyDef`, `PropertyBag` or `Context`, and no change to resolver or executor frames:
  nothing on the datapath or command path changes.
- **The new read and write keep no `PropertyDef` on the stack.** The view gets values already coerced, and
  lib allocates a resolved def only for dynamic defs; there are none here.
- **`ObjectLayouts`** holds one layout per transform type used, and stored layouts only while a payload or
  object holds their schema.

### 10. Other block types

- Out of scope. `coredcc.Scene`, `coredcc.GraphDef` and `coredcc.DriverList` keep their payloads.

## Stages

Each stage passes `node tools/gate.mjs pre-commit` and is committed alone.

| Stage | What | What its tests prove |
|---|---|---|
| S1 | `UnreadFields::withPlain` in lib | Plain entries are written as fields typed from their values and read back. An entry of tag 0xFF or another tag is refused. A copy keeps the original's references. |
| S2 | `ObjectLayouts`: typed and numbered layouts, record names (making and parsing), stored layouts by schema with load charges. Not used by `Object` yet. | Layouts for TRS and `io.type` are made. A channel named `flags` makes no typed layout. Hostile names are refused. A stored layout of a schema equals that schema byte for byte. |
| S3 | `Object::write`, `readFrom` and `assign` in the new form, for every case in points 1 to 4 and 8. Payload version 2. The old reader stays for version 1 only, as scaffolding to delete in S4. `unreadFields()` returns `UnreadFields`. | The tests that save with this build and load again pass unchanged, upgrades included. Payload checks (`hasEntry`, `testObjectFields`, `testOtherVersion`, `testUnread`) are rewritten. Pending objects write back the bytes they were read from. |
| S4 | Delete the old reader. A version-1 payload fails (point 5). `Fields`, `objectOfType` and the other hand-made payloads become the new form. `test_library_v1` expects placeholders. The new test file. | Old objects are placeholders that are kept and saved unchanged. The fixture's save is still byte-equal. Hostile payloads and record names are handled. A reader without the scene kit sees an object's fields. |
| S5 | Measurements (below) and docs: `docs/schemas.md` (coredcc's own types, known open points), `docs/implementation-tasklist.md`, `tests/fixtures/README.md`, `docs/debugging.md` if anything bit. The bench's titles name the new form. | The bars below. |

## What to measure

`node tools/bench.mjs objects`, three runs before (at this plan's commit) and three after S4, on an idle
machine. The bench's first column is the real `coredcc.Object`, its second the stand-in, unchanged.

| Row | Today (one run at `1a87688`) | Stand-in | Bar after |
|---|---|---|---|
| File, stored | 36,432,440 | 18,696,139 | at most 110% of the stand-in |
| File, raw | 40,889,041 | 24,240,820 | at most 110% of the stand-in |
| One payload, mean | 305 | 127 | at most 140 bytes |
| Save, median | 561 ms | 499 ms | no slower than today |
| Load, median | 362 ms | 377 ms | no slower than today |
| litestl heap a loaded block holds | 2,537 | (not comparable) | at most today's + 2% |
| `BlockSnapshot::byteSize`, one object | 6,072 | 5,910 | no larger than today |
| Snapshot chunk, mean of 1,000 | 369 | 191 | at most 110% of the stand-in |
| `sizeof(Object)` | (print it) | | unchanged |

- **"No slower"** means the median of the three runs' medians is not above today's by more than today's own
  range across its three runs.
- **Also reported, without a bar:** a load of the same file by a Runtime without the TRS type (all pending),
  and its save, against today's.

## Claims this plan depends on

Each is stated so it can be shown false. Paths are under `source/coredcc/` unless they say otherwise.

1. `BlockReader::schema()` and `BlockReader::fieldDefs()` (`lib/block_io.h`) can be called before
   `BlockReader::fields` without counting as a read of the payload, so `fields` can still be its only read.
2. A payload written by `BlockWriter::fields` with unread fields has a schema whose record type name is the
   layout's `typeName()` (`schemaWithUnread`, `lib/field_map/types.cc`).
3. litestl accepts a record type name of 1 to 1,024 bytes with any bytes but NUL, `:` included, and
   `RecordType::name()` returns it as written (`extern/litestl/io/record.h`).
4. A payload whose schema bytes equal the layout's is read by index; any other goes through `matchFields`,
   with values coerced by the layout's defs in both cases (`lib/block_fields.cc`).
5. Payloads loaded from one file share one `PayloadSchema` object per distinct schema, so a decision kept per
   schema pointer is made once per schema per load.
6. A def's API name must be an identifier (`props/def.cc`, the "must be an identifier" check), so `#0` can't
   be a field of a layout.
7. `FieldLayout::make` refuses two defs of one name (InvalidArgument), and a transform type can register a
   channel named `flags`, `locks`, `parent`, `data`, `transformType` or `transformVersion`
   (`TransformRegistry::checkInfo` doesn't refuse it).
8. Channel defs are only Bool, Int, Float, Vec2 to Vec4, Enum and Quat, never dynamic
   (`TransformTypeInfo::channels`, `scene/transform_registry.cc` `checkDef`). Each maps to a field type
   (`lib/field_map.h`), and none holds a pointer.
9. `TransformRegistry::add` never replaces a registered type, and nothing removes one, so a layout kept per
   `TypeId` stays valid for the Runtime's life.
10. A transform type's version is below 2^31 (`checkInfo` refuses larger; `testVersions`' "large" case), so
    10 decimal digits always hold it.
11. `coerce` for a Pointer def compares only the value's `StableRef::type` with the def's target, and never
    looks the block up (`props/def.cc`), so writing `type` as the def's target reads back whatever the
    block's struct is.
12. A pointer whose `type` equals the def's target is written with that part left out (`docs/schemas.md`,
    "A pointer's type is left out"), so `parent` and `data` cost no type bytes.
13. `FieldView::set` gets values already coerced and checked by `detail::keptValue` (`ViewTarget::take`), and
    a false return sends the field to unread.
14. `coerce` plus `keptValue` take values that `detail::takeChannel` refuses only in these cases: a Float or
    Int scalar into a vector or Quat channel; an Int 0 or 1 into a Bool channel; a whole Float past 2^53 into
    an Int channel (re-refused by the view); an Int past 2^53 that a double holds exactly into a Float
    channel.
15. When a provider's `deserialize` returns an error during a load, the block stays a `MissingType`
    placeholder holding its payload, the error is an issue in the `LoadReport` (`LibraryFiller::fill`,
    `lib/io/fill.cc`), and a save writes that payload back byte for byte.
16. `LibraryFiller::fillAttachments` runs for every record, placeholders included (`lib/io/load.cc`), so
    `fixture.Tag` still loads onto the placeholder `Child`, and a save of the fixture still writes it in
    place.
17. A file whose blocks carry no schema keeps `minReader` 1 and is a version-1 file's bytes but for the
    version and checksum (`lib/io/format.h`, `docs/schemas.md` "Versions"), so `test_save_and_load_again`
    holds with the four objects as placeholders.
18. `fieldDefs(rt, schema)` gives each field's def and data, and `FieldLayout::make(rt, name, defs, data,
    names)` gives back the same field types and meta byte for byte, for the six own fields' defs and every
    channel def kind of claim 8. So a stored layout's schema equals the payload's schema when every field has
    a def, no name repeats and no other field holds a pointer.
19. `LibraryFiller::why` refuses only payloads newer than the registered version, so a build from F1 up to
    this change keeps version-2 objects as placeholders and saves them unchanged. A build before F1 refuses
    any file with `minReader` 2.
20. `BlockReader::fields` on a payload without a schema reads named entries as `bag()` would, which for the
    old two-list form would read only the first list and leave bytes over. So the provider must refuse
    version 1 before calling it. No build wrote a version-2 object without a schema, and no build wrote a
    version-1 object with one.
21. A static Enum field read through its own def gives the item's number, and the def's `EnumMeta` turns it
    back into the key, so pending entries have the shapes `ChannelEntries` users expect (`appendChannels`'
    shapes).
22. `ChannelEntries` works on any `Vector<BlockEntry>` of plain values (`scene/channel_entries.h`,
    `scene/object_io.cc`), so `TransformModel::upgrade`, its binding and the TS wrapper need no change.
23. `BlockWriter::fields` writes an `UnreadFields` entry with tag 0 and a defined value as a field typed from
    its value, or under `kEntryFieldTag` when no type fits (`lib/field_map/types.cc`), and its `refs` as rows.
    So `withPlain`, which refuses nonzero tags, can't make an entry a save takes for a kept field.
24. `Object` keeps `FileData` behind `detail::OwnCopy` (a `unique_ptr`), so adding to `FileData` doesn't
    change `sizeof(Object)`. `UnreadFields` is the same size as `Vector<BlockEntry>`.
25. Saves and snapshot writes run on one thread per Runtime, and `serialize` may change a Runtime extension
    (custom properties' `DefSets::wrote` already does, `scene/custom/io.cc`). So a layout made lazily in the
    const `Object::write` is safe.
26. A stored layout's cost can be charged before it is made through `BlockReader::charge`, as
    `DefSets::readSet` does, so a hostile file of many distinct schemas is bounded by `LoadLimits`.
27. `ObjectProvider::duplicate` copies the `Object` with its copy constructor, `OwnCopy` copies `FileData`,
    and a copied `UnreadFields` reports the same references, which `forEachRef` visits for both copies.
28. Snapshot restore (`assignPayload`) goes through `ObjectProvider::assign` with a payload `writePayload`
    made in this build, never one from a file.
29. `OptRef`'s cells are `RefKind::OptStrong`, `isStrong(OptStrong)` is true (`lib/block.h`), and a load makes
    `MissingBlock` placeholders for strong references whose target isn't in the file, the same for either
    payload form.
30. The stand-in's fields and set-rules are what the real object writes for a TRS object, so the real
    payload's mean is within a few bytes of 127. The only differences are the record name, which is in
    `SCHM` once, and the `channels` defs' meta, which is the same defs.
31. `canonicalTypeName(rt, TypeNameKind::Transform, name)` maps an alias to its current name, so a record
    name written under an alias picks the current type's layout through `matchFields`.
32. forgedcc and UberTopo read and write no `coredcc.Object` payload, register no transform type, and ship no
    library file; neither compares saved bytes of objects (`kits/renderkit/src/`, `tests/` in forgedcc).
33. No test outside `tests/lib/test_library_v1.cc`, `tests/scene/test_scene_formats.cc`,
    `tests/scene/test_scene_io.cc`, `tests/scene/test_scene_locks.cc`, `tests/drive/test_drive_assign.cc`
    and `tests/scene/io_doc.h` builds an object payload by hand or reads one's entries. No file in the
    repository (tests, `apps/testapp`, `tests/wasm`) holds saved object bytes but `library_v1.cdcclib`.
34. `LoadReport::missingType` counts `MissingType` placeholders of any type, registered or not
    (`countPlaceholders`), so the fixture's count becomes 5.
35. A read through the current or stored layout of 100,000 TRS objects costs no more than the stand-in's
    load: one layout decision per schema, the same `FieldView` work, plus today's own per-object cost
    (`setTransformType`'s `registerId`, `canonicalTypeName`).
36. `Object::assign` with a payload the provider refuses changes nothing in the object (it reads into a fresh
    `Object` first).

## Open questions for the owner

1. **Old objects: placeholders or a refused load?** The plan keeps each old object as a placeholder, with an
   issue, missing from the scene, and saved unchanged. The rest of the file works. The other choice is to
   refuse the whole file with one message, which needs a new lib path. **Recommendation: placeholders.**
2. **Transform types with a channel named like an object field** (`flags`, `locks`, `parent`, `data`,
   `transformType`, `transformVersion`): the plan writes their objects with numbered channels, which keeps
   the values and loses the names in files. The other choice is to refuse such channel names when the type
   registers. No type in coredcc, forgedcc or the tests has one. **Recommendation: numbered**, since it
   breaks no host.

## Pressure test

(To be filled in after the falsification.)
