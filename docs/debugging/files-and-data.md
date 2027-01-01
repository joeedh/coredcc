# Debugging: Files and data

Part of the [debugging guide](../debugging.md), which has the entry format. Areas here: Files, Migrators, Custom properties, Library, Kits.

## Files: "this object was saved before objects had a schema" on load
- **Symptom:** a file opens with one issue per object, "this object was saved before objects had a schema,
  and only a build from before that change can read it: this build keeps it and saves it unchanged, so open
  the file in such a build to work with it". The objects are missing from the viewport and the outliner;
  `listPlaceholders` lists them, a script's `scene.objects["name"]` finds none, and an evaluation skips
  them. The load report keeps the first 1,000 issues and counts the rest, so a file of 100,000 old objects
  reports 100,000 and holds 1,000.
- **Cause:** the file was saved by a build before 2026-12-12, whose `coredcc.Object` payloads were named
  entries (payload version 1). This build reads only fields of a schema (version 2) and keeps each old
  object as a `MissingType` placeholder holding its payload.
- **What it means:** nothing is lost while the file is only opened and saved: the old payloads are written
  back byte for byte, and a file with nothing else new keeps `minReader` 1. A file that is given new
  objects and saved holds old objects that no build after the change reads and new ones (`minReader` 2)
  that no build before it reads. Open the file in an older build to keep working with the old objects.
- **How to spot an old-form object:** `Datablock::placeholderData().version == 1` on a block of type
  `coredcc.Object`, and its payload has no schema (`placeholderData().schema` is null). A version-2 payload
  without a schema fails as damaged ("an object payload without a schema: the file is damaged"), as does
  version 0 or a version 1 with a schema ("an object payload of version 1, with a schema: the file is
  damaged"), and a numbered payload without a type name ("an object payload without a transform type:
  the file is damaged"). A new
  object's payload's record type name starts with `coredcc.Object` (`docs/file-format.md`).

## Library: A relations audit fails: "the relations index is stale"
- **Symptom:** `Library::auditRelations()` (or `collect()` while `auditsRelations()`, or `CommandDoc` after a
  command, undo or redo) fails with Internal: "the relations index is stale: a reference of 'X' to 'Y' changed
  without writeRef(owner, ...) or noteRefsChanged(owner)".
- **What it means:** block X's `forEachRef` now reports a different number of references to Y (of some kind) than
  the index counted. If X has no entry in the index at all, Y is any target X reports, or "nothing" when it
  reports none; "a block with no record" is a target that isn't in the Library.
  Some write to one of X's cells wasn't reported with X as the owner.
- **The usual causes:**
  - a cell assigned directly (`cell.target = ...`, or a struct copied over one) instead of `writeRef(owner, ...)`;
  - `initRef` on a cell that then joined X's list without `noteRefAdded(X, cell)`, or a cell that left without
    `noteRefRemoved`;
  - a report naming the wrong owner: another block's handle, or a `Scene` method given a handle that isn't the
    scene's own block (it is then a null owner, and nothing is reported);
  - a provider whose `forEachRef` changes what it reports without any write (a kind that depends on state, cells
    built on the fly), or a block restored by the host's own undo without `noteRefsChanged(X)`.
- **The same message from a delta** ("stale", naming X and the target it lost): `noteRefRemoved` or
  `writeRef(owner, ...)` took away a reference the index never counted. It is reported once, and the block is
  enumerated again, so the next audit passes; the missing report happened earlier, when that reference came in.
- **Finding the writer:** turn the audit on (`setAuditRelations(true)`) and call `auditRelations()` after smaller
  and smaller steps of the failing test; the first step after which it fails holds the write. Then look in that
  step for writes to X's cells (search for the cell's member name), and check each names X. A quick check that a
  report is the culprit: add `noteRefsChanged(X)` after the suspect write; if the audit then passes, the write
  was the unreported one.
