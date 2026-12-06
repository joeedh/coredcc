#pragma once

/** \file
 * PropValue: one property value of any kind, as the datapath layer and commands pass
 * them around (architecture §4).
 */

#include "coredcc/base/status.h"
#include "coredcc/props/kind.h"
#include "coredcc/props/ref.h"

#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace litestl::binding {
struct BindingBase;
template <typename T> struct Binder;
namespace types {
template <typename T> struct Struct;
}
} // namespace litestl::binding

namespace coredcc {

/** How deep a list or struct value may nest: a list of scalars is 1. */
inline constexpr int kValueMaxDepth = 32;
inline constexpr size_t kListMaxItems = size_t(1) << 24;
inline constexpr size_t kStructMaxFields = size_t(1) << 16;
inline constexpr size_t kBytesMaxSize = size_t(64) << 20;
/** The most items and fields a value may hold at all depths together, each counted where
 * it is held: a payload that ten lists share counts ten times, as it does when the value
 * is written, coerced or compared. */
inline constexpr uint64_t kValueMaxParts = uint64_t(1) << 26;

/**
 * An opaque tagged value. Vectors, matrices and quaternions are doubles; Mat4 is
 * column-major, Quat is xyzw.
 *
 * A List is values in order, a Struct named values in order (a "struct value": not a
 * registered struct of the datapath), and Bytes a run of bytes coredcc doesn't look
 * into. They are immutable like every value: code builds a Vector and makes the value
 * from it. Their copies share one constant payload, so a copy costs a count.
 *
 * operator== and hash() compare floating-point components bitwise, so NaN equals
 * itself and -0.0 differs from 0.0. That keeps the two consistent with each other, and
 * a watcher of a NaN value doesn't fire on every flush. Use approxEqual() for
 * numeric closeness.
 *
 * The `as*` accessors abort on the wrong type (a programmer error); the `try*` ones
 * return nothing instead. Read an Optional input or member with `try*` or isUndefined():
 * it may hold Undefined. A non-Optional one always holds a value of its kind, Pointers
 * included, so `as*` is right for it.
 */
class PropValue {
public:
  enum class Type : uint8_t {
    /** No value: an unset Optional property, an empty pointer, or nothing read. */
    Undefined,
    Bool,
    Int,
    Float,
    String,
    Vec2,
    Vec3,
    Vec4,
    Mat4,
    Quat,
    Enum,
    Flags,
    Pointer,
    List,
    Struct,
    Bytes,
  };

  /** One named value of a Struct. */
  struct Field;

  PropValue() = default;

  static PropValue ofBool(bool v);
  static PropValue ofInt(int64_t v);
  static PropValue ofFloat(double v);
  static PropValue ofString(std::string_view v);
  static PropValue ofVec2(double x, double y);
  static PropValue ofVec3(double x, double y, double z);
  static PropValue ofVec4(double x, double y, double z, double w);
  /** Vec2/3/4, Mat4 or Quat from `componentCount(type)` doubles. */
  static PropValue ofComponents(Type type, const double *components);
  static PropValue ofQuat(double x, double y, double z, double w);
  static PropValue identityMat4();
  static PropValue ofEnum(int64_t v);
  static PropValue ofFlags(uint64_t v);
  /** A Pointer to `ref`, or Undefined for a null `ref`: no Pointer value holds a null
   * ref. */
  static PropValue ofPointer(StableRef ref);
  /** The absent value; the same as PropValue(). */
  static PropValue undefined()
  {
    return PropValue();
  }

