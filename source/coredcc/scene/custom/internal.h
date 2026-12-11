#pragma once

/** \file
 * Custom properties inside coredcc_scene: the kinds, the shared sets of definitions, the
 * attachment's data, and the one change of definitions that the C++ calls and the
 * commands' exec, undo and redo all make (install).
 */

#include "coredcc/scene/custom_properties.h"

#include "litestl/util/map.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <memory>
#include <optional>
#include <string_view>

namespace coredcc {
class Context;
class Runtime;
} // namespace coredcc

namespace coredcc::custom {

/** A struct per kind, in this order (kKinds). */
enum class Kind : uint8_t {
  Bool,
  Int,
  Float,
  String,
  Vec2,
  Vec3,
  Vec4,
  Quat,
  Mat4,
  Enum,
  Flags,
  Bytes,
  BoolList,
  IntList,
  FloatList,
  StringList,
  Vec2List,
  Vec3List,
  Vec4List,
};
inline constexpr int kKindCount = 19;

struct KindInfo {
  /** The item struct: "coredcc.CustomFloat". */
  const char *structName;
  /** The key of the `kind` member, and of add's `kind` input for a kind that isn't a
   * list: "FLOAT"; "LIST" for every list. */
  const char *key;
  PropKind prop;
  /** A list's item kind; Collection for a kind that isn't a list. */
  PropKind item;
};
const KindInfo &kindInfo(Kind k);
/** The kind of a definition, or none for one custom properties don't take. */
std::optional<Kind> kindOf(const PropertyDef &def);

/** The value of `add`'s `kind` input for LIST, past the kinds that aren't lists. */
inline constexpr int64_t kListKindKey = 12;

/** A set of definitions. Shared, and never changed once made: an edit makes another. */
struct DefSet {
  litestl::util::Vector<PropertyDef> defs;
  uint64_t hash = 0;

  /** The index of the definition named `name`, or -1. */
  int indexOf(std::string_view name) const;
};
using DefSetPtr = std::shared_ptr<const DefSet>;

/** The Runtime's sets, by content, held weakly: equal definitions give one set while
 * anything holds it. One thread (the document's) makes and drops them. */
class DefSets {
public:
  static constexpr const char *kExtName = "coredcc.CustomPropertyDefs";
  explicit DefSets(Runtime *)
  {
  }
  /** The set of `defs`: one alive with equal definitions, or a new one. Null for none. */
  DefSetPtr intern(litestl::util::Vector<PropertyDef> defs);
  /** Sets alive now. */
  int liveCount();

private:
  /* Drops the entries whose set is gone. */
  void sweep();
  litestl::util::Map<uint64_t, litestl::util::Vector<std::weak_ptr<const DefSet>>> byHash_;
  int entries_ = 0;
  int sweepAt_ = 64;
};

/** One property's value: a value of its definition, or Undefined while it is unset. An
 * unset property reads as its definition's default, or as Undefined when the definition is
 * Optional. */
struct Slot {
  /** Into the data's set. */
  const PropertyDef *def = nullptr;
  PropValue value;
};

/** The attachment's data: the set, and a slot for each of its definitions, in order. */
struct Data {
  DefSetPtr defs;
  litestl::util::Vector<Slot, 1> slots;

  /** The slot of the property named `name`, or null. */
  Slot *find(std::string_view name);
};

/** A slot an undo step holds while the property isn't on the block: a removed one. */
struct KeptSlot {
  litestl::util::string name;
  Kind kind = Kind::Bool;
  PropValue value;
};

/** What install does with slots, beyond keeping each one whose name stays. */
struct Moves {
  /** The property that `renamedFrom` names in the current set is `renamedTo` in the
   * target. */
  std::string_view renamedFrom, renamedTo;
  /** The name of `kept`'s property. */
  std::string_view keptName;
  /** A slot that comes in (when the target has its name and the current set doesn't) and
   * goes out (when the current set has its name and the target doesn't). */
  std::optional<KeptSlot> *kept = nullptr;
};

const TypeId &attachmentType();
/** The block's data, or null. */
Data *dataOf(const Library &lib, BlockHandle block);
/** The block's set, or null. */
DefSetPtr setOf(const Library &lib, BlockHandle block);
/** Whether the block may have custom properties edited: Live, a struct with `custom`, and
 * no attachment this build couldn't read. `who` starts the message. */
Status checkBlock(const Library &lib, BlockHandle block, const char *who);
/** Whether `def` may be added to `set` (null for none). */
Status checkNewDef(const DefSet *set, const PropertyDef &def, const char *who);
/** Whether `name` is a property's name: an identifier. */
Status checkName(std::string_view name, const char *who);

/**
 * Puts `target` (null: no definitions, no attachment) on the block, where it has
 * `expected` now (null: no attachment). A slot keeps its value when its name stays (after
 * `moves`' rename) with its kind; one the target adds is unset, or the kept one. The data
 * object stays where it is unless the attachment comes or goes. Tells listeners of
 * `custom`, and of `attachments` when it comes or goes.
 *
 * FailedPrecondition, with nothing changed, when the block's set isn't `expected`: the
 * definitions were changed outside the history.
 */
Status install(Library &lib,
               BlockHandle block,
               const DefSetPtr &expected,
               const DefSetPtr &target,
               const Moves &moves = {});

/** The set of `defs` from `lib`'s Runtime. */
DefSetPtr internSet(Library &lib, litestl::util::Vector<PropertyDef> defs);

/** `def` renamed to `to`; its UI name follows when it was the one its name gave. */
PropertyDef renamedDef(const PropertyDef &def, std::string_view to);

/** The structs and the attachment type (api.cc, data.cc). */
Status registerStructs(Runtime &rt);
Status registerAttachment(Runtime &rt);

} // namespace coredcc::custom