- **The other audit messages** ("has an entry for a block that isn't indexed", "reverse table names a user ...",
  "reverse table misses users") are bugs of the index itself (`lib/relations.cc`), not of a writer. "a provider's
  forEachRef failed" means a provider set a sticky error while being enumerated; take the error to see why.

## Files: A test fails because it took version 2 to mean "a newer build"
- **Symptom:** after `kVersion` moved to 2, a test that builds files by hand (`RawFile`) expects Unsupported and
  gets InvalidArgument, or a golden differs in one byte and the checksum.
- **Cause:** the test wrote `2` where it meant `kVersion + 1`. A code a build doesn't know is "from a newer
  build" (Unsupported) only in a file of a later version than its own; in its own version it is damage
  (InvalidArgument). Found in `test_io_review` in A5 stage F1.
- **Fix:** write versions relative to `detail::libio::kVersion`. Regenerate a golden from the test's
  "the golden is now:" output, after checking which bytes differ.
- **How to spot it next time:** search the tests for a literal version beside `RawFile::version` or
  `minReader`.

## Files: "coredcc assertion failed: ... (a NUL in a name, key or string)" while reading fields
- **Symptom:** a hostile or damaged payload of fields aborts in `base/text.cc` instead of failing its read.
- **Cause:** litestl allows a NUL in a record's names, strings and enum items; coredcc's strings don't.
  Any text from a record that becomes a `PropValue`, a `KeySegment` or a name has to be checked first.
  Found in A5 stage F2 by `test_fields_hostile`: a pointer's key segment was built after the damage was
  noted.
- **Fix:** check with `memchr` before building the string, and skip the build once the read is failed.
  Names in a schema are checked once per schema (`detail::cleanNames`), not per block.
- **How to spot it next time:** `test_lib_fields_hostile` flips every bit of a payload. Run it after
  any change to `lib/field_map/read.cc`.

## Files: A field of a payload of fields is read into the wrong def, or a pointer into the wrong block
- **Symptom:** values load into the neighbouring field, or every pointer of a list names its first target.
- **Cause:** the two places an index is kept: a file schema's field index against the layout's def index
  (`FieldPlan::def`, from `matchFields`, kept per pair of schemas for a load), and a `Ref`'s ordinal into
  the block's rows, which counts the `Ref`s in the record's order across all fields.
- **Fix:** a plan is keyed by both schemas (the file's and the layout's), never by the layout alone; a
  writer appends a row each time it writes a `Ref`, in the order it writes them.
- **How to spot it next time:** `test_fields_unread`'s `test_two_schemas` and `test_thousand_pointers`.

## Files: `fieldDefs` gives a field no def, or `readFields` leaves a field out
- **Symptom:** `fieldDefs` (`lib/read_fields.h`) answers NotFound or InvalidArgument for a field, or a
  field written with a value is missing from `readFields`'s struct.
- **Cause, by `why`:**
  - NotFound: the field has no meta. Its schema was written before stage F4, or it is a field kept
    unread, which carries its one-field type and no def.
  - InvalidArgument: the meta isn't a def this build can read: damaged, of a kind this build doesn't
    know, or nested past 12 levels. The message says which part. "isn't of the field's type": the def
    maps to another field type than the field has (a damaged or hand-made schema, or a pointer whose
    def names another target than its `type` meta).
  - `isLaterType`: the field's type is a later build's; its value is skipped, never guessed.
  - `isNamedEntry`: the field holds a named entry kept whole (tag 0xFE); its value is skipped too.
  - To see a field's value beside its def, use `FieldValues::byField[i]` with `fieldDefs(...)[i]`: the two
    are joined by position, and a name stored twice has an entry at each place.
- **How to check:** `defValueFromBytes` on the field's `meta()` gives the data as a value; print it
  with `toString()` and compare with the table in `props/def_data.h`.