  /**
   * The makers of the three compound types. `make*` is for input from outside (text, a
   * file, a script) and answers InvalidArgument or OutOfRange; `of*` is the same with a
   * failed check, for input the caller built.
   * - A list: at most kListMaxItems items.
   * - A struct: at most kStructMaxFields fields; names unique, not empty, without a NUL.
   *   A field whose value is Undefined is left out: an absent field is never held.
   * - Bytes: at most kBytesMaxSize.
   * - Nesting: at most kValueMaxDepth levels, and kValueMaxParts items and fields in all.
   */
  static Result<PropValue> makeList(litestl::util::Vector<PropValue> items);
  static PropValue ofList(litestl::util::Vector<PropValue> items);
  /** A list of Floats, and one of Ints. */
  static PropValue ofNumbers(std::span<const double> numbers);
  static PropValue ofInts(std::span<const int64_t> ints);
  static Result<PropValue> makeStruct(litestl::util::Vector<Field> fields);
  static PropValue ofStruct(litestl::util::Vector<Field> fields);
  static Result<PropValue> makeBytes(std::span<const uint8_t> bytes);
  static PropValue ofBytes(std::span<const uint8_t> bytes);

  Type type() const
  {
    return type_;
  }
  bool isUndefined() const
  {
    return type_ == Type::Undefined;
  }

  bool asBool() const;
  int64_t asInt() const;
  double asFloat() const;
  const litestl::util::string &asString() const;
  int64_t asEnum() const;
  uint64_t asFlags() const;
  const StableRef &asPointer() const;

  /** Component count of the stored type: 1 for Float, 2-4 for vectors and Quat, 16 for
   * Mat4, 0 otherwise. */
  int componentCount() const;
  /** Component `i` of a Float, vector, Mat4 or Quat. */
  double component(int i) const;

  /* ---- List: items are read by index, by value, or all at once as numbers ---- */
  size_t listSize() const;
  PropValue listItem(size_t i) const;
  /** Each item in order, by reference, as `f(index, item)`, until `f` returns false;
   * whether it reached the end. For a walk of a long list: listItem copies the item,
   * which allocates for a Pointer, String or Mat4. The reference is good only inside
   * the call. */
  template <typename F> bool listEach(F &&f) const
  {
    using Fn = std::remove_reference_t<F>;
    return listEachRaw(
        [](void *fn, size_t i, const PropValue &item) {
          return bool((*static_cast<Fn *>(fn))(i, item));
        },
        const_cast<void *>(static_cast<const void *>(&f)));
  }
  /** Every item into `out`, which has listSize() places. False, with `out` unspecified,
   * unless each item is a Float or an Int. */
  bool listNumbers(std::span<double> out) const;
  /** As listNumbers, for a list whose items are all Ints. */
  bool listInts(std::span<int64_t> out) const;

  /* ---- Struct ---- */
  size_t structSize() const;
  const litestl::util::string &structName(size_t i) const;
  PropValue structValue(size_t i) const;
  /** The index of the field called `name`, or -1. */
  int fieldIndex(std::string_view name) const;
  /** The value of the field called `name`, if there is one. */
  std::optional<PropValue> field(std::string_view name) const;

  /* ---- Bytes ---- */
  std::span<const uint8_t> asBytes() const;
  std::optional<std::span<const uint8_t>> tryBytes() const;

  /** 0 for a scalar, a vector and Bytes; 1 for a list or struct of those; and so on. */
  int depth() const;
  /** Whether this is a Pointer, or holds one at any depth. */
  bool holdsPointer() const;
  /** The items and fields it holds at all depths: 0 for anything but a List or Struct. */
  uint64_t partCount() const;
  /** Whether both are of one compound type and share a payload. Equal then, at no cost. */
  bool sharesPayload(const PropValue &b) const;

  std::optional<bool> tryBool() const;
  std::optional<int64_t> tryInt() const;
  std::optional<double> tryFloat() const;
  const litestl::util::string *tryString() const;
  std::optional<int64_t> tryEnum() const;
  std::optional<uint64_t> tryFlags() const;
  const StableRef *tryPointer() const;

  bool operator==(const PropValue &b) const;
  bool operator!=(const PropValue &b) const
  {
    return !operator==(b);
  }
  uint64_t computeHash() const;

  /** Same type, and numeric components within `eps` (absolute), or both NaN.
   * Non-numeric parts compare with ==. */
  bool approxEqual(const PropValue &b, double eps) const;

