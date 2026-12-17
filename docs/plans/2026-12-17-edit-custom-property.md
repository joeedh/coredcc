# Editing a custom property's definition in place (2026-12-17)

- **Status:** built (2026-12-17), after its pressure test (§8); results in §9.
- **Goal:** change the range, UI name, default and other parts of a custom property's definition, with undo,
  keeping its value and its place. Today that takes a remove and an add, which loses the value.
- **From:** [the task list](../implementation-tasklist.md), "Left by A5's feature review".
- **Builds on:** [custom properties](../custom-properties.md) and §4.9 of
  [the A5 plan](2026-12-11-a5-schemas-and-custom-props.md).
- **Checked against:** coredcc master `6c0dcb6`.

## 1. What is added

- **`core.customProperty.edit(block, name, …)`,** undoable and `RerunSafe` like the other three.
- **`CustomProperties::edit(lib, block, def)`,** the C++ call, not undoable, like the other three. `def`
  replaces the definition of the property it names.

### The command's inputs
- **An input that isn't given leaves its part as it is.**
- `uiName` (`""` gives back the one derived from the name), `description`, `subtype`, `optional`, `hardMin`,
  `hardMax`, `softMin`, `softMax`, `step`, `precision`, `unit`, `displayUnit`, `items`, `default` (a literal).
- **`clear`,** Flags of `HARD_MIN`, `HARD_MAX`, `SOFT_MIN`, `SOFT_MAX`, `DEFAULT`: takes the part away. The other parts
  have a value that says "none" (`NONE`, `0`, `""`). Giving a part and clearing it is refused.
- **Of a list,** the numeric inputs and `subtype` are its items', as for `add`.
- **An edit that changes nothing is refused,** as a rename to the same name is: when the block's set of definitions
  would be the one it has. The C++ call returns ok for it, and changes nothing.
- **An input on the wrong kind is refused,** in `clear` too (a range of a String, items of a Float, a default of a
  pointer). Clearing a part that isn't there does nothing.
- **An edit has no gesture:** each one is an undo step. A UI sends one when a drag ends.
- **A property whose name an unread field also has is refused** (`checkUnreadName`): the wider definition would take
  the unread value at the next load, and the property would change by itself.
- **The property's name is changed with `rename`,** and its kind, item kind and pointer target can't change:
  - a value of one kind rarely means anything as another, and every conversion would need a rule;
  - a path's struct (`coredcc.CustomFloat`) follows the kind, so layouts and watchers would break;
  - remove and add does it, and says what it does.

## 2. The stored value

A stored value that its definition doesn't take can't stay. `BlockReader::fields` refuses a value that the def
wouldn't take as it is, so after a save and a load the property would be unset, with the value in an unread field
beside it.

- **The rule: the stored value is carried over to the new definition.**
  - A number outside the new hard range is clamped, in each component or item, as a write is. (A Quat or a Mat4
    with a narrow range is then no rotation any more, also as with a write.)
  - Enum and Flags values go by key: the old number gives the key, and the key the new number. A value that uses a
    removed item **refuses the edit**, naming the item. The user sets another value first.
  - Any other value that the new definition doesn't take refuses the edit (a lower `maxLength`, through C++).
  - Pointers are left alone.
  - Nothing is dropped without a word.
- **An unset property stays unset,** and reads as the new default.
- **An existing default is the definition's, not a value.** If a new range or new items exclude it, the edit is
  refused until it gives another `default`. `add` refuses such a default too. A given default is checked against the
  range after the edit.
- **A default counts as there only when it differs from the kind's own** (`defdata::formatDefault`: 0, the first
  item). Sets are shared by `sameAs`, which doesn't see whether a default was given, so the mark isn't reliable.
- **`optional=true` with a default that is there is refused** unless the edit clears it.
- **A range must hold the kind's own default** unless the property has one of its own. An Optional property can't
  have one, and a list's item has no input for one, so there the range must hold 0. `add` has the same limit, which
  comes from `PropertyDef::validate`. The error says so. Lifting it is a change in `props/`, listed as a new gap in
  the task list.
