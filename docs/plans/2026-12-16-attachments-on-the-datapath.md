# Attachments on the datapath, and unit families for light

Status: plan, pressure-tested once and revised (2026-12-16; "Pressure test" below says what broke and what
changed). The owner took all six recommendations of "Open questions" on 2026-12-16, so every "open
question" the text names is decided as recommended. Every stage is built (2026-12-16, "A1 results" to "U2 results" at the
end). It covers two rows of "Tracked, without a plan yet" in
[the task list](../implementation-tasklist.md): `attachments` on the datapath of `coredcc.Object`, `coredcc.Scene`
and `coredcc.ObjectData`, and unit families for light. forgedcc asked for both on 2026-12-03 in its C3 plan
(`C:\dev\forgedcc\docs\plans\2026-12-03-c3-neutral-blocks.md`, §9, lines 524-532). Neither blocks C3. Both are
wanted before milestone 4 (the window; [the strategy](2026-12-01-dcc-host-integration-strategy.md) §14), where
property editors show these values.

## Goal and non-goals

- **Goal 1:** `objects["Cube"].attachments["render.MaterialSlot"].material` is a path. It reads, writes with
  undo, is watched, has a canonical form, checks a pointer's target type, and keeps the Library's references
  right, as any member of a block does. The same holds on a scene and on every data block, UberTopo's complex
  included.
- **Goal 2:** a property can say that it is an illuminance, a luminous intensity or a luminance, so a property
  sheet formats and parses it with a unit, as it does a length. Exposure (EV) is an open question (§9.3).
- **Why:** without goal 1, forgedcc assigns a material only through its command `render.material.assign`, an
  editor can't show the slot, and `setPointer`'s type check never runs for an attachment (C3 plan, line 555:
  "Commands check types and undo their ref writes themselves"). Without goal 2, forgedcc's light intensity is a
  plain float whose description names the unit (C3 plan, lines 95-97).
- **Not in this plan:**
  - Attaching and detaching through the path. `attachments` stays a read-only collection; `core.block.attach`
    and `core.block.detach` stay the way to add and remove one.
  - Any new attachment type. forgedcc's `render.MaterialSlot` and `render.SceneView` already have their
    structs (`kits/renderkit/src/slot.cc:213-232`, `camera.cc:418-434`), written "for when coredcc puts
    attachments on the datapath".
  - Per-face materials, or anything else about what a material slot means.
  - Conversions between photometric and radiometric units, or between EV and lux-seconds.
  - Aspect tags on attachment members ([A7](2026-12-12-a7-write-aspects.md) §3 already says each member says
    for itself).

## What exists

Read for this plan: every file cited below, at the lines cited. Not read: what "Not checked" lists.

### Attachments on the datapath

- **`addAttachments(ApiStruct &)`** (`api/attachments.h:7-12`, `api/attachments.cc:42-87`) adds a collection
  `attachments` whose items are the block's attachments that have a data struct, keyed by the attachment type's
  name.
  - `eachAttachment` (`attachments.cc:18-32`) walks `Library::forEachAttachment`, which gives only attachments
    whose type is registered and whose data was read. It skips a type without `dataStruct`.
  - An item is `PointerRef{data, dataStruct, OwnerKey()}` (`:34-38`): the attachment's own data, with no owner.
  - `lookup` matches a StringKey against the type's name (`:61-72`); a Handle key finds nothing. `keyOf` gives
    the type's name (`:73-83`).
  - The collection's def names the item struct `coredcc.Attachment` (`:85`), which no code registers.
- **Who calls it:** only the test fixture's own `Object` struct (`tests/api/scene_fixture.h:210`), used by
  `tests/command/test_command_attachments.cc` (`test_paths`, `:222-250`). That test covers a read of
  `.length`, a write with undo and redo, the canonical key (`[attachments, "acme.notes", x]`, owner the block),
  a type without a data struct not listed, an unknown key, and undo past the attach and back.
  - No coredcc struct calls it. A grep of `C:\dev\forgedcc\source`, `C:\dev\forgedcc\kits` and
    `C:\dev\UberTopo\source` finds no call and no member named `attachments`.
- **The three structs:**
  - `coredcc.SceneObject` (`scene/object_struct.cc:103-204`): `name`, `flags`, `parent`, `data`,
    `transform`, `transformType`, `locks`, `custom`. `coredcc.Object` inherits from it (`:206-263`) and adds
    its own `parent`, `data`, `transform`, `transformType`. A script's object type also inherits from it, with no
    members of its own (`bind/foreign_object.cc:339-341`).
  - `coredcc.Scene` (`scene/scene.cc:706-766`): `name`, `objects`, `selectedObjects`, `activeObject`, `frame`,
    `units`, `custom`.
  - `coredcc.ObjectData` (`scene/object.cc:650-654`): `activeAttributes` and `custom`. UberTopo's complex
    (`complex_api.h:444-446`), forgedcc's light and camera (`renderkit/src/light.cc:232`, `camera.cc:392`) and
    the test app's box (`testapp/boxes.cc:203`) inherit from it.
- **`custom` is the precedent.** `addCustomProperties` is called for exactly these three structs
  (`custom_properties.h:56-62`), and a host calls it for its own roots that inherit none of them.
- **Resolving through a collection** (`api/resolve.cc:377-481`): the item's key comes from `keyOf`, and
  `Walk::enter` (`:84-130`) appends the member and the key to the canonical key, because the item has no owner.
  It then gives the item the block as its owner (`:127`). So the canonical form of a path through
  `attachments` is the block plus `[attachments, "<type>", <member>]`, and every accessor below it sees the
  block in `self.owner`.
  - There is no datapath `pathOf`. The canonical form is `ResolvedPath::canonical` and `canonicalize()`
    (`resolve.cc:668-679`); as text it is `formatRef` (`api/ref_text.h:33-35`).
- **Writes** (`api/resolve_write.cc`):
  - `writeAt` posts `notify(canonical.owner, member name, member's postedAspects())` (`:198`). The
    `core.property.set` command does the same in `written` (`command/set_property.cc:295-302`).
  - `setPointer` checks the target's struct against the member's `target` or `candidates` (`:77-88`), then
    calls `noteOwnerRefs(canonical.owner)` (`:91`), which marks the owner block's references changed
    (`:22-27`).
- **Undo of a write by path** (`command/set_property.cc:382-399`), in this order: a NoUndo member writes
  without undo; a member's own `undoHandler` wins; else the owner block type's `BlockTypeInfo::setUndo`
  (`blockTypeHandler`, `:356-367`); else `core.property.set`, which keeps the canonical ref
  (`:90`), re-resolves it at undo and redo (`:246-293`), and pins the blocks its values name.
  - **UberTopo's complex has a `setUndo`** (`complex_block.h:460-464`, `complex_api.h:463`). It runs
    `ubertopo.complex.set` (`complex_api.h:290-339`), whose comment says "Its exec writes in one transaction;
    undo and redo are the journal's" (`:223-226`). Custom properties step around it with their own
    `undoHandler` (`scene/custom/api.cc:269-277`: "Not the block type's setUndo"); so do active attributes.
