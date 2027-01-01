#pragma once

/** \file
 * Socket types, and the conversions between them.
 */

#include "coredcc/base/runtime.h"
#include "coredcc/graph/value.h"
#include "coredcc/props/def.h"

#include "litestl/binding/binding.h"
#include "litestl/util/map.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <string_view>

namespace coredcc {

namespace detail {
/** Whether `s` is identifiers joined by dots, as the names of node types and of socket
 * types that are registered by name have to be: "my.scale". */
bool isDottedName(std::string_view s);
} // namespace detail

/** A socket type. Registered ones live as long as the Runtime, at a stable address, so
 * they are compared by address. */
struct SocketType {
  litestl::util::string name;
  /** Its hash, under which files and other types find it. */
  TypeId id;
  GraphValue::Type valueType = GraphValue::Type::None;
  /** What its values mean, where two types share a value type: Color for `color`, which
   * is a Vec3 as `vec3` is. None for the rest. */
  PropSubtype subtype = PropSubtype::None;
  /** The payload type, for valueType Payload. */
  TypeId payload;
  /** An enum type's items; none for any other type. enumMeta() reads them. */
  EnumMeta enumItems;
  /** An unlinked socket's value when nothing else gives one: zero, the identity, "", the
   * null payload, or the key of an enum type's default item. */
  GraphValue defaultValue;

  /** The items of an enum type, or null for any other. A value of an enum type is a
   * String that holds the key of an item. */
  const EnumMeta *enumMeta() const
  {
    return enumItems.items.size() > 0 ? &enumItems : nullptr;
  }
  /** Whether `v` may be a value of this socket type. */
  bool holds(const GraphValue &v) const;
  /** OK if holds(v), else a TypeMismatch that says why not. For a String that isn't the
   * key of an enum type's item it names the keys there are, with suggestions. (`check`
   * alone is a macro in some hosts, Unreal for one.) */
  Status checkValue(const GraphValue &v) const;
  /** False for payloads, which have no literal. */
  bool hasLiteral() const
  {
    return valueType != GraphValue::Type::Payload;
  }
  /** The PropertyDef of a literal of this type, with its subtype. An enum type's is an
   * Enum with its items and default. hasLiteral() only. */
  PropertyDef literalDef(std::string_view apiName) const;

  /**
   * A value of a property (what coerce() gives for literalDef(), say) as a value of a
   * socket of this type, and toProp the reverse. They differ from GraphValue's functions
   * of the same names only for an enum type, whose items are numbers in properties and
   * keys in sockets.
   *
   * fromProp of an Enum number that no item has is OutOfRange. Like GraphValue's, it
   * doesn't check that the type holds what it gives: a String, which is how a def stores
   * a key, comes back as it is, whether or not it is a key. Use holds() or
   * checkValue() for that.
   */
  Result<GraphValue> fromProp(const PropValue &v) const;
  /** See fromProp. Undefined for a value that an enum type doesn't hold. */
  PropValue toProp(const GraphValue &v) const;
};

/** Converts `in`, a value of the source type, to the target type. */
using SocketConvertFn = Status (*)(const GraphValue &in, GraphValue &out);

/** The weights that turn a `color` into a number, (r R + g G + b B) / (r + g + b). The
 * weights are relative, and the default weights sum to 1. */
struct LuminanceWeights {
  double r = 0.2126;
  double g = 0.7152;
  double b = 0.0722;
  bool operator==(const LuminanceWeights &) const = default;
};

/**
 * Socket types and conversions. A Runtime extension.
 *
 * **The types** it is created with: `bool`, `int`, `float`, `vec2`, `vec3`, `vec4`,
 * `mat4`, `quat` and `string`, one per GraphValue::Type, and then `color`: linear RGB in
 * the host's working color space, a Vec3 with subtype Color. builtin() and typeOf() of a
 * Vec3 answer `vec3`.
 *
 * **A host adds** payload types, by C++ type or by name, and enum types, whose values are
 * the keys of a list of items. An enum's value is a String, for which builtin() and
 * typeOf() answer `string`: only the socket says that it is an enum. A host can't add any
 * other type with a literal.
 *
 * **The conversions** it is created with, one table for every graph: bool, int, float,
 * vec2, vec3, vec4 and color each convert to every other of them (42 pairs), and nothing
 * converts to or from mat4, quat, string, an enum or a payload unless a host adds it.
 * - bool, int and float: false is 0 and true 1; to bool is `!= 0`; to int truncates
 *   toward zero and saturates, and NaN becomes 0.
 * - a number to a vector or color: the number (as a float) in every component.
 * - a vector to float: the mean of its components. A color to float: its luminance, the
 *   mean of its components weighted by luminanceWeights(). A gray (R = G = B) gives R
 *   exactly, whatever the weights, and so to int its truncation.
 * - a vector or color to int: that float, then as float to int.
 * - a vector or color to bool: whether any component is `!= 0`. NaN is `!= 0`, so a NaN
 *   anywhere gives true, as a NaN float does.
 * - vec2, vec3 and vec4 to each other: components dropped from the end, or zeros added.
 *   vec3 and color: component by component. vec2 and vec4 to and from color: by way of
 *   vec3, so a color to vec4 has w = 0 and a vec4's w is dropped.
 *
 * Nothing registered can be replaced or removed. Registering (and setting the weights)
 * returns Busy while a graph evaluates.
 */
class SocketTypeRegistry {
public:
  static constexpr const char *kExtName = "coredcc.SocketTypeRegistry";

