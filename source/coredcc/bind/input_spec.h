#pragma once

/** \file
 * The defs of a script command's inputs and outputs (plans/2026-12-02-script-inputs.md,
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
 *   Strings or Bools a List of those. Other items, and the empty list, are refused;
 * - a Struct is a struct value whose fields are inferred the same way, each with its
 *   value as its explicit default. The empty struct is refused;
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
SpecResult
inputSpecList(const string &name, const InputSpec &item, int64_t minCount, int64_t maxCount);
/** A struct value without fields yet: add them with inputSpecAddField. One that has none
 * when it is used is InvalidArgument. */
SpecResult inputSpecStruct(const string &name);
/** Adds `field`, by its name, to the struct value `spec`. A Pointer field is made
 * Optional. FailedPrecondition once `spec` has a default or is Optional. */
Status inputSpecAddField(const InputSpec &spec, const InputSpec &field);
/** Bytes of at most `maxSize` (-1: the most there may be), of `format` ("" for none). */
SpecResult inputSpecBytes(const string &name, int64_t maxSize, const string &format);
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
