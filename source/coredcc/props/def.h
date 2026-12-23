#pragma once

/** \file
 * PropertyDef: the description of one property, as structs, commands and tools
 * declare them (architecture §4), and coerce(), the single place values are converted
 * to a property's kind.
 */

#include "coredcc/base/id.h"
#include "coredcc/base/status.h"
#include "coredcc/props/kind.h"
#include "coredcc/props/units.h"
#include "coredcc/props/value.h"

#include "litestl/util/function.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <limits>
#include <memory>
#include <string_view>
#include <variant>

namespace coredcc {

struct EnumItem {
  /** The identifier scripts and files use, e.g. "SMOOTH". */
  litestl::util::string key;
  int64_t value = 0;
  litestl::util::string uiName;
  litestl::util::string description;
  litestl::util::string icon;
};

/** Int, Float, vector, Quat and Mat4 properties. Ranges apply to each component. */
struct NumericMeta {
  /** coerce() clamps to the hard range. */
  double hardMin = -std::numeric_limits<double>::infinity();
  double hardMax = std::numeric_limits<double>::infinity();
  /** The UI's slider range, inside the hard range. An infinite bound means the hard
   * range's bound. */
  double softMin = -std::numeric_limits<double>::infinity();
  double softMax = std::numeric_limits<double>::infinity();
  /** UI drag step; 0 means a default. */
  double step = 0.0;
  /** Decimals shown, 0 to 15. */
  int precision = 3;
  UnitFamily unit = UnitFamily::None;
  /** What to show values in: a unit of the family (units::findUnit), or empty for its
   * base unit. Values are in the base unit all the same. */
  litestl::util::string displayUnit;

  /** displayUnit's symbol, or the base unit's. Empty for a family without units. */
  const char *displaySymbol() const;
};

/** The name of component `i` for a UI: "X", "Y", "Z" and "W" of vectors and quaternions,
 * "R", "G", "B" and "A" of colors. Null for others, as a Mat4's. */
const char *componentName(PropKind kind, PropSubtype subtype, int i);

/** Enum and Flags properties. Flags items are single bits. */
struct EnumMeta {
  litestl::util::Vector<EnumItem, 1> items;

  const EnumItem *findKey(std::string_view key) const;
  const EnumItem *findValue(int64_t value) const;
};

struct StringMeta {
  /** 0 for no limit. */
  int64_t maxLength = 0;
};

/** Pointer and Collection properties: the struct they point to or hold. */
struct TargetMeta {
  StructId target;
};

class PropertyDef;

/** List properties: every item is of one def, whose own name is "item". The def is
 * shared by the copies of the def that holds it, and can't be dynamic. */
struct ListMeta {
  std::shared_ptr<const PropertyDef> item;
  int64_t minCount = 0;
  int64_t maxCount = int64_t(kListMaxItems);
};

/** StructValue properties: the fields, in order, shared like a list's item def. */
struct StructMeta {
  std::shared_ptr<const litestl::util::Vector<PropertyDef>> fields;

  int count() const;
  const PropertyDef &at(int i) const;
  const PropertyDef *find(std::string_view name) const;
};

/** Bytes properties. */
struct BytesMeta {
  int64_t maxSize = int64_t(kBytesMaxSize);
  /** What the bytes are, e.g. "image/png". coredcc keeps it and doesn't read them. */
  litestl::util::string format;
};

/** Patches a copy of a def at read time, for owner-dependent ranges, items or flags.
 * `owner` is the struct instance the property belongs to (a PropertyBag for bag
 * entries). It may be null: BlockReader::fields through a FieldView passes
 * FieldView::owner(), which is null unless the view returns its object, so a hook checks.
 * validate() checks the static def without calling the hook. */
using PropDynamicFn = litestl::util::function<void(PropertyDef &def, const void *owner)>;

/**
 * A property's description. A value type, built fluently:
 *
 *     PropertyDef::floatProp("radius").range(0, 100).softRange(0, 10)
 *         .subtype(PropSubtype::Distance).unit(UnitFamily::Length)
 *         .defaultValue(PropValue::ofFloat(1.0));
 *
 * The kind-specific metadata is read through numeric(), enumMeta(), stringMeta() and
 * target(); a builder call for metadata the kind doesn't have aborts (a programmer
 * error). validate() checks the whole def, and registries call it.
 */
/** What a def is validated for. */
enum class DefUse {
  /** A member, a tool setting, a node param: anything that may hold its default. */
  Any,
  /** A command's input or output, which holds its implicit default only until given. */
  CommandIo,
  /** A command's input: CommandIo, and the only use that may be fromContext. */
  CommandInput,
};

class PropertyDef {
public:
  PropertyDef(PropKind kind, std::string_view apiName);

