# A2 stage P1b: pointers that a block keeps inside a list or struct

- Status: built (2026-12-08): K1 `f5e3fa3`, K2 `ab608ba`, and K3 with the times and the documents. §12 says
  what building found. Draft 2 (2026-12-07) was revised after its pressure test (§11). The owner asked for
  the stage on 2026-12-07. What works is in [values.md](../values.md), "Pointers a block keeps".
- Part of: [A2: list, struct and bytes values](2026-12-04-a2-list-struct-bytes-values.md) (task list row 12e). That
  plan's §3.9 has the first design and §13 has the pressure test that broke it. This file replaces §3.9's
  P1b part. Where the two differ, this one holds; "What changed from §3.9" below lists the differences.
- Depends on: P1a (`801afeb`) and P2 (`ef97608`), which are on master. Nothing waits on this stage.
- Breaks no host: everything it allows is refused today.

## 1. Goal

A block, or an attachment of one, can keep a List or Struct value that holds pointers into blocks, as a
settable member. The first user is expected to be forgedcc's per-face materials: a list of material pointers
in an object's or a mesh's slot attachment.

Such a value must behave as a single Pointer member with a cell does today:
- the collector sees every target, so a kept target isn't freed;
- duplicate and append remap every target;
- a target that isn't Live (deleted and still in the history, or a placeholder) reads as absent, and comes
  back when the block does;
- undo of a write puts back every link, also those to blocks that aren't Live;
- a save and a load keep every link.

## 2. Non-goals

- A script block type that keeps such a value. `BagRefs` isn't bound to scripts.
- A stored read for scripts (§4.6 refuses the one write that would need it).
- Graph parameters, graph extras, tool settings, remembered inputs and layouts: they go on refusing a
  pointer inside a value.
- A smaller pointer item (264 bytes each today). It is tracked in the task list on its own.

## 3. What exists (checked against master `a093df6`)

- **`lib/bag_refs.h`:** `BagRefs` keeps one `RefCell` for each Pointer property of a bag, by name. The cell
  is the truth for the target. `value()` rebuilds the pointer from it, and `forEachRef` reports it.
  `setAt` refuses a List or Struct def that holds a pointer (`bag_refs.cc:42`).
- **A cell keeps the id of a block that isn't Live.** `Library::resolveRef` answers null for it
  (`library.cc:353`), so a Pointer member reads `Undefined`.
- **`lib/block_io.cc`:** an entry is a name, a tag, its reference rows and a body.
  - `EntryCodec::writeBlockId` always writes index 0. `readBlockId` takes any index the entry has.
  - `BlockReader::bag` takes an entry with one row when its value is a pointer into a block, and with none
    otherwise (`:387`). The rest go in `unread`.
  - An entry of a List or Struct whose body fails with Unsupported is kept whole as bytes (`:264`).
- **`props/value_io.cc`:** `writePart` fails for a Pointer inside a value, and `readPart` answers
  Unsupported for tag 12 inside one. Tag 16 is reserved for it (`value_io.h`).
  - An `Undefined` inside a value is written as tag 0 with an empty body, and reads back. A graph's extras
    and entries without a def can hold one today.
  - `PropValue::ofPointer` of a ref with a null block id is `Undefined` (`props/ref.h`).
- **`api/struct.cc:183`:** `ApiRegistry::add` refuses a settable Value member whose def holds a pointer.
- **`api/resolve.cc`:** `setValue` coerces with the plain `coerce(def, v)`. `widen` reads the member with
  its `get` for a write through a path into the value. `setPointer` resolves its target, so it takes only
  a target that resolves, of the member's struct.
- **`command/set_property.cc`:** `SetProperty` keeps the old and new values that `getValue` gives. For a
  Pointer member with a `PointerAccessor::cell` it also keeps the cell's ids, and writes the cell when the
  old target isn't Live. Pins are a vector, searched for each pin.
- **`command/list_commands.cc`:** the three list commands read the list with `getValue`, change it and
  write it with `setValueUndo`.