## Files: A file saved by a host has a KITS chunk that an older golden doesn't
- **Symptom:** a saved file grows by a chunk; a byte-for-byte golden of a host's file fails.
- **Cause:** a type it writes is owned by a kit other than `core`, so the save names that kit
  (`lib/io/kits.h`). Types registered outside any kit, and `core`'s, add nothing.
- **Fix:** regenerate the golden; the chunk isn't critical, so older readers still load the file.
- **How to spot it next time:** load the new file and look at `Library::fileKits()`: it lists each kit and
  type the chunk names ([schemas.md](../schemas.md), "In a file").

## Custom properties: A custom property's undo fails: "definitions aren't those this step was made for"
- **Symptom:** undo or redo of `core.customProperty.add`, `.edit`, `.remove` or `.rename` leaves a sticky error that
  says the block's definitions aren't those the step was made for, and the block is unchanged.
- **Cause:** something changed the block's custom properties outside the history after the step ran:
  `CustomProperties::add` and the other C++ calls, which aren't undoable. Each step keeps the set of
  definitions before and after by pointer and refuses to act on another.
- **Fix:** make the edit with the commands, or only on a library whose history is clear (setting a block
  up), or clear the history after it.
- **How to spot it next time:** `CustomProperties::def(lib, block, i)` lists what the block has; the step's
  record holds `before` and `after` (`scene/custom/commands.cc`).

## Custom properties: A block's custom properties can't be edited after a load: "can't be read"
- **Symptom:** after a load, `CustomProperties::add`, `edit`, `remove` or `rename`, or the four commands, refuse a
  block with "custom properties ... can't be read", and `custom` is empty, though the file had properties.
- **Cause:** the attachment stayed opaque. Its payload was of a later version, had no schema, didn't fit
  its schema, passed the load's limit, or had no field at all; or this build registers the type Transient
  (a build before U2). The load report has an issue for the block that says which.
- **Fix:** none needed to keep the data: a save writes the opaque attachment back as it was read. To edit
  it, load the file in a build that reads it.
- **How to spot it next time:** `lib.hasAttachment(block, type)` is true while `lib.attachment(block, type)`
  is null. A property that is missing but whose neighbours read is a field kept unread, not an opaque
  attachment: look in `custom::dataOf(lib, block)->unread` (`scene/custom/internal.h`).

## Migrators: A block stays a placeholder: "has no migrator from version N"
- **Symptom:** a load, an append or `resolvePlaceholders` leaves a block (or an attachment, as opaque) with
  the issue "fields: the block type 'T' has no migrator from version N, so its payload of version M can't be
  read as version V". It loaded before the type registered migrators.
- **Cause:** once a type has any `PayloadMigrators` entry, `in.fields` needs one for every version from the
  lowest migrator to the registered one, and checks the whole chain before it runs any. A payload older
  than the lowest migrator (version 0 too) enters the chain at the lowest one, so only a missing version
  above it is a gap: a type with migrators for 1 and 3 but not 2, say.
- **Fix:** register a migrator for each missing version, one that returns ok if the step changed nothing a
  migrator sees. A kit registers them with its types.
- **How to spot it next time:** `rt.ext<PayloadMigrators>().find(kind, type, v)` for each v from the
  payload's version (`placeholderData().version`) up.

## Migrators: A migrator doesn't see a field the payload has
- **Symptom:** a migrator's `fields.field("x")` is empty, though the file has `x`.
- **Cause:** a migrator sees only what this build can read as a value, by the name it was stored under. Not
  shown: a field of a later litestl type, a named entry kept whole (a list or struct with an item of an
  unknown tag), a pointer set to null, a value nested 32 levels deep, and the earlier fields of a name
  stored twice. Those are read as without migration. Former names (`FieldLayout::formerly`) apply after
  the whole chain, so a migrator sees `rough`, not `roughness`, even one of a version after the rename.