  static PropertyDef boolProp(std::string_view name)
  {
    return {PropKind::Bool, name};
  }
  static PropertyDef intProp(std::string_view name)
  {
    return {PropKind::Int, name};
  }
  static PropertyDef floatProp(std::string_view name)
  {
    return {PropKind::Float, name};
  }
  static PropertyDef stringProp(std::string_view name)
  {
    return {PropKind::String, name};
  }
  static PropertyDef enumProp(std::string_view name)
  {
    return {PropKind::Enum, name};
  }
  static PropertyDef flagsProp(std::string_view name)
  {
    return {PropKind::Flags, name};
  }
  static PropertyDef vecProp(std::string_view name, int components);
  static PropertyDef mat4Prop(std::string_view name)
  {
    return {PropKind::Mat4, name};
  }
  static PropertyDef quatProp(std::string_view name)
  {
    return {PropKind::Quat, name};
  }
  /** A Pointer to a `target` instance (any struct for a null StructId). It has no
   * default: Undefined. */
  static PropertyDef pointerProp(std::string_view name, StructId target);
  static PropertyDef collectionProp(std::string_view name, StructId element);
  /** A list of `item`s: any kind but Collection, a list's included. The default is the
   * empty list. */
  static PropertyDef listProp(std::string_view name, PropertyDef item);
  /** A struct value of `fields`, any kind but Collection. The default is the fields'
   * defaults. */
  static PropertyDef structProp(std::string_view name,
                                litestl::util::Vector<PropertyDef> fields);
  static PropertyDef bytesProp(std::string_view name)
  {
    return {PropKind::Bytes, name};
  }

  /* ---- builder ---- */
  PropertyDef &uiName(std::string_view s);
  PropertyDef &description(std::string_view s);
  PropertyDef &icon(std::string_view s);
  PropertyDef &subtype(PropSubtype s);
  /** Adds access flags (the other builder calls set). */
  PropertyDef &access(PropAccess a);
  PropertyDef &ui(PropUi u);
  PropertyDef &defaultValue(PropValue v);
  PropertyDef &dynamic(PropDynamicFn fn);
  /* Numeric kinds only. */
  PropertyDef &range(double hardMin, double hardMax);
  PropertyDef &softRange(double softMin, double softMax);
  PropertyDef &step(double s);
  PropertyDef &precision(int p);
  /** `display` as NumericMeta::displayUnit. */
  PropertyDef &unit(UnitFamily u, std::string_view display = {});
  /* Enum and Flags only. */
  PropertyDef &item(std::string_view key,
                    int64_t value,
                    std::string_view uiName = {},
                    std::string_view description = {},
                    std::string_view icon = {});
  /** Enum and Flags only: the items come at run time, from a hook validate() can't see
   * (an ApiMember's `dynamic`, which gives the whole def). validate() then takes an Enum
   * with no items, and doesn't check the default against the items. A static check of an
   * enum key can't tell whether it is one. */
  PropertyDef &itemsAtRunTime();
  /** Renames the def. The UI name stays as it is. */
  PropertyDef &apiName(std::string_view s);
  /** Whether itemsAtRunTime() marked it. */
  bool hasItemsAtRunTime() const
  {
    return itemsAtRunTime_;
  }
  /* String only. */
  PropertyDef &maxLength(int64_t n);
  /* List only: how many items it may have, both ends included. */
  PropertyDef &countRange(int64_t min, int64_t max);
  /* Bytes only. */
  PropertyDef &maxSize(int64_t n);
  PropertyDef &format(std::string_view tag);
  /**
   * A command input captured from the context at `path` when a run doesn't give it
   * (retired plan 2026-12-02-script-inputs §4.2): the executor's `start` resolves the path
   * from the context root, checks what it finds against this def, and stores it. Not
   * Optional means the run is refused when nothing is there. Only command inputs take it
   * (validate), without a default, and not on a Collection. The command registry checks
   * the path's syntax; what it names is checked at each capture.
   */
  PropertyDef &fromContext(std::string_view path);

