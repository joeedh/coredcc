#pragma once

/** \file
 * The defs of a script command's inputs and outputs (retired plan 2026-12-02-script-inputs,
 * §4.1 and §4.4): what TS's `pointer`, `required`, `optional`, `listOf`, `structOf` and
 * `bytes` build, and a default of any kind a script can write.
 *
 * A spec is built bottom-up, each part with its own name: a list's item, then the list;
 * a struct value's fields, then the struct. `commandDefSpecInput` adds it to a def.
 * Errors name the facade and the part, as "inputSpecList 'points': ...".
 */

#include "coredcc/bind/facades.h"
#include "coredcc/command/command.h"

#include <memory>

namespace coredcc::script {

/** A def a script is building: an input, an output, a list's item or a struct value's
 * field. Copies share it. */
class InputSpec {
public:
  struct Core;
  InputSpec();
  Core &core() const
  {
    return *core_;
  }
  static const litestl::binding::types::Struct<InputSpec> *defineBindings();

private:
  std::shared_ptr<Core> core_;
};

struct SpecResult {
  Status status;
  InputSpec value;
  static const litestl::binding::types::Struct<SpecResult> *defineBindings();
};

/**
 * A def of the kind a default value is, with that value as its explicit default, as the
 * value means when written (values.md, "From a script"):
 * - Bool, Int, Float, String, Vec2-4, Quat and Mat4 as they are;
 * - a List of numbers is a List of Floats (an Int one is `listOf('Int')`), and of
 *   Strings or Bools a List of those. A list of other items (or an empty list) is
 *   refused;
 * - a Struct is a struct value whose fields are inferred the same way, each with its
 *   value as its explicit default. An empty struct is refused;
 * - Bytes are Bytes.
 * Anything else (Undefined, a Pointer) is InvalidArgument, naming what makes one.
 */
SpecResult inputSpecOfValue(const string &name, const PropValue &defaultValue);
/** A def of `kind` (Bool, Int, Float, String, Vec2-4, Quat, Mat4) without a default: so
 * a required one, unless made Optional. */
SpecResult inputSpecOfKind(const string &name, const string &kind);
/** A Pointer to the struct named `target`, or any that inherits from it. NotFound, with
 * suggestions, for a struct that isn't registered. */
SpecResult inputSpecPointer(Context &ctx, const string &name, const string &target);
/** A List of `item`s, which holds `minCount` to `maxCount` items (-1: no bound). A
 * Pointer item is made Optional, since its target can go away; an Optional item of any
 * other kind is InvalidArgument. */
SpecResult inputSpecList(const string &name,
                         const InputSpec &item,
                         int64_t minCount,
                         int64_t maxCount);
/** A struct value without fields yet: add them with inputSpecAddField. One that has none
 * when it is used is InvalidArgument. */
SpecResult inputSpecStruct(const string &name);
/** Adds `field`, by its name, to the struct value `spec`. A Pointer field is made
 * Optional. FailedPrecondition once `spec` has a default or is Optional. */
Status inputSpecAddField(const InputSpec &spec, const InputSpec &field);
/** Bytes of at most `maxSize` (-1: the most there may be), of `format` ("" for none). */
SpecResult inputSpecBytes(const string &name, int64_t maxSize, const string &format);
/**
 * An input captured from the context at `path` when a run doesn't give it (TS's
 * `fromContext`; retired plan 2026-12-02-script-inputs §4.2). Its def is the member's that
 * the path names from the root of `ctx`, resolved statically, without an instance:
 * - a Pointer member: a Pointer to its declared target (its one candidate, if it
 * refines);
 * - an item of a collection (`.active`, `["key"]`, `[0]`): a Pointer to the collection's
 *   item struct. Through `.active` it is Optional when the collection's activeMember is,
 *   or when it has none;
 * - a value member: the member's kind, subtype, unit, ranges, items, and a List's or
 *   struct value's item and fields. A dynamic member's hard range is dropped, and a
 *   dynamic Enum or Flags member is refused, since its items depend on the instance;
 * - a component (`location[1]`): a Float with the member's numeric metadata; a key of an
 *   enum or flags (`flags[HIDE]`): a Bool; a collection's `.length`: an Int.
 * It is Optional when the member is, or with `optional`; `required` makes it required.
 * The definition is the declared struct's own member, or the one the subtypes that have
 * it agree on: members of that name that differ in kind, unit, numeric metadata or items
 * are refused, naming the structs. A path into a value (`stops[2].position`, a list's
 * `.length`), a collection itself, one that can't be checked (an unregistered struct, a
 * key a hook adds) and a path the root doesn't have are InvalidArgument or NotFound.
 */
SpecResult inputSpecContext(
    Context &ctx, const string &name, const string &path, bool required, bool optional);
/** Makes `spec` Optional: absent when not given. Refused with a default. */
Status inputSpecOptional(const InputSpec &spec);
/** Gives `spec` an explicit default, converted to it as a set would be. */
Status inputSpecDefault(const InputSpec &spec, const PropValue &value);

/** An input of the kind `defaultValue` is, as inputSpecOfValue makes it. A name that
 * isn't an identifier is InvalidArgument, and one the def's inputs have AlreadyExists. */
Status
commandDefValueInput(CommandDef &def, const string &name, const PropValue &defaultValue);
/** An output, made as for commandDefValueInput. */
Status
commandDefValueOutput(CommandDef &def, const string &name, const PropValue &defaultValue);
/** An input of `spec`, by its name, checked as a def is (PropertyDef::validate). */
Status commandDefSpecInput(CommandDef &def, const InputSpec &spec);
/** An output of `spec`. */
Status commandDefSpecOutput(CommandDef &def, const InputSpec &spec);

} // namespace coredcc::script