  explicit SocketTypeRegistry(Runtime *rt);
  ~SocketTypeRegistry();
  SocketTypeRegistry(const SocketTypeRegistry &) = delete;
  SocketTypeRegistry &operator=(const SocketTypeRegistry &) = delete;

  /** Registers payload type T, as a socket type named PayloadTraits<T>::name. Registering
   * T again is fine, and so is T after addNamedPayloadType of its name: they are one
   * type. Returns AlreadyExists if the name belongs to another C++ type (or to a type
   * with a literal). */
  template <class T> Result<const SocketType *> addPayloadType()
  {
    return addPayload(PayloadTraits<T>::name, litestl::binding::types::typeKeyOf<T>());
  }
  /**
   * Registers a payload type by its name alone, for graphs whose values are never made in
   * coredcc, as those of a compiled kind. Graphs treat it like any payload type. It has
   * no literal, defaults to null, and links only to itself.
   *
   * A name that a payload type has already, by name or by C++ type, gives that type. A
   * name that a type with a literal has is AlreadyExists, and one that isn't identifiers
   * joined by dots InvalidArgument.
   */
  Result<const SocketType *> addNamedPayloadType(std::string_view name);
  /**
   * Registers an enum type, whose values are the keys of the items of `items`, an Enum:
   *
   *     sockets.addEnumType(
   *         "proc.side", PropertyDef::enumProp("item").item("LEFT", 0).item("RIGHT", 1));
   *
   * The type takes the items and the default from `items`, whose own name has to be valid
   * but is used for nothing. It links only to itself. The structs that show its sockets
   * at paths are registered with it, and belong to the same kit. This creates the
   * NodeTypeRegistry if there is none yet.
   *
   * InvalidArgument for a name that isn't identifiers joined by dots, and for a def that
   * isn't valid, isn't an Enum, or is dynamic, Optional, from the context or with items
   * at run time.
   *
   * The same name again gives the type that is there, if the keys, the numbers, their
   * order and the default are the same; the first registration's UI names stay. Otherwise
   * the name is AlreadyExists, as is one that another type has, or whose structs' names
   * are taken.
   */
  Result<const SocketType *> addEnumType(std::string_view name, const PropertyDef &items);
  /** Adds a conversion between two registered types. AlreadyExists if there is one, which
   * every pair of the built-in table has. */
  Status addConversion(std::string_view from, std::string_view to, SocketConvertFn fn);

