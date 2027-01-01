# Custom properties

Properties a user or a script defines on one block, at run time: `objects["Cube"].custom["radius"].value`.
The design is §4.8 and §4.9 of the A5 plan. The API is
`source/coredcc/scene/custom_properties.h`; this document describes behaviour, not the code behind it.

The attachment is saved with its block, so custom properties survive a save and a load ("In files"
below). How payloads of fields work in general is [schemas.md](schemas.md).

## Where they are

- **The `custom` collection** is on `coredcc.SceneObject` (so on `coredcc.Object` and a script's object types),
  `coredcc.Scene` and `coredcc.ObjectData`. A host calls `addCustomProperties(ApiStruct &)` for its own block
  structs. A block whose struct has no `custom` can't have custom properties: the calls and commands refuse it.
- **`custom` is their one address.** The attachment type `coredcc.CustomProperties` has no data struct, so the
  block's `attachments` collection doesn't list it, and `attachments["coredcc.CustomProperties"]` is NotFound.
- **An item per property, keyed by name.** Its struct is one per kind, all derived from
  `coredcc.CustomProperty`:
  - read-only `name`, `kind`, `uiName` and `description`;
  - `value`, which reads and writes the property.
- **Kinds:** Bool, Int, Float, String, Vec2, Vec3, Vec4, Quat, Mat4, Enum, Flags, Bytes, lists of Bool,
  Int, Float, String, Vec2, Vec3 and Vec4 (`coredcc.CustomFloatList` and so on), a pointer to a block
  (`coredcc.CustomPointer`) and a list of them (`coredcc.CustomPointerList`). See "Pointers" below. Not
  offered: struct values, lists of lists, lists of enums.
- The member's `dynamic` hook gives **`value` the def that the property was defined with**. The definition
  includes the property's range, step, unit, subtype, items, default, UI name and whether the property is
  Optional. A script reads it with `meta(path)`. The catalog shows only the kind.
- **Unset properties** read as their default, or as `Undefined` when they are Optional. A write of the default
  sets the property; its undo unsets it again.

## Defining them

- coredcc has the four commands below. All four are undoable and `RerunSafe`, so a script command may run them.
  - `core.customProperty.add(block, name, kind, …)`. `kind` is `BOOL` … `BYTES`, `LIST` with `itemKind`, or
    `POINTER`. A `POINTER`, or a `LIST` whose `itemKind` is `POINTER`, needs `target`, the name of a
    registered struct that a block type's data struct is or inherits from (`"coredcc.Object"`,
    `"coredcc.SceneObject"`), and takes no `default`.
    The rest is optional: `uiName`, `description`, `subtype`, `optional`, `hardMin`, `hardMax`, `softMin`, `softMax`,
    `step`, `precision`, `unit`, `displayUnit`, `items` (the keys of an ENUM or FLAGS, valued 0, 1, 2 … or 1, 2, 4 …) and `default`, a
    literal of the property as text (`0.5`, `(1, 0, 0)`, `HIGH`, `"A|B"`, `[1, 2]`). None of these inputs is
    remembered between runs. Of a list, the numeric inputs and the subtype are its items'.
  - `core.customProperty.edit(block, name, …)` changes parts of a definition in place ("Editing a definition").
  - `core.customProperty.remove(block, name)`.
  - `core.customProperty.rename(block, name, to)`. The UI name follows the name unless it was set. A rename
    to the same name is refused.
  - A default outside the hard range (`hardMax=1 default="5"`, or a component or list item past it) is refused,
    not clamped.
- **From C++:** `CustomProperties::add(lib, block, def)`, `edit(lib, block, def)`, `remove`, `rename`, and readers (`propertyCount`,
  `def`, `find`, `stored`). `def` and `find` return a `std::shared_ptr<const PropertyDef>` that shares the
  block's set of definitions, so the definition stays valid after the property is removed or the block
  changes. The calls aren't undoable. Use them only on a block for which the history holds no steps (a
  library whose history is clear, as when a host sets blocks up). Otherwise a later undo or redo of such a
  step fails when it acts, because it finds definitions it wasn't made for: it reports a sticky error and
  leaves the block as it was, after the record's earlier steps have already run.
- **Names** are identifiers. A definition can't be read-only, can't have a hook, and can't be Optional with a
  default.

## Editing a definition

`core.customProperty.edit` changes the parts it is given and leaves the rest. The property keeps its place and
its value. The design is the plan.

- **Inputs:** `add`'s optional ones, without `target`. The kind, the item kind and the target can't change: that
  takes a remove and an add.
- **Taking a part away:** `clear` takes `HARD_MIN`, `HARD_MAX`, `SOFT_MIN`, `SOFT_MAX` and `DEFAULT`. `description=""`
  clears the description, `uiName=""` gives back the one derived from the name, and `subtype`, `unit` and
  `displayUnit` have their own "none". Another `unit` drops the `displayUnit`.
- **The stored value** is clamped to a new range, each component and list item by itself. Undo brings the old
  value back.
