#pragma once

/** \file
 * Custom properties: properties a user defines on a block at run time, reached through
 * the datapath as `objects["Cube"].custom["radius"].value` (docs/custom-properties.md;
 * docs/plans/2026-12-11-a5-schemas-and-custom-props.md §4.8 and §4.9).
 *
 * - They live in an attachment of coredcc's, `coredcc.CustomProperties`, which a block has
 * while it has a definition (or fields of a newer build it keeps unread). A save keeps them,
 * as fields of the shared set's schema (docs/custom-properties.md, "In files"). A duplicate
 * copies them.
 * - The definitions are PropertyDefs, kept in shared sets that never change: blocks with
 * the same definitions hold one set. An edit of the definitions makes another set.
 * - Each property's value is written with `core.property.set`, as any member's.
 * - The definitions change through `core.customProperty.add`, `.edit`, `.remove` and
 * `.rename`, with undo; or through CustomProperties::add and the like, without.
 */

#include "coredcc/base/status.h"
#include "coredcc/lib/library.h"
#include "coredcc/props/def.h"

#include <memory>
#include <string_view>

namespace coredcc {

class ApiStruct;

/** The attachment type. */
inline constexpr const char *kCustomPropertiesType = "coredcc.CustomProperties";
/** The collection member addCustomProperties adds, keyed by a property's name. */
inline constexpr const char *kCustomMember = "custom";
/** The items' base struct: `name`, `kind`, `uiName` and `description`, read-only. A
 * struct per kind inherits from it and adds `value`: `coredcc.CustomFloat`,
 * `coredcc.CustomVec3List` and the others (customPropertyStruct). */
inline constexpr const char *kCustomPropertyStruct = "coredcc.CustomProperty";

/**
 * `block`, `name`, `kind`, and for a list `itemKind`; for a `POINTER`, or a list of them,
 * `target`, the struct it points to (`coredcc.Object`), which must be registered. Optional:
 * `uiName`, `description`, `subtype`, `optional`, `hardMin`, `hardMax`, `softMin`, `softMax`,
 * `step`, `precision`, `unit`, `displayUnit`,
 * `items` (the keys of an Enum or Flags, valued by their order: 0, 1, 2 or 1, 2, 4) and
 * `default` (a literal of the definition, as text: `0.5`, `(1, 0, 0)`, `A`, `"A|B"`; none
 * for pointers). None is remembered between runs. Attaches the attachment for the block's
 * first definition.
 */
inline constexpr const char *kAddCustomPropertyCommand = "core.customProperty.add";
/**
 * `block`, `name`, and the parts of the definition to change; those not given stay. The
 * inputs are add's optional ones, without `target`, and `clear`, which takes parts away:
 * HARD_MIN, HARD_MAX, SOFT_MIN, SOFT_MAX, DEFAULT. A `uiName` of "" gives the one the name
 * gives. `items` is the whole new list of keys: an item whose key stays keeps its number.
 * The property keeps its place and its value, clamped to a new range; an edit is refused
 * when it removes an item that the value or the default uses, and when it changes nothing.
 * The kind and a pointer's target can't change.
 */
inline constexpr const char *kEditCustomPropertyCommand = "core.customProperty.edit";
/** `block`, `name`. Removes the definition and its value, and the attachment with the
 * last definition. */
inline constexpr const char *kRemoveCustomPropertyCommand = "core.customProperty.remove";
/** `block`, `name`, `to`. The value stays. */
inline constexpr const char *kRenameCustomPropertyCommand = "core.customProperty.rename";

/**
 * Adds the collection `custom` to a block's struct (its root: the struct the block type's
 * `dataStruct` names, or a parent of it). coredcc calls it for `coredcc.SceneObject`,
 * `coredcc.Scene` and `coredcc.ObjectData`; a host calls it for its own block structs that
 * inherit none of them. Needs registerCustomProperties's structs at the first read only.
 */
void addCustomProperties(ApiStruct &st);

/**
 * The C++ calls, for a host that sets blocks up. They aren't undoable: like any edit
 * outside the history they are for a block the history holds no step of, as when a host
 * makes or restores one. An earlier step's undo would otherwise meet definitions it
 * wasn't made for, and fail.
 *
 * Each refuses a block whose struct has no `custom` member (FailedPrecondition), a block
 * that isn't Live, and one whose `coredcc.CustomProperties` this build couldn't read. Each
 * tells listeners of the block's `custom`, and of `attachments` when it attaches or
 * detaches.
 */
struct CustomProperties {
  /**
   * Adds a definition at the end, with its value unset. `def` must validate, have an
   * identifier as its name that no other property of the block has, and be of a kind
   * custom properties take: Bool, Int, Float, String, Vec2, Vec3, Vec4, Quat, Mat4, Enum,
   * Flags, Bytes, or a List of Bool, Int, Float, String, Vec2, Vec3, Vec4 or Pointer. No
   * dynamic hook, no fromContext, no NoUndo or ReadOnly. A pointer names its target struct,
   * which `lib`'s Runtime registers (NotFound otherwise).
   */
  static Status add(Library &lib, BlockHandle block, const PropertyDef &def);
  /**
   * Replaces the definition of the property that `def` names, in its place, with the rules
   * of `add` (but not for a pointer's target, which can't change; nor can the kind). What a
   * newer build wrote in the old definition goes. The value is kept: numbers are clamped to
   * the range, an Enum's and Flags' items found by key, and a value `def` doesn't take
   * refuses the edit. NotFound for no such property.
   */
  static Status edit(Library &lib, BlockHandle block, const PropertyDef &def);
  /** Removes a definition and its value. NotFound for no such property. */
  static Status remove(Library &lib, BlockHandle block, std::string_view name);
  /** Renames a property, keeping its value. Its UI name follows when it was the one the
   * name gave. */
  static Status rename(Library &lib, BlockHandle block, std::string_view name, std::string_view to);

  /** How many properties the block has. */
  static int propertyCount(const Library &lib, BlockHandle block);
  /** The definition of the `i`-th, or of the one named `name`; null for none. It shares
   * the ownership of the block's set of definitions, which never changes, so it stays
   * valid after the block's definitions change or the block goes. */
  static std::shared_ptr<const PropertyDef> def(const Library &lib, BlockHandle block, int i);
  static std::shared_ptr<const PropertyDef>
  find(const Library &lib, BlockHandle block, std::string_view name);
  /** The value the property holds: Undefined while it is unset (it then reads as its
   * default, or as Undefined when it is Optional). Undefined for no such property. Of
   * pointers, the stored view: every link, also to a block that isn't Live. */
  static PropValue stored(const Library &lib, BlockHandle block, std::string_view name);
  /** About what the block's attachment takes in memory, in bytes, without its shared set
   * of definitions. 0 for none. */
  static uint64_t byteSize(const Library &lib, BlockHandle block);
  /** Whether two blocks share one set of definitions. */
  static bool shareDefinitions(const Library &lib, BlockHandle a, BlockHandle b);
  /** Sets of definitions alive in `rt`: those some attachment or undo step holds. */
  static int liveDefinitionSetCount(Runtime &rt);
};

/** Registers the attachment type and the structs. registerSceneTypes calls it. */
Status registerCustomProperties(Runtime &rt);
/** Registers the four commands. registerSceneCommands calls it. */
Status registerCustomPropertyCommands(Runtime &rt);

} // namespace coredcc