- **`props/def.h`:** `coerce(rt, def, v)` narrows a pointer typed as a struct that inherits from its def's
  target. `sameTarget` in `props/ref.h` compares two refs without their types.
- **`PropValue::listEach`** visits a list's items without copying them (since P2).
- **Hosts:** forgedcc's slot attachment and scene view keep a `RefCell` each in typed data, write it with
  `BlockWriter::ref`, and give it as `PointerAccessor::cell`. Neither host gives a `BagRefs` any pointer.

## 4. Design

### 4.1 Two views of a kept value

- **The stored view has every link,** also to a block that isn't Live. A file is written from it, and undo
  keeps it.
- **The live view is what `get` gives.** An item whose target isn't Live is `Undefined` in its place, and
  the list keeps its length. A struct field whose target isn't Live is left out.
- **Why two:** with the live view alone, a write of one item would read the list, change it and write it
  back without the links it couldn't see.
- **A member that keeps pointers in a value gives both:** `ValueAccessor::get` is the live view, and a new
  optional `ValueAccessor::getStored` is the stored view.
  - `ApiRegistry::add` refuses a settable Value member whose def holds a pointer and that has no
    `getStored`. With one it is allowed. A read-only one needs none, as today.
  - It also refuses `getStored` together with `ValueAccessor::save`. Undo would go through `save`'s
    `restore`, which tells the Library nothing of the references it changed.

### 4.2 Cells (`lib/bag_refs`)

- **`BagRefs` keeps a sequence of cells for a List or Struct property that holds pointers,** beside the one
  cell of a Pointer property.
- **One cell for each pointer into a block that the bag's value holds,** in the order a walk of the value
  meets them: a list's items in order, a struct's fields in the value's order, at any depth.
  - An absent item, and a pointer that isn't into a block, have no cell.
  - The walk needs no def. It is a new `visitPointers(value, fn)` in `props/value.h`.
- **`setAt(rt, bag, index, value)`** narrows with `coerce(rt, def, value)`, sets the bag, and makes the
  cells from the value it stored. The overload without a Runtime stays, and doesn't narrow.
- **`value(bag, index)` is the stored view.** It walks the bag's value beside the cells:
  - a cell with the value's own id leaves the pointer as it is;
  - a cell with another id (after a duplicate or an append) gives the pointer that id;
  - a cell with no target (the library unlinked it) makes the place absent.
  - If no cell differs, the bag's value is returned as it is, sharing its payload.
  - If one differs, the rebuilt value is kept in the `BagRefs` with the ids it was built for, and returned
    until a cell changes again. So a duplicated block rebuilds its list once, not at every read.
- **`liveValue(lib, bag, index)` is the live view:** the stored view, with each place whose cell
  `Library::resolveRef` answers null for made absent. When every target is Live it is the stored view
  itself. It isn't cached: while a target isn't Live each read builds the list.
- **`forEachRef` visits every cell,** so the collector sees them, and duplicate and append remap them.
- **The other functions, for a List or Struct property:**
  - `reset` drops its cells.
  - `isSet` is the bag's `wasSet`.
  - `find(name)` answers null, and `cell(name)` is a programming error (a `CDCC_CHECK`).
- **If the cells and the value's pointers disagree in number,** the host wrote the bag behind its
  `BagRefs` (`PropertyBag::setAt`, `copyEntry`). The stored view is then the bag's own value, and
  `BlockWriter::bag` fails with Internal, as it does today for a pointer that has no cell.
- **A pointer with a key** into a Live block reads as present in the live view whether or not the keyed
  item is still there, as a bag's Pointer property does today.
- **A def's default can't hold a pointer inside a List or Struct** (`validate` refuses it): an unset
  property has no cells, so nothing would keep a default's targets.
