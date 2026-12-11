# Custom properties

Properties a user or a script defines on one block, at run time: `objects["Cube"].custom["radius"].value`.
The design is §4.8 and §4.9 of [the A5 plan](plans/2026-12-11-a5-schemas-and-custom-props.md). The code is
`source/coredcc/scene/custom_properties.h` (public) and `source/coredcc/scene/custom/` (inside).

**Not saved yet.** Until stage U2 the attachment is Transient: a save drops custom properties, and a load
has none. Hosts haven't been told of them for that reason.

## Where they are

- **The `custom` collection** is on `coredcc.SceneObject` (so on `coredcc.Object` and a script's object types),
  `coredcc.Scene` and `coredcc.ObjectData`. A host calls `addCustomProperties(ApiStruct &)` for its own block
  structs. A block whose struct has no `custom` can't have custom properties: the calls and commands refuse it.
- **An item per property, keyed by name.** Its struct is one per kind, all derived from
  `coredcc.CustomProperty`:
  - read-only `name`, `kind`, `uiName` and `description`;
  - `value`, which reads and writes the property.
- **Kinds:** Bool, Int, Float, String, Vec2, Vec3, Vec4, Quat, Mat4, Enum, Flags, Bytes, and lists of Bool,
  Int, Float, String, Vec2, Vec3 and Vec4 (`coredcc.CustomFloatList` and so on). Pointers come in stage U3.
- **`value`'s def is the property's own definition** (through the member's `dynamic` hook): its range, step,
  unit, subtype, items, default, UI name and whether it is Optional. A script reads it with `meta(path)`. The
  catalog shows only the kind.
- **Unset properties** read as their default, or as `Undefined` when they are Optional. A write of the default
  sets the property; its undo unsets it again.

## Defining them

- **Commands** (all three undoable and `RerunSafe`, so a script command may run them):
  - `core.customProperty.add(block, name, kind, …)`. `kind` is `BOOL` … `BYTES`, or `LIST` with `itemKind`.
    The rest is optional: `uiName`, `description`, `subtype`, `optional`, `min`, `max`, `softMin`, `softMax`,
    `step`, `unit`, `items` (the keys of an ENUM or FLAGS, valued 0, 1, 2 … or 1, 2, 4 …) and `default`, a
    literal of the property as text (`0.5`, `(1, 0, 0)`, `HIGH`, `"A|B"`, `[1, 2]`). None of these inputs is
    remembered between runs. Of a list, the numeric inputs and the subtype are its items'.
  - `core.customProperty.remove(block, name)`.
  - `core.customProperty.rename(block, name, to)`. The UI name follows the name unless it was set. A rename
    to the same name is refused.
  - A default outside the hard range (`max=1 default="5"`, or a component or list item past it) is refused,
    not clamped.
- **From C++:** `CustomProperties::add(lib, block, def)`, `remove`, `rename`, and readers (`count`, `def`,
  `find`, `stored`). They aren't undoable. Use them only on a block for which the history holds no steps (a
  library whose history is clear, as when a host sets blocks up). Otherwise a later undo or redo of such a
  step fails when it acts, because it finds definitions it wasn't made for: it reports a sticky error and
  leaves the block as it was, after the record's earlier steps have already run.
- **Names** are identifiers. A definition can't be read-only, can't have a hook, and can't be Optional with a
  default.

## Undo

- **A write** is `core.property.set` of that one value, with its own undo step, gestures and folds. `value`
  has its own undo handler, so a block type's `setUndo` doesn't take it.
- **Its check allows a missing property** (`SetPropertyFlags::MemberMayBeMissing` on `runSetProperty`). A
  record checks all its steps before any acts, so in a group that adds `x` and then sets it, the write's redo
  is checked before `x` is back. The step still fails when it acts if `x` isn't there by then.
- **The three commands keep only what they change:** the sets of definitions before and after, by pointer,
  and a removed property's value. Undo and redo put those back in place and leave the other values alone, so
  a write made outside the history survives. They need no `assign` on the block type or its attachments.
- **Their checks ask only for the library.** A step that finds other definitions than it expects fails when it
  acts, with a sticky error.

## Memory and sharing

- Blocks with equal definitions share one unchanging set (`DefSets`, a Runtime extension, with weak
  pointers). A set goes when no block and no undo step holds it.
- Per block: the attachment (a pointer to the set, and one slot of 56 bytes per property). One with 5 scalar
  properties is 376 bytes (`test_scene_custom`, "test_memory").
- A duplicate copies the attachment (values included) and shares the set.

## What listeners hear

- A write posts the block with `value` and with `custom`; a watcher of one property doesn't hear a write to
  another.
- The commands post `custom`, and `attachments` when they attach or detach.
- `core.block.detach` of the attachment, and its undo and redo, post `attachments` and `custom`: the
  attachment type lists `custom` in `AttachmentTypeInfo::affectsMembers`.
