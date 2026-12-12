#pragma once

/** \file
 * The layouts coredcc.Object's payload is written and read with (docs/schemas.md, "Objects:
 * a layout per transform type"). Internal to scene/.
 *
 * - **Typed:** the channel defs of transform type T at version v, then the object's six own
 *   fields. Its record type name is `coredcc.Object:<T>:<v>`, which a reader parses before it
 *   reads any field.
 * - **Numbered:** the six own fields and `channels`, a List of Float. Record name
 *   `coredcc.Object`.
 * - **Waiting:** for a typed record whose type isn't registered at its version: the six own
 *   fields alone, under the record's own name. Every other field is kept whole
 *   (UnreadFields), in the file's order, so the payload is written back as it came; the own
 *   fields come last in a typed layout for that reason.
 */

#include "coredcc/lib/block_io.h"
#include "coredcc/lib/field_layout.h"
#include "coredcc/scene/transform_registry.h"

#include "litestl/util/map.h"
#include "litestl/util/vector.h"

#include <map>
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

/** How a payload is read and written back: typed, numbered or waiting. */
struct ObjectReadPlan {
  ObjectRecordName name;
  /** The canonical transform type of a typed or waiting one, as an object holds it, and
   * its id. `registered`: the Runtime has the name for the id (the first object read with
   * the plan registers it, as Object::setTransformType does). */
  std::string type;
  litestl::util::string typeName;
  TypeId typeId;
  mutable bool registered = false;
  /** The layout the payload is read with. */
  std::shared_ptr<const FieldLayout> layout;
  /** `layout` is the current typed layout of `type` at `name.version`: its Enum fields are
   * numbered as the type's channels are. Neither numbered nor waiting. */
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
/** Fills `p.role` from `p.layout`. */
void assignRoles(ObjectReadPlan &p);

} // namespace detail

/**
 * The Runtime's object layouts and read plans. A Runtime extension; one thread (the
 * document's) uses it.
 *
 * The typed plans of registered types are kept for the Runtime's life, one per type, and
 * the numbered one. A waiting plan is held by the objects that wait with it (Object's
 * FileData) and by nothing else: the table here finds one by its record name while some
 * object holds it, by a weak pointer, and drops entries whose plan has gone.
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

  /** How to read a payload of `schema`, which `in` reads: typed for a type registered at
   * the record's version, numbered, or waiting (a new waiting plan's cost charged to `in`).
   * An error fails the read: a name that isn't an object's, or one past what a record name
   * can be. */
  Result<detail::ObjectReadPlanPtr> planFor(const SchemaPtr &schema, BlockReader &in);

  /** Waiting plans alive, wherever they are held: for tests. */
  int64_t pendingPlans() const;
  /** Entries in the table that finds them, the dead included: for tests. */
  int64_t pendingEntries() const
  {
    return int64_t(pending_.size());
  }

private:
  /* Fills `typeName` and `typeId` from `type`. */
  static void nameType(detail::ObjectReadPlan &plan);
  Result<detail::ObjectReadPlanPtr> pending(std::string_view recordName,
                                            detail::ObjectRecordName name,
                                            const std::string &type,
                                            BlockReader &in);

  /* The plans last given for schemas, typed or numbered (never a waiting one, which a
   * type's arrival makes stale): a load's objects share a few schemas, so most reads find
   * theirs here without parsing the record name. */
  struct Recent {
    const void *schema = nullptr;
    std::weak_ptr<const PayloadSchema> alive;
    detail::ObjectReadPlanPtr plan;
  };
  static constexpr int kRecent = 4;
  Recent recent_[kRecent];
  int nextRecent_ = 0;

  Runtime *rt_;
  litestl::util::Map<uint64_t, detail::ObjectReadPlanPtr> typed_;
  std::shared_ptr<const FieldLayout> numbered_;
  detail::ObjectReadPlanPtr numberedPlan_;
  std::map<std::string, std::weak_ptr<const detail::ObjectReadPlan>> pending_;
  size_t sweepAt_ = 16;
};

} // namespace coredcc