  /* ---- reading ---- */
  PropKind kind() const
  {
    return kind_;
  }
  const litestl::util::string &apiName() const
  {
    return apiName_;
  }
  /** The UI name: set explicitly, or derived from apiName ("edgeCrease" -> "Edge
   * Crease"). */
  const litestl::util::string &uiName() const
  {
    return uiName_;
  }
  const litestl::util::string &description() const
  {
    return description_;
  }
  const litestl::util::string &icon() const
  {
    return icon_;
  }
  PropSubtype subtype() const
  {
    return subtype_;
  }
  PropAccess access() const
  {
    return access_;
  }
  bool hasAccess(PropAccess a) const
  {
    return hasFlag(access_, a);
  }
  const PropUi &ui() const
  {
    return ui_;
  }
  const PropValue &defaultValue() const
  {
    return default_;
  }
  /** Whether defaultValue() was given, rather than the kind's implicit one ("", 0, an
   * enum's first item, an empty list, a struct of its fields' defaults, no bytes). */
  bool hasExplicitDefault() const
  {
    return defaultSet_;
  }
  /** PropAccess::Optional: the value may be Undefined. */
  bool isOptional() const
  {
    return hasAccess(PropAccess::Optional);
  }
  /** Whether a command input (or a field of a struct value given as one) must be given:
   * it isn't Optional and has no explicit default. Implicit defaults don't count. */
  bool isRequired() const
  {
    return !isOptional() && !defaultSet_;
  }

  const NumericMeta *numeric() const
  {
    return std::get_if<NumericMeta>(&meta_);
  }
  const EnumMeta *enumMeta() const
  {
    return std::get_if<EnumMeta>(&meta_);
  }
  const StringMeta *stringMeta() const
  {
    return std::get_if<StringMeta>(&meta_);
  }
  const TargetMeta *target() const
  {
    return std::get_if<TargetMeta>(&meta_);
  }
  const ListMeta *listMeta() const
  {
    return std::get_if<ListMeta>(&meta_);
  }
  const StructMeta *structMeta() const
  {
    return std::get_if<StructMeta>(&meta_);
  }
  const BytesMeta *bytesMeta() const
  {
    return std::get_if<BytesMeta>(&meta_);
  }

  /** The path fromContext() set; empty for none. */
  const litestl::util::string &contextPath() const
  {
    return contextPath_;
  }
  bool isFromContext() const
  {
    return contextPath_.size() > 0;
  }
  /**
   * A command input named `name` of what this member def holds, for a script's
   * fromContext input: the kind, subtype, metadata (units, ranges, items, the item or
   * fields of a List or StructValue) and names of this def, without its default, access
   * flags, dynamic hook or context path. The hard range is dropped when a hook may change
   * it: this def's own, or another the caller knows of (`dynamic`, a member's).
   */
  PropertyDef derivedInput(std::string_view name, bool dynamic = false) const;

  /** Whether this is a Pointer, or a list or struct value with one at any depth. */
  bool holdsPointer() const;
  /** The same for Enum and Flags, which are stored as keys. */
  bool holdsEnum() const;

  bool isDynamic() const
  {
    return bool(dynamic_);
  }
  /** This def as seen for `owner`: a copy patched by the dynamic hook, if any. */
  PropertyDef resolved(const void *owner) const;

  /** Whether `b` says the same, hooks aside: what a UI shows of them doesn't differ. */
  bool sameAs(const PropertyDef &b) const;

  /**
   * Checks the def: an identifier apiName, ordered ranges with the soft range inside
   * the hard one, precision 0-15, a unit that the subtype can have (a Distance is a
   * Length), enum items with unique identifier keys and unique values (single bits for
   * Flags, at least one item), and a default value that coerce() accepts unchanged. A
   * Pointer's implicit default is Undefined (none).
   * With DefUse::CommandIo, an implicit default isn't checked, here or in an item def or
   * field: a command input or output without an explicit default must be given or set,
   * and so must a struct value's field, so a count range may refuse the empty list.
   * Optional isn't allowed on a Collection or with an explicit default, and an explicit
   * Undefined default isn't allowed at all: it would be an Optional under another name.
   * A List's item def and a StructValue's fields are checked the same way; they can't be
   * Collections or dynamic. A Pointer item def or field must be Optional, and an item def
   * of another kind can't be. A List's or StructValue's default can't hold a Pointer:
   * what keeps such a value keeps a cell for each pointer, and an unset one has none.
   * fromContext is allowed only with DefUse::CommandInput, without an explicit default,
   * and not on a Collection; an item def or a field never has it.
   */
  Status validate(DefUse use = DefUse::Any) const;

private:
  PropKind kind_;
  litestl::util::string apiName_;
  litestl::util::string uiName_;
  litestl::util::string description_;
  litestl::util::string icon_;
  PropSubtype subtype_ = PropSubtype::None;
  PropAccess access_ = PropAccess::None;
  PropUi ui_;
  PropValue default_;
  std::variant<std::monostate,
               NumericMeta,
               EnumMeta,
               StringMeta,
               TargetMeta,
               ListMeta,
               StructMeta,
               BytesMeta>
      meta_;
  PropDynamicFn dynamic_;
  litestl::util::string contextPath_;
  bool defaultSet_ = false;
  /* itemsAtRunTime(). Here rather than in EnumMeta, where it would grow every def by 8
   * bytes: a script command's nesting on N-API has no stack to spare (debugging.md). */
  bool itemsAtRunTime_ = false;