- **Fix:** match the stored name. A type that has migrators renames fields in the migrator of the version
  that renamed them (`fieldedit::renameField`). With `formerly()` as well, `fields()` fails with
  FailedPrecondition.
- **How to spot it next time:** `writePayload` the block in the old build and list its schema's field names;
  a hand-made reader with `PayloadAccess::setSubject` runs the chain in a test.

## Migrators: A read fails with "has migrators and its layout has former names"
- **Symptom:** every read of a type fails with FailedPrecondition, and its blocks stay placeholders.
- **Cause:** the type has migrators and its `FieldLayout` has `formerly()` names. Former names would apply
  after the chain, where no migrator sees them, so `fields()` refuses the two together.
- **Fix:** drop `formerly()` and rename in the migrator of the version that renamed the field, with
  `fieldedit::renameField`; or, when the first migrator came after the rename, in the lowest one.

## Migrators: A migrator gives another result after a later version changed the type's defs
- **Not a bug, since the feature review:** a migrator's input is read from the file alone, by the field
  types and defs the file stores, never by the type's current layout. If a migrator's result changes with
  the layout, check that it doesn't read `Library` state that changed too. `test_input_from_file_alone`
  pins this for dropped, retyped and renumbered fields.

## Migrators: After a chain, a value is wrong but the same file reads right without migrators
- **Symptom:** a field the migrators don't touch has another value, type or reference kind after a migrated
  read than after one without migrators.