- **Soft bounds that the edit doesn't give are cut to the new hard range,** since they are only a UI's hint:
  - both are cleared when nothing of them is left inside it;
  - a kept one that a given one contradicts is cleared.
  - A given one outside the hard range is refused. `validate` doesn't catch every case, so the edit checks it.

### Items of an Enum or Flags
- **`items` is the whole new list of keys, in order.** An item is the same item when its key is the same.
- **A kept item keeps its number,** and its UI name, description and icon. A new item takes the lowest free number
  (Flags: the lowest free bit, 0 to 62). **A number that this edit frees isn't free yet:** a new item never takes
  the place of one removed in the same edit.
- **A default stays the same item.** Without one of its own, an Enum's default is its first item. When another item
  comes first, the edit writes the old one as an explicit default, so that unset properties don't change. If the
  old first item is removed, the new first one is the default.
- So a stored value, a script that compares numbers and the default keep their meaning when items are added,
  removed or moved.
- **Through C++,** `def` may number its items as it likes. The stored value is then carried over by key.
- **Renaming an item isn't possible:** it is a removal and an addition. Left out until somebody asks.

## 3. Undo and redo

- **The record keeps what the other three keep:** the sets of definitions before and after, by pointer.
- **Beside them, the edited property's value before and after,** only when the edit changed it.
- **Undo** puts the old set back. If the value is still the one the edit made, it puts the old value back.
  Otherwise something outside the history wrote it, and that write stays, carried over as in §2, also when the edit
  had changed no value. One that the old definition can't take is unset.
- **Redo** does as exec, and records the value before and after again. A value that the new definition can't take
  (again a write outside the history) is unset instead of failing the redo.
- **The value changes inside `install`, together with the set,** because listeners are called from its one
  `notify(custom)`, and may read the value there.
- **The other properties' values aren't touched.**
- **Checks** ask only for the library, as the others' do.

## 4. Sets, sharing and files

- **An edit makes another set for that block** (`DefSets::intern`). The other blocks that shared the old set keep the
  old definitions. The same edit on each of them makes them share one set again.
- **In a file** the block's schema is then another one. No change of format, and no migration: older files keep their
  schemas and load as before.
- **A schema's identity includes UI text,** so an edit of only a UI name makes another schema too. That is known and
  stays.
- **Parts of a definition that a newer build wrote** (`SetParts::data`) are kept, except those the edit changes. The
  edit is made on the def data, and the definition is read from the result:
  - base: the kept data, or `defToValue(def)` when there is none;
  - each input sets or removes one part of it (of a list: of its `item`);
  - `defFromValue` gives the new definition, validated, and says whether unknown parts are left.
  - A changed item list keeps the unknown parts of the items that stay.
  - A part set to its format constant is removed. `uiName=""` and a new item write the derived name, since a
    missing `uiName` means the name itself. `optional` changes its one bit of `access`.
  - **Parts that depend on an unknown one aren't edited alone:** `displayUnit` or `subtype` beside an unknown
    unit, and `unit` beside an unknown subtype, are refused, since the newer build might refuse the result. A new `unit` drops the
    old `displayUnit`.
- **The C++ call** takes a whole definition, so it drops the kept data. Its kind, item kind and target must be the
  property's (InvalidArgument), and its name one the block has (NotFound).
- **A pointer's target isn't checked again** (`checkTarget`), since it can't change: the UI name of a pointer whose
  target isn't registered can be edited.

## 5. The gaps listed beside this one

| Gap | Here? |
|---|---|
| `add` is narrower than def data | **In part:** `add` gets `precision` and `displayUnit`, as `edit` has them. An item's UI name and description, `icon`, `ui`, length and count limits stay out of both |
| No C++ setter but by path | No: a setter has the pointer rules to repeat, and no host has asked |
| No warning for many schemas | No: it needs a decision on when and where to warn |
| A newer `CustomProperties` attachment missing from `listPlaceholders` | No: it is about attachments, not definitions |
| Scripts read `meta(path)`, not def data; Flags capped at 63 | No |
| A schema's identity includes UI text | No (§4) |
| `FieldLayout`'s two error channels; uneven names of the read functions | No |

## 6. Tests

