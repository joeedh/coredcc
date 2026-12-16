# `coredcc.Object` with a schema

Status: done (`a72eae1`, 2026-12-12), after a pressure test and six reviews; the results and each review are in the last sections.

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
- **Changes to lib:** two small additions, `UnreadFields::withPlain` (point 2) and
  `FieldView::takesStored` (point 3). Nothing else in `lib/` changes.

## What exists

Read from the code at `d17f76e`.

- **Provider** (`scene/object.cc`, `ObjectProvider`): `serialize` calls `Object::write`; `deserialize` makes an
  `Object` and calls `Object::readFrom`; `assign` calls `Object::assign`; `duplicate` copies the `Object`.
  `kObjectPayload = 1`. No migrators.
- **The payload** (`scene/object_io.cc`, `Object::write`) is two `BlockWriter::entries` lists:
  1. The object's fields: first the unread ones (`unreadFields()`), then `transformType` (String, always),
     `transformVersion` (Int, when not 0), `flags` (a Flags value of 32 bits, when not None), `locks` (String
     of channel names, when any), `parent` and `data` (a ref each, when the target isn't null).
  2. The channels: first the unread ones (`unread()`, when the object is of their type), then either one
     entry per channel def by its API name (`detail::appendChannels`; an Enum as its key) or, when the type
     isn't registered or the channel count differs from the type's, one Float entry per channel named `#0`,
     `#1`, and so on.
  - Named channels are written only when the type is registered, the object isn't pending, and the count
    matches (`named`). Locks are written as names (`detail::lockNames`) when named, else as `#i`.
- **Reading** (`Object::readFrom`): the six fields by name; the rest stays in `FileData::fields`. The type name
  is canonicalized (`canonicalTypeName`). If the type is registered at the stored version, channels start at
  its defaults and named entries are taken by `detail::takeChannel`; `#i` entries become the channels in
  order; everything else stays in `FileData::unread`. With no numbered channels and no usable type the object
  is **pending**: `unread` holds all of the file's channel entries.
- **`detail::takeChannel`'s rule** (`scene/channel_io.cc`, `take`): a value of the def's own value type is
  taken as it is (NaN, infinities, −0.0 and values outside the def's range included); an Int channel also
  takes a whole Float up to 2^53; a Float channel an Int up to 2^53; an Enum channel only a String naming one
  of its keys. Nothing else.
- **In memory** (`scene/object.h`): `Object` holds `type_`, `locks_`, `file_` (`OwnCopy<FileData>`, a pointer),
  `flags`, `parent` and `data` (`OptRef`, kind OptStrong), `channels`, `rt_`, `typeName_`.
  `static_assert(sizeof(Object) <= 384)`. `FileData` holds `fields` and `unread` (`Vector<BlockEntry>`), `type`,
  `locks` (names this build doesn't know), `version`, `pending`, `upgradeFailed`.
- **Pending objects resolve** on `read()` (with `keepRefs`) and on `readObject` (`resolve()`):
  `Object::upgrade` copies the entries, runs `TransformModel::upgrade(from, ChannelEntries)` when the versions
  differ, then `detail::takeChannels`. A failed upgrade sets a sticky error once and leaves the object
  pending.
- **Type changes:** `FileData::type` scopes `unread` and the locks to one transform type. After a change to
  another type they aren't written but are kept, so an undo back finds them.
- **`ChannelEntries`** (`scene/channel_entries.h`) is a view over a `Vector<BlockEntry>`. It is bound for
  scripts; `bind/ts/scene.ts` wraps it for `defineTransformType`'s `upgrade`.
- **Every built-in transform type is version 0.**
- **Measured** (`node tools/bench.mjs objects`, 100,000 TRS objects): a payload is 305 bytes; the file
  36,432,440 bytes stored and 40,889,041 raw; save 561 ms; load about 359 ms (358.4 to 359.2 over three runs
  by the pressure test); a loaded block holds 2,537 bytes of litestl heap; a snapshot's chunk is 369 bytes.
  The stand-in: 127 bytes, 18,696,139 and 24,240,820, save 499 ms, load 371.8 to 374.8 ms (+4%), chunk 191.
- **The stand-in** (`tests/bench/bench_objects.cc`, from `8d2e46e`, ported to `UnreadFields` in `1a87688`)
  writes the six own fields (`transformType` String, `transformVersion` Int, `flags` Int, `locks` String,
  `parent` and `data` Optional pointers to `coredcc.SceneObject` and `coredcc.ObjectData`), then the TRS
  channel defs, through a `FieldView`.
- **Hosts:** forgedcc names `coredcc.Object` as a type and as a pointer target in its own payloads, and
  registers no transform type. It reads no object payload and has no library files. UberTopo names it only in
  a plan. Neither changes.

## The design

### 1. One layout per transform type and version, named in the schema's record type name

- **Layouts.** Every layout has the six own fields first, with the stand-in's defs. Then:
  - **Typed:** the channel defs of transform type T at version v, by their API names, with their own ranges
    and UI names. Record type name `coredcc.Object:<T>:<v>`: T as the Runtime's canonical name, v in decimal
    without leading zeros (`0` for version 0, which every built-in type has).
  - **Numbered:** one field `channels`, a List of Float. Record type name `coredcc.Object`.
- **The record name is the truth.** A typed payload's `transformType` field must name the same type
  (canonicalized) and its `transformVersion` field the same version (absent means 0). If either differs the
  read fails ("an object payload whose fields disagree with its schema's name") and the object stays a
  placeholder with its payload. In a numbered payload the two fields are the only source.
- **Parsing:** the name must start with `coredcc.Object:`. The version is the digits after the last `:`: `0`,
  or 1 to 10 digits without a leading zero, below 2^31. The type is everything between, non-empty, and may
  itself hold `:` and `.` (`TransformRegistry::checkInfo` allows both). Anything else fails the read as "not an
  object payload this build knows".
- **Writing:** typed when the type is registered, the object isn't pending, and the channel count matches;
  numbered otherwise (today's `named` rule). Also numbered when T's typed layout can't be made:
  - a channel named like one of the six own fields (`FieldLayout::make` refuses two defs of one name; the
    owner chose this, 2026-12-12);
  - a record name past litestl's 1,024 bytes, so a type name of more than about 990 bytes.
- **`flags`** is an Int, and keeps 32 bits as today (`ObjectFlags(uint32_t(...))`): the view refuses a value
  outside 0 to 2^32 − 1, which then stays in `unreadFields()`.
- **Where layouts live:** a Runtime extension `ObjectLayouts` (`scene/object_layouts.{h,cc}`): T's current
  typed layout by `TypeId`, made on first use; the numbered layout; and a read plan per schema met (point 3).
- **Rejected:**
  - Channels as one List of Float in a single layout: it loses the names, which `upgrade` and a reader without
    the kit need.
  - Channels as one nested StructValue field: a struct value per object to make on every save and load.
  - Picking by a field's value: `in.fields` is the payload's only read, so the layout must be chosen first.
  - `flags` as a Flags def: `coerceFlags` refuses bits no item names, so a newer build's flag would be lost.

### 2. The two unread lists stay two

- **`unreadFields()`** becomes `const UnreadFields &` (callers compile: it has `size`, `empty`, `[]` and
  iteration). It holds the fields the read layout (point 3) doesn't take, kept whole with their rows and row
  kinds: fields without a def, of a later litestl type, holding a named entry, holding a pointer (other than
  `parent` and `data`), earlier fields of a repeated name, and own fields whose value the own def refuses.
  It belongs to the object and survives type changes.
- **`unread()`** stays `std::span<const BlockEntry>` of plain values, tied to `FileData::type`:
  - while pending: the file's channel values, by name, waiting for the type or an upgrade;
  - otherwise: channel values that `takeChannel`'s rule refused, and what an upgrade left.
- **Every field of the read layout other than the six own fields counts as a channel.** A future build that
  adds an object-level field must raise `kObjectPayload`, so older builds keep its objects as placeholders
  rather than scope the field to a transform type. `docs/schemas.md` says so.
- **Writing:** the unread are `unreadFields()`, then `unread()` (while the object is of that type), combined
  by a new `UnreadFields::withPlain(std::span<const BlockEntry>)`. It returns a copy followed by the plain
  entries, and refuses (InvalidArgument) an entry with a nonzero `unknownTag`, so no provider can make a kept
  field. lib writes a plain entry as a field typed from its value, with no meta.
  - So after a save and a load, a refused value or an upgrade's leftover is a field without a def, and is in
    `unreadFields()`. It is kept and written back; a later upgrade doesn't see it. Accepted: this only
    happens after a channel changed kind without a version bump, or an upgrade left a value no channel takes.

### 3. Reading: one rule, whether the type is there or not

- **The read layout** of a typed payload is chosen per schema:
  - the current typed layout of T at v, when the payload's schema has the same bytes (this build's own
    payloads without unread fields: the fast path);
  - otherwise a **stored layout** made from the schema itself: `fieldDefs(rt, schema)` (`lib/read_fields.h`),
    then `FieldLayout::make(rt, recordName, defs, data, names)`, with `data[i]` from `defValueFromBytes` where
    a def had parts this build ignored. It takes the six own fields (if their stored defs are of the kinds
    this build writes), and every other field that has a def, isn't `isLaterType` or `isNamedEntry`, holds no
    pointer, and is the last of its name. Its cost is charged to the load (`DefSets::setCost`'s formula). A
    stored layout that can't be made fails the read; the object stays a placeholder.
- **Channel values are taken as stored, never coerced.** A new `FieldView::takesStored(int i)` (default
  false) tells lib to give field i's value to `set` as `readValue` decoded it by its field type, without
  `coerce` and `keptValue`. The object's view answers true for every field but the six own ones. So NaN
  (with its payload bits), infinities, −0.0 and values outside a def's range read back exactly as written,
  and the layouts keep the channel defs' ranges for readers without the kit.
- **What the view does with a channel value**, in field order:
  - **T is registered at v:** the channels start at T's defaults; `takeChannel`'s rule decides. That rule
    gains one case: an Enum value is taken when it is one of the def's item values (lib already matched it
    by key). A value the rule refuses goes to `unread()`.
  - **Otherwise (pending):** the value goes to `unread()`, an Enum as its key (by the stored def's items),
    the shapes `ChannelEntries` users have always seen.
  - **Resolve** (the type registers later, or the version differs): `TransformModel::upgrade` on a copy of
    `unread()`, then `detail::takeChannels`: the same rule on the same values. So a file read with the type
    registered before the load and after it gives the same channels and the same two lists (a test).
- **Numbered payloads** take `channels` as stored too: every item a Float, or an Int up to 2^53. Any other
  item refuses the whole field into `unreadFields()`.
- **Never registered, or newer than this build's version:** the object stays pending and is written back
  through its stored layout with `unreadFields()` before it.
  - Nothing is lost. The bytes are the same when every field is in the stored layout, which is always the
    case for a payload this build wrote without unread fields. Otherwise fields the stored layout doesn't take
    move to the front.
- **The read plan cache.** `ObjectLayouts` keeps, per schema, the decision (typed or numbered, T, v, the read
  layout, the own fields' indices, and T's channel index per field when T is registered at v):
  - keyed by the schema's address, with a `weak_ptr` to the schema checked on every lookup, so a reused
    address never finds a stale plan; nothing in the table holds a schema strongly;
  - swept of expired entries whenever it doubles past 64, so it holds at most twice the live schemas plus 64;
  - a pending object holds its stored layout (a `shared_ptr` in `FileData`), never the payload's schema.
- **Rejected:** reading through the current layout with coercion and upgrading from `unreadFields()`. It
  refused NaN and clamped out-of-range values, and it put refused values in different lists depending on
  when the type registered (the pressure test).

### 4. Numbered channels

- **The form:** the numbered layout's field `channels`, a List of Float, in channel order. `#0` can't be a
  field name: a def's API name must be an identifier.
- **Locks** of a numbered object stay `#i` names in the `locks` String.
- **Reading:** a non-empty list becomes the channels (not pending). An empty or absent list with no usable
  type makes the object pending with no entries, as today.

### 5. Files in the old form: placeholders, kept and saved unchanged

The owner chose this on 2026-12-12.

- **Payload version 2** (`kObjectPayload`). `deserialize` and `assign` fail when `in.version() < 2`, before
  reading anything. A version-2 payload without a schema fails as damaged.
- **The issue's words:** "this object was saved before objects had a schema: this build keeps it and saves
  it unchanged but can't show it, and if you add objects and save, no build will show the whole file; open
  the file in an older build to keep working with this object."
- **What happens:** the load goes on. Each such object stays a `MissingType` placeholder holding its payload,
  with that issue in the `LoadReport` (`LibraryFiller::fill`). It is a GC root, isn't evaluated, isn't on the
  datapath, isn't editable. Its attachments load onto it or stay opaque as for any placeholder.
- **What a user sees:** the file opens with one issue per old object, and those objects are missing from the
  viewport and the outliner. `listPlaceholders` lists them.
- **What a save writes:** those payloads byte for byte, beside new objects in the new form. A file with only
  old objects and no other schema keeps `minReader` 1.
- **The consequence, plainly:** a file opened here with old objects, then given new objects and saved, holds
  old objects no build after this change reads and new objects no build before it reads. No build shows the
  whole file. The message says so, and `docs/schemas.md` and `docs/debugging.md` repeat it.

### 6. `minReader` and other builds

- Every file with a new-form object has `SCHM`, so it is format 2 with `minReader` 2.
- A build before F1 refuses the file ("the library section needs a newer build (format 2)").
- A build from F1 up to this change keeps each new object as a placeholder ("written by a newer version of
  its type") and saves it unchanged.

### 7. The fixture and the tests

- **`library_v1.cdcclib` stays as it is,** for version-1 framing. Its four objects are now placeholders.
  - `checkFixture` takes whether objects are Live. From the fixture: `missingType` 5, issues 6, the four
    objects placeholders with the old-form issue, the scene's cells naming them, `fixture.Tag` on `Child`.
  - `test_save_and_load_again`: unchanged; the save is the fixture with version 2 and `minReader` 1.
  - `test_generator`: version 2 with `minReader` 2 and Live objects.
  - `tests/fixtures/README.md` says so.
- **`tests/scene/io_doc.h`:** `Fields` writes a new-form payload: a typed or numbered record name, the own
  fields, channels and extra fields of "another build" (from defs, a later litestl type, a named entry).
  `hasEntry` reads the fields a payload sets through `readPayloadFields`.
- **Rewritten for the new form, with their purpose kept:**
  - `test_scene_formats`: `testObjectFields`, `testOldNullPointerField` (a `parent` with no parts is not set),
    `testLittleOfAFile`, `testWriteDropsWaitingRefs` and `testResolveRewritesRefs` (a pointer field of a
    pending payload is in `unreadFields()`, and survives `writeChannels` and a resolve), `testLoadCost`'s
    3,000 kept entries.
  - `test_scene_io`: `testOtherVersion` (point 3's rule), `testUnread`, `testHostile`.
  - `test_drive_assign` `testObject`.
  - `test_scene_custom_io` (`schemaCount` 1 and 2) and `test_scene_custom_hostile` (`schemaCount == 10000`):
    every object now adds its layout's schema. Each count gains the objects' schemas, and each test also
    checks that the custom definitions' schemas are still written once.
- **Expected to pass unchanged:** `testVersions`, `testFailedUpgrade`, `testEntries`, `testSceneFields`,
  `testMissingType`, `testNumbers`, `testTypeAlias`, `testRoundTrip`, `testDuplicate`, `testAppend`,
  `testMemory`, `testAliases` (a Scene payload), `test_scene_locks` `testFiles`, `test_bind_scene_bulk`'s
  upgrade, `tests/wasm/scene.test.ts`.
- **New** (`tests/scene/test_scene_object_schema.cc`):
  - channel values read back bit for bit: NaN with a payload, ±infinity, −0.0, out of range, for each channel
    kind held as doubles (Float, Vec, Quat), and a numbered object with one NaN; Bool, Int and Enum
    channels round a double their kind doesn't hold, as before (review, item 7);
  - the same file loaded with the type registered before and after: channels and both lists equal;
  - record names: version `0`, a type name holding `:`, a type name too long for a typed layout, bad
    prefixes, versions with leading zeros or past 2^31, fields disagreeing with the name;
  - an old-form object: a placeholder with the issue's exact words, saved unchanged, `minReader` unchanged;
  - a transform type with a channel named `flags`: written numbered, read back;
  - a pending object written back; with extra fields, nothing lost;
  - a Runtime without `registerSceneTypes` lists an object's fields by name through `readFields`;
  - the read plan cache: 10,000 writes of an object with unread fields, history cleared, the table back to
    its size;
  - snapshot, undo, duplicate and append of typed, numbered and pending objects.
  - `withPlain` and `takesStored` get tests in `tests/lib/`.

### 8. Pointers, locks, custom properties, attachments

- **`parent` and `data`** are Optional pointer defs targeting `coredcc.SceneObject` and `coredcc.ObjectData`.
  The view writes each pointer's `type` as the def's target, so that part is left out of the bytes, and the
  read accepts it whatever the target's own struct is. Cells keep kind OptStrong.
- **A target a save nulled** reads as not set. **A target missing from the file** gets a `MissingBlock`
  placeholder, as today.
- **Append** reads through `deserialize`; **duplicate** copies the `Object`; **restore** goes through
  `assign` with a payload this build wrote. The rule that keeps another type's file data for an undo stays.
- **Locks:** the `locks` String of names. **Custom properties and attachments:** their own payloads, unchanged.

### 9. Stack and size

- **`Object` doesn't grow.** `FileData::fields` becomes an `UnreadFields` (one `Vector<BlockEntry>`, as
  before), and `FileData` gains a `shared_ptr` (16 bytes), only in objects that have file data.
- **No growth** of `PropertyDef`, `PropertyBag`, `BlockPayload`, `BlockEntry`, `Context`, or resolver and
  executor frames. `FieldView` gains a virtual function, which adds no member.
- **No `PropertyDef` on the stack** in the new read and write.

### 10. Other block types

- Out of scope. `coredcc.Scene`, `coredcc.GraphDef` and `coredcc.DriverList` keep their payloads.

## Stages

Each stage passes `node tools/gate.mjs pre-commit` and is committed alone.

| Stage | What | What its tests prove |
|---|---|---|
| S1 | lib: `UnreadFields::withPlain` and `FieldView::takesStored` | Plain entries are written and read back; nonzero tags are refused; a view that takes stored values gets NaN and out-of-range values exactly, and one that doesn't is unchanged. |
| S2 | `ObjectLayouts`: typed and numbered layouts, record names, read plans and stored layouts, the cache. Not used by `Object` yet. | Layouts for TRS and test types; a channel named `flags` gives no typed layout; names parsed from the right; a stored layout of this build's schema equals it; the cache stays bounded. |
| S3 | The switch: `Object::write`, `readFrom`, `assign` in the new form (points 1 to 4 and 8); payload version 2; old form refused with the issue (point 5); every test in point 7 updated; the new test file. The old reader is gone in this stage (it can't stay: the fixture would then be saved in the new form). | The suite passes. |
| S4 | Measurements and docs. | The bars below. |

## What to measure

`node tools/bench.mjs objects`, three runs before (at this revision) and three after S3, CPU load noted.

| Row | Today | Stand-in | Bar after |
|---|---|---|---|
| File, stored | 36,432,440 | 18,696,139 | at most 110% of the stand-in |
| File, raw | 40,889,041 | 24,240,820 | at most 110% of the stand-in |
| One payload, mean | 305 | 127 | at most 140 bytes |
| Save, median | 561 ms | 499 ms | no slower than today |
| Load, median | about 359 ms | about 373 ms | within 5% of today, with the cause of any slowdown found and reported |
| litestl heap a loaded real `Object` holds | 2,537 | (not comparable) | at most 2% above today |
| `BlockSnapshot::byteSize`, one object | 6,072 | 5,910 | no larger than today |
| Snapshot chunk, mean of 1,000 | 369 | 191 | at most 110% of the stand-in |
| `sizeof(Object)` | (printed) | | unchanged |

- **"No slower"**: the median of three runs' medians is not above today's by more than today's range.
- **Before S3:** profile the stand-in's 4% on load. If its cause is cheap to remove in lib, remove it.
- **Dropped:** a load by a Runtime without the TRS type. `registerSceneTypes` always registers TRS, so the
  bench can't make one without a second way to register scene types; pending objects are covered by tests,
  not measured.

## Claims this plan depends on

Each is stated so it can be shown false. Paths are under `source/coredcc/` unless they say otherwise.

1. `BlockReader::schema()` and `BlockReader::fieldDefs()` can be called before `BlockReader::fields` without
   counting as a read.
2. A payload written by `BlockWriter::fields` with unread fields has a schema whose record type name is the
   layout's `typeName()` (`schemaWithUnread`).
3. litestl accepts a record type name of 1 to 1,024 bytes with no NUL, `:` included.
4. A payload whose schema bytes equal the layout's is read by index; any other goes through `matchFields`.
5. A def's API name must be an identifier, so `#0` can't be a field of a layout.
6. `FieldLayout::make` refuses two defs of one name, and `TransformRegistry::checkInfo` allows a channel
   named like an own field, and type names holding `:` and `.`.
7. Channel defs are only Bool, Int, Float, Vec2 to Vec4, Enum and Quat, never dynamic, never pointers.
8. `TransformRegistry` never replaces or removes a type, so a layout kept per `TypeId` stays valid.
9. A transform type's version is below 2^31, and every built-in type's is 0.
10. Pointer `coerce` compares only `StableRef::type` with the def's target, and a pointer whose `type` is the
    def's target is written without that part.
11. In `readRecord` (`lib/field_map/read.cc`) the value given to `FieldTarget::take` is `readValue`'s, decoded
    by the field's type before any coercion; so a view that skips coercion gets F64 bits exactly, a vector
    as its components, and a static Enum matched by key to the layout def's item value (or the key as a
    String when no item has it).
12. `BlockWriter::fields` doesn't coerce or range-check a view's values, so NaN and out-of-range channel
    values are written as they are.
13. `PropValue::ofFloat` and `ofComponents` keep a NaN's bits, and copying a `PropValue` keeps them.
14. When a provider's `deserialize` fails during a load, the block stays a `MissingType` placeholder holding
    its payload, with the error as an issue, and a save writes that payload back byte for byte.
15. `fillAttachments` runs for placeholders too, so `fixture.Tag` loads onto the placeholder `Child`.
16. A file whose blocks carry no schema keeps `minReader` 1, so `test_save_and_load_again` holds.
17. `fieldDefs(rt, schema)` plus `FieldLayout::make` reproduce this build's typed schemas byte for byte (the
    pressure test checked TRS, FBX, Matrix and every channel kind).
18. `LibraryFiller::why` refuses only newer payloads, so builds from F1 up to this change keep new objects as
    placeholders. A build before F1 refuses `minReader` 2.
19. No build wrote a version-2 object without a schema, nor a version-1 object with one.
20. `ChannelEntries` works on any `Vector<BlockEntry>` of plain values, so its API, the binding and the TS
    wrapper don't change.
21. `BlockWriter::fields` writes an `UnreadFields` entry with tag 0 as a field typed from its value (or under
    `kEntryFieldTag`), so `withPlain` keeps `UnreadFields`' rule.
22. `FileData` is behind `OwnCopy`, so `sizeof(Object)` doesn't change.
23. Saves and snapshot writes run on one thread per Runtime, and `serialize` may change a Runtime extension.
24. A stored layout's cost can be charged before it is made through `BlockReader::charge`.
25. `OwnCopy` copies `FileData`, and a copied `UnreadFields` reports the same references.
26. Snapshot restore uses a payload `writePayload` made in this build.
27. `OptRef`'s cells are OptStrong, which `isStrong` counts as strong.
28. A `PayloadSchema` held by no payload, layout or snapshot is freed, and its address can be reused; a
    `weak_ptr` to it then reports expired.
29. forgedcc and UberTopo read and write no `coredcc.Object` payload and ship no library file.
30. Besides the files point 7 names, no test or file in the repository builds an object payload by hand,
    reads one's entries, holds saved object bytes, or counts a file's schemas.
31. `LoadReport::missingType` counts `MissingType` placeholders of registered types too.
32. A load through the read plan costs, per object, one cache lookup plus the stand-in's work plus today's
    per-object cost (`setTransformType`, `canonicalTypeName`).
33. `Object::assign` with a refused payload changes nothing (it reads into a fresh `Object` first).

## Open questions for the owner

Both were answered on 2026-12-12: old objects become placeholders; a channel named like an object field gets
numbered channels.

## Pressure test

A fresh agent tried to falsify the first version of this plan (`93ce652`), with the plan and the code but not
the author's reasoning. It ran experiments against the built libraries and three benchmark runs.

**Held:**
- The design's core: layouts named by the record name, stored layouts from the payload's defs, placeholders
  for old objects.
- The provider can read `in.schema()->type().name()` before `fields()`; `FieldMatches` is keyed by the pair
  of schemas; `minReader` follows from `SCHM` being present; undo's `same()` compares schemas by bytes;
  placeholders of a registered type already occur; `prune` keeps placeholder objects in a scene; attachments
  load onto placeholders.
- A layout from `fieldDefs` reproduces the schema for the six own fields plus TRS, FBX, Matrix and every
  channel kind (experiment).

**Broke, and how the plan changed:**
1. **Channel values didn't round-trip within one build.** `coerce` refuses NaN ("NaN is not a value"), and a
   value outside a def's range is clamped, so `keptValue` refuses it. Channels reach such values through
   `writeTransform`, `writeChannels` and `solveWorld`, and TS types can set `hardMin`/`hardMax`. A save and load
   would have moved them to `unreadFields()` and reset the channel; a numbered object with one NaN would have
   lost its whole list. Also untested: an Int into an Enum by number, a Float 1.0 into a Bool.
   - Change: channels are taken as stored (`FieldView::takesStored`), by `takeChannel`'s rule (point 3).
     Tests for each value and kind.
2. **Registration order changed the result.** With the type registered before the load, coercion decided and
   refusals went to `unreadFields()`; after, `takeChannels` decided and they went to `unread()`.
   - Change: one rule for both (point 3), and a test that compares both orders.
3. **Stage S3 couldn't pass the gate** with the old reader kept: the fixture's objects would load Live and
   be saved in the new form, breaking `test_library_v1`'s byte comparison and `(2, 1)` versions.
   - Change: S3 and S4 merged; the old reader goes in the same stage.
4. **Unlisted tests counted schemas:** `test_scene_custom_io` (`schemaCount` 1 and 2) and
   `test_scene_custom_hostile` (10,000).
   - Change: added to point 7 and claim 30.
5. **The bars failed on the stand-in itself:** its load is 4% above today's, and its heap per block isn't the
   real `Object`'s.
   - Change: load within 5% of today with the cause found (and removed if cheap); heap measured on the real
     `Object`; the "Runtime without TRS" row dropped, with the reason.

**Unlisted claims, now settled:**
- Every built-in type is version 0: the record name ends in `:0`, and the parser takes it.
- Type names may hold `:` and `.`: the name is parsed from the right, and a test uses such a type. 1,024
  bytes bounds the whole record name; a longer one gives a numbered layout (tested).
- The record name and the `transformType` and `transformVersion` fields can disagree: the name is the truth,
  and disagreement fails the read (tested).
- The plan cache keyed by schema address could have found a stale plan at a reused address, or grown with
  every write of an object with unread fields: it is now weak, checked on lookup, and swept (tested).
- The stored layout must leave out `isLaterType` and `isNamedEntry` fields even when they have a def.
- "A pending object writes back byte for byte" was false when a field without a def follows one with a def
  among the unread: the claim is now "nothing is lost; the bytes are equal when the stored layout takes every
  field".
- `flags` keeps 32 bits, as today, not more.

## Results

Built in four commits: S1 `a610e2a` (lib), S2 `03da2f7` (`ObjectLayouts`), S3 `5653950` (the switch and the
tests), S4 (this section, the docs, the benchmark's titles).

### Measured

`node tools/bench.mjs objects` (100,000 objects, 7 repetitions each), three runs after S3 at CPU load 6 to
7% (idle machine). "Today" is the single run at `1a87688` before the plan; the stand-in ran in the same
process each time and is unchanged code, so it shows the machine's drift.

| Row | Today | After, runs 1 / 2 / 3 | Stand-in, same runs | Bar | Met |
|---|---|---|---|---|---|
| File, stored | 36,432,440 | 18,697,047 / 18,696,792 / 18,695,936 | 18,697,035 / 18,696,780 / 18,695,924 | ≤ 110% of stand-in | yes (100.0%) |
| File, raw | 40,889,041 | 24,240,837 (each run) | 24,240,820 | ≤ 110% of stand-in | yes |
| One payload, mean | 305 | 127 | 127 | ≤ 140 | yes |
| Save, median | 561.40 ms | 510.95 / 495.06 / 492.89 ms | 503.83 / 492.65 / 494.25 ms | no slower than today | yes (median 495 ms, −12%) |
| Load, median | 361.74 ms | 377.67 / 368.86 / 366.93 ms | 374.33 / 368.21 / 372.98 ms | within 5% of today | yes (median 368.9 ms, +2.0%) |
| Heap a loaded `Object` holds | 2,537 | 2,537 | 3,433 | ≤ 2% above today | yes (equal) |
| `BlockSnapshot::byteSize` | 6,072 | 5,910 | 5,910 | ≤ 6,072 | yes |
| Snapshot chunk, mean of 1,000 | 369 | 191 | 191 | ≤ 110% of 191 | yes |
| `sizeof(Object)` | (not printed then) | 328 | | unchanged | yes, by construction |

- **The load's 2%:** the new reader is within noise of the stand-in in every run, and the stand-in reads
  through the same lib path (`BlockReader::fields` with a `FieldView`), so the difference from today is
  lib's per-payload cost of a read of fields against named entries: the `FieldMatches` lookup by the pair of
  schemas, `chainOf`, and the `FieldRead` set-up, per payload. This is inferred from the comparison, not
  from a profiler; the stand-in's 4% was not profiled before S3, since the bar was met without it.
  `ObjectLayouts::planFor` adds one hash lookup per payload; channel values skip `coerce` and `keptValue`.
- **`sizeof(Object)`** can't have changed: no member of `Object` changed (`FileData` grew a `shared_ptr`
  and its `fields` became an `UnreadFields`, both behind `OwnCopy`). The benchmark now prints it.
- Today's row is one run, not three: building the benchmark at the old revision again would have taken a
  second build tree. The stand-in's runs bound the drift.

### Decisions made while building

- `ObjectLayouts::typed()` returns the typed layout's read plan, which `current` plans share, so this
  build's own payloads find their plan without making one, and a write needs no second table.
- A value that holds a pointer is never a channel: the view refuses it, so a kept pointer field named like
  a channel stays in `unreadFields()` with its rows.
- A pending object whose channels were set directly (not through `writeChannels`) is written numbered,
  with `unread()` as plain fields, as the old writer wrote both; the stored layout is used only while its
  channels are empty.
- A numbered `channels` list that refuses an item refuses the whole list, and none of its items is kept as
  channels.
- A stored layout is charged as `DefSets` charges a set: per field of the schema before `fieldDefs`, then
  `setCost`'s formula for the defs it picks.
- `Object::write` returns a `Status` (only `withPlain` can fail), and `readFrom` returns one, so
  `deserialize` frees its `Object` on a failure (`LibraryFiller::read` expects the provider to).
- A failed read leaves no name behind: the type's name is registered only after the record name and the
  fields agree.
- Old-form error code: Unsupported; a version-2 payload without a schema: InvalidArgument.
- Tests: hand-built payloads use `ObjectFields` in `tests/scene/io_doc.h` (fields of defs, kept fields
  made by a real read through a layout that has none of them, plain values through `withPlain`).
  Cases that needed an unknown litestl type in an object payload were dropped; lib's
  `test_fields_unread` covers kept later types.
- After a reload, a plain value is offered again to a channel of its name (`scale` in `testUnread`);
  only one whose name no channel has is in `unreadFields()`. The plan said all of them would be.
- `testLoadCost`'s bound for 3,000 kept fields went from 8 to 16 entries each: a kept field now costs its
  part of the schema and the def a read makes for it (about 8 entries, which made the old bound flaky).

### Review (2026-12-12)

An independent review of the branch found three bugs, each shown by an experiment, and nine weaker points;
all are fixed in `06362d1` and `96bb62e`. Tests: `tests/scene/test_scene_object_builds.cc` (new) and the
files above.

- **A value crossing builds whose channels differ grew without bound and never came back** (A has `extra`,
  B hasn't): B wrote it as a field without a def, A's stored layout had no def for it, so A kept it whole
  and wrote its own default beside it. Fixes: a stored layout gives a field without a def a def of its
  stored type, so it is offered to the channel of its name; a value a channel refused is written *in place
  of* that channel's field while the channel is as the read left it (`FileData::asRead`); two values of one
  name in unread(): the last. `testOtherVersion` has master's expectations again (`extra` 8, 9, 10 back in
  A; the first round had changed them to 0 and `unreadFields() == 1` without saying so). Ten rounds A→B
  keep payload sizes and both lists constant, every A channel as written.
- **A waiting object of an aliased type wrote a record name and a `transformType` that disagreed**, which a
  Runtime without the alias refused. The stored form now writes the record's name; a test walks typed,
  numbered and stored writes with and without aliases.
- **Read plans outlived their load** (a Runtime table swept only at twice its peak: 3,000 stored layouts
  stayed after the Library went). Plans now live in the load's `BlockReader::loadCache` (new, lib) and go
  when the load ends; outside a load nothing is kept. Tests count live stored layouts
  (`ObjectLayouts::storedLayouts`): none after a load of 3,000 schemas, one per waiting object, none after
  10,000 reads outside a load and 1,000 commands undone with the history cleared.
- **Messages:** only a version-1 payload without a schema is an old file; version 0, or 1 with a schema, is
  damage. The old-file message now says only a build from before the change can read it. A numbered
  payload without a type name is damage.
- **`testLoadCost`'s bound** is now measured: per field, what a load charges against the litestl heap held
  after it (native; WASM's are smaller and pass the same bound). A value: 1,536 charged, 238 held (+ a
  stored layout's 911 while the load lasts); waiting: 2,676 / 1,149; kept whole: 766 / 320, waiting
  755 / 320. Three charges were cut: a field without meta is no longer charged a def (`kReadCostNoDef`),
  lib's kept field is charged twice its bytes, not four times, and a stored layout's schema is charged for
  the fields it picks, not the whole file schema (kept whole: 1,834 and 1,194 before). The test asserts
  charge ≥ held and ≤ 2 × (held + the read's transient FieldDefInfos and defs).
- **Load bar.** After the fixes the load was 389 ms against the stand-in's 370: the read view's
  `std::map`, which MSVC's library allocates in its default constructor, once per object. Made lazily
  (`96bb62e`).

**Corrected numbers**, three runs of `bench.mjs objects` at CPU load 8–10%, after `96bb62e` (median of
runs; "today" stays the single run at `1a87688`: building master's bench again needs a second worktree and
build tree):

| Row | Today | After, runs 1 / 2 / 3 | Stand-in | Bar | Met |
|---|---|---|---|---|---|
| File, stored | 36,432,440 | 18,696,412 / 18,696,731 / 18,694,898 | 18,696,400 / 18,696,719 / 18,694,886 | ≤ 110% | yes |
| Payload | 305 | 127 | 127 | ≤ 140 | yes |
| Save, median | 561.40 ms | 506.13 / 503.13 / 496.04 | 498.76 / 492.00 / 490.81 | ≤ today | yes |
| Load, median | 361.74 ms | 377.49 / 365.48 / 365.15 | 370.86 / 367.35 / 368.42 | ≤ +5% | yes (+1.0%) |
| Heap per object | 2,537 | 2,537 | 3,433 | ≤ 2,588 | yes |
| Snapshot / chunk | 6,072 / 369 | 5,910 / 191 | 5,910 / 191 | ≤ 6,072 / 210 | yes |

The stored-layout path (new rows of the benchmark): 100,000 objects each with one value no channel takes
(`note`, one schema): file 19,496,419, payload 135, save 911 ms, load 442 ms (+21%), heap 2,537 (litestl
only: `FileData` isn't on its heap). A schema per object (20,000): load 1.63–1.67 s, about 82 µs an object;
the plans live until the load ends, charged to it.

### Second review (2026-12-12)

A second review found five bugs in the first round's mechanisms and three design objections. Three of the
bugs (the quadratic name scan, the invented defs of a waiting object, the undercharged transient) had one
cause: a waiting object's plan made a def for each field that had none. **The fix is that no definition is
ever made for a field that had none.** Tests: `tests/scene/test_scene_object_invariants.cc` (new) and the
files above.

**The mechanism now:**
- A record of a type this build has at the record's version reads through this build's typed layout,
  whatever the file's channels are. lib matches the file's fields by name; any field nothing takes is kept
  whole (`unreadFields()`), as it came: type, def or none, bytes, references, in the file's order, and absent
  if the record left it out.
- Any other typed record *waits*: its plan is the six own fields alone under the file's record name; every
  other field is kept whole and written back first, so the payload and schema are the file's. The plan is
  held by its objects (`FileData::plan`, a `shared_ptr`); the Runtime's table holds weak pointers and
  sweeps them.
- A kept field named like a channel that no field of that name gave a value to is *refused*
  (`FileData::refused`, indices). While the channel is at the type's default, the kept field is written in
  the channel's place (the channel's field absent); the first time the channel differs (a write or a save),
  the kept field is dropped for good.
- When the type comes at the file's version, each kept plain field named like a channel is offered to it
  (`plainKeptValue`); from another version, plain values go through `upgrade`, and its leftovers are
  `unread()`, which holds nothing else now.
- lib keeps the schema a write of kept fields gives (`UnreadFields` holds it; any change resets it), interns
  it per Library by layout and kept types, and a read whose kept fields are the schema's first ones and whose
  tail is the layout keeps the payload's own schema.

**The bugs and objections, each with its fix:**
1. *Resetting a channel brought back the refused value.* `asRead` (the channels as read) was compared with
   the channels at write; a reset made them equal again. Now `dropRefused` runs at each `writeChannels` and
   each write and drops the refused field once the channel differs. `testNoResurrection`.
2. *Two fields of one name lost data, also across kinds.* The plan picked one def per name. Now no def is
   made: lib offers each field to the layout's def of its name, and keeps the others whole.
   `testNothingLost`, `testTwoOfAName`.
3. *The name scan was quadratic.* It was the stored layout's per-name search for a def. Gone with it.
   `testLinearRead`: 65,536 fields read in 22–24 ms, 55–60 times 2,048 fields' (linear 32, n log n 46,
   quadratic 1,024; the bound is 96).
4. *A waiting object rewrote its schema with invented defs.* The waiting plan has the own fields only.
   `testSameBytes`, which also found that a field another build left out was dropped by the read: an object
   now keeps such a field as absent (`FieldView::keepsAbsent`, `kKeptFieldTag` with value false; lib).
5. *Transient memory was undercharged.* The per-field defs are gone; `keepField` reserves exactly and is
   charged its entry three times over (a `Vector` growing by half), its bytes, name, refs and the type it
   makes. Measured below.
6. *Plans owned by what uses them.* Done as asked: `FileData` holds its plan, the Runtime's table is weak,
   and a write whose kept set is unchanged reuses its schema. Bars below.
7. *Measure the peak* with 8-, 100- and 1,000-byte names: `testLoadCost` samples the litestl heap from a
   second thread during the load, and checks charge ≥ peak and charge ≥ 1.5 × held, and that a limit one
   byte under the larger of the two refuses the load while the charged limit loads it.
8. *`sizeof(FileData)`*: 1,832 bytes on master, 1,296 now (x64). `asRead` is gone; `refused` is a
   `Vector<int32_t>` of indices; `unread`, rare now, has one inline entry instead of four
   (`Vector<BlockEntry, 1>`; MSVC refuses an inline size of 0); `UnreadFields` grew 32 bytes (the kept
   schema and its layout). An object with one value no channel takes costs one `FileData` (1,296, on the
   C++ heap) and 75 bytes of litestl heap (2,612 against 2,537 in the bench); an object without one has no
   `FileData`.

**Bars of objection 6**, measured:
- Write then assign of 10,000 objects (`exp2`, scratch, release): one kept value 31.4 ms, none 27.2 ms
  (1.15×; bar 2×).
- `bench.mjs objects`, one-value row against the plain row: load 1.07–1.10×, save 1.02–1.08× (bar 1.3×).
- Nothing alive after the Library and history go: `testPlansGoWithTheObjects` (`pendingPlans() == 0`),
  `testNothingKept` (2,000 record names: table at most 64 entries).

**Benchmark**, three runs of `bench.mjs objects` at `873d47e` (medians, ms; heap in bytes):

| Row | Run 1 | Run 2 | Run 3 |
|---|---|---|---|
| Objects: save / load | 555.67 / 389.60 | 550.93 / 391.72 | 523.16 / 387.50 |
| Stand-in: save / load | 513.92 / 378.69 | 513.30 / 377.28 | 507.40 / 377.62 |
| One value no channel takes: save / load | 574.53 / 429.75 | 563.57 / 420.18 | 565.98 / 425.10 |
| A schema per object (20,000): save / load | 267.55 / 198.86 | 265.07 / 197.33 | 266.82 / 198.48 |
| Heap per object: objects / stand-in / one value / schema each | 2,537 / 3,465 / 2,612 / 6,199 | same | same |

- Payload 127 bytes (one value: 135); file sizes as in the first review.
- The first runs after the fixes had the load 4–8% behind the stand-in: each read allocated a `Vector<bool>`
  of taken channels. Bits now (`873d47e`); the load is 2.6–3.8% behind.
- The save is 3–8% behind the stand-in, against about 1% in the first review; it stays under today's
  561.40 ms. The machine was busier (the stand-in's save went from 491–499 to 507–514 ms).
- The old "a value no channel takes costs 80% more to save" (911 against 500 ms) is gone: 564–575 ms.

**Planted faults**, each caught by the test named, the tree restored after each:
- I1: lib drops a kept field whose name was kept before → `testNothingLost`, `testSameBytes`.
- I2: a refused value never drops → `testNoResurrection` (both forms).
- I3: objects don't keep absent fields → `testSameBytes`.
- I4: a name scan over the kept fields per field → `testLinearRead` (1,111× for 32× the fields).
- I5: a kept field charged only its bytes and name → `testLoadCost` (charge under the peak, and a limit
  under the peak loads).
- 6: the plan table holds a strong reference → `testPlansGoWithTheObjects`, `testNothingKept`.

**Peak and charge per kept field** (native clang release; bytes):

| Name | Form | Charged | Held after | Peak during |
|---|---|---|---|---|
| 8 | value / list | 944 / 1,089 | 377 / 411 | 486 / 522 |
| 8, waiting | value / list | 1,044 / 987 | 376 / 410 | 481 / 520 |
| 100 | value / list | 1,642 / 1,586 | 761 / 795 | 1,142 / 1,110 |
| 1,000 | value / list | 6,519 / 6,562 | 3,995 / 4,029 | 5,731 / 5,893 |

**Behaviour that differs from master, by sequence** (master read and wrote named entries):
- *A file of build A read by B, whose channel refuses A's value, saved by B, read by A:* master wrote B's
  unread entries before its channels, so B's default stood and A lost its value on B's first save. Now A
  gets its value back while B hasn't touched the channel; once B changed it, B's value stands (as master).
- *Two fields of a name, no channel of it:* master kept both entries; so do we.
- *A waiting object saved unchanged:* master wrote back its entries; the bytes were equal. Same now,
  schema included.
- *Kept pointer fields and a change of transform type:* master's `unread()` entries were the type's, so a
  change of type stopped reporting their references and a collect could free the target. Now a kept
  pointer field keeps its target alive for the object's life (an undo can bring the type back); this is a
  behaviour change, documented in `schemas.md` and `embedding.md`. Only a refused field goes with the
  change (`testUnread`: master kept all five; now three stay).
- *Where a value lives:* master's `unread()` held values no channel took; now they are in `unreadFields()`,
  kept whole with their defs, and `unread()` holds only an upgrade's leftovers. Tests that counted
  `unread()` count `unreadFields()`.
- *Read time:* master's named-entry read was linear; so is this.
- *Load limit:* master charged per entry with no measured peak; the charge now covers the measured peak.

**Coverage the first round removed, restored:**
- `testUnread`: the unknown-tag entry (`rotation`, tag 200, one byte) round-trips as an entry of its tag
  with its byte (checked through `payloadFieldDefs` and the kept bytes; a kept field's `raw` is now its type
  and value, so `raw.size() == 1` can't hold); after the matrix→trs round trip both lists are checked by
  size and by name.
- `testObjectFields`: master's hostile inputs in the new form: `parent` three times (a pointer kept, a
  later type's tag 201 with a reference, the own one), `flags` three times (Int 1, a pointer, Int 2),
  `transformVersion` −1 and 2^40, `data` as an Int. Kept fields are checked by name and order, the tag-201
  field as a named entry; the byteSize bound counts the 8 kept fields (master's 9 counted a second `flags`
  that the own def now takes). The comment says "a name twice" again.
- `testLoadCost`: a limit one byte under the peak refuses the load; the charged limit loads it.
- `resolveFile`'s `keepRefs` branch: removed; no path reached it (`resolve()` returns false).
- The line over the formatter's width in `test_scene_object_builds.cc` is reflowed; added lines over 100
  columns were reformatted.

**Test expectations that differ from master** (old → new): values no channel takes moved from `unread()`
to `unreadFields()`: `testMissingType` 8 → `unreadFields()` 8; `testNumbers` 3 → 3; `testOtherVersion`'s
counts likewise; `testUnread` 5 in `unread()` → 5 in `unreadFields()`, and after a change of type and back
5 → 3 (the refused `scale` fields go), with the target still used; `testVersions` `unread()` 1 or 2 →
`unreadFields()`; `test_drive_assign`'s `testObject` 1/0/1 → the same in `unreadFields()`;
`testObjectFields` 9 → 8 (above).


### Third review (2026-12-12)

The third review found four bugs and three objections, all but one in the second round's "refused value"
machinery: a refused value written in its channel's place was dropped by saves, snapshots and undos, and
const paths changed the object. **The machinery is removed, and objects follow master's rule.**

**Removed:** `FileData::refused`, `Object::dropRefused`, `atDefault`, `ObjectWriteView`'s `inPlace_` (and
its Typed `isSet` check), the refused scan in `readFrom` and in `resolveFile`, `ObjectReadView`'s taken bits
(`takenLow`, `takenHigh`, `wasTaken`), the drop of waiting values in `writeChannels`, and
`FieldMatches::internSweepAt` with its sweep.

**The rule now:**
- A write puts the kept fields first, in file order, each as it came; then the layout's own fields. Two
  fields of one name in a record are legal.
- A read takes, for each channel, the last field of its name whose stored value the channel accepts; a
  taken field is consumed, and every other field is kept whole, whatever its kind.
- Nothing drops a kept field: not an edit, a change of type, a save, a snapshot, a copy or an undo. Const
  paths change nothing (`testConstPaths`).
- When the type arrives, the channels consume what they accept; an absent field named like a channel is
  consumed too (finding 3: the first re-save after the arrival is now the second).
- An upgrade sees every kept field through `ChannelEntries`, as master offered them: plain ones as values,
  the rest whole. What it leaves as it was stays kept whole, def and type intact; what it adds or rewrites
  is `unread()`. `resolveFile(keepRefs)` is back: `read()` keeps no upgrade that changes references, and
  `resolve()` reports one (`testResolveRewritesRefs`, master's expectations).

**The other findings:**
- 5: `unreadRefs` counts every reference the object reports (`forEachCell`), not only `unread()`'s.
  `unread()` now never holds references (an upgrade can only set plain values), and kept fields are
  reported whatever the type, so a change of type changes no reference.
- 7: `UnreadFields::byteSize` counts its share of the kept schema and its intern key (twice the schema's
  bytes, divided by its holders). An interned schema's entry goes with its last holder (a deleter), which
  `testSchemaShare` pins. X9 (100,000 objects): with distinct kept sets, 3,577 bytes of litestl heap and
  about 950 bytes of std heap per object, first save 1.68 s; with one set, nothing on litestl's heap and
  about 300 bytes of std heap, 0.45 s. `UnreadFields`' 32 bytes cost nothing to an object with nothing
  kept: it has no `FileData` (finding 8 made that true at load too).
- 8: `ObjectLayouts::planFor` remembers the plans of the last four schemas (typed or numbered), with the
  type's name and id; `readFrom` makes no `FileData` for an object that keeps nothing and canonicalizes
  `transformType` only when it isn't the plan's.

**Benchmark**, three runs of `bench.mjs objects` (medians, ms):

| Row | Run 1 | Run 2 | Run 3 |
|---|---|---|---|
| Objects: save / load | 535.87 / 340.87 | 540.18 / 347.52 | 534.23 / 341.56 |
| Stand-in: save / load | 498.39 / 377.12 | 502.81 / 376.24 | 498.27 / 373.24 |
| One value no channel takes | 550.66 / 391.14 | 555.90 / 387.65 | 549.16 / 388.53 |
| A schema per object (20,000) | 323.73 / 198.85 | 257.46 / 187.67 | 263.05 / 191.14 |

- The load is 8–10% faster than the stand-in (bar: ≤ 380 ms and ≤ stand-in + 1%). The save is 7–8% behind
  it, as in the second review. Heap per object unchanged (2,537 / 3,465 / 2,612 / 6,199).

**Planted faults**, each caught, the tree restored after each:
- I1, the arrival consumes every plain field → `testNothingLostWaiting`.
- I3, an absent channel field not consumed at the arrival → `testAbsentAtArrival`.
- I4, a name scan per kept field → `testLinearRead` (1,095× for 32× the fields).
- I5, a kept field charged only its bytes and name → `testLoadCost`.
- Const paths, a write drops a kept pointer field → `testConstPaths` (and the audit).
- Pointer/list, a channel write drops kept `scale` and `location` → `testKeptPointerAndList`.
- Undo bytes, a channel write drops kept plain values (the second round's drop) → `testUndoBytes`. A fault
  in `assign` was not caught: `ObjectChanges` undoes by writing channels, not by `assign`.
- The upgrade, untouched fields not kept whole → `testNothingLostWaiting` (the Enum `tone`),
  `testVersions`, `testResolveRewritesRefs`.
- Finding 7, an intern entry outlives its schema → `testSchemaShare`.

### Fourth review (2026-12-12)

The fourth review ran its sequences against master's libraries and the branch's: 27 steps matched master,
two were better, three were worse. Each sequence is now a test, `tests/scene/test_scene_object_differential.cc`,
with master's result as a literal (or "differs from master: ..." where this build does better).

**The bugs:**
- 1, a save fails or loses fields after a change of type. The third round hid kept fields through
  `fileOfType()` while another type was set, but still reported their references, so a save with a kept
  pointer failed ("forEachRef reports a reference that serialize didn't write") and one without lost the
  field. My note that master's `unread()` was hidden too was wrong for master's other list: its
  object-level fields were written whatever the type. **Now nothing is hidden:** `unreadFields()` and
  `unread()` are the object's whatever its type, every write writes them, and references are reported for
  what is written. `assign` takes the payload's file data as it is (master kept the old file data when
  the payload had none, because a snapshot under another type didn't hold it; now every snapshot does).
  - This is better than master for the channel section's entries, which master hid under another type and
    lost in a save (S3, S5 of the differential: A gets its `extra` 8, 9, 10 back).
  - Every channel of a typed record is written present (`ObjectWriteView::isSet`, Form::Typed). The
    review expected a kept field named like a channel of the new type to stay kept; it doesn't, at the
    next load. A read consumes every field of a channel's name that the channel accepts, the last
    standing (master's `takeChannels` did the same); keeping earlier accepted ones would break S1 and S2,
    where A must consume B's kept 2.5. So the type's own value stands, and the kept field is consumed at
    that load (`testKeptNamedLikeNewChannel`); master lost it earlier, at the save.
- 2, an upgrade's rename of a field kept whole was ignored. Matching now pairs untaken entries with
  originals first by name, then (a rename) by bytes and references under another name; a renamed one is
  kept whole under the new name (`UnreadFields::rename`, `renamedKeptField`), its references counted as
  before. **Its def is renamed too** (the def's `name` part; parts this build doesn't know stay), so a
  reader without the type sees a field and a def of the new name (`testRenamedDefs`).
- 3, a waiting plan's charge depended on other Libraries. `pending()` charged only when no Library held
  the plan. Now a load is charged once for each plan it uses, whoever holds it (`BlockReader::chargeOnce`,
  which a load's `FieldMatches` remembers). lib also charges each new field plan it makes (its entry,
  plans and a slot per field). `testWaitingPlans`: 60 objects of 900-byte types charge 1,511,680 bytes
  with the plans held elsewhere and without, against a peak of 1,406,590.
- 4, `byteSize` divided the schema by its holders. It now counts the whole schema for each holder, so one
  object's size doesn't depend on others and a budget errs high.

**The smaller ones:**
- 5, the intern deleter's thread: a schema's holders (objects, snapshots in the History, a save's table)
  live and die on the Library's thread; the evaluator's threads read channels, never payloads. Said in a
  comment at the deleter, with what a holder on another thread would need.
- 6, `testLoadCost` has an upper bound again: the charge per field at most a quarter over 1,140 +
  6.5 × (name bytes − 8), from the measurements in both orders (most: 1,131 for 8 bytes, 7,631 for 1,000).
- 7, `testLoadCost` is deterministic: ids come from a counter, and it runs with the Scene record before
  its objects and after them. The order changes the charge by about 10% (6,860 against 7,567 bytes per
  1,000-byte field), on master too; tracked in `docs/implementation-tasklist.md`, cause not found.
  - **Explained (2026-12-16), and not a fault.** A load needs the most it has charged at any one time, and
    `BlockReader::entries(fn)` charges an entry while it is read, then gives the charge back when `fn` takes
    it. The Scene takes its list of objects that way: 2,000 refs at 4 × `sizeof(RefCell)` each, 320,000 bytes
    for a moment. Read first, that comes on top of little. Read last, it comes on top of everything else.
    That accounts for the gap: 7,865,088 against 8,185,088 bytes is exactly 320,000. In `testLoadCost` today
    the two orders need 2,883 and 2,936 bytes per object. Both charge the same 5,878,619 bytes in total. With
    the refund turned off, both need 2,940. The 1,000-byte field gap no longer shows: 8,586 against 8,583.
  - **What the Scene keeps is still covered.** Once the entry's charge is refunded, the RefCells that
    `takeCells` keeps aren't charged themselves. The DriverList's graphs work the same way. Each list keeps at
    most one cell per distinct target of its record's own rows, and a Scene has two lists. The parse charged
    every row `kRowCost` (7 × `sizeof(RefCell)`), so no file can make them outgrow the limit. The tasklist
    entry is removed.
- 8, `test_scene_formats.cc` (34.1 KB) is split: versions of transform types and the references of
  waiting objects into `test_scene_object_versions.cc`, the load's charge into
  `test_scene_object_load_cost.cc`; 14.2 KB remain.

**Benchmark**, three runs of `bench.mjs objects` (medians, ms):

| Row | Run 1 | Run 2 | Run 3 |
|---|---|---|---|
| Objects: save / load | 553.63 / 347.33 | 519.53 / 346.61 | 549.31 / 347.10 |
| Stand-in: save / load | 504.06 / 380.00 | 505.14 / 378.95 | 506.71 / 377.38 |
| One value no channel takes | 561.37 / 390.56 | 559.19 / 392.60 | 561.07 / 390.13 |
| A schema per object (20,000) | 270.31 / 198.98 | 268.38 / 194.45 | 260.40 / 194.12 |

- As in the third review: the load 8–9% faster than the stand-in, the save 3–9% behind it. Heap per
  object unchanged (2,537 / 3,465 / 2,612 / 6,199).

**Planted faults**, each caught, the tree restored after each:
- 1, kept fields hidden again under another type → the differential (S3), `testKeptThroughTypeChange`
  (the save fails), `test_scene_io`.
- 2, a renamed kept field left under its old name → the differential (S6, rename).
- 3, a held plan not charged → `testWaitingPlans` (739,584 against 1,511,680).
- 4, `byteSize` by share → `testSchemaShare`.

### Fifth review (2026-12-12)

The fifth review re-ran the differential (78 of 88 steps equal to master, 10 better, none worse) and found two
bugs with one cause: a record has one namespace, and a read by name took kept fields for roles they didn't
have. Both fixes were decided by the coordinator.

**The bugs and their fixes:**
- 1 (X1), a kept field that the current type's channel accepts was lost by any `assign` or copy: a TRS
  object's kept Float `size`, changed to io.type (whose `size` is a Float), lost it at a snapshot's undo.
  **D1, by position:** `FieldView::byPosition`, which only the object's read view sets. When a payload's
  schema ends in exactly the layout this build writes for its record (`tailIsLayout`: record name, and
  each field's name, def and type), lib reads with positional plans: the tail by index, every field before
  it kept whole and offered to nothing (`FieldMatches::Entry::positional`, charged when made). Every
  undo, redo, snapshot, copy and reload within a build is such a payload. Another build's layout, another
  version, and a waiting object when its type arrives still read by name.
  - Kept to objects, as the brief preferred: other `fields()` users weren't each shown and tested to be
    right with it.
- 2 (X4, X7, X3e), a kept field named like an own field became the object's value when the own field was
  written absent. **D2:** `ObjectWriteView` writes an own field (and a numbered object's `channels`)
  present whenever a kept field has its name: a null pointer, flags 0, version 0, no locks. A present null
  pointer now sets the parent or data to null (`ObjectReadView::set` took only non-null pointers, and kept
  a null one whole). A reader by name then takes the object's own value, the last of its name.
- Bytes: whether a field is written present depends only on the kept fields' names, so a save that changes
  nothing changes no byte (`testKeptTakeable`, the roles test's re-saves).

**Seen to fail first**, on a0fa871's library with the new tests:
- X1: the undo, the redo, the copy, the save and reload, and both changes back to TRS lost `size`.
- X4/X7 and the six own names: `transformVersion` failed the read ("an object payload whose fields
  disagree with its schema's name"); `flags` became 1; `locks` became 7; `parent` and `data` were set.
  This was so for typed and waiting objects.
- X3e: `parent` was gone after the save and reload, the object reparented, and the re-save differed.

**The smaller ones:**
- `assignPayload`'s doc says an object takes the kept fields the payload holds, and only those.
- `byteSize` counts the whole shared schema for each object. One kept 1-character String costs 2,814
  bytes against 440 without; about 800 of that is the schema. Deleting 10,000 such objects is therefore
  overcharged by about 8 MB of undo budget. This is accepted: only created and deleted blocks in the
  history count it.
- `chargeOnce` is per load: keyed by the load's budget, forgotten when its `LibraryFiller` goes, and set
  only once the charge succeeded. A failed charge fails that block's read (an issue; the load goes on),
  and the next block is charged again.
  - Nested loads can't happen: `LibraryFiller::ready` refuses a busy Library.
  - Two appends of one file into one Library are each charged the same (`testAppendsCharged`: 761,600
    bytes both times; 763,392 after the sixth review).
- A renamed field that holds a reference keeps it, and the relations audit passes (X3e,
  `testRenamedDefs`).
- `testLoadCost` failed under parallel ctest once D1 was in (charged under the most seen, 1,000-byte names,
  Scene first). A kept field is now charged its type a third time, the copy kept for the load
  (`keptTypes`). The upper bound is 1,160 + 7.5 × (name bytes − 8), plus a quarter.

**Benchmark**, three runs (medians, ms):

| Row | Run 1 | Run 2 | Run 3 |
|---|---|---|---|
| Objects: save / load | 537.59 / 347.23 | 547.04 / 344.66 | 553.28 / 347.24 |
| Stand-in: save / load | 501.15 / 380.26 | 496.34 / 376.57 | 536.81 / 377.09 |
| One value no channel takes | 558.57 / 388.08 | 549.75 / 386.08 | 555.39 / 387.18 |
| A schema per object (20,000) | 268.54 / 195.07 | 263.80 / 193.41 | 261.95 / 194.89 |

- Same-build loads are no slower:
  - Objects load in 345–347 ms, against 347 in the fourth review.
  - The row with a kept field (`note`) reads by position and loads in 386–388 ms, against 390–393.
  - Heap per object is unchanged.

**Planted faults**, each caught:
- D1, always by name → the roles test (X1), `testKeptTakeable`, `testKeptNamedLikeNewChannel`.
- D2, own fields absent → the roles test (other build, `transformVersion`: the read fails).

**Expectations that changed:**
- `testKeptNamedLikeNewChannel`: the field is consumed at the next load → it stays kept, and the re-save
  is the same bytes.
- `testVersions`: a newer build's `extra` is consumed by this build's reload → it stays kept with `scale`.

### Sixth review (2026-12-12)

The sixth review re-ran the differential (78 of 88 steps equal to master, 10 better, none worse). D1 and D2
held under attack. It found one bug that had to be fixed, plus stale documents and smaller items.

**The bug and its fix:**
- A kept field named like an own field was lost when the file passed through a build with another layout.
  - T1: build A (`io.type` v0) keeps a field named `transformType`, `transformVersion`, `flags`, `locks`,
    `parent` or `data`. Loaded in B (`io.type` v1, an upgrade), the field was gone, and back in A it was
    still gone.
  - T7: an upgrade renames `linked` onto `parent`, or `extra` onto `flags` or `transformVersion`. Loaded
    in a build of the same version with one more channel, the field was lost, and with `parent` its
    reference too.
  - The cause: a read by name offered every field of an own name to the own definition, which consumed
    each one it accepted. Master kept such fields apart from the own fields, in its channel section.
- **The fix: an own field read by name takes only the last field of its name.**
  - Every earlier field of that name is kept whole. Since D2 the last one is always the writer's own,
    written present.
  - How: `FieldView::lastOfName`, which only the object's read view sets, for its own fields and a
    numbered object's `channels`. For a view that reads by position, lib makes plans in which every field
    but the last that maps to such a definition is kept whole, with form 1: offered to nothing, and shown
    to no migrator (`FieldMatches::Entry::lastOnly`, charged when made, made only when a schema has such a
    field twice). They serve both the read by name and an upgrade.
  - Channels keep their rule: each field of the name is offered in turn, an accepted one is consumed,
    and the last accepted stands. `object.h` and `schemas.md` state both rules side by side, and
    `file-format.md` states them for a foreign reader.
- **The absent case**, pinned by `testOwnNameAbsent`: another build's file has a kept field of an own
  name and the own field of that name absent. Only a writer older than D2, or a hand-built file, writes
  that. The own field keeps its default, and the earlier field is kept.

**Seen to fail first**, on 7748d09's library with the new tests:
- `testOwnNamesOtherBuild` now also checks the kept field, for each of the six names. It was gone in B
  (the upgrade), back in A, and in A and in B for a waiting object. The object's own values were right
  in every case.
- `testRenamesOntoOwnNames` (was `testRenameOntoParent`) adds T7's renames and the build with one more
  channel:
  - `linked`→`parent`: `parent` and its reference were lost (users 1 → 0).
  - `extra`→`flags` and `extra`→`transformVersion`: the field was lost.
- `testOwnNameAbsent`: flags became 1, and nothing was kept.

**Planted fault:** with `lastOfName` false (an own field consumes earlier fields), the roles test and
the differential's renames fail.

**The documents:**
- A waiting object's type can arrive in two ways, and they differ in one case. `object.h` and
  `schemas.md` now say so, with T4's example:
  - **Saved while it waits, then loaded where the type exists:** the payload ends in this build's
    layout, so the load reads by position, and an earlier kept `size` 2.5 stays kept.
  - **The type registered while the object waits (`readObject`):** the kept fields are read by name, and
    the channel consumes the 2.5.
  - The channel's value is the same either way.
- `file-format.md` now covers what a foreign reader needs:
  - `transformVersion` is present when a kept field has that name.
  - A writer must write its own field present when it keeps a field of that name.
  - It has the by-position rule.
  - By name, the last field of an own name is the object's own.

**The smaller ones:**
- `chargeOnce` keys on the load's budget, which is now only ever a `LibraryFiller`'s:
  - `LibraryFiller::read` takes the filler, not a budget pointer.
  - `~LibraryFiller` forgets the filler's marks, so no other load meets them at a reused address.
  - `readPayloadFields` has no `BlockReader`, so it never reaches `chargeOnce`. Its stack budget can't
    leave a mark.
  - Nested loads can't happen (`LibraryFiller::ready`).
- `testAppendsCharged` was planted against: with the marks kept by the Library rather than the load,
  the second append took 377,344 bytes against 763,392, and the test failed.
  - A mark keyed without the load but still dropped at the scope's end passes, as it should: one scope
    is one load.
  - The bound is now 763,392 both ways (761,600 before): `FieldMatches::Entry` grew by the `lastOnly`
    plans.
- T6, a deleted parent, compared with master by building the same program against master's library:
  - Both builds are byte-stable only from the second save on.
  - Master: 1,044 → 975 → 975 bytes.
  - This branch: 1,745 → 1,698 → 1,698 bytes.
  - A save nulls the row of a pointer to a deleted block, and the reload writes it as a null. Tracked,
    not fixed: it is master's behavior.
- `block_fields.cc`: the stale comment is gone, and the comment above `charged` says what `charged` and
  `markCharged` each do.
- No benchmark run: the by-position path is unchanged, and the new plans apply only to a read by name.

**Expectations that changed:**
- `test_scene_formats` `testObjectFields`: a kept `parent` pointer and a kept `flags` 1, before the own
  fields of those names, were consumed. Now they are kept: 8 kept fields → 10.

**Tracked:**
- After the target of a pointer is deleted, the first re-save differs from the first save. The row the
  save nulled is written as a null pointer. From then on the bytes are stable. Master does the same.

**Expectations against master**, every test file on master that this branch changes (`git diff
master..HEAD -- tests/`). F: a consequence of the format; I: an improvement; L: a loss.

| Test | Master → now | Why | |
|---|---|---|---|
| `test_library_v1` `checkFixture` | 4 objects live → placeholders (`MissingType`, version 1), issues 2 → 6 | old-form objects aren't read (the owner's decision) | L |
| `test_library_v1` generator | file versions (2, 1) → (2, 2) | objects have a schema, which a version 1 reader can't open | F |
| `test_drive_assign` `objectOfType` / `testObject` | `unread()` 1 / 0 / 1 → `unreadFields()` 1 / 0 / 0, and 1 from a payload that holds it | values of another type are kept fields; `assign` takes the payload's file data as it is (fourth review; was 1 / 0 / 1) | F |
| `custom_io_doc.h`, `test_scene_custom_io`, `test_scene_custom_hostile` | `schemaCount` n → `kObjectSchemas` + n | objects add their layout's schema | F |
| `io_doc.h` | `Fields` (entries) → `ObjectFields` (fields of a schema) | payloads have schemas | F |
| `test_scene_io` `testMissingType` | `unread()` 8, 0 under TRS and after its save → `unreadFields()` 8 throughout, under TRS and after its save too | where kept values live; written whatever the type (fourth review; was 8 / 0 / 8) | F, I |
| `test_scene_io` `testOtherVersion` | `unread()` 3 / ≤ 2 / 1 / 2 / 2 → `unreadFields()` 3 / 0 / 1 / 2 / 2 | the round trip leaves nothing over | F, I |
| `test_scene_io` `testUnread` | 5 kept, 5 after a change of type and back; target users 0 while the type is another | 5 throughout, written under the other type too; users 1 throughout | I (only once the fields are also written, which the fourth review's fix 1 made true; before it, a save under the other type failed) |
| `test_scene_io` `testHostile` | no name left by an old payload | also none by fields that disagree with the record name | I |
| `test_scene_formats` `testObjectFields` | 9 kept → 10, named | the input is fields now; a pointer field holds one reference; an own field by name takes only the last of its name (sixth review; was 8) | F |
| `test_scene_formats` `testOldNullPointerField` → `testNullPointerField` | a null-pointer entry kept as Undefined → nothing kept, `parent` not set | an unset Optional pointer is absent in a schema | F |
| `test_scene_formats` (now `test_scene_object_versions`) `testLittleOfAFile` | entries `#i` → field `channels` | numbered layout | F |
| `test_scene_formats` `testVersions`, no upgrade | `size` in `unread()` (plain) → kept whole in `unreadFields()` | an untouched field keeps its def and type | I |
| `test_scene_formats` `testVersions`, copy writes channels | copy's 2 entries dropped → both kept | nothing is dropped by an edit | I |
| `test_scene_formats` `testVersions`, this build's channels over a newer file | `unread()` empty → `scale` kept | as above; `extra` is the last one accepted | I |
| `test_scene_formats` `testWriteDropsWaitingRefs` → `testWriteKeepsWaitingRefs` | entry and target dropped (users 0, a rescan) → kept (users 1, none) | as above | I |
| `test_scene_formats` `testResolveRewritesRefs` | `unread()` 1 → 1 after a read, 0 and users 0 after `readObject` | the same in `unreadFields()` (2 → 2 → 1; the waiting `x` stays) | F |
| `test_scene_formats` `testLoadCost` (now `test_scene_object_load_cost`) | 3,000 kept entries cost 1–8 × `sizeof(BlockEntry)` | charge, held and peak per field, names of 8–1,000 bytes, both record orders, an upper bound | I |
| `test_scene_formats.cc` | one file → three (`_versions`, `_load_cost`) | the 35 KB rule | — |
| `tests/CMakeLists.txt`, `tests/bench/CMakeLists.txt` | — | new tests and `bench_objects` | — |
