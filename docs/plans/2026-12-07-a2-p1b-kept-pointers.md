# A2 stage P1b: pointers that a block keeps inside a list or struct

- Status: draft 1 (2026-12-07), not pressure-tested yet. The owner asked for the stage on 2026-12-07.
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
  - `BlockReader::bag` takes an entry with at most one row (`:387`), and puts the rest in `unread`.
  - An entry of a List or Struct whose body fails with Unsupported is kept whole as bytes (`:264`).
- **`props/value_io.cc`:** `writePart` fails for a Pointer inside a value, and `readPart` answers
  Unsupported for tag 12 inside one. Tag 16 is reserved for it (`value_io.h`).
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
- **If the cells and the value's pointers disagree in number,** the bag's own value is the stored view.
  Nothing should make that happen. It isn't a check, because a foreign provider may write cells.
- **A host member that keeps pointers in a value** keeps the value in a bag with a `BagRefs`, reports
  `forEachRef`, and gives `get` as `liveValue`, `getStored` as `value`, and `set` as `setAt`.
  - A host that keeps its own `RefCell`s in typed data (forgedcc's way) may build both views itself.
    `mapPointers(value, fn)` in `props/value.h`, which the two views above are made with, is there for it.

### 4.3 Files

- **A pointer inside a value has tag 16.** Its body is one byte, 0 or 1, and for 1 the body a Pointer has.
  - An absent list item is tag 16 with 0. So is any `Undefined` inside a list or struct: only a pointer's
    place can hold one.
  - Tag 12 inside a value stays Unsupported to read. A presence byte other than 0 or 1 is Unsupported too,
    so a reader keeps such an entry whole.
  - A build from V3 to P2 doesn't know tag 16, and keeps the whole entry as bytes with its rows.
- **Rows.** `EntryCodec::writeBlockId` gives out 0, 1, 2 and so on within an entry, in place of always 0.
  `readBlockId` takes them only in that order, each once. Another order is Unsupported.
- **`BlockWriter::bag`** writes the stored view of such a property, with enums as keys. The entry's rows
  are one for each pointer into a block in the value it writes, in order, of the `BagRefs`' kind.
- **`BlockReader::bag`** takes a List or Struct entry whose rows are as many as its body read, and sets it
  with `setAt(rt, …)`, which makes the cells.
  - A row that the save nulled (its target wasn't saved) reads as a ref with a null id, which is
    `Undefined`: the item comes back absent, and has no cell.
  - `keptValue` compares pointers with `sameTarget`, so a narrowed type is no loss.
- **An entry with a pointer inside that nothing takes is kept as bytes with its rows,** never as a parsed
  value. Written again from a parsed value, the pointers after an absent one would take the wrong rows.
  - In `BlockReader::bag`: an entry no def takes, or whose value the def would change.
  - In both forms of `BlockReader::entries`: every such entry. A caller sees `unknownTag` set and `value`
    Undefined, as for a type the build doesn't know, and writes it back as it does those. Its rows are in
    `refs`, which callers already report from `forEachRef`.
- The plain codec (`ValueCodec`, ids by client name) writes tag 16 too. Nothing stores such a value
  through it today.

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
  - The error names the place: `materials[3]: …`.
- **`setStoredValue(ctx, rp, v)`** writes without that check, and otherwise as `setValue` does. It is for
  undo: the old value may name blocks that aren't Live.
- **Both call `Library::noteRefsChanged`** after a write to a Value member whose def holds a pointer.

### 4.5 Undo

- **`SetProperty` keeps the stored view** as its old and new values (`getStoredValue`), and writes them
  with `setStoredValue` when the member has `getStored`.
- **It pins every block either value names,** at any depth (`visitPointers`). Pins are found by handle in
  a set while they are gathered, so 100,000 are linear.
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
- **Scripts get no stored read; `writeValue` is refused** (§13 offered either).
- **A null row needs no rule of its own:** it reads as `Undefined` through `PropValue::ofPointer`.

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
  - an entry whose rows aren't 0, 1, 2 in order, and one with presence byte 2, are kept whole;
  - `reset`, `isSet`, `find`.
- **K2 (`tests/command`, `tests/wasm`):**
  - `ApiRegistry::add` refuses the member without `getStored` and takes it with one;
  - the pressure test's case: a list `[A, B]` with B deleted, then a write of item 0, each of the three
    list commands, each undone, then the undo of B's delete: every link is where the design says;
  - two writes in one gesture fold into one record;
  - a pointer typed as a subtype is narrowed, one of another struct is refused, and one to a block that
    isn't Live is refused unless the stored view has it;
  - the history's pins keep a block that only an old value names;
  - a script sets the list from `exec`, undoes it, and is refused `writeValue`.
- **Deliberate faults** in each stage's new code, as P2 did, with the tests that catch them listed.

## 8. Costs to measure (100,000 pointers, RelWithDebInfo)

- `setAt`: the cells are 40 bytes each beside the items' 264.
- The stored view and the live view when nothing differs, which should allocate nothing.
- The first stored view after a duplicate, and the second.
- The live view with one target deleted.
- `setValue` of the whole list (every target resolved), and of one item (one resolved).
- One `core.list.insert`, and the bytes its record holds.

## 9. Claims this plan depends on

For the pressure test. Each is about the code as it is, or about what the design does.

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
