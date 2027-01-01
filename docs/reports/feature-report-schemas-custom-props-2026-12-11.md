# Feature review: schemas in library files, and custom properties (2026-12-11)

- **What was reviewed:** Track A step 5, stages L1 to U3 and F5's documents: litestl's serializer
  (`io/record.h`, `io/record_value.h`), schemas in library files, payloads of fields, migrators, definitions
  as data, reading without the kit, custom properties and the Pointer member that takes any block. The
  references are [schemas.md](../schemas.md), [file-format.md](../file-format.md) and
  [custom-properties.md](../custom-properties.md); the plan is
  A5.
- **How:** a fresh agent did the review. The agent received the headers, the bindings, the documents, the goal and
  design of the plan, and the sources of the two hosts (forgedcc's render kit and UberTopo). The agent did not
  receive the authors' reasoning. The agent read code and built nothing. Its findings were fixed on a branch, which
  a second fresh agent then reviewed; that review's findings are the second table.
- **Outcome:** no finding against how references are counted or how a file is bounded. The findings are about
  what the format fixes for good and about rules that were only documented. Twenty-six findings in the first
  review: seventeen fixed, eight deferred and one left as it is. Twelve in the review of the fixes: eleven
  fixed and one stated as a rule of the format. The fixes are commits `c5a2bfc..c68f443`, with litestl `319ba7d` (PR #50).
- **Why now:** no released product writes these files. Changes to the format were cheap on this day and
  won't be after the hosts adopt it.

## Findings and what was done

| # | Finding | Done |
|---|---|---|
| 1 | A definition written as data left a part out whenever it equalled the code's default (precision, list and bytes limits, ranges, a UI name derived from the name, the bit positions of the access flags, each kind's default value). A later change to any of those would have changed what old files mean | Fixed. Every left-out part has a format constant of its own in `props/def_data.h`, the access flags have their own bit mapping, and a UI name is left out only when it equals the name. `test_format_constants` pins each by literal value, and a new access flag without a mapping fails the build. `SCHM` for the 12-field benchmark type went from 639 to 751 stored bytes for a file |
| 2 | Kinds were spelled three ways (`FLOAT` in the command, `"Float"` in definition data), and the range was `min`/`max` in the command but `hardMin`/`hardMax` in definition data | Fixed. Definition data's keys are UPPER_SNAKE, as [naming.md](../naming.md) says for stored keys, from a table of their own. The add command takes `hardMin`/`hardMax` |
| 3 | `KITS` couldn't grow: an entry kind this build doesn't know made the whole chunk damaged, and entries had no length | Fixed. The chunk starts with a layout byte, and each kind is a section with a length. A section of an unknown kind is kept and written back. Damage inside one section's frame costs that section only |
| 4 | coredcc's later-type carrier, tag 0xFE, sat where litestl's document put its own later types | Fixed in litestl (PR #50): tags 0xF0 to 0xFF are reserved for clients. coredcc checks its tag against that range when it is compiled |
| 5 | A reader written from the documents couldn't read a schema: the pointer struct, the encoding of a field's `meta` and `KITS` were specified only in code | Fixed. [file-format.md](../file-format.md) specifies the file byte by byte, with a complete example whose hex dump a test compares with a saved file |
| 6 | A migrator saw each value as the current layout reads it, so a migrator written for version 1 would see something else once a later version changed or dropped that field | Fixed. A migrator sees what a read without the kit gives: the stored types and the stored definitions. `payload_migrators.h` says what that is for each kind |
| 7 | `formerly()` on a type with migrators could lose data, and only a sentence in a document said not to | Fixed. `fields()` refuses it with FailedPrecondition, on a write as well as a read, so the first save in a kit's tests fails |
| 8 | A type's first migrator forced an empty migrator for every older version, and a forgotten one turned old files into placeholders | Fixed. A payload older than the lowest migrator enters the chain there. A gap above the lowest is still an error, and so is a migrator at or above the type's version |
| 9 | Unread fields were a `Vector<BlockEntry>` with conventions inside it that a provider could break by editing it | Fixed. `UnreadFields` is an opaque type; only `lib/` fills one, through an internal header. File bytes are unchanged |
| 10 | `FieldView::owner()` defaulted to the view itself, which a dynamic def's hook can't know about | Fixed. It defaults to null, and a hook must accept a null owner |
| 11 | `BlockWriter::setSchema` was public, unchecked and used only by tests | Fixed. It is reachable only through `detail::PayloadAccess` |
| 12 | Two enums for "a block or an attachment", one of which let `Slot` through to a run-time refusal | Fixed. `PayloadKind` has the two values |
| 13 | `setField`, `removeField` and `renameField` were free functions in `coredcc` | Fixed. They are in `coredcc::fieldedit` |
| 14 | A placeholder's values and definitions came from two calls that could only be joined by name, which goes wrong for a name stored twice | Fixed. `readFields` also gives the values by position (`byField` in TS), in the order of `fieldDefs` |
| 15 | `CustomProperties::def()` and `find()` gave a raw pointer that any undo, load or command could leave dangling | Fixed. They give shared ownership of the definition set |
| 16 | Names: the C++ `withKit` meant something else than the TS one; `count`, `liveDefinitionSets`, `laterType` and `namedEntry` broke [naming.md](../naming.md); a doc comment said a single pointer needs no target | Fixed: `annotateWithKit`, `propertyCount`, `liveDefinitionSetCount`, `isLaterType`, `isNamedEntry` |
| 17 | The guide to fields and migrators was spread over three documents, and didn't cover changing a field's type or splitting a field. `custom-properties.md` cited internals | Fixed. [schemas.md](../schemas.md) has seven walkthroughs, each one a test in `test_schema_walkthroughs.cc` |
| 18 | No way to change a custom property's definition in place; remove and add loses the value | Deferred: tracked in the task list. An addition, which breaks nothing later |
| 19 | No C++ setter for a custom property's value other than by path | Deferred: tracked |
| 20 | A save doesn't warn when one type writes many schemas (data of one block in a default) | Deferred: tracked |
| 21 | A `coredcc.CustomProperties` attachment of a later version isn't listed by `listPlaceholders`, and its `custom` reads as empty | Deferred: tracked |
| 22 | Scripts get a definition in `propertyMeta` form, not as definition data, and the add command takes less than definition data holds | Deferred: tracked |
| 23 | A schema's identity includes UI text, so a changed tooltip sends older files down the slower matching path | Deferred: tracked. The code makes that choice at run time, and the file format does not fix the choice. F5 measured the path at +7% of a load with a bag and level with a view |
| 24 | `FieldLayout` has two error channels: `make`'s Result and `formerly()`'s sticky status | Deferred: tracked |
| 25 | The sibling read functions are named and shaped unevenly, and the TS `readFields` takes id text where commands take a `Ref` | Deferred: tracked |
| 26 | `FieldView::cells` is valid only until the next call, and a `BlockReader` needs its payload to outlive it | Left as it is: both are documented where they are declared, and neither can be held across a call by accident in the code that uses them |

## Findings of the review of the fixes

| # | Finding | Done |
|---|---|---|
| 27 | After fix 6, a migrator that renamed an Enum or Flags field passed on the stored item's number, which the current def read by its own numbering: a renumbered enum read as the wrong item, silently | Fixed. A migrator sees an item as its key, and the current def takes it by key |
| 28 | The format document didn't give the hash that makes an id from a name, or say that an Int holding 64 unsigned bits is two's complement | Fixed. An "Ids" section gives the bytes hashed and the prefix for each place, with an example for each that a test pins |
| 29 | Each kind's own default value (Quat, Mat4, an Enum's first item) was still a code default | Fixed, as finding 1: `defdata::formatDefault`, pinned by literal value |
| 30 | Tag 0xFF reached files in named entries (a kept field after a provider goes back to `bag()`) without being documented, and such a field never reached a def again | Fixed. The tags are reserved in the document, and `fields()` reads such an entry as the kept field it was. A read that runs migrators still keeps it as an entry: tracked |
| 31 | The document didn't say that a record may hold two fields of one name, or which wins | Fixed: the later one wins, and a writer writes kept fields before its own |
| 32 | `KITS`: a damaged known section cost the intact unknown ones; kept sections followed another rule than known kinds when files are appended | Fixed. The document also says kept sections are never pruned, and that a layout byte other than 0 drops the chunk with an issue |
| 33 | Definition data didn't round-trip byte for byte in two cases (`dynamic` on a kind without items, an empty UI name) | Stated as rules in the document: what a writer may not write |
| 34 | Nothing caught a new access flag without a mapping | Fixed: it fails the build |
| 35 | The refusal of finding 7 fired only on a read, so a kit whose tests don't load what they save would ship it | Fixed: `BlockWriter::fields` makes the same check |
| 36 | A migrator at or above the type's version was silently ignored | Fixed: refused, on a read and on a write |
| 37 | `detail::UnreadAccess` was declared in a public header | Fixed: it is in the internal `lib/unread_access.h` |
| 38 | Not covered by a test: `UnreadFields` copied, moved and assigned against live references; `byField` for an attachment; a hook with a null owner | Tests added. The test app's one hook that read its owner checks for null |

## What a host changes to build against this

Neither forgedcc nor UberTopo uses any of the changed names today; both were read for it.

- `fields()` takes and gives `UnreadFields` where it took a `Vector<BlockEntry>`.
- `PayloadMigrators::add` and `kitOfType` take `PayloadKind`.
- The migrator helpers are `fieldedit::setField`, `removeField` and `renameField`.
- A type with migrators renames in a migrator, never with `formerly()`; its lowest migrator is below its
  version.
- A dynamic def's hook accepts a null owner.
- `CustomProperties::def` and `find` return `std::shared_ptr<const PropertyDef>`.
- `core.customProperty.add` takes `hardMin` and `hardMax`.
- TS: `isLaterType`, `isNamedEntry`; `readFields` also returns `byField`.
- A file that master wrote between F4 and this review holds `KITS` in the old layout and definition data
  with the old keys. `KITS` reads as an issue and is written again in the new layout. Definition data with an
  old `kind` key fails as a definition (`props/def_data.h`): a kit's own layout still reads the field by its
  name and type, a custom property with it is kept unread and written back, and a read without the kit gives
  the value as stored. No such file is known outside the tests.

## Not verified

- The second review ran nothing but a script that decoded the document's hex dump; the rest is from reading.
- No fault was planted for the build check of finding 34.
- The rule for kept `KITS` sections on append is tested through `FileKits`, not by appending two files.