- **A host member that keeps pointers in a value** keeps the value in a bag with a `BagRefs`, both in the
  block's data, reports `forEachRef`, and gives `get` as `liveValue`, `getStored` as `value`, and `set` as
  `setAt`.
  - A `BagRefs` made for one serialize or deserialize (forgedcc's bags of plain fields) can't keep
    pointers: its cells die with it. That is so for a Pointer property today.
  - A host that writes through `setAt` itself, outside `setValue`, calls `Library::noteRefsChanged`.
  - A host that keeps its own `RefCell`s in typed data (forgedcc's way for one pointer) writes them with
    `BlockWriter::ref` and reads them with `BlockReader::ref`, a count and then each, as it does one. It
    builds both views itself; `mapPointers(value, fn)` in `props/value.h`, which the two views above are
    made with, is there for it. Tag 16 is then not involved.

### 4.3 Files

- **A pointer inside a value has tag 16,** with the body a Pointer has.
  - An absent item stays what it is today: tag 0 with an empty body. So a file that exists reads as it
    did, and a list with no pointer in it is written as it was.
  - Tag 12 inside a value stays Unsupported to read.
  - A build from V3 to P2 doesn't know tag 16, and keeps the whole entry as bytes with its rows. A list
    whose every item is absent has no tag 16 and no rows, so such a build reads and writes it unharmed.
- **Rows.** `EntryCodec::writeBlockId` gives out 0, 1, 2 and so on within an entry, in place of always 0.
  - `readBlockId` counts its reads. A List or Struct entry is well formed when the body read as many
    indices as the entry has rows, in the order 0, 1, 2. One that isn't is kept whole as bytes, as an
    entry with an unknown tag inside is.
  - A Pointer entry reads as today, whatever index it has.
- **`BlockWriter::bag`** writes the stored view of such a property, with enums as keys. The entry's rows
  are one for each pointer into a block in the value it writes, in order, of the `BagRefs`' kind.
- **`BlockReader::bag`** takes a well-formed List or Struct entry with rows, and sets it with
  `setAt(rt, …)`, which makes the cells.
  - A row that the save nulled (its target wasn't saved) reads as a ref with a null id, which is
    `Undefined`: the item comes back absent, and has no cell. The entry then has one row more than
    pointers, which is why the reads are counted and not the pointers.
  - `keptValue` compares pointers with `sameTarget`, so a narrowed type is no loss.
- **A List or Struct entry with rows that nothing takes is kept as bytes with its rows,** never as a parsed
  value. Written again from a parsed value, the pointers after a nulled row would take the wrong rows.
  - `readEntry` hands out the body's bytes beside the parsed value. The payload outlives the reader, so
    they are copied only when the entry is kept.
  - In `BlockReader::bag`: an entry no def takes, one whose value the def would change, and one that
    `setAt` refuses (a count out of range, a struct this build doesn't have).
  - In both forms of `BlockReader::entries`: every such entry. A caller sees `unknownTag` set and `value`
    Undefined, as for a type the build doesn't know, and writes it back as it does those. Its rows are in
    `refs`, which callers already report from `forEachRef`.
- The plain codec (`ValueCodec`, ids by client name) writes tag 16 too. Nothing stores such a value
  through it today, and an older build's `readBag` would report the entry as an issue and drop it.

### 4.4 Reads and writes through the API (`api/resolve`)

- **`getStoredValue(ctx, rp)`** reads as `getValue` does, with the member's `getStored` in place of its
  `get` when it has one. It takes every kind of path `getValue` takes.
- **`setValue` narrows:** it coerces with `coerce(ctx.runtime(), def, v)` when the def holds a pointer.
  `insideSet` does the same for the place it writes.
- **A write through a path into the value** (`widen`) reads the stored view, so the links it can't see
  survive. A path that ends at a pointer place sets that one item; `Undefined` makes it absent.
- **`setValue` checks the targets of a member with `getStored`:** each pointer in the new value must
  resolve, to a struct of its def's target, as `setPointer` requires of a single pointer.
  - A pointer that the member's stored view already holds (by `sameTarget`) passes without resolving. So
    a write of one item, or a list command, on a list with a deleted target still works.
  - A pointer is first compared with the stored view's pointer at the same place of the walk, which costs
    nothing more. Only when one differs is a set of the stored view's pointers built, once for the write.
  - The error names the place: `materials[3]: …`.
- **`setStoredValue(ctx, rp, v)`** writes without that check, and otherwise as `setValue` does. It is for
  undo: the old value may name blocks that aren't Live.
- **Both call `Library::noteRefsChanged`** after a write to a Value member whose def holds a pointer.

### 4.5 Undo

- **`SetProperty` keeps the stored view** as its old and new values (`getStoredValue`).
  - `exec` writes with `setValue`, so a new value's targets are checked.
  - Undo and redo write with `setStoredValue` when the member has `getStored`.
- **It pins every block either value names,** at any depth (`visitPointers`). Pins are found by handle in
  a set, so 100,000 are linear.
  - A fold adds only the pins the record doesn't have. Writes in one gesture then hold one pin for each
    block any of them named, not one for each block of each write.
  - A pin doesn't keep a block from being freed when the history trims the record that deleted it. The
    old value then names an id that doesn't resolve: it reads absent, and a save nulls its row. A single
    Pointer's cell behaves so today.
- **The three list commands read with `getStoredValue`.**
- **An undo handler** (`ApiMember::undoHandler`, `BlockTypeInfo::setUndo`) that keeps a value itself reads
  it with `getStoredValue` and writes it back with `setStoredValue`. `docs/embedding.md` says so. coredcc
  has one member handler (`scene/active_attributes.cc`), on a member that holds no pointer.
- **Cost:** one edit of a list keeps two whole lists in the history, the old and the new. Writes in one
  gesture fold into one record.

### 4.6 Scripts

- A script reads the live view and may set a whole value with `setValue` from `exec`, which is undoable
  through `SetProperty`. A script that reads the list and sets a changed copy drops the links it couldn't
  see, and undo brings them back. `docs/values.md` says to use the list commands.
- **`writeValue` (the unrecorded write, for a script command's own undo and redo) is refused** for a member
  with `getStored`: Unsupported, saying to write with `setValue` from `exec`. A script has no stored read,
  so what it would write back could have lost links.
- **`writeInteractive` is refused the same way** when the open interactive command has no
  `writeInteractive` slot: it would fall back to an unrecorded `setValue` (`set_property.cc:417`). This
  holds for C++ callers too. A command with the slot makes the write itself, and a C++ one reads the
  stored view first.

### 4.7 Refused, as today

- A settable member that holds pointers and has no `getStored` (`ApiRegistry::add`).
- A graph parameter, a graph's stored extras, a layout input, tool settings and remembered inputs.

### 4.8 An owner that isn't a block

- A tool or the context may have such a member, with `getStored`. Nothing collects or remaps for it: its
  links are weak, and its getter leaves out what doesn't resolve. `docs/embedding.md` says so.

## 5. What changed from §3.9 of the A2 plan

- **Cells are one for each pointer into a block that the value holds.** §3.9 had one for each pointer
  place of the def, absent ones too, found by walking the def. The walk needs no def now.
- **Rows are made from the value that is written.** §3.9 took them from the cells.
- **The stored view is cached after a remap** (the pressure test's cost finding). The live view isn't.
- **An unread entry with a pointer inside is kept as bytes** (the pressure test's finding), and so
  `BlockReader::entries` never gives one parsed.
- **`setValue` checks targets and `setStoredValue` doesn't** (§13 left that open).
- **Scripts get no stored read; `writeValue` and the fallback of `writeInteractive` are refused** (§13
  offered either).
- **A null row needs no rule of its own:** it reads as `Undefined` through `PropValue::ofPointer`.
- **Tag 16 has no presence byte,** and an absent item stays tag 0 (this plan's pressure test, §11).
- **Ids are compared as they are, not canonical.** `BagRefs::value` has no registry. An id kept under a
  client's alias costs one more rebuild or one more resolve, and nothing else.

## 6. Stages

Each is gated on its own. They are built on one branch (`a2-p1b`) and pushed together.

1. **K1: props, cells and files.** `visitPointers` and `mapPointers`; tag 16; the row order; `BagRefs`;
   `BlockWriter::bag`, `BlockReader::bag` and `entries`.
2. **K2: the API, undo and commands.** `getStored`, the registry's rule, `getStoredValue`,
   `setStoredValue`, narrowing, the target check, `widen`, `SetProperty`, the list commands, `writeValue`.
3. **K3: times and documents.** The cases of §8 in `bench_values`; `docs/values.md`, `docs/embedding.md`,
   `docs/optional-audit.md` where it lists refusals; the task list.

## 7. Tests

- **K1 (`tests/lib`):**
  - set and read both views of a list, a struct with a pointer field, and a list of structs;
  - a deleted target: the live view has it absent, the stored view has it, and the undo of the delete
    brings it back in the live view;
  - duplicate and append: the copy's stored view names the copies, and a second read builds nothing;
  - the collector keeps a target that only such a list names;
  - a save and a load, with an absent item between two present ones;
  - a save while a target is deleted: the load has that item absent and the others right;
  - an entry no def takes, with an absent item before a pointer: written again and loaded by a build
    that has the def, every link is where it was;
  - an entry whose indices aren't 0, 1, 2 in order, and one with a row more than it reads, are kept whole;
  - a list of `Undefined` and numbers in an entry without a def is written as it is today, byte for byte;
  - a bag written behind its `BagRefs` fails the write with Internal;
  - a default that holds a pointer is refused by `validate`;
  - `reset`, `isSet`, `find`.
- **K2 (`tests/command`, `tests/wasm`):**
  - `ApiRegistry::add` refuses the member without `getStored`, takes it with one, and refuses `getStored`
    with `save`;
  - the pressure test's case: a list `[A, B]` with B deleted, then a write of item 0, each of the three
    list commands, each undone, then the undo of B's delete: every link is where the design says;
  - two writes in one gesture fold into one record, with one pin for each block;
  - `writeInteractive` without the slot is refused;
  - a pointer typed as a subtype is narrowed, one of another struct is refused, and one to a block that
    isn't Live is refused unless the stored view has it;
  - the history's pins keep a block that only an old value names;
  - a script sets the list from `exec`, undoes it, and is refused `writeValue`.
- **Deliberate faults** in each stage's new code, as P2 did, with the tests that catch them listed.

## 8. Costs to measure (100,000 pointers, RelWithDebInfo)

- `setAt`: the cells are 40 bytes each beside the items' 264.
- The stored view and the live view when nothing differs, which should allocate nothing.
- The first stored view after a duplicate, and the second.
- The live view with one target deleted, and a read of one item by path then: `getValue` reads the whole
  member first, so each read builds the list (about 26 MB).
- `setValue` of the whole list (every target resolved), and of one item (one resolved, no set built).
- One `core.list.insert` at the front (the set is built), and the bytes its record holds.
- A duplicated block holds its list twice from the first read on: the bag's value and the rebuilt one.

## 9. Claims this plan depends on

For the pressure test. Each is about the code as it is, or about what the design does. They are as draft 1 had
them: §11 has what became of each, and claims 5 and 12 are false.

1. Every pointer into a block that a kept value holds gets a cell, and nothing else writes the bag's value
   of such a property behind `BagRefs`, so the cells and the value's pointers stay in step.
2. The collector, duplicate and append reach a provider's references only through `forEachRef`, and
   rewrite a cell's `target` in place without changing how many cells there are.
3. `PropValue::ofPointer` of a block ref with a null id is `Undefined`, so a nulled row reads as an absent
   item with no further rule, and the entry's body still reads to its end.
4. A build from V3 to P2 keeps an entry whose body holds tag 16 whole, rows and all, and writes it back
   with the same rows in the same order.
5. Nothing today writes an `Undefined` inside a list or struct to a file, so writing it as tag 16 changes
   no file that exists.
6. Callers of `BlockReader::entries` (scene objects, the driver list, graph extras, hosts) keep an entry
   with `unknownTag` set and write it back with its rows, and report its `refs` from `forEachRef`.
7. `readBlockId` taking indices only in order breaks no entry that exists: a Pointer entry reads index 0
   once.
8. A member's `set` gets the value `setValue` coerced, so narrowing in `setValue`, `insideSet` and
   `setAt(rt, …)` covers every write path into a kept value.
9. `SetProperty` is the only place in coredcc that reads a member to write it back later, apart from the
   three list commands, `widen`, and undo handlers.
10. The target check in `setValue` doesn't refuse a write that works today: no settable member with
    pointers inside exists.
11. Undo of a write, after the block a new item named was deleted, still passes: it goes through
    `setStoredValue`, and the pins keep the blocks the old value names.
12. A script's only unrecorded write is `writeValue`, so refusing it there closes the stored-view gap for
    scripts.
13. A cell of a block that was freed for good is either nulled by the library or left with an id that
    never resolves; both read as absent in both views or in the live view, and neither crashes a save.

## 10. Open questions

- None for the owner. Whether the live view should be cached is decided by §8's time for it.

## 11. Pressure test (2026-12-07)

A fresh agent had draft 1 and the code (`a093df6`), and the two hosts, without the author's reasoning. It
read; it built and ran nothing.

**Survived** (claims of §9 as draft 1 numbered them)
- 1, with the caveat that a host can write the bag behind its `BagRefs`. → §4.2 now says what happens.
- 2: the collector marks through `forEachRef` (`lib/gc.cc:138`), duplicate rewrites `target` in place
  (`lib/duplicate.cc:92`), and append remaps a file's rows before deserialize (`lib/io/plan_ids.cc:285`).
- 3: a nulled row reads to its end and gives `Undefined` (`props/value_io.cc:101`, `value.cc:348`).
- 4, for P2 and master. Builds from V3 to P1a were not read this time; the A2 plan's §13 checked them.
- 6: scene objects, the scene, the driver list, graph extras and forgedcc's three block types each keep
  an unknown entry, write it back and report its `refs`.
- 7: the writer always writes index 0, and an entry of rows alone never calls `readBlockId`.
- 8: `ValueAccessor::set` is called at one place (`api/resolve.cc:870`).
- 9, for coredcc. Block snapshots also read and write back, through payloads, which is safe.
- 10: every such member is refused today.
- 11, though a pin doesn't keep a block the history frees. → §4.5 says so.
- 13: a freed block's id stays in other blocks' cells, and a save handles an id with no record.
- **Walked and held:** duplicate on both paths and append; a target deleted, an item edited and both
  undone; the same across a save and a load; a struct field going absent; a list of structs; a pointer
  that isn't into a block; snapshot undo of whole blocks; the values of a fold; a script's `setValue` from
  `exec`; the three list commands, whose indices agree between the views.

**Broke**
- **Claim 5: an `Undefined` inside a value is written today,** as tag 0, by a graph's extras and by
  entries without a def. As tag 16 it would have made an older build keep a list with no pointer in it as
  bytes, and this build hand it back unparsed. → Tag 16 is only a present pointer; an absent item stays
  tag 0 (§4.3).
- **Claim 12: scripts have a second unrecorded write,** `writeInteractive`, which falls back to `setValue`
  when the open command has no slot for it. → Refused for a member with `getStored` (§4.6).
- **A bag written behind its `BagRefs` passed silently,** and under the relations audit a save of it
  failed in `compareRefs`. → The writer fails for it with Internal (§4.2).
- **A member with both `save` and `getStored`** would undo through `restore`, which never calls
  `noteRefsChanged`. → `ApiRegistry::add` refuses the pair (§4.1).
- **Pins grew with each fold:** 100 drag steps on 100,000 pointers held 10 million. → A fold adds only new
  pins (§4.5).
- **"Kept as bytes" needed bytes the reader had dropped** by the time a def refused the entry, and the
  list of cases left out a failed `setAt`. → `readEntry` hands out the body (§4.3).

**Changed, beyond the fixes above**
- A default can't hold a pointer inside a value (§4.2).
- A host with its own cells writes them with `BlockWriter::ref`; a `BagRefs` made for one serialize can't
  keep pointers (§4.2).
- `exec` keeps the checked write; only undo and redo use `setStoredValue` (§4.5).
- The target check compares place by place before it builds a set (§4.4).
- §8 lists three more costs.
- A stale comment at `props/def.h:320` ("neither can hold a Pointer at all") is corrected in K1.

**Not verified by the test**
- Whether a host's own `SnapshotUndo` provider is affected. coredcc has none that reads a member.

## 12. What building found (2026-12-08)

**K1: props, cells and files** (`f5e3fa3`)
- **Tag 16 was two older tests' stand-in for "a later build's tag".** They use 17 now. A body under tag 16
  that isn't a Pointer's is a read error, as a bad body under any known tag is.
- **`BagRefs::cell(name)` checks that the property isn't a list or struct,** which has no one cell.
- **An existing test asserted each old refusal** (`BagRefs::setAt`, the file writer, a list with a pointer
  in bytes). Each asserts the new behaviour now.
- **Faults:** 23 planted, 22 caught. The one left made no difference: a null cell's pointer was mapped to a
  pointer with a null id, which `PropValue::ofPointer` reads as `Undefined` anyway (claim 3). One fault
  needed a new test: a bag with cells, but too few of them.

**K2: the API, undo and commands** (`ab608ba`)
- **"Has the member this pointer already?" compares hashes, not refs** (§4.4 had refs, place by place, and
  then a set). `targetHash` (`props/ref.h`) hashes what `sameTarget` compares. The check keeps the stored
  view's hashes in the walk's order, and sorts a copy the first time a pointer isn't where it was. No ref
  is copied. Two targets with one 64-bit hash would let an unchecked pointer through, which is what
  `setStoredValue` allows anyway.
- **`resolve` already refuses a ref whose type isn't its target's struct.** The check of the place's target
  after it matters for a ref given with no type, which a def takes as it is.
- **The set of pinned ids isn't kept in the record.** As a member it made every `SetProperty` larger, and
  two tests of the history's memory budget failed. `exec` and a fold each build it for the call.
- **Undo and redo use `setStoredValue` for every member,** not only one with `getStored`: for any other
  member it is `setValue`.
- **`insideSet` takes the Runtime,** so that a pointer written to one place narrows.
- **`keepsPointers(rp)`** is the one question that the refusals of `writeValue` and `writeInteractive` ask.
- **The script cases are tested natively,** through the facades that the TS binding calls
  (`tests/bind/test_bind_kept_pointers.cc`), and not in `tests/wasm`: the test app has no block type with
  such a member.
- **`tests/props/test_value_compound.cc` was past 35 KB** and is split: its file-form tests are
  `test_value_compound_files.cc`.
- **Faults:** 26 planted, 25 caught, one of them after a test was added (a link given without a type and
  again with one). The one left only removed the place-by-place shortcut, which costs time and changes no
  result.

**K3: times and documents**
- **The times of §8 are in `docs/values.md`,** "Pointers a block keeps". For 100,000 pointers:
  - both views cost 1.5 ms and 11 ms while nothing differs, and allocate nothing;
  - with a target deleted, the live view and a read of one item by its path are 33 ms each;
  - a write of one item is 46 ms, more than a write of the whole list (27 ms), because the list is made
    again around the item and a copied pointer allocates;
  - one `core.list.insert` is 68 ms and holds 58 MB in the history.
- **`docs/optional-audit.md` needed no change:** it doesn't list these refusals.
- **A watcher isn't told when a target's delete changes the live view.** A Pointer member with a cell
  behaves so today. `docs/values.md` says it.
- **Master had moved by seven commits** (script-inputs O5 and O6) when the stage was done. The branch was
  rebased, with one conflict in a doc comment of `props/def.h`, and built and tested again.
- **CI's two MSVC presets failed on the first push** (`6e7dd26`): warning C4457 in
  `BlockReader::readEntry`, where K1 gave a new parameter the name of a local in its loop. clang doesn't
  warn of it, so the pre-commit gate passed. The parameter is renamed. For a stage that adds parameters
  to old functions, `node tools/gate.mjs ci --only native-msvc-release` before the push is worth its
  minutes.

**Still not verified**
- A block with such a property under `BlockSnapshot` or `SnapshotUndo`. Both restore a block from its
  bytes, and a payload keeps a link to a deleted block (K1's tests read one back). No test here runs them.
- The TS binding end to end, for the reason above.