- **The default** isn't clamped. An edit whose range or items the default doesn't fit is refused until it gives
  another one or clears it. The same goes for making a property with a default Optional.
- **A new range has to contain 0** (the range of a QUAT or a MAT4 also has to contain 1) in three cases: the
  property has no default of its own, the property is Optional, or the property is a list. The `add` command has
  the same requirement. For a list whose item has its own default, made from C++, it is that default.
- **Soft bounds** that the edit doesn't give are cut to the new hard range, and cleared when nothing is left.
- The **`items`** input holds the complete new list of keys. An item whose key stays keeps its number, UI name
  and description, so moving or adding items changes no value. A new one gets the lowest number that is free and
  that this edit didn't free. Removing an item that the value or the default uses is refused.
- **The implicit default follows the first item.** An Enum or Flags with no default of its own defaults to its first item.
  An edit that puts another item first writes the old one as an explicit default, so unset values keep their meaning. If
  the old first item is removed, the new first one is the default.
- **Renaming an item isn't possible.** It is a removal and an addition, so a value that uses the old item is refused
  until it is changed.
- **No C++ setter per part.** Each part goes through `edit` with a whole definition: a setter would repeat the range,
  item and pointer checks for each part, and no host has asked for one.
- If an edit would change nothing, the command returns a failure.
- **Other blocks** that shared the set keep the old definition. An edit is per block.
- **From C++,** `CustomProperties::edit` takes a whole definition, which replaces the one of its name. The value is
  carried over in the same way, an Enum's and Flags' items by key.

## Undo

- **A write** is `core.property.set` of that one value, with its own undo step, gestures and folds. `value`
  has its own undo handler, so a block type's `setUndo` doesn't take it.
- **Its check allows a missing property** (`SetPropertyFlags::MemberMayBeMissing` on `runSetProperty`). A
  record checks all its steps before any acts, so in a group that adds `x` and then sets it, the write's redo
  is checked before `x` is back. The step still fails when it acts if `x` isn't there by then.
- **The four commands keep only what they change:** the sets of definitions before and after, by pointer,
  a removed property's value, and one that an edit changed. Undo and redo put those back in place and leave the other values alone, so
  a write made outside the history survives. They need no `assign` on the block type or its attachments.
- **An edited property written outside the history** keeps that write through undo and redo, clamped to the
  definition that is put back. If the restored definition can't hold the written value (such as a removed item),
  coredcc unsets the property.
- **Their checks ask only for the library.** A step that finds other definitions than it expects fails when it
  acts, with a sticky error.

## Memory and sharing

- Blocks with equal definitions share one unchanging set of definitions, which the Runtime finds by
  content. A set goes when no block, no undo step and no `def()` or `find()` result holds it.
- A set owns its `FieldLayout`, so its payload schema too. Blocks that share a set share the schema, and a
  save writes it once.
- Per block: the attachment (a pointer to the set, one slot of 56 bytes per property, a pointer to the
  fields kept unread, and two to the cells of pointers and the kept views of lists, null without
  pointers). One with 5 scalar properties is 400 bytes by `byteSize`, and 496 as the allocator sees it
  with the block's list of attachments (`test_scene_custom`, "test_memory"; the A5 plan's bar is 512).
- Per set: the layout's definitions (680 bytes each), its schema, and its table entries; the pointer-type
  schema a layout keeps is one per Runtime. With 5 definitions a set costs about 8.5 KB.
- **A definition is shared by every block that has the same set, and a default is part of the
  definition.** So data that differs per block belongs in the value, never in the default. A default of
  each block's own gives each block its own set: for 100,000 objects with 5 definitions, about 8.5 KB and
  one schema in the file per object, and a load about five times slower (2.5 s against 0.5 s;
  `node tools/bench.mjs custom -- --only files`).
- A duplicate copies the attachment (values and unread fields included) and shares the set.

## In files

- **Format.** The payload is fields of the set's schema ([file-format.md](file-format.md) has the bytes),
  one field per property, whose meta is the definition as def data. The payload version is 1; no migrator
  is registered. The type is core, so a file has no KITS entry for it.
- **A save** writes each distinct set's schema once. Two sets that differ only in a UI name are two schemas.
- **A load** reads the definitions from the schema's meta once per schema, then finds the equal set or makes
  it. Blocks of one schema share a set.
- **Fields this build can't take** are kept unread, beside the properties it reads, and written back as read:
  - meta that is missing, malformed, or names a kind custom properties don't offer (a struct value, a
    list of lists or of enums);
  - a field of a type from a later build, or one whose meta names an entry by name;
  - a definition that the add command would refuse (a hook, read-only, Optional with a default, a name that
    isn't an identifier, a pointer that isn't Optional or names no target).
