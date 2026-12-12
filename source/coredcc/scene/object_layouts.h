#pragma once

/** \file
 * The layouts coredcc.Object's payload is written and read with (docs/schemas.md, "Objects:
 * a layout per transform type"). Internal to scene/.
 *
 * - **Typed:** the object's six own fields, then the channel defs of transform type T at
 *   version v. Its record type name is `coredcc.Object:<T>:<v>`, which a reader parses before
 *   it reads any field.
 * - **Numbered:** the six own fields and `channels`, a List of Float. Record name
 *   `coredcc.Object`.
 * - **Stored:** made from a payload's own schema, for a type that isn't registered at the
 *   payload's version: the fields this build can hold as values, with the defs the file gave.
 */

#include "coredcc/lib/block_io.h"
#include "coredcc/lib/field_layout.h"
#include "coredcc/scene/transform_registry.h"

#include "litestl/util/map.h"
#include "litestl/util/vector.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace coredcc {

class Runtime;

namespace detail {

/** The record type name of a numbered layout, and the start of a typed one's. */
inline constexpr const char *kObjectRecord = "coredcc.Object";

/** The object's own fields, first in every layout, in this order. */
enum ObjectField : int {
  kObjTransformType = 0,
  kObjTransformVersion,
  kObjFlags,
  kObjLocks,
  kObjParent,
  kObjData,
  kObjOwnFields,
};
/** Their names, by ObjectField. */
const char *objectFieldName(int field);
/** The index of the own field called `name`, or -1. */
int objectFieldOf(std::string_view name);
/** The name of the numbered layout's one field after the own ones. */
inline constexpr const char *kObjChannels = "channels";

/** What a record type name says: numbered, or typed with a transform type and version. */
struct ObjectRecordName {
  bool numbered = true;
  std::string type;
  uint32_t version = 0;
};
/** `coredcc.Object`, or `coredcc.Object:<type>:<version>` with the version parsed from the
 * right: `0`, or 1 to 10 digits without a leading zero, at most INT32_MAX. Nullopt for any
 * other name. */
std::optional<ObjectRecordName> parseObjectRecord(std::string_view name);
/** The typed record name. */
std::string objectRecordName(std::string_view type, uint32_t version);

/** How a payload of one schema is read: shared by every payload of that schema. */
struct ObjectReadPlan {
  ObjectRecordName name;
  /** The canonical transform type of a typed one. */
  std::string type;
  /** The layout the payload is read with. */
  std::shared_ptr<const FieldLayout> layout;
  /** `layout` is the current typed layout of `type` at `name.version`: its Enum fields are
   * numbered as the type's channels are. */
  bool current = false;
  /** With `current`: the type. Transform types are never removed, so it stays valid. */
  const TransformType *typeOf = nullptr;
  /** Per field of `layout`: an ObjectField, or -1 for a channel (typed) or `channels`
   * (numbered). */
  litestl::util::Vector<int8_t> role;
  /** With `current`: per field, the index of the type's channel def and its first channel;
   * -1 for an own field. */
  litestl::util::Vector<int32_t> channelDef, firstChannel;
};
using ObjectReadPlanPtr = std::shared_ptr<const ObjectReadPlan>;

} // namespace detail

/**
 * The Runtime's object layouts and read plans. A Runtime extension; one thread (the
 * document's) uses it.
 *
 * The typed layouts of registered types are kept for the Runtime's life: one per type.
 * Every other plan (a stored layout, made from a payload's own schema) is kept only for the
 * load it was made in (BlockReader::loadCache), by the schema, which the table holds; it
 * goes when the load ends, and a stored layout with it unless a pending object holds it.
 * Outside a load (an undo, a copy) a plan is made for the read and dropped after it.
 */
class ObjectLayouts {
public:
  static constexpr const char *kExtName = "coredcc.ObjectLayouts";
  explicit ObjectLayouts(Runtime *rt);

  /** The plan of the typed layout of a registered type at its version, which `current`
   * plans share; null when there can't be one (a channel named like an own field, or a
   * record name past 1,024 bytes): such objects are written numbered. */
  const detail::ObjectReadPlanPtr &typed(const TransformType &type);
  const std::shared_ptr<const FieldLayout> &numbered();

  /** How to read a payload of `schema`, which `in` reads: made the first time the schema is
   * met in a load (a stored layout's cost charged to `in`). An error fails the read: a name
   * that isn't an object's, or a stored layout that can't be made. */
  Result<detail::ObjectReadPlanPtr> planFor(const SchemaPtr &schema, BlockReader &in);

  /** Stored layouts alive, wherever they are held: for tests. */
  int64_t storedLayouts() const
  {
    return *alive_;
  }

private:
  Result<detail::ObjectReadPlanPtr> makePlan(const SchemaPtr &schema, BlockReader &in);

  Runtime *rt_;
  litestl::util::Map<uint64_t, detail::ObjectReadPlanPtr> typed_;
  std::shared_ptr<const FieldLayout> numbered_;
  /* Shared with each stored layout's deleter, which may outlive this. */
  std::shared_ptr<int64_t> alive_ = std::make_shared<int64_t>(0);
};

} // namespace coredcc
