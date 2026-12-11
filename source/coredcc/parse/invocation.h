#pragma once

/** \file
 * Invocation strings: a command id with named arguments, as scripts, keymaps and the
 * console write them (architecture §6).
 *
 *     mesh.extrude(dist=1.0 mode='REGION')
 *     view.frame
 *     object.transform(offset=(0, 0, 1.5), target="objects[\"Cube\"]")
 *     ramp.add(stop={position=0.5 color=(1, 0, 0, 1)} faces=[3, 7, 12] key=x"00ff10")
 *
 * Grammar (spaces and tabs allowed between tokens):
 *
 *     invocation := id [ '(' [ arg ( sep arg )* ] ')' ]
 *     id         := ident ( '.' ident )*
 *     sep        := whitespace, or one ',' with optional whitespace around it
 *     arg        := ident '=' value
 *     value      := scalar | sequence | struct | bytes
 *     sequence   := '(' [ value ( sep value )* ] ')' | '[' ... ']'
 *     struct     := '{' [ field ( sep field )* ] '}'
 *     field      := ( ident | quoted ) '=' value
 *     bytes      := 'x' quoted, hex digits in pairs
 *     scalar     := number | quoted | ident
 *
 * Values stay raw: the command layer converts them against the input's PropertyDef
 * (a quoted path becomes a Pointer there: one from the Context's prefix, or with a
 * leading `/` from its root). So `(1, 2, 3)` and `[1, 2, 3]` are one sequence, which is a
 * vector for a Vec3 input and a list for a List input. Sequences and structs nest, to
 * kRawValueMaxDepth levels. Argument names are unique, and so are a struct's.
 */

#include "coredcc/base/status.h"

#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <string>
#include <string_view>
#include <vector>

namespace coredcc {

struct RawScalar {
  enum class Kind : uint8_t { Number, String, Identifier };

  Kind kind = Kind::Number;
  /** The number as written (without a leading '+'), the string's contents, or the
   * identifier. */
  litestl::util::string text;
  /** Number only: no fraction or exponent. Integers fit int64. */
  bool isInteger = false;

  bool operator==(const RawScalar &b) const;
};

/** How deep sequences and structs may nest in a value: `[[1]]` is 2. */
inline constexpr int kRawValueMaxDepth = 32;

struct RawValue {
  enum class Kind : uint8_t { Scalar, Sequence, Struct, Bytes };

  Kind kind = Kind::Scalar;
  /** Scalar only. */
  RawScalar scalar;
  /** A Sequence's items, or a Struct's values. */
  std::vector<RawValue> items;
  /** Struct only: the name of each item. */
  std::vector<litestl::util::string> names;
  /** Bytes only. */
  std::vector<uint8_t> bytes;

  static RawValue of(RawScalar s);

  bool isSequence() const
  {
    return kind == Kind::Sequence;
  }
  /** The scalar, if this is one; and if it is a quoted string. */
  const RawScalar *asScalar() const
  {
    return kind == Kind::Scalar ? &scalar : nullptr;
  }
  const RawScalar *asString() const
  {
    return kind == Kind::Scalar && scalar.kind == RawScalar::Kind::String ? &scalar
                                                                           : nullptr;
  }
  /** "a number", "a string", "a sequence", "a struct", "bytes": for error messages. */
  const char *describe() const;

  /** The same shape and scalars. Which brackets a sequence was written with doesn't
   * count. */
  bool operator==(const RawValue &b) const;
};

struct InvocationArg {
  litestl::util::string name;
  RawValue value;
  /** Where the argument's name starts in the input, for error messages. */
  uint32_t offset = 0;
};

struct Invocation {
  litestl::util::string command;
  litestl::util::Vector<InvocationArg> args;

  const InvocationArg *find(std::string_view name) const;
  /** Equal command and arguments, in order (offsets are ignored). */
  bool operator==(const Invocation &b) const;
  /** The canonical spelling: `id(a=1 b="x" c=(1, 2) d={k=1} e=x"00")`, or just `id` with
   * no arguments. parseInvocation(toString()) gives back an equal Invocation. */
  std::string toString() const;
};

/** Parses an invocation; errors report an offset as parsePath does. */
Result<Invocation> parseInvocation(std::string_view text, size_t *errorOffset = nullptr);

/** Parses one value, as an argument's is written (`(1, 2)`, `"x"`, `[a, b]`), with
 * whitespace around it and nothing else. Errors as parseInvocation's. */
Result<RawValue> parseRawValue(std::string_view text, size_t *errorOffset = nullptr);

} // namespace coredcc