- **C++** (`tests/scene/test_scene_custom_edit.cc`):
  - each part changed, cleared and left alone, on a scalar, a vector, a list, an enum, flags and a pointer;
  - clamping (scalar, component, list item), and undo and redo of it;
  - a removed item in use refuses; kept items keep their numbers when the order changes;
  - each refusal of §1 and §2, each leaving the block as it was;
  - a write outside the history between edit and undo, in range and out of it;
  - a group of add, set, edit, rename and remove, undone and redone twice;
  - blocks that share a set: one edited, then the rest, sharing again;
  - listeners: `custom` posted, and a watcher of `value` hears a clamp;
  - a save and a load after an edit: the value, the range, and no unread field;
  - an edit of a definition with a newer build's parts keeps the ones it didn't change;
  - an item removed and another added in one edit, with the removed one stored, and as the default;
  - items reordered with no default and an unset value;
  - a write outside the history between undo and redo, then undo;
  - a change listener that reads the value from inside the notification;
  - a property with an unread field of its name.
- `tests/scene/test_scene_rerun.cc` gets the command's case.
- **Script** (`tests/wasm/custom.test.ts`): an edit, its `meta`, undo, and a refusal.

## 7. Claims this plan depends on

1. A load doesn't give a property a stored value outside its hard range or items: it goes to the unread fields.
2. `defFromValue(defToValue(d))` is `sameAs(d)` for every definition that custom properties take, so an edit through
   def data changes only the parts it names.
3. `FieldLayout::make` writes `data[i]` as the field's meta when it is given, so kept data must be edited along with
   the definition.
4. Nothing but the block's slots points into a set's definitions, so that replacing the set leaves nothing dangling.
   The undo records of `core.property.set` keep values and paths, not definitions.
5. Undo and redo of earlier and later `core.property.set` steps can't put a value under a definition that doesn't
   take it, as long as all edits go through the history.
6. `install` replaces values in place, and a notification of `custom` is enough for watchers of `value`.
7. The command meets `RerunSafe`'s contract.
8. An Enum's value is stored in memory by number and in a file by key.
9. The cells of a pointer or a list of pointers are kept by `install` when the kind stays.

## 8. Pressure test (2026-12-17; fresh-context agent; read the code, small programs against `coredcc_props`)

- **Survived:** claims 3, 4, 5, 7, 8 and 9.
- **Broke, and changed the plan:**
  - **Claim 1's consequence was wrong.** The property stays after a load, unset, with the value unread beside it.
    That also showed that an edit could take such a value up at the next load: such a property is now refused (§1).
  - **Claim 2 is true but for a name `_`,** whose empty UI name reads back as `_` (left as it is). `sameAs` doesn't
    compare whether a default is explicit: §2's rule for when a default is there.
  - **Claim 6 is half true.** Watchers are fine, but listeners are called inside `notify`, so the value has to
    change before it (§3).
  - **Enum numbers.** Items A, B, C with C stored, edited to A, B, D: D took C's number, and the value became D. The
    number alone can't tell a removed item. Values and defaults go by key, and a freed number isn't reused (§2).
  - **An implicit Enum default moved** when the items were reordered (§2).
  - **Def data parts don't map one to one to inputs** (§4): derived UI names, format constants, the `access` bit,
    and parts that depend on an unknown one.
  - **Undo after undo, an outside write and redo** lost that write: redo records again (§3).
- **New gap found:** `validate` checks the implicit default, so an Optional Float or a list of Floats can't have a
  range without 0, in `add` or here (§2).

## 9. Results (2026-12-17)

- **Built as planned,** in `scene/custom/edit.cc`, `commands.cc` and `data.cc`, with the tests of §6.
- **A review of the code** (fresh-context agent, reading only) found no crash and nothing left half done. It found
  these, all fixed and tested:
  - **A rename left the old derived UI name in a newer build's kept data,** so the next edit, or a save and a load,
    brought it back. This was there before the edit command; `renameAt` now rewrites that part too.
  - The default of a list with a least count of items couldn't be edited.
  - `softMin=inf` and `softMax=-inf` passed the check against the hard range.
  - `subtype` could be edited alone beside a newer build's unit (§4).
  - A list whose item has its own default was held to 0 instead of that default.
  - `CustomProperties::edit` with an equal definition kept the newer build's data.
  - A soft range of one point was cleared by an edit that didn't cut it.