  /** Sets the weights of a color's luminance. The default is linear Rec. 709's (the sRGB
   * primaries), whose sum is 1; a host that works in another color space sets its own at
   * startup: they aren't saved in any file.
   *
   * The weights are relative: the luminance is their weighted mean, computed as
   * R + (g / s)(G - R) + (b / s)(B - R) with s = r + g + b, so that a gray gives its own
   * value exactly. A host that passes them to a shader divides them by their sum. One may
   * be negative (ACES AP0's blue is about -0.0721).
   *
   * Busy while a graph evaluates. InvalidArgument if a weight isn't finite, or their sum
   * isn't finite and greater than zero. Setting the weights to the values they already
   * have changes nothing. A change moves stamp(), so every graph instance does a full
   * pass when it next evaluates; only the kernels fed by a conversion from a color to a
   * number run again. luminanceWeights() returns them as they were set. */
  Status setLuminanceWeights(double r, double g, double b);
  LuminanceWeights luminanceWeights() const
  {
    return weights_;
  }
  /** Changes whenever the result of converting `from` to `to` may have changed: for a
   * color to a number, when the weights change. 0 for the other conversions, whose
   * results never change. */
  uint64_t conversionStamp(const SocketType &from, const SocketType &to) const;

  /** The type, or null. */
  const SocketType *find(std::string_view name) const;
  /** The NotFound error for `name`, with suggestions. */
  Status unknown(std::string_view name) const;
  /** The built-in type of a value type, so `string` for a String that is an enum's key;
   * null for None and Payload. */
  const SocketType *builtin(GraphValue::Type type) const;
  /** The type of a value; null for None, a null payload and a payload that isn't
   * registered. A Vec3 is a `vec3`, never a `color`, and a String a `string`, never an
   * enum. */
  const SocketType *typeOf(const GraphValue &v) const;
  /** The type of a socket whose literal is `def`: `color` for a Vec3 with subtype Color,
   * else builtin() of its kind's value type. Null for a kind sockets can't carry, and for
   * an Enum, which doesn't say which enum type it is. */
  const SocketType *literalType(const PropertyDef &def) const;
  /** Calls fn(const SocketType &) for every type, in the order they were registered. */
  template <class Fn> void forEachType(Fn &&fn) const
  {
    for (const Entry *e : types_) {
      fn(e->type);
    }
  }

  /** Whether a socket of `from` can feed one of `to`: the same type, or a conversion. */
  bool canConvert(const SocketType &from, const SocketType &to) const;
  /** `in`, a value of `from`, as a value of `to`. TypeMismatch without a conversion. A
   * conversion that gives a value of another type is Internal. */
  Status convert(const SocketType &from,
                 const SocketType &to,
                 const GraphValue &in,
                 GraphValue &out) const;

  /** Moves with every registration. */
  uint64_t stamp() const
  {
    return stamp_;
  }
  Status validate() const;

private:
  struct Entry {
    SocketType type;
    /** The payload's C++ type (litestl's typeKeyOf); null while only its name is
     * known. */
    const void *typeKey = nullptr;
  };
  struct PairKey {
    uint64_t from = 0, to = 0;
    uint64_t computeHash() const
    {
      return from * 0x9E3779B97F4A7C15ull ^ to;
    }
    bool operator==(const PairKey &b) const = default;
  };

  struct Conversion {
    SocketConvertFn fn = nullptr;
    /** The registry applies it to the luminance of `in`, a color. */
    bool luminance = false;
  };

  /** `typeKey` is null for a type registered by name. */
  Result<const SocketType *> addPayload(std::string_view name, const void *typeKey);
  Result<Entry *> addEntry(SocketType type);
  Entry *entry(std::string_view name) const;
  void addBuiltinConversions();

  Runtime &rt_;
  uint64_t stamp_ = 0;
  litestl::util::Vector<Entry *> types_;
  litestl::util::Map<uint64_t, Entry *> byId_;
  litestl::util::Map<PairKey, Conversion> conversions_;
  LuminanceWeights weights_;
  /** weights_.g and weights_.b divided by their sum, as convert() uses them. */
  double relG_ = 0, relB_ = 0;
  /** The stamp of the last change of the weights, or 0. */
  uint64_t weightsStamp_ = 0;
};

} // namespace coredcc