- **Two fields of one name** (a file this build doesn't write: `add` and `rename` refuse such a name): the
  property's definition is the last of them that custom properties take. Every field of the name is then
  offered to the property, in order: one whose value the definition takes sets it (the last such stands)
  and is gone; one whose value it can't take stays unread. With no field that gives a definition, all
  stay unread (`test_scene_custom_newer`, "test_two_fields_one_name").
- **A name an unread field holds is refused** by `add`, `edit` and `rename` (calls and commands, AlreadyExists,
  naming the newer build), since a property of it would take that field's value at the next load and
  drop the field.
- **The whole attachment stays opaque**, with an issue in the load report, when its payload is of a later
  version, it has no schema, its bytes don't fit the schema, it would pass the load's limit, or it has no
  field at all. An opaque attachment is written back as it was read. The calls and the four commands refuse
  the block ("can't be read"), and `custom` reads as empty.
- **A definition's data from a later build** (parts this build doesn't know) is kept beside the definition in
  the set, with the names it uses, and written back as read. A rename keeps them, with the name part
  rewritten, and an edit by the command keeps those it doesn't change; adding or removing another definition
  keeps them too. The C++ `edit` drops them.
- **An attachment with only unread fields** stays on the block when its last property is removed.
- **Undo** records hold sets by pointer, so they work across a save and a load in the same Runtime: a load
  finds the same set. A BlockSnapshot restores the attachment through `assign`, under whatever set its
  schema names.
- **A build before U2** registered the type Transient. It keeps the attachment of a newer file opaque with
  the issue "isn't read from files", refuses to edit it, and writes it back unchanged.
- **The load's limit** is charged, for a schema met the first time, the definitions its read makes, and
  for a new set what the set holds; and each block its slots. A load is linear in the
  fields: a layout of 16 definitions or more finds names by a sorted hash index.

## Pointers

- **Two kinds.** `coredcc.CustomPointer` holds one pointer; `coredcc.CustomPointerList` a list of them. The
  definition names its target struct (`target`). A pointer is always Optional and has no
  default; a list of them reads `[]` unset.
- **Each pointer is a reference the Library knows of:** a reference cell kept beside the property values,
  so the attachment of scalar properties doesn't grow. The cell is the truth for
  which block is named: remapping, unlinking and undo write it. A single pointer's slot value stays
  Undefined; its one cell is all there is.
- **Two views.** `value` reads the live view: a pointer to a block that isn't Live, or that isn't of the
  target struct (a file can name one), reads null (an absent item in a list). The stored view
  (`CustomProperties::stored`, `getStoredValue`) keeps every link, and a file writes it.
- **A list's live view is kept** until the Library's epoch moves or the property is
  written, so a read of `xs[0]` or `xs.length` doesn't check all 100,000 items each time (0.8 us against
  6.3 ms). The first read after any change to the Library's blocks or references makes it again, in
  O(items). A target that reads absent keeps its place: `length` counts it.
- **Writes** refuse a block of another struct (TypeMismatch), a block this Library doesn't have, and a
  struct that isn't a block's root (a custom property item), a list's item as a single pointer.
- **A path through a single pointer** works: `custom["x"].value.transform.location` is read, written with
  undo, watched and used in a layout. `value` is a Pointer member to any block
  (`PointerAccessor::anyBlock`, see [embedding.md](embedding.md)); a static check of a path through it says
  "can't tell", so a layout through it is accepted, and its TS target type is `unknown`.
- **A path doesn't continue past a pointer in a list** (`value[0].name` is InvalidArgument): that is the
  datapath's rule for any value. `value[0]` reads and writes the item.
- **Undo of a single pointer** goes through the cell (`PointerAccessor::cell`), so it puts back a link to a
  block deleted since. A list's goes through `save`, which keeps its stored view, or that it was unset: a
  first write undone leaves it unset, as other lists, and puts back links to blocks deleted since.
- **`remove`** keeps the removed slot's cells in its undo step and pins the blocks they name, so a target
  deleted after the remove comes back with both undos.
- **Files:** each pointer has its row in the payload's ref table. A load checks that the rows are in step
  with the pointers; out of step, the attachment stays opaque. A row naming no block reads null. A pointer
  whose type disagrees with the definition's target leaves that field unread. A target struct this Runtime
  doesn't register is kept: the property reads null and refuses writes until it is registered, and a save
  writes its name back. So is a registered target that no block type's struct is (`add` refuses one): it
  reads null and refuses writes. A build before U3 keeps a pointer field unread, with its rows as references, and
  writes it back.
- **Memory** (`node tools/bench.mjs custom -- --only pointers`): `CustomProperties::byteSize` of an
  attachment with one pointer set is 504 bytes (one Float: 120); with a list of 8 set, 3360 bytes (8 Floats:
  736).

## What listeners hear

- A write posts the block with `value` and with `custom`; a watcher of one property doesn't hear a write to
  another.
- The commands post `custom`, and `attachments` when they attach or detach.
- `core.block.detach` of the attachment, and its undo and redo, post `attachments` and `custom`: the
  attachment type lists `custom` in `AttachmentTypeInfo::affectsMembers`.