  NumericMeta &numericMut();
  EnumMeta &enumMut();
};

/** "edgeCrease", "edge_crease" -> "Edge Crease"; "HTTPServer" -> "HTTP Server". */
std::string uiNameFromApiName(std::string_view apiName);

/**
 * Converts `value` to `def`'s kind: the one conversion point for every set.
 * - Int <- Int, or a Float that is integral and inside int64.
 * - Float <- Float or Int. NaN is an error for every numeric kind.
 * - Bool <- Bool, or an integral 0 or 1.
 * - Enum <- Enum or an integral known value, or String (a key; suggestions on a miss).
 * - Flags <- Flags or a non-negative integral (known bits only), or String keys joined
 *   by '|' ("" is no flags).
 * "Integral" includes a Float holding an integer: JS numbers arrive as Float.
 * - Vec <- the same Vec, or a scalar broadcast; Quat <- Quat or Vec4.
 * - Undefined <- Undefined for an Optional def; any other is InvalidArgument ("'x' needs
 *   a value"), Pointers included: an empty pointer is an Optional one.
 * - Pointer <- Pointer (of the target struct type, when both are known; coerce with a
 *   Runtime also takes a subtype's).
 * - String <- String, within maxLength.
 * - List <- a List whose items the item def takes, within the count range; or a Vec2,
 *   Vec3, Vec4 or Mat4 when the item def is Int, Float, Bool, Enum or Flags (scripts
 *   send short arrays of numbers as those). A list that already conforms comes back as
 *   it is, sharing its payload.
 * - StructValue <- a Struct. A field it lacks gets the field's default, or stays absent
 *   when the field is Optional; one the def lacks is an error. The result has the def's
 *   fields in the def's order.
 * - Bytes <- Bytes, within maxSize.
 * - Flags also <- a List of Strings, its keys (the empty list is no flags), and Enum a
 *   List of one String.
 * An error inside a list or struct names the place: `stops[3].position: ...`.
 * Numeric components are then clamped to the hard range. A Collection takes no value.
 * A dynamic def is FailedPrecondition: resolve it for its owner first (resolved()).
 */
Result<PropValue> coerce(const PropertyDef &def, const PropValue &value);

class Runtime;

/** Which struct inherits from which, for coerce with a Runtime: the Runtime's ApiRegistry
 * fills `isA` while it exists (api/struct.h). Until then only a struct is itself. */
struct StructHierarchy {
  static constexpr const char *kExtName = "coredcc.StructHierarchy";
  explicit StructHierarchy(Runtime *)
  {
  }
  litestl::util::function<bool(StructId type, StructId base)> isA;
};

/**
 * coerce(), where a Pointer whose target's struct inherits from the def's target is taken
 * as one of the def's, at any depth inside a list or struct: its ref's type becomes the
 * def's target. The other coerce compares a ref's type exactly, and an object's Ref is
 * typed with its own struct. A narrowed ref isn't == the one given (StableRef compares
 * types): compare targets with sameTarget.
 */
Result<PropValue>
coerce(const Runtime &rt, const PropertyDef &def, const PropValue &value);

namespace detail {
/** validate() and coerce() for List, StructValue and Bytes (def_compound.cc). */
Status validateCompound(const PropertyDef &def, std::string &why, DefUse use);
Result<PropValue> coerceCompound(const PropertyDef &def, const PropValue &value);
/** An error from inside a list or struct, with the place in front of it. The inner def's
 * message starts with its own name ("item: ...", "position: ..."), which the place
 * replaces: "stops[3]: ...", "stops[3].position: ...". Suggestions are kept. */
Status placedError(const Status &inner, const std::string &place, const char *innerName);
} // namespace detail

} // namespace coredcc