- **Watchers** (`api/change_bus.h:36-50`) re-read when their last resolution touched a changed
  `(owner, member)`, when the bus's epoch moved, or when the Library's epoch moved. `Library::attach` and
  `detach` move the Library's epoch (`lib/library.cc:785-787`, `:802-803`). coredcc already posts
  `(block, "attachments")` when an attachment comes or goes: `command/attachment_commands.cc:149-159` (plus
  the type's `affectsMembers`, `lib/attachment.h:126-130`), `scene/active_attributes.cc:203`, `:226`, and
  `scene/custom/data.cc:472`.
- **Active attributes** (`scene/active_attributes.{h,cc}`, built by
  [A3b](2026-12-03-a3b-active-attributes.md)):
  - The attachment type `coredcc.ActiveAttributes` has a data struct of the same name (`:525-530`).
  - The member `activeAttributes` of `coredcc.ObjectData` returns the data block's own data typed as that
    struct, whether or not the attachment is there (`:533-546`). Its three members (`uvSet`, `colorSet`,
    `normalSet`) find the block by `self.owner` and read through `activeAttribute` (`:154-159`, `:462-467`);
    they never read `self.data`. Without the attachment they read empty.
  - Their setter refuses (`:470-474`). Their `undoHandler` runs `core.attribute.setActive` (`:479-485`,
    `:426-454`), whose fold key and fold test use the block and the gesture, not a path (`:363-376`).
  - So with `attachments` on `coredcc.ObjectData`, a block with names has a second address for them:
    `data.attachments["coredcc.ActiveAttributes"].uvSet`. The A3b plan noted this for a host that adds
    `attachments` (§5, line 237). Its "both addresses" result (§11, line 395) means the data block's struct
    and the attachment's struct reached through `activeAttributes`; `test_scene_active_attributes.cc` has no
    path through `attachments`.
- **Custom properties:** `coredcc.CustomProperties` has no data struct ("No data struct: the datapath reaches
  the properties through `custom`", `scene/custom/data.cc:492-499`). So `attachments` never lists it, and
  `custom["name"].value` stays their one address. No change is needed for them.
- **`AttachmentTypeInfo::dataStruct` is read only by `api/attachments.cc`.** A grep of `source/coredcc` for
  `dataStruct` finds no other reader of an attachment type's field: the others are `BlockTypeInfo`'s.
- **Opaque attachments and placeholders:**
  - An attachment whose kit isn't loaded, or whose payload this build couldn't read, is kept opaque
    (`library.cc:820-861`). `forEachAttachment` doesn't give it, so `attachments` doesn't list it.
    `hasAttachment` sees it (`:810-818`).
  - A placeholder block isn't Live, so `blockRoot` (`object_struct.cc:12-24`) and `blockPointer`
    (`resolve.cc:510-528`) give null for it: no path reaches its struct at all.
- **Static checks** (`api/static_resolve.cc`): for a collection without `staticItem`, the item's structs are
  `itemStruct` and its subtypes (`:320-325`). `coredcc.Attachment` isn't registered, so `only()` marks the
  place unknown (`:362-370`). A layout path through `attachments` then gets the warning "it can't be checked"
  (`layout/validate.cc:121-130`, `:179-183`).
- **Scripts:**
  - Scripts reach members by path (`getValue`, `setValueUndo`, `watch`), so a new member needs no binding.
  - The catalog writes a collection's target from its def (`bind/catalog.cc:40-52`, `bind/meta.cc:199-204`,
    `:316-319`); an unregistered name writes none. The generated TS paths then type the items `unknown`
    (`bind/ts/gen_paths.ts:82-86`).
  - `readFields(block, attachment)` (`bind/field_facades.cc:110`) reads an attachment's saved fields by type
    name. It isn't the datapath and isn't touched here.

### Unit families

- `enum class UnitFamily : uint8_t { None, Length, Angle, Time, Mass, Factor }` (`props/units.h:20`). A `Unit`
  is a name, a symbol, a scale (base units per one), whether a space goes before the symbol, and aliases
  (`:28-39`). Values are stored in the base unit (`:3-8`).
- **Where a family is written down, and how:**
  - **Def data** (schemas in files, custom property definitions): by key, `LENGTH` and the others
    (`props/def_data.cc:186-188`, `:836-853`; `docs/file-format.md:359`). A reader maps an unknown key to
    `None`, drops the display unit, and sets `ignored` (`def_data.cc:685-692`). A caller that writes the def
    again keeps the data it read and writes that back (`def_data.h:50-54`; `scene/custom/defs.cc:331-338`).
  - **The scene's display units:** one string field per family with the unit's symbol
    (`scene/scene_io.cc:23-31`, `:134-138`). A default is written too; it is left out only when the scene keeps
    an unread field of that name (`:117-124`), and `tests/scene/test_scene_formats.cc:301` pins a default
    `factorUnit` as written. A field this build can't read stays in `fields_` and is written back (`:145-151`).
  - **Scripts:** by name (`props/bindings.cc:51-56` binds names 0 to `Factor`). The TS union is
    `bind/ts/index.ts:82`, and `tests/wasm/enums.types.ts:19` checks it equals the bound enum.
  - **`core.customProperty.add`'s `unit` input:** an enum whose item values are the family's number
    (`scene/custom/commands.cc:457-463`, read at `:143-145`). It is "not remembered between runs"
    (`custom_properties.h:46`), so the number isn't kept.
  - **`UnitSettings`** keeps a display index per family in `uint8_t display_[6]` (`props/unit_settings.h:105-107`),
    read unchecked as `display_[int(family)]` (`:90-93`). Nothing ties the 6 to the enum.
  - **`coredcc.UnitSettings`** has one enum member per family (`api/format.cc:413-446`). Each unit's name is
    an item key of that enum (`:417-418`), and an item key must be an identifier (`props/def.cc:525-529`).
    `registerSceneType` calls `registerUnitSettings` first (`scene/scene.cc:773`), so a unit whose name isn't an
    identifier leaves every Runtime without scene types.
- **A def's subtype and unit must agree** (`props/def.cc:37-61`, `:498-501`); subtypes `None` and `Xyz` agree
  with every family. A display unit must be a unit of the family (`:508-511`).
- **Looking a unit up by text is case-sensitive,** and a mistyped symbol of two letters gets no suggestions.
- **forgedcc's photometric values** (renderkit):
  - `render.Light.intensity` is one float for three kinds: lux for a sun, candela for a point light, nits for an
    environment (`light.cc:54-63`). Its unit depends on the instance's `kind`.
  - `render.Camera.exposure` is EV100 (`camera.cc:82-88`), and `render.Material.emissionStrength` is in nits
    (`material.cc:60-66`).
  - These defs are also the payload fields' defs (`Fields`, `FieldType`, `offsetof`), so their unit would be
    written into files with the schema.

## The design

### 1. Where `attachments` goes

- `addAttachments` is called for `coredcc.SceneObject`, `coredcc.Scene` and `coredcc.ObjectData`, beside
  `addCustomProperties` (`object_struct.cc:202`, `scene.cc:764`, `object.cc:653`).
- **`coredcc.SceneObject`, not only `coredcc.Object`:** a script's object type and any host object type inherit
  `coredcc.SceneObject`, and `custom` is there for the same reason. The alternative, `coredcc.Object` alone,
  leaves `objects["X"].attachments` failing for some objects in one scene. This is open question 2.
- **The name is reserved:** a constant `kAttachmentsMember = "attachments"` in `api/attachments.h`, documented
  in `docs/embedding.md` beside `activeAttributes`. The override check (`api/struct.cc:103-127`) would refuse a
  host struct that has its own `attachments` of another kind; none does today.
- **Hosts' own roots:** a host calls `addAttachments` for a block struct that inherits none of the three, as it
  does `addCustomProperties`. coredcc doesn't add it to `coredcc.GraphDef`, `coredcc.DriverList` or other
  non-scene block types in this plan.

### 2. Items, keys and errors

- Unchanged: items are the attachments with a data struct, in the order they were attached; the key is the
  type's name; the canonical key holds the name, never the index.
- **`find` replaces `lookup`,** so a miss says why (the resolver returns `find`'s error as given,
  `api/struct.h:129-137`). Every miss stays NotFound; only the message differs:
  - a registered type without a data struct: "'X' isn't listed in 'attachments': its type has no data struct".
    That is true of `coredcc.CustomProperties` too, which is on the datapath elsewhere, so the message doesn't
    say "isn't on the datapath";
  - a type the block holds unread (opaque: its kit isn't loaded, or its payload is a newer build's): "the
    block's 'X' isn't loaded";
  - otherwise an ok null, which the resolver reports as NotFound "no such item in 'attachments'".
  - **Why NotFound and not FailedPrecondition:** `core.property.set`'s check treats only NotFound as "the
    member is gone" (`command/set_property.cc:157-168`). Any other code is a plain refusal, which neither
    loses the history nor passes `MemberMayBeMissing` (§5). The first draft used FailedPrecondition, and the
    pressure test found a group it would leave unable to redo.
  - **Why at all:** an editor showing a slot from a kit that isn't loaded should say so, not "no such item".
    The alternative, keeping `lookup`, loses nothing but the message.
- **`coredcc.Attachment` stays unregistered.** Registering an empty base struct would make the static checker
  call `attachments[0].material` an error (no member `material` in `coredcc.Attachment`), while the path
  resolves at run time. Unregistered, the checker says "can't tell", which is true.

### 3. One address for each of coredcc's own attachments

- **Decision (open question 1):** `coredcc.ActiveAttributes` loses its `dataStruct` in its `AttachmentTypeInfo`
  (`active_attributes.cc:527`). Its struct stays registered and reached through `activeAttributes`. `attachments`
  then doesn't list it, just as it doesn't list `coredcc.CustomProperties`.
- **Why:** each of coredcc's own attachments then has one address, the one its plan designed. No reader of an
  attachment type's `dataStruct` exists besides `attachments` (see "What exists"), so nothing else changes.
- **What it costs:** `attachments.length` doesn't count coredcc's own two; an editor that lists a block's
  attachments shows the active names under `activeAttributes`, not in the list.
- **The alternative, two addresses that behave alike,** is what the task list says. §4 lists what that would
  have to cover; it is kept as the fallback if the owner prefers it.

### 4. If the owner keeps two addresses: what "behave alike" covers

For `data.activeAttributes.uvSet` (A) and `data.attachments["coredcc.ActiveAttributes"].uvSet` (B), from the
code as it is:

| What | A | B | Alike? |
|---|---|---|---|
| Read, with names set | the name | the name (members read by owner, not `self.data`) | yes |
| Read, no names | "" | NotFound: no attachment, so no item | **no** |
| Read, attachment unread (newer payload) | "" | NotFound: not listed | **no** |
| Write without undo (`setValue`, script `write`) | refused by the setter | refused by the same setter | yes |
| Write with undo | `core.attribute.setActive` | the same command, the block from `self.owner` | yes |
| A first name (no attachment yet) | works | can't: the path doesn't resolve | **no** |
| Clearing the last name | the path reads "" | the path stops resolving | **no** |
| Undo record and fold key | block, role, gesture | the same | yes |
| Posts | the command's `notify(owner, "uvSet")`, and `attachments` when it attaches or detaches | the same | yes |
| Watcher fires | touched `(block, activeAttributes)`, `(block, uvSet)` | touched `(block, attachments)`, `(block, uvSet)` | yes, both re-read |
| Canonical form | `[activeAttributes, uvSet]` | `[attachments, "coredcc.ActiveAttributes", uvSet]` | **no**: two refs for one value |
| Static check | exact | unknown (exact after §7) | after §7 |

- So two addresses can only be alike while names are set. The table's "no" rows are what a test would pin as
  differences, not hide.

### 5. Undo: a write through `attachments` is a `core.property.set` that allows a missing member

- **Decision (open question 3):** for a path through `attachments`, `setValueUndo` doesn't ask the owner block
  type's `setUndo`. It runs `runSetProperty` with `SetPropertyFlags::MemberMayBeMissing`, on every block type.
  A member's own `undoHandler` still wins, and has to pass the flag itself.
- **Why not the block type's handler:** an attachment isn't the block type's data. Today UberTopo's handler
  would take `data.attachments["render.MaterialSlot"].material` on a complex and run it as
  `ubertopo.complex.set`. That command writes in a transaction (`complex_api.h:245-254`); a transaction that
  journals nothing records no handle (`edit_command.h:166-170`), and an undo with no handles does nothing
  (`:293-294`). So the slot would be written and its undo would be empty. Custom properties step around the
  handler the same way, per member (`custom/api.cc:269-277`).
- **Why the flag** (found by the pressure test): a record checks every step before any acts
  (`command/executor/record.cc:120-132`, `:183-199`), and an attachment comes and goes with commands that
  share a group with writes to it.
  - Redo of `{core.block.attach; write attachments["X"].m}`: the write's check runs before the attach is
    redone, finds nothing, and without the flag answers HistoryLost, which drops the redo side
    (`executor/history.cc:261-270`).
  - Undo of `{write; core.block.detach}`: the same check before the detach is undone, and everything older is
    dropped (`history.cc:187-192`).
  - Custom properties had the same hole and got this flag (`docs/custom-properties.md`, "Undo";
    `tests/scene/test_scene_custom_undo.cc:53-74`).
  - **What the flag costs:** when an attachment was detached outside the history, the step's check passes and
    the step fails when it acts, where today it would answer HistoryLost at the check.
- **How a path through `attachments` is recognised,** in `set_property.cc` before `blockTypeHandler` (`:395`):
  - the canonical owner is a block, the key has at least three segments, and the first is the member
    `attachments`;
  - and that member, on the owner's root struct, is a collection whose item struct is `coredcc.Attachment`,
    the name only `addAttachments` gives. The reserved name (§1) is enforced only for structs that inherit the
    three, so the name alone would take the handler away from a host root that has its own `attachments`.
- **A limit to document** (`api/attachments.h`, `docs/embedding.md`): a pointer with an `address` callback
  inside an attachment's struct replaces the canonical key (`api/resolve.cc:103-114`). Unless the callback
  spells `[attachments, "<type>", …]` itself, a write below it isn't recognised, and the block type's handler
  takes it.
- **Alternatives that lost:**
  - A handler on the `attachments` member that covers every write below it. `undoHandler` today applies only to
    the member written; widening that changes it for every member.
  - Leaving it to each block type's handler to recognise attachment paths. UberTopo would have to change, and
    every future handler would have to know.

### 6. What follows from the existing code, with no change

- **Writes post** `(block, member, member's aspects)` through both write paths. An attachment's member says
  its aspects for itself (A7 §3); unsaid is every aspect, so the scene evaluator re-reads the block.
- **Watchers** of a path through `attachments` re-read after a write to its member, after an attach or detach
  (the Library's epoch), and after a post of `attachments`.
- **A member name shared** by a block struct and an attachment's struct (`name`, say) makes a watcher of one
  re-read after a write to the other. It reads the same value and doesn't fire. Harmless.
- **Pointer members** get `setPointer`'s type check (forgedcc's §9 point) and `noteOwnerRefs` on the block.
  `core.property.set` keeps a pointer member's cell (`PointerAccessor::cell`), so undo restores a link to a
  material that isn't Live. forgedcc's slot gives a cell (`slot.cc:226`).
- **Pointer writes and the relations index:** the index enumerates through `Library::forEachRef`
  (`lib/relations.cc:193`), which includes attachments' cells (`lib/library.cc:662-668`). So the owner form of
  `writeRef` is right for a cell in an attachment, and `core.property.set`'s undo already uses it
  (`set_property.cc:288-290`).
- **Paths held across an attach or detach:** a watcher re-resolves; a `core.property.set` record re-resolves its
  canonical ref at undo and redo. After a detach outside the history, the step's check passes (§5) and the
  step fails when it acts.
- **Duplicates** follow the type's `onDuplicate`: a dropped attachment's paths fail on the copy.

### 7. Static checks: `staticItem`

- The `attachments` collection gets a `staticItem` (`api/struct.h:152-154`) that looks the key up in the
  AttachmentTypeRegistry at check time:
  - a registered type with a data struct: that struct (exact);
  - a registered type without one: an error, the same text as §2 (it fails at run time too);
  - an unknown name, or a Handle key: a null StructId, which `only()` makes unknown ("can't tell"). A kit may
    register the type later.
- `staticItem` takes only the key, so `addAttachments` becomes `addAttachments(ApiStruct &, Runtime &)` and the
  lambda keeps the `Runtime *`. The struct lives in that Runtime's ApiRegistry, so the pointer outlives it. The
  only caller outside coredcc's own registration is the test fixture.
- An index key stays unknown. `.active` is a static error, as it is at run time (`static_resolve.cc:300-303`):
  `attachments` has no `active`.
- **Why:**
  - Milestone 4's layouts would otherwise warn on every slot path.
  - A script command's `fromContext` input refuses a path the checker can't tell
    (`bind/input_spec.cc:559-564`). Without A2 no such input can go through `attachments` at all.
- **Order matters:** a layout check or a `fromContext` input made before a kit registers its attachment type
  sees "unknown", and after it sees the struct. A kit registers its types before its layouts and commands.
- The alternative is to accept the warning and the refused inputs.

### 8. Scripts

- Nothing to bind. Paths, watches and undo work through the existing facades.
- The catalog shows `attachments` as a Collection with no target, and generated TS types its items `unknown`.
  Typing items by key would need the catalog to carry a per-key target; not in this plan.
- A script can't register an attachment type. The script test (stage A3) uses one the test app registers.

### 9. Unit families for light

#### 9.1 The families and their units

Appended after `Factor`, so existing numbers stay:

| Family | Name (scripts) | Def-data key | Base unit | Other units |
|---|---|---|---|---|
| Illuminance | `Illuminance` | `ILLUMINANCE` | lux, `lx` | footcandle, `fc` (alias `foot-candle`), 10.763910416709722 lx (1 lm/ft², ft = 0.3048 m) |
| LuminousIntensity | `LuminousIntensity` | `LUMINOUS_INTENSITY` | candela, `cd` | none |
| Luminance | `Luminance` | `LUMINANCE` | nit, `cd/m²` (aliases `nit`, `nits`, `nt`, `cd/m2`) | none |
| Exposure (open question 4) | `Exposure` | `EXPOSURE` | exposure value at ISO 100, `EV` | none |

- **A unit's name is an identifier:** it is an item key of the scene's unit setting ("What exists"). So the
  unit is named `footcandle`, and `foot-candle` is an alias. The first draft's name would have failed
  `registerUnitSettings` in every Runtime.
- **The constant is written as the literal.** `1/(0.3048*0.3048)` gives that double; `1/0.3048/0.3048` gives
  another.
- **Kept small:** foot-lamberts, lumens and watts are left out. Lumens are luminous flux, another quantity.
- **Luminance's symbol** is open question 5: `cd/m²` is the SI symbol, "nits" is what forgedcc's descriptions
  and many engines say. Both parse either way; the question is what `format` prints.

#### 9.2 Display settings

- **A count of families in `props/units.h`** (`kUnitFamilyCount`, one past the last enumerator).
  `UnitSettings::kFamilies` is that count, the initializer of `display_` is checked against it with a
  `static_assert`, and the script binding and U1's walk test take their last family from it. Today a missed
  bump of `kFamilies` reads past the array, and no test fails.
- `UnitSettings::display_` grows to one slot per family, the new ones 0 (the base unit).
- **Only Illuminance gets a scene setting,** `illuminanceUnit` in `coredcc.UnitSettings` and in the scene
  payload, because it is the only new family with two units. A family with one unit has nothing to choose.
  When a unit is added to another, its setting comes with it.
- **Every scene saved by a build with U1 holds `illuminanceUnit`,** `"lx"` by default, as it holds the other
  unit settings: a default is written too ("What exists"). The plan keeps that rule.

#### 9.3 EV, honestly

- EV is a base-2 logarithm of exposure, not a linear scale of a base unit. The `Unit` model (number × scale)
  can't convert it to anything, and there is nothing in this plan to convert it to.
- **What still fits:** a family whose one unit is `EV` with scale 1. It stores the value as given (EV100, as
  forgedcc's camera has it), prints "15 EV", parses "15 EV" and "15", and tells a property sheet the number is
  an exposure. It adds no arithmetic.
- **What doesn't:** a second unit (EV at another ISO, or lux-seconds) would need an affine or logarithmic map,
  which `Unit` doesn't have and which depends on a calibration constant. That is why it is a one-unit family
  or nothing.
- **The choice is open question 4.** Recommended: add it, as a label, with this section's limits in its doc
  comment.

#### 9.4 Compatibility

- **No number is persisted.** Files hold keys (def data) and symbols (scene settings); scripts hold names;
  the custom-property command's number lives only in memory. Appending enumerators keeps every existing number.
- **An older coredcc reading a newer file:**
  - a def with `ILLUMINANCE`: read with no unit and no display unit, marked `ignored`, and written back as it
    was read. The value is unchanged; an older UI shows a bare number.
  - a scene with `illuminanceUnit`: the field is kept unread and written back.
- **A newer coredcc reading an older file:** nothing is missing; every new setting has its default.
- **Hosts that switch on `UnitFamily`:** none found in forgedcc or UberTopo (a grep finds only `.unit(...)`
  calls in forgedcc's renderkit).
- **What the compiler finds:** coredcc's three switches over the family list every enumerator without a
  `default` (`units.cc:15-29`, `:160-174`; `def_data.cc:838-852`). clang's `-Wswitch` under `/WX` names each
  one, and the pre-commit gate is a clang build. MSVC at `/W4` doesn't warn of a missing case (read from its
  documented defaults, not from a build), and each switch is followed by a `return "?"` or `return {}`, so an
  MSVC build alone would compile a miss.
- **What no compiler finds:** the hand-written lists of families. Review alone can miss one, so U1 adds a test
  that walks every family from 0 to `kUnitFamilyCount` and checks that each list knows it. They are:
  - `unitFamilyOfName` (`units.cc:34-39`) and `unitOfName` (`def_data.cc:271-276`);
  - the `unit` input's keys (`custom/commands.cc:459`) and the cast that reads it (`:144`);
  - the scene's fields (`scene_io.cc:27-31`) and `registerUnitSettings` (`format.cc:442-446`);
  - the binding's last enumerator (`bindings.cc:53-54`) and `kFamilies` with its initializer
    (`unit_settings.h:106-107`), both of which §9.2's count replaces;
  - the TS union (`bind/ts/index.ts:82`), which `tests/wasm/enums.types.ts` checks against the bound enum.
    That check runs in `wasm-st-debug`, not in the pre-commit gate, so it is part of U1's gate.
- **Agreement with subtypes:** the light families agree with the subtypes that agree with every family,
  `None` and `Xyz`. No light subtype is added.

### 10. Stack and size

- `PropertyDef`, `PropertyBag`, `ApiMember`, `Context`, `Object`, `BlockPayload` and `BlockEntry` don't change.
  `NumericMeta::unit` stays a `uint8_t`. `CollectionAccessor` already has `find` and `staticItem`.
- `UnitSettings` grows by 4 bytes of array, about 24 to 32 bytes with padding. It is copied by value in
  `Context::units()` (`api/context.cc:20-39`) and on the format and parse paths (`api/format.cc:36-44`); it isn't
  held in a command's frames on the invoke path. `Scene` grows by the same.
- So the "Nested script commands" trap in `docs/debugging.md` (growth of `PropertyDef`, `PropertyBag` or frames
  on the invoke path) isn't touched. The Debug run of `testapp_napi` is still part of A3's gate.
- No new `register*(Runtime &)` function: the members are added inside `registerObjectType`,
  `registerSceneType` and `registerUnitSettings`, which open a `CoreKitScope` already. Stage A3's test attachment
  type is registered by the test app, under its kit (`testapp/host.cc:316-321`).

## Stages

| Stage | What | Gate |
|---|---|---|
| A1 | `attachments` on the three structs; `kAttachmentsMember`; `find` with reasons; `coredcc.ActiveAttributes` without a data struct (or, if the owner keeps two addresses, its tests); the undo routing of §5 | pre-commit, `native-clang-debug`, `wasm-st-debug` (it changes every catalog) |
| A2 | `staticItem`, and `addAttachments(ApiStruct &, Runtime &)` | pre-commit |
| A3 | Scripts: a test attachment type in the test app, and a script test on both backends | pre-commit, `wasm-st-debug`, `testapp_napi` in Debug |
| U1 | `kUnitFamilyCount`; Illuminance, LuminousIntensity, Luminance; `illuminanceUnit` | pre-commit, `wasm-st-debug` |
| U2 | Exposure, if the owner says so (open question 4) | pre-commit, `wasm-st-debug` |

A1 to A3 go in order. U1 and U2 are independent of them and of each other's order, U2 after U1.

### A1 tests

New file `tests/scene/test_scene_attachments.cc` (added to `tests/CMakeLists.txt`), on the real scene types
(`registerSceneTypes`), with a test attachment type `test.Note` whose struct has a float `x` (tagged
`.posts(kOtherAspect)`), a string, a read-only member, and a pointer `target` to `coredcc.SceneObject` with a
cell. Its provider gives a `forEachRef` for the cell and an `assign`: a Payload attachment without `assign`
makes snapshot commands refuse its block (`lib/assign.cc:127-136`).

- **A group that attaches and writes** (`core.block.attach`, then a write of `x`): undo, redo, undo and redo
  again, with the value right each time and the history whole.
- **A group that writes and detaches:** the same, and the steps older than the group can still be undone.
- On an object, a scene, a data block of a host type that inherits `coredcc.ObjectData`, and a script-style
  object type that inherits `coredcc.SceneObject`: read `.length`, read and write `x` with `setValue` and
  `setValueUndo`, undo, redo.
- `canonicalize` gives the block and `[attachments, "test.Note", x]`; `formatRef` and `parseRef` round-trip it.
- A change listener hears one change of `(block, "x")` with `kOtherAspect` for each write, undo and redo.
- A watcher of the path fires once per write; after a `core.block.detach` it reports the error; after undo of
  the detach it reads the value again.
- `target`: a target of another struct is TypeMismatch; a right one writes, `Library::validate()` and the
  relations audit pass, undo puts back a link to a block that was deleted in between.
- A block type with a `setUndo` (as `test_scene_custom_undo.cc:413` makes one) isn't asked for a write through
  `attachments`, and is asked for its own member.
- A root struct that inherits none of the three, with a collection of its own named `attachments` and a
  `setUndo`: its handler is still asked for a write below that collection.
- `coredcc.ActiveAttributes` and `coredcc.CustomProperties` aren't listed on a block that has both. This is a
  new assertion: no test has a path to the active names through `attachments` today. (With two addresses,
  §4's table as cases instead.)
- A type without a data struct isn't listed, and its key gives §2's message. An opaque attachment (made with
  `attachOpaque`) isn't listed, and its key gives §2's message. Both are NotFound.
- A group that detaches an opaque attachment, attaches a new one of that type and writes it: undone, it can
  be redone.
- A detach outside the history: the write's undo passes its check and fails when it acts, with a message that
  names the path. The test pins what the history holds afterwards.
- `tests/command/test_command_attachments.cc` keeps passing unchanged (it asserts only that "acme.bare" and
  "nope" don't resolve, `:241-243`).

**Documents:** `api/attachments.h` (the three structs, the reserved name, `find`'s reasons, that a member's own
`undoHandler` passes `MemberMayBeMissing`, and the `address` limit of §5); `docs/embedding.md`
(the reserved name, the undo routing, host roots); `docs/custom-properties.md` (one address, not listed);
`docs/render-geometry.md` "Active attributes" (one address); `docs/modules.md` if it lists what `api/` gives the
scene.

### A2 tests

- `tests/api/test_static_resolve.cc`: through `attachments["test.Note"].x` exact; a type without a data struct an
  error; an unknown name and `[0]` unknown.
- `tests/layout/test_validate.cc`: a layout path through a registered slot gives no warning.
- A script command's `fromContext` input through `attachments["test.Note"].x` is accepted once the type is
  registered, and refused for a name no kit has registered.

**Documents:** `api/attachments.h`; `docs/embedding.md` (register a kit's attachment types before its layouts
and commands).

### A3 tests

- The test app registers an attachment type with a data struct (a note with a string and a pointer), owned by
  its kit (`testapp/host.cc:316-321`), attachable to its box. Its provider has `forEachRef` and `assign`, as
  A1's test type does.
- A script test, new `tests/wasm/attachments.test.ts`, added to the suite list in `tests/wasm/run.mjs:30`
  (the list is written by hand): read, write with undo and redo, watch, a wrong pointer target refused, the
  catalog lists `attachments` on `coredcc.ObjectData`.
- `tests/bind/test_bind_kits.cc` passes (the new type is owned).

**Documents:** `docs/embedding.md`'s script section if it lists the paths a script can use.

### U1 tests

- `tests/props/test_units.cc`: format and parse in each new family; `fc` and `foot-candle` to lux and back;
  `cd/m²`, `nit`, `nits` parse; an unknown unit that is long enough to get suggestions (`luxx`) has them. Its
  list of families (`:85-89`) gains the new ones.
- `tests/props/test_def_data.cc`: the three new keys pinned by value; a def with an unknown key still reads as
  `None` and `ignored`. Its unknown key today is "Luminance" (`:485`), which differs from the new `LUMINANCE`
  only by case, so it gets another.
- `tests/props/test_def.cc`: the family lists (`:91-96`, `:150`) gain the new ones; subtype `Distance` with
  `Illuminance` doesn't validate; `None` with it does.
- `tests/props/test_unit_settings.cc`: its family list (`:189-190`) gains them; `illuminanceUnit` set to `fc`
  formats in fc.
- `tests/scene/test_scene_units.cc` (`:80-86`, `:106-112`, `:520`) and `tests/scene/test_scene_io.cc`
  (`:101-105`): `illuminanceUnit` is saved as the other unit settings are, and read back.
- `tests/scene/test_scene_formats.cc`, where the unread-field cases live: an unknown symbol in
  `illuminanceUnit` is kept and written back.
- `tests/wasm/enums.types.ts` typechecks with the new names.
- A walk of every family, 0 to `kUnitFamilyCount`: its name and def-data key round-trip,
  `core.customProperty.add`'s `unit` input has its key, the script binding names it, and a family with more
  than one unit has a scene field and a `coredcc.UnitSettings` member. Every unit's name is an identifier.

**Documents:** `props/units.h`; `docs/file-format.md:359` (the keys); `docs/schemas.md` if it lists keys (its line
277 doesn't); the custom property command's `unit` input description.

### U2 tests

- As U1 for `Exposure`: "15 EV" formats and parses, `EXPOSURE` is pinned, and the doc comment says it converts
  to nothing.

## What hosts change

- **forgedcc (`C:\dev\forgedcc`):** nothing is required. It builds coredcc as a submodule, so it takes this with
  a gitlink bump. Then, if it wants:
  - Its slot and scene-view structs become reachable as written. `render.material.assign` stays; an editor can
    also write the slot's `material` by path.
  - Its slot's setter uses the owner-less `Library::writeRef(cell, target)` (`slot.cc:224`). That rebuilds the
    relations index whole at its next read and logs a change without a name (`lib/library.cc:445-451`), so
    each write by path would also cost the scene evaluator a full lookup. Through `attachments` the block is
    in `self.owner`, and the owner form of `writeRef` is right for an attachment's cell (§6).
  - Its `SlotProvider` has no `assign`, so snapshot commands refuse a block that holds a slot
    (`lib/assign.cc:127-136`). That is so today, without this plan.
  - Tag the slot's `material` with `.posts(...)` for materials only, if its renderer follows aspects.
  - Give `render.Camera.exposure` and `render.Material.emissionStrength` their families. A unit on a payload
    field's def goes into the saved schema. An older forgedcc saves its own schema for its own fields, so a
    file it saves again has no unit key there; nothing else is lost.
  - `render.Light.intensity` is one float in three units by kind. A `dynamic` hook can give it the unit per
    instance (getMeta applies it, `api/resolve_read.cc:247-257`), with two costs: the saved schema has no unit
    for it, and a script command's `fromContext` input on that member is refused when the families differ
    (`bind/input_spec.cc:466-477`, `command/executor/capture.cc:147-153`). forgedcc has no such input today.
    Three members, one per kind, avoid both.
  - Call `addAttachments` on its own roots that inherit none of the three (`render.Material`), if a material
    should show its attachments.
- **UberTopo (`C:\dev\UberTopo`):** nothing is required. Its complex inherits `coredcc.ObjectData`, so it gets
  `attachments` with the bump. Under §5 its `complex_set_undo` no longer has to cope with attachment writes,
  which it never saw. Its own struct has no member named `attachments`.
- **Name collisions:** none. No struct in forgedcc or UberTopo that inherits the three has a member
  `attachments`.

## Claims this plan depends on

1. `addAttachments` is called only by `tests/api/scene_fixture.h:210`. No struct of coredcc, forgedcc
   (`source`, `kits`) or UberTopo (`source`) calls it or has a member named `attachments`.
2. No struct that inherits `coredcc.SceneObject`, `coredcc.Scene` or `coredcc.ObjectData`, in any of the three
   repositories or the test app, has a member named `attachments`, so adding it fails no registration's
   override check. A script can't add a member to a block's struct.
3. An item of `attachments` has a null owner, so `Walk::enter` appends `attachments` and the type's name to the
   canonical key and sets the item's owner to the block. Every accessor below it sees the block in
   `self.owner`.
4. Both write paths post `(canonical owner, member name, member's postedAspects())` for a write through
   `attachments`, with the block as owner.
5. A watcher of a path through `attachments` re-reads after an attach or a detach, because both move the
   Library's epoch, whether or not anyone posts `attachments`.
6. `setPointer`'s type check runs for a pointer member of an attachment's struct reached through `attachments`,
   and refuses a target whose struct isn't the member's target or a subtype of it.
7. After a pointer write through `attachments`, `noteOwnerRefs` marks the block's references changed, so the
   relations index and the collector see a ref written into an attachment's cell, even by the owner-less
   `writeRef`.
8. `setValueUndo` asks the owner block type's `setUndo` for a write through `attachments` today, and
   UberTopo's handler would make it a `ubertopo.complex.set` whose undo doesn't restore an attachment's cell.
9. Only `api/attachments.cc` reads `AttachmentTypeInfo::dataStruct`. Clearing it for
   `coredcc.ActiveAttributes` changes no file, duplicate, snapshot, catalog or binding behaviour.
10. Active attributes' members find the block through `self.owner` and never read `self.data`, and their writes
    go through `core.attribute.setActive`, whose record and fold key don't depend on the path.
11. `coredcc.CustomProperties` has no data struct, so `attachments` never lists it, with or without this plan.
12. An opaque attachment isn't listed by `attachments`, and no path reaches a placeholder block's struct.
13. Static resolution of a path through `attachments` is "unknown" today, and a layout path through it gets a
    Warning, not an error.
14. A `staticItem` that keeps a `Runtime *` is safe: the struct that holds it is destroyed with that Runtime.
15. No `UnitFamily` number is persisted in a file, a script value, a remembered input or an undo record.
16. An older coredcc reads a def whose unit key it doesn't know as `None`, flags it `ignored`, and writes the def
    data back as read; it keeps a scene field it can't read and writes it back. (The first draft also said a
    scene's unit setting is written only when it isn't the default. That broke: see "Pressure test".)
17. The three `switch`es over `UnitFamily` in coredcc have no `default`, so a clang build lists each one to
    update; the hand-written lists of §9.4 are every other place that names each family; no host switches on
    it. (The first draft said "the build" and listed five; see "Pressure test".)
18. The `Unit` model represents lux and foot-candles, candela and nits exactly; 1 fc = 10.763910416709722 lx.
19. A `dynamic` hook can give a member its unit family per instance, and `getMeta`, `formatValue(ctx, path)`
    and `parseValue(ctx, path, text)` use the patched def.
20. Neither part grows `PropertyDef`, `PropertyBag`, `ApiMember` or `Context`; `UnitSettings` grows by at most 8
    bytes and isn't held in frames on the invoke path.
21. A layout or a driver that reads a path through `attachments` works at run time without A2. A2 changes what
    the static checker says, and with it whether a `fromContext` input through `attachments` can be declared.
22. Added by the pressure test: a write through `attachments` that is a plain `core.property.set` is not
    enough, because a group may attach or detach in the same record. It needs `MemberMayBeMissing` (§5).
23. Added by the pressure test: a unit's name is an item key of an enum, so it must be an identifier (§9.1).

## Open questions for the owner

**Answered (owner, 2026-12-16): all six as recommended.** One address for active attributes; `attachments` on
`coredcc.SceneObject`; writes through `attachments` skip the block type's `setUndo` and allow a missing member;
Exposure is added as a label-only family (stage U2); luminance prints as `cd/m²`; a scene setting for
illuminance only.

**Confirmed after the build (owner, 2026-12-16):**
- `illuminanceUnit` is written by default, as the other scene settings are (§9.2).
- Exposure's names stay as the builder chose them: unit `exposureValue`, symbol `EV`, aliases `ev` and `EV100`.

1. **One address for active attributes, or two that are tested alike?** The task list says two that behave
   alike. Recommended: one, by clearing `coredcc.ActiveAttributes`' `dataStruct` (§3), as custom properties
   already have one. §4 shows two addresses differ whenever a block has no names, so "alike" would be a list of
   pinned differences.
2. **`attachments` on `coredcc.SceneObject` or only on `coredcc.Object`?** Recommended: `coredcc.SceneObject`
   (§1), where `custom` is, so script and host object types have it too.
3. **Writes through `attachments` skip the owner block type's `setUndo`, and are a `core.property.set` that
   allows a missing member?** Recommended: yes (§5). This changes what UberTopo's handler would have been
   given, though it is given nothing today. Its cost: after a detach made outside the history, an undo of
   such a write fails when it acts, not at its check.
4. **Exposure (EV):** a one-unit family that labels and converts nothing (§9.3), or left out? Recommended: add it
   (stage U2), with the limits in its doc comment.
5. **What `format` prints for luminance:** `cd/m²` (SI) or `nits`. Recommended: `cd/m²`, with `nit` and `nits`
   accepted when parsing.
6. **A scene setting for illuminance only** (§9.2)? Recommended: yes; the others have one unit each.

## Not checked

The pressure test settled three items of the first draft's list: UberTopo's undo of a write that journals
nothing (claim 8), that the relations index sees an attachment's cells (claim 7), and how the test app and
`tests/wasm` take a new type and a new suite (stage A3). Still not checked:

- Nothing was built or run, by the author or by the test. What MSVC says of a switch that misses a case is
  from its documented defaults.
- Whether any facade in `bind/` holds a `PointerRef` or `ResolvedPath` across calls; a grep for such fields in
  `source/coredcc` found none outside `Context` and the snapshot code, but the facades weren't read.
- Compiled graphs (A6) and drivers reading paths through `attachments`; claim 21 is from the resolver's code,
  not from theirs.
- What forgedcc's renderer listens for when a slot is written by path: member names or aspects.
- Whether a script may give `core.customProperty.add`'s `unit` input as a number.
- A round trip through a script of a symbol that isn't ASCII (`cd/m²`).
- Whether forgedcc can add a `dynamic` hook to a member that `addField` made.
- `docs/schemas.md` beyond its line 277, and whether `docs/modules.md` lists `api/attachments`.

## Pressure test

One test, 2026-12-16, by a fresh agent that had the first draft and the code of coredcc, forgedcc and
UberTopo, and not the author's reasoning. It read code and built nothing; its one experiment was the
arithmetic of the foot-candle constant. The author of this revision checked the lines both breaks rest on.

### Survived
- Claims 1 to 15, 18, 19 and 20, each against the code.
  - Claim 7 is now from code: `Library::forEachRef` gives attachments' cells to the relations index.
  - Claim 8's second half is now from UberTopo's code, not from a comment.
  - Claim 9: every other reader of a `dataStruct` takes a block type's entry, not an attachment type's.
- A custom property named `attachments` doesn't collide: its canonical key starts with `custom`.
- A pointer in an attachment's struct is reached by garbage collection and duplication through `forEachRef`.
- Watchers hold no pointer across an attach, a detach or a load that leaves an attachment opaque.
- No test pins the member list of the three structs, and no host breaks at any stage.

### Broke, and what changed
- **A write through `attachments` as a plain `core.property.set` loses history** in a group that also
  attaches or detaches (claim 22). §5 now runs it with `MemberMayBeMissing`, on every block type, and A1 has
  the two group tests.
- **A unit named "foot-candle" fails `registerUnitSettings` in every Runtime** (claim 23). It is `footcandle`
  with an alias (§9.1), and U1's walk test checks that every unit's name is an identifier.
- **`find`'s FailedPrecondition** was neither "the member is gone" nor passed by the flag, so a group that
  swaps an opaque attachment for a new one couldn't be redone. `find` now answers NotFound with the reason in
  its message (§2), and A1 tests that group.
- **Claim 16, "written only when not the default":** a default unit setting is written too. Every scene saved
  with U1 holds `illuminanceUnit` (§9.2), and the U1 test that said otherwise is rewritten.
- **Claim 17:** only clang names a switch that misses a family, and there are more hand-written lists than
  five. §9.4 lists them, and §9.2 adds a count of families that two of them now take.
- **`kFamilies` isn't tied to the enum,** so a missed bump reads past an array with no failing test. §9.2's
  count and a `static_assert` close it.
- **§5's test went by the member's name alone,** which would take the handler away from a host root with its
  own `attachments`. It now also checks the collection's item struct, and A1 tests such a root.

### Bent
- **Claim 21:** A2 isn't only about a warning. A `fromContext` input through `attachments` can't be declared
  without it, and what the checker says depends on whether the kit has registered its type yet (§7).
- **An `address` callback inside an attachment's struct** hides the path from §5. Documented as a limit.
- **A unit from a `dynamic` hook** leaves no unit in the saved schema and blocks `fromContext` inputs on that
  member ("What hosts change").
- **forgedcc's slot setter by path** costs a full lookup in the scene evaluator for each write, not only a
  rebuild of the index ("What hosts change").
- **Three wordings:** the light families agree with subtype `Xyz` as well as `None`; `.active` on
  `attachments` is a static error, not unknown; the "not listed" assertion for active attributes is new, not
  a change to a test that exists.

### Added from its omissions
- Test attachment types need a `forEachRef` and an `assign` (A1, A3).
- A new script suite has to be added to `tests/wasm/run.mjs` by hand (A3).
- A1's gate includes `wasm-st-debug`, since it changes every catalog.
- The U1 tests name the files that pin today's family lists.

## A1 results

Built 2026-12-16 on the branch `attachments-datapath`.

### What was built
- `addAttachments` is called for `coredcc.SceneObject`, `coredcc.Scene` and `coredcc.ObjectData`, beside
  `addCustomProperties`. `api/attachments.h` has `kAttachmentsMember` and `kAttachmentStruct`
  (`"coredcc.Attachment"`), and documents the three structs, the reserved name, the misses, the undo routing,
  and the `address` limit.
- `find` replaces `lookup`. A registered type without a data struct and an attachment held unread are NotFound
  with §2's messages; anything else (a Handle key too) is an ok null, which the resolver reports as "no such
  item in 'attachments'".
- `coredcc.ActiveAttributes` has no `dataStruct` any more; its struct stays registered and reached through
  `activeAttributes`.
- `setValueUndo` (`command/set_property.cc`, `throughAttachments`) checks, after the member's NoUndo flag and
  `undoHandler` and before the block type's `setUndo`, for a canonical owner that is a block, a key of at least
  three segments starting with the member `attachments`, and that member of the block type's `dataStruct` (or
  a parent) being a collection whose item struct is `coredcc.Attachment`. Such a write runs `runSetProperty`
  with `MemberMayBeMissing`.
- Documents: `api/attachments.h`, `command/set_property.h` (the steps of `setValueUndo`, the flag),
  `lib/registry.h` (`setUndo`), `lib/attachment.h` (`dataStruct`), `docs/embedding.md` (new section
  "Attachments on the datapath"), `docs/custom-properties.md`, `docs/render-geometry.md`, `docs/modules.md`.

### What differed from the plan
- **The undo failure after a detach outside the history didn't name the key.** A StableRef is resolved by its
  own walk (`api/resolve.cc`), which said "resolve: no item with that key in 'attachments'" for an ok null.
  It now says `resolve: no item "test.Note" in 'attachments'` (or `#<handle>`), for every collection. The
  message is built in a non-inlined helper (`noItem`), so the walk's frame doesn't grow. No test pinned the old
  text.
- **The test type's pointer cell is `OptStrong`, not `Strong`.** With a Strong cell, `core.block.delete` of the
  target deleted the object that holds the attachment too (the delete cascade), which isn't what the test is
  about. An Optional pointer is OptStrong anyway. Recorded in `debugging.md`.
- Otherwise the code matched the plan's line numbers at `b474750`.

### What the tests showed
- `tests/scene/test_scene_attachments.cc`, 13 cases, on the real scene types through `CommandDoc`: the three
  groups (attach and write; write and detach, with older steps still undoable; detach an unread attachment,
  attach a new one and write it), each undone and redone twice with a clean history; an object, the scene, a
  `test.Shape` data block (inherits `coredcc.ObjectData`) and a `test.Host` object (inherits
  `coredcc.SceneObject`, as a script's object type does); canonical form, `formatRef`/`parseRef`; one post of
  `(block, x)` with `kOtherAspect` per write, undo and redo; a watcher through a write, a detach and its undo;
  the pointer member (TypeMismatch for a scene and a data block, relations audit, undo to a deleted target);
  a block type's `setUndo` skipped for `attachments` and asked for its own member; a host root's own
  `attachments` collection still going to its `setUndo`; coredcc's two attachments not listed; the misses and
  their messages.
- **A detach outside the history:** the write's undo returns NotFound, `resolve: no item "test.Note" in
  'attachments'; undo of 'core.property.set' failed and was redone; undo can try again`. No sticky error; the
  history keeps the step (same size, can undo, nothing to redo). Attached again by hand, the same undo works.
- **Shown failing without the change** (each by a temporary edit, then reverted):
  - `MemberMayBeMissing` replaced by `None`: all three group tests fail (the redo or undo is lost: "nothing to
    undo" / "nothing to redo", and a history notice).
  - The routing switched off: the `setUndo` test fails ("test.Taken's setUndo" takes the write).
  - The item-struct test dropped from the routing: the host-root test fails (its `setUndo` isn't asked).
  - Not shown: the "not listed" assertions with `dataStruct` kept for active attributes.
- `tests/command/test_command_attachments.cc` passes unchanged.

### Gates
- `node tools/gate.mjs pre-commit`: passed, 279 tests (a first run failed only because `spike_napi` was skipped:
  the worktree had no `npm ci` in `tests/wasm`).
- `node tools/gate.mjs ci --only native-clang-debug`: passed, 281 tests.
- `node tools/gate.mjs ci --only wasm-st-debug`: passed, 274 tests.
- **CI on `d9dc009` failed in both MSVC jobs:** C4458 in the new test, a lambda parameter `rt` that hides
  `Doc::rt` (`docs/debugging.md`, "Builds pass on clang-cl but fail on MSVC"). No MSVC gate had been run.
  Fixed after A3's commit, where `node tools/gate.mjs ci --only native-msvc-debug` passed with 278 tests.

## A2 results

Built 2026-12-16 on the branch `attachments-datapath`, after A1 was merged (`d9dc009`).

### What was built
- `addAttachments(ApiStruct &, Runtime &)`. The collection's `staticItem` keeps the `Runtime *` and looks the key
  up in its AttachmentTypeRegistry when a check runs:
  - a registered type with a data struct: that struct;
  - a registered type without one: the NotFound error of §2, with the same text (shared with `find`);
  - an unknown name or a Handle key: a null StructId, which `only()` makes "can't tell".
- Callers: `sceneObjectStruct(Runtime &)` (`scene/object.h`), `sceneStruct(Runtime &)` in `scene/scene.cc`,
  `coredcc.ObjectData` in `registerObjectType`, and the test fixture (`tests/api/scene_fixture.h`).
- Documents: `api/attachments.h` (static checks, and that `rt` must be the struct's Runtime); `docs/embedding.md`
  ("Attachments on the datapath": static checks, and that a kit registers its attachment types before its
  layouts and commands).

### What differed from the plan
- Nothing in the code. An index key (`attachments[0]`) needed no work: without a string key `staticItem` isn't
  asked for an index, and the static walk falls back to `itemStruct`, which isn't registered, so it is "can't
  tell" as the plan says. `.active` is the error "'attachments' has no active item".
- The `fromContext` test is in `tests/scene/test_scene_attachments.cc` (`test_from_context`), which now also
  depends on `coredcc_bind`: it uses the real scene types and `inputSpecContext`, as a script command's input does.

### What the tests showed
- `tests/api/test_static_resolve.cc` (`test_attachments`): "can't tell" before the type is registered; then
  `member test.Note.x` and `struct test.Note` exactly; a member the struct hasn't is the usual error; a type
  without a data struct is §2's error at the subscript; an unknown name, `[#3]` and `[0]` are "can't tell";
  `.active` is an error.
- `tests/layout/test_validate.cc` (`test_attachments`): the layout path is a Warning ("it can't be checked")
  before the type is registered, gives no issue after, and a type without a data struct is an Error.
- `test_from_context`: refused ("it can't be checked") for a name no kit has registered; NotFound "no data
  struct" for a type without one; accepted as a Float input for `test.Note`; and accepted for the first name
  once a kit registers it.
- **Shown failing without the change** (`staticItem` set to null, then reverted): the static-resolve test (the
  exact struct, the missing member, the no-data-struct error all came back "can't tell"), the layout test (still
  a warning after registration; no error for the bare type), and `test_from_context` (refused for `test.Note`).
- **The A1 review's check:** with `coredcc.ActiveAttributes` given its `dataStruct` back (temporary edit,
  reverted), `test_own_types_not_listed` fails: both `.length` assertions fail (1 and 2, not 0 and 1), and
  `attachments[0].x` then reads the active-attributes struct ("no member 'x' in coredcc.ActiveAttributes"),
  which aborts the test. So the "not listed" assertions do catch it; the test is unchanged.

### Gates
- `node tools/gate.mjs pre-commit`: passed, 279 tests.

## A3 results

Built 2026-12-16 on the branch `attachments-datapath`, on A2 (`df951f8`).

### What was built
- **The test app's attachment type `testapp.Note`** (`source/coredcc/testapp/notes.{h,cc}`), registered inside
  the `testapp` kit's registration (`registerAll`, beside `registerFieldsBlocks`), so it and its struct are
  owned by the kit.
  - Data struct `testapp.Note`: a string `text`, and an Optional pointer `target` to `coredcc.SceneObject`
    with a cell (`RefKind::OptStrong`), written with the owner form of `writeRef`.
  - Provider: `create`, `destroy`, `serialize`, `deserialize`, `assign` and `forEachRef`; storage Payload.
  - Any block can have one; the script test puts it on a box.
- **`tests/wasm/attachments.test.ts`**, added to the list in `tests/wasm/run.mjs`. Four tests, run on both
  backends (`spike_ts` on wasm-st, `spike_napi` on the addon):
  - `.length`, a miss before the attach ("no such item in 'attachments'"), read and write with undo and redo,
    undo past the attach and back, a write without undo;
  - a PathReader watch: a write, a `core.block.detach` (the path reports an error), and its undo;
  - `target`: a box (TestBox) is TypeMismatch, an object writes, reads through (`target.name`), undo, redo;
  - the catalog: `attachments` is a Collection with no target on `coredcc.ObjectData`, `coredcc.SceneObject`
    and `coredcc.Scene`, and `testapp.Note` is the `testapp` kit's struct with `text` and `target`.
- `docs/script-hosts.md`, "Inputs captured from the context": a `fromContext` input through `attachments` is
  checked against the type's data struct, so define the command after the kit that registers the type.
  `docs/embedding.md` has no list of script paths, so it is unchanged.

### What differed from the plan
- **`test_optional_inventory` builds the test app's host from its sources** (`tests/CMakeLists.txt`), so
  `notes.cc` went into that list too, and its golden file `tests/bind/optional_inventory.txt` gained one line,
  `member testapp.Note.target Pointer->coredcc.SceneObject optional cell` (written with
  `COREDCC_UPDATE_INVENTORY=1`; no other line changed). The plan didn't mention this test.
- `tests/bind/test_bind_kits.cc` needed nothing: it checks coredcc's own registrations, and passes.

### What script authors see
- From A1 (unchanged here): the catalog lists `attachments` on the three structs as a Collection with no
  `target`, and generated TS paths have `attachments: Prop<"Collection", never, unknown, 'ReadOnly'>` on them
  and on every struct that inherits them (`TestBox` too). Items are `unknown`.
- From A3: the test app's catalog and generated paths gain the struct `testapp.Note`
  (`interface testapp_Note { text: Prop<"String">; target: Prop<"Pointer", never, Anycoredcc_SceneObject,
  'Optional'> }`). That is the test app's, not coredcc's.

### What the tests showed
- All four script tests pass on both backends.
- **Shown failing without the change:** with `registerNotes` taken out of the test app (temporary edit,
  reverted), all four tests fail on the addon (`spike_napi`: 157 of 161 pass).

### Gates
- `node tools/gate.mjs pre-commit`: passed, 279 tests. (A first run failed to link `test_optional_inventory`,
  before `notes.cc` was in its sources.)
- `node tools/gate.mjs ci --only wasm-st-debug`: passed, 274 tests.
- `node tools/gate.mjs ci --only native-clang-debug`: passed, 281 tests, `testapp_napi` among them.

## U1 results

Built 2026-12-16 on the branch `attachments-datapath`, on master `9c8fbe5`.

### What was built
- **`kUnitFamilyCount`** in `props/units.h`, one past `Luminance`. Taken from it:
  - `UnitSettings::kFamilies`. Its defaults are now `kDefaultDisplay[]`, sized by its initializer and checked
    against `kFamilies` with a `static_assert`; `display_` is a `std::array` copied from it.
  - The binding's last enumerator (`props/bindings.cc`).
  - The loops of `unitFamilyOfName` and `unitOfName`, which were hand-written lists.
  - `core.customProperty.add`'s `unit` input: its items are now `defdata::unitKey(i)` for every family, not a
    hand-written list of keys. Its description says the keys are def data's.
- **The families,** appended after `Factor`:
  - Illuminance: `lux` (`lx`), and `footcandle` (`fc`, aliases `foot-candle` and `foot-candles`), whose scale
    is the literal `10.763910416709722`.
  - LuminousIntensity: `candela` (`cd`).
  - Luminance: `nit`, printed as `cd/m²`. `nit` and `nits` are its name and plural; the aliases are `nt` and
    `cd/m2`.
  - Def-data keys `ILLUMINANCE`, `LUMINOUS_INTENSITY` and `LUMINANCE`; script names `Illuminance`,
    `LuminousIntensity` and `Luminance`, in the TS union too.
- **`illuminanceUnit`:** a member of `coredcc.UnitSettings` and a field of the scene's payload, written as the
  other unit settings are (a default too).
- **Documents:** `props/units.h` (the families, and every list a new family needs), `api/format.h`,
  `def_data.h`, `docs/file-format.md` (the keys), `tests/fixtures/README.md`. `docs/schemas.md` lists no keys.

### What differed from the plan
- **The version 1 fixture's byte check.** `test_lib_library_v1` checked that a save of
  `tests/fixtures/library_v1.cdcclib` is the fixture with only its version and checksum changed. Every scene
  a U1 build saves holds `illuminanceUnit`, so the scene's payload grows by one entry. The fixture can't be
  made again (it is version 1), so the test now builds the expected file from the fixture with
  `withIlluminanceUnit`: the scene's blob (the one that holds "factorUnit") gains the entry
  `illuminanceUnit = "lx"` at its end, and the DATA chunk is rebuilt. The plan didn't name this test.
- **Pinned counts:** `test_scene_formats`' `unreadFields().size() == 15` became 16, because the test now
  also gives the scene an `illuminanceUnit` it can't read ("phot"). No other golden file or count changed.
- **The plan's alias list** named `nit` and `nits`; they are the unit's name and its plural, which every unit
  parses, so the aliases are only `nt` and `cd/m2`.
- **A script can't give `core.customProperty.add` a `displayUnit`**: the command has no such input. A test
  that tried it was removed.

### `cd/m²`
- In the source it is written as an escape, `"cd/m\xC2\xB2"` (UTF-8 of U+00B2), as the other non-ASCII
  symbols in `units.cc` are. `test_props_units` also checks that the literal `"cd/m²"` in a source file is
  those bytes, which passes under clang-cl and MSVC (both build with `/utf-8`).
- Everywhere else it is UTF-8 bytes in a `const char *` or a string, compared byte by byte: the scene's string
  field holds the symbol of the display unit, def data holds a display unit as text, and scripts get and give
  UTF-8 strings.
- A script reaches it through `format`, `parse`, `formatUnit` and `parseUnit`. `tests/wasm/custom.test.ts`,
  "light units", round-trips it on both backends: a LUMINANCE property formats as `250 cd/m²`, `3 cd/m²`
  parses to 3, and `formatUnit`/`parseUnit` agree.
- Luminance has one unit, so it has no scene setting, and the scene's payload never holds `cd/m²`.

### Numbers
- **A script may give `unit` as a number:** `coerceEnum` (`props/def.cc`) takes an integral number whose value
  is an item's. The numbers are Illuminance 6, LuminousIntensity 7 and Luminance 8; 9 is OutOfRange ("unit:
  9 is not one of its values") until U2. The script test pins all four.

### What the tests showed
- **New tests:**
  - `tests/scene/test_unit_families.cc`, the walk over every family, 0 to `kUnitFamilyCount`: name and def-data
    key round-trip; `core.customProperty.add`'s `unit` input has the key, and a property added with it has the
    family; the binding names it; a family with more than one unit has exactly one scene field that changes
    with its display unit, and a `coredcc.UnitSettings` member of that name whose items are the units' names;
    every unit's name is an identifier.
  - `test_props_units` (`test_light`), `test_props_def` (Distance with Illuminance fails, None with it passes),
    `test_props_def_data` (the new keys; "RADIANCE" and "Luminance" are unknown and `ignored`;
    "LUMINANCE" isn't), `test_props_unit_settings` (fc as the display unit), `test_scene_units` and
    `test_scene_io` (saved and read back), `test_scene_formats` (an unknown `illuminanceUnit` is kept and
    written back until one is set; `testUnitsWritten`: a new scene's payload holds `illuminanceUnit = "lx"`).
- **The walk test, shown failing** with one list at a time made to miss the new families (temporary edits,
  reverted):
  - the scene's fields without `illuminanceUnit`: "Illuminance: 0 scene fields changed";
  - `registerUnitSettings` without it: "no member 'illuminanceUnit' of coredcc.UnitSettings";
  - the binding's last enumerator back to `Factor`: the item count fails;
  - the `unit` input with 6 keys: the item count fails, then the add aborts;
  - `unitOfName` with 6 families: the def round trip fails;
  - `unitFamilyOfName` with 6 families: the name round trip fails;
  - the unit named `foot-candle`: every Runtime fails `registerUnitSettings` ("item key 'foot-candle' is not an
    identifier"), so the test aborts while making its document.
  - A short `kDefaultDisplay` is a compile error (the `static_assert`), and so is a missing case in a switch
    under clang.
- **`test_lib_library_v1` failed** before its change (`sameBytes(saved, withVersion(fixture, 2))`).

### Gates
- `node tools/gate.mjs pre-commit`: passed, 280 tests. (A first run failed in `spike_napi`, on the test that
  gave `displayUnit`.)
- `node tools/gate.mjs ci --only wasm-st-debug`: passed, 275 tests (`spike_ts` type-checks
  `enums.types.ts`).
- `node tools/gate.mjs ci --only native-msvc-debug`: passed, 279 tests.

## U2 results

Built 2026-12-16 on the branch `attachments-datapath`, on U1.

### What was built
- **`UnitFamily::Exposure`**, after `Luminance`; `kUnitFamilyCount` follows it. One unit: `exposureValue`,
  symbol `EV`, scale 1, aliases `ev` and `EV100`. Def-data key `EXPOSURE`; script name `Exposure`, in the TS
  union too. It formats "15 EV" and parses "15 EV" and "15".
- **The doc comment** on `UnitFamily` (`props/units.h`) says what §9.3 does: EV is a base-2 logarithm, so a
  unit that is a number times a scale converts it to nothing; another unit would need an affine or
  logarithmic map and a calibration constant; the family labels the number and stores it as given.
- No scene setting: the family has one unit. `kDefaultDisplay` gained its 0.
- `docs/file-format.md` lists the key.

### What differed from the plan
- The plan names no unit name; it is `exposureValue`, an identifier, as the walk test requires.
- The aliases `ev` and `EV100` are this stage's; the plan named none.

### What the tests showed
- `test_props_units` (`test_exposure`: one unit, scale 1, "15 EV" both ways, "-2.5 EV", "15 ev", lux refused),
  `test_props_def_data` (`EXPOSURE` pinned), `test_props_def` and `test_props_unit_settings` (their family
  lists). The walk test covers it without change.
- Script: the `unit` input's number 9 is now Exposure, and 10 is OutOfRange; an EXPOSURE property formats as
  "15 EV" and parses "12 EV".
- **Not shown failing:** without the enumerator the new tests don't compile, which is the only way to take
  the change out.

### Gates
- `node tools/gate.mjs pre-commit`: passed, 280 tests.
- `node tools/gate.mjs ci --only wasm-st-debug`: passed, 275 tests.
- `node tools/gate.mjs ci --only native-msvc-debug`: passed, 279 tests.