- **Cause:** a bug: the rule (A5's "F3 results", "Review") is that a field the chain didn't change reads
  exactly as without migration. The F3 review found three ways this broke: a later null dropped before the
  chain, an earlier field of a name kept unread instead of offered, and unread fields rebuilt from their
  values (which lost their stored types, and took reference kinds by target, swapping weak and strong).
- **How to spot it next time:** `test_lib_fields_migrate_keep` reads one payload by hand with and without a
  subject (`PayloadAccess::setSubject`) and an identity migrator, and compares the defs and the unread
  entries byte for byte; add the failing payload to it.

## Files: Reading fields asserts "handles are non-negative"
- **Symptom:** a damaged payload of fields trips `KeySegment::ofHandle`'s assertion in a debug build.
- **Cause:** the pointer reader made the key segment before it checked the handle read from the file. Found
  by F3's damage test, which flips each bit of a payload that has pointers with key segments.
- **Fix:** `lib/field_map/read.cc` checks the handle first and reports the payload as damaged.
- **How to spot it next time:** a value read from a file goes through the same check the entries reader
  (`props/value_io.cc`) makes before it reaches an asserting constructor.

## Files: An object's save of a file it didn't change differs from the file
- **Symptom:** loading a file and saving it again, with no edit, changes an object's payload or the `SCHM`
  section (`test_scene_object_invariants`'s `testSameBytes` fails).
- **Causes seen** (the object schema's second review, 2026-12-12):
  - a field was given a def it didn't have in the file (a waiting object's plan made defs for values written
    without one); the rule now is that no def is made for a field that had none;
  - a field the record left out (its presence bit clear) was dropped by the read, so the schema written back
    lacked it. `ObjectReadView::keepsAbsent` keeps such fields as absent ones (`kKeptFieldTag`, value Bool
    false);
  - (third review) an absent field named like a channel was kept while the object waited, written as a
    kept field once the type arrived, and dropped by the next typed read, so the first re-save after the
    type's arrival differed from the second. Now the arrival consumes it, as a typed read does.
- **How to spot it next time:** print `payloadFieldDefs` of both payloads. Look for a field that is missing or
  extra (or whose def changed), because that field points to the cause. Compare `unreadFields()` with what a
  read through a layout without defs keeps (`keptOf` in the test).

## Files: A value another build refused comes back, or a save loses it
- **Symptom:** after an edit, a save, an undo or a copy, a field another build wrote is gone, or the next
  build reads an old value instead of the one this build wrote.
- **History:** the second review wrote a refused value in its channel's place while the channel held the
  default, and dropped it once the channel changed (`dropRefused`). The third review (2026-12-12) found
  that this lost fields on saves and undos and changed bytes on const paths, and removed it.
- **The rule now is master's:** kept fields are written first and the object's own after them; a reader
  takes the last field of a name its channel accepts. Nothing drops a kept field. If a value seems to come
  back, check which field is last in the record (`payloadFieldDefs`) and whether the reader's channel
  accepts it (`detail::takeValue`).
- **Where it's pinned:** `tests/scene/test_scene_object_master.cc` (master's results, case by case) and
  `test_scene_object_invariants`'s `testConstPaths`.

## Library: The relations index forgets a block's references after a provider failed twice
- **Symptom:** after a provider's `forEachRef` failed, `usersOf` misses a user whose cells are plainly there, or
  a later `auditRelations()` says the index is stale for a block that reported every change.
- **Cause:** `forEachRefWith` reports a failure only when the provider sets a *new* sticky error. While one is
  still pending (nobody took it), a second failing enumeration looks like success, and a rescan records the
  cells it got before the failure (often none) as the block's references, and marks it clean. Found in S3 of the
  relations-index plan: `destroyFromHistory` settles once to find Strong users and again before its sweep, and
  takes the sticky error only at its end.
- **Fix:** `Library::forEachRefWith`, through which every enumeration of a provider or attachment passes,
  takes any pending sticky error before calling the provider and checks whether the provider set one. If it
  did, the call fails (its Status carries the provider's message) whether or not an error was pending. The
  earlier error then goes back as the sticky one (the first error wins, as in `Runtime::setStickyError`);
  with none pending, the provider's stays sticky as before. Tests: `tests/drive/test_relations_sticky.cc`.
- **How to spot it next time:** a provider failure in the log, then a stale index; `RelationsStats::rescans`
  moved for the block although its rescan should have failed.

## Library: A crash in `PropValue::operator=` from `Vector::contract`, in release builds only
- **Symptom:** an access violation in `PropValue::freeHeap`, called from `PropValue::operator=` inside
  `litestl::util::Vector<T>::contract()`. Release only, and not every run.
- **Cause:** litestl's `contract()` move-assigns elements into memory it just allocated, which holds no
  constructed objects. `PropValue::operator=` then frees whatever heap pointer the garbage looks like. Any
  element type whose assignment reads its old value is affected.
- **Fix:** don't call `contract()` on a Vector of such types. Size it first with `reserve_exact(n)` and append
  (`scene/custom/data.cc`, `install`). litestl fixed `contract()` in PR #48 (`e85a8a5`, pinned since
  2026-12-11), and copy assignment, which destroyed its elements twice when it had to grow.
- **How to spot it next time:** symbolize the crash frames (`llvm-symbolizer --relative-address`) and look for a
  call to `contract` that calls `operator=`.

## Kits: a core feature's first use fails in a strict host, "'core.x' is registered outside a kit"
- **Symptom:** the first call of a coredcc feature fails only in a host with strict kits, such as forgedcc's:
  FailedPrecondition, "coredcc.CommandRegistry: 'core.group' is registered outside a kit, which this host doesn't
  allow (strict kits)". The native tests pass, because their Runtimes aren't strict.
- **Cause:** coredcc registers some commands on first use (`core.group` at the first `beginGroup`,
  `core.property.set` at the first edit), in whatever kit scope the caller has open. A script's top-level call has
  none, and strict mode refuses that.
- **Fix:** open a `CoreKitScope` around the lazy registration (`command/executor/groups.cc`, as
  `command/set_property.cc` does), so core owns it.
- **How to spot it next time:** a lazy registration, `find(...)` then `add...` on a miss, with no `CoreKitScope`.
  `tests/bind/test_bind_kits.cc`'s `test_late` makes each one in a strict Runtime; add a new one there.