  /** A readable form: `true`, `3`, `0.5`, `"text"`, `(1, 2, 3)`, `#4` for an enum,
   * `0x5` for flags, or a StableRef's debug form; `[a, b]` for a list, `{name=value}`
   * for a struct and `x"00ff"` for bytes, each cut short with a count when long. Not an
   * invocation literal: that needs the PropertyDef (enum keys), and lives in command/. */
  std::string toString() const;

  /** Bytes this value keeps outside itself: a String's, Pointer's or Mat4's part, a
   * compound type's payload without its items, and 0 for the rest. What a string or a
   * key allocates in turn isn't counted. */
  size_t heapBytes() const;
  /** heapBytes(), with everything a compound value holds: each item with its own
   * deepBytes(), names and bytes. A shared payload counts once for each holder. */
  size_t deepBytes() const;

  /** Bound with its copy constructor, type() and componentCount(): the `as*` accessors
   * abort on the wrong type, so scripts read values through bind/'s checked facades. */
  static const litestl::binding::types::Struct<PropValue> *defineBindings();

  PropValue(const PropValue &b);
  PropValue(PropValue &&b) noexcept;
  PropValue &operator=(const PropValue &b);
  PropValue &operator=(PropValue &&b) noexcept;
  ~PropValue();

private:
  /* A String, Pointer or Mat4 keeps its part out of line, so a scalar or vector value
   * stays small (48 bytes) and allocation-free. Each allocates only its own part: which
   * of the three heap_ points to follows from type_. */
  struct Mat {
    double m[16] = {};
  };
  litestl::util::string &str() const
  {
    return *static_cast<litestl::util::string *>(heap_);
  }
  StableRef &ref() const
  {
    return *static_cast<StableRef *>(heap_);
  }
  double *mat() const
  {
    return static_cast<Mat *>(heap_)->m;
  }
  const double *comps() const
  {
    return type_ == Type::Mat4 ? mat() : d_;
  }
  /** A copy of the out-of-line part, or null when the type has none. */
  void *cloneHeap() const;
  void freeHeap();
  bool isCompound() const
  {
    return type_ == Type::List || type_ == Type::Struct || type_ == Type::Bytes;
  }
  bool listEachRaw(bool (*f)(void *, size_t, const PropValue &), void *fn) const;
  /* The compound types' share of the above and of ==, hash and toString
   * (value_compound.cc). heap_ is their payload, counted and constant. */
  void *compoundShare() const;
  void compoundRelease();
  size_t compoundHeapBytes() const;
  bool compoundEquals(const PropValue &b) const;
  uint64_t compoundHash() const;
  void compoundToString(std::string &out) const;

  Type type_ = Type::Undefined;
  union {
    bool b_;
    int64_t i_;
    uint64_t u_;
    double d_[4] = {};
  };
  void *heap_ = nullptr;
};

struct PropValue::Field {
  litestl::util::string name;
  PropValue value;
};

const char *propValueTypeName(PropValue::Type type);

/** The value type a property of `kind` stores (Undefined for Collection; Struct for
 * StructValue). */
PropValue::Type valueTypeFor(PropKind kind);

/** Component count of a value type (see PropValue::componentCount). Differs from
 * componentCount(PropKind) for Int, Bool, Enum and Flags, which aren't components. */
int valueComponentCount(PropValue::Type type);

} // namespace coredcc

namespace litestl::binding {
/** PropValue::Type, bound as the enum `coredcc::PropValueType` (props/bindings.cc): a
 * top-level name, so generated TS doesn't nest an enum inside the class. */
template <> struct Binder<coredcc::PropValue::Type> {
  static const BindingBase *bind();
};
/** PropKind and PropSubtype, bound as enums (props/bindings.cc). Scripts see them as the
 * strings their names give; the enums let a type-level test check those unions. */
template <> struct Binder<coredcc::PropKind> {
  static const BindingBase *bind();
};
template <> struct Binder<coredcc::PropSubtype> {
  static const BindingBase *bind();
};
} // namespace litestl::binding
