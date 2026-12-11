#pragma once

/** \file
 * Custom properties inside coredcc_scene: the kinds, the shared sets of definitions, the
 * attachment's data, and the one change of definitions that the C++ calls and the
 * commands' exec, undo and redo all make (install).
 */

#include "coredcc/lib/block_io.h"
#include "coredcc/lib/field_layout.h"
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

/** What a set is made of: definitions in order, and per definition the def data a file gave
 * it that this build doesn't wholly know (props/def_data.h), written back as it was until
 * the definition is edited here. */
struct SetParts {
  litestl::util::Vector<PropertyDef> defs;
  /** Empty, or one per definition: Undefined for none. */
  litestl::util::Vector<PropValue> data;
  /** The names `data` needs that the Runtime doesn't know (the read's own table), or null. */
  std::shared_ptr<const NameTable> names;
};

/**
 * A set of definitions. Shared, and never changed once made: an edit makes another. The
 * definitions live in the set's FieldLayout, which maps them onto the schema a payload of
 * them has (lib/field_layout.h): blocks that share a set share that schema, so a file holds
 * the definitions once.
 */
struct DefSet {
  FieldLayout layout;
  /** SetParts::data and names, as the set was made with them. */
  litestl::util::Vector<PropValue> data;
  std::shared_ptr<const NameTable> names;
  uint64_t hash = 0;

  int size() const
  {
    return layout.size();
  }
  const PropertyDef &def(int i) const
  {
    return layout.def(i);
  }
  /** The index of the definition named `name`, or -1. */
  int indexOf(std::string_view name) const;
  /** A copy of what the set is made of, for an edit. */
  SetParts parts() const;
};
using DefSetPtr = std::shared_ptr<const DefSet>;

/**
 * The Runtime's sets, by content, held weakly: equal definitions give one set while
 * anything holds it. One thread (the document's) makes and drops them. Also the set each
 * payload schema a read met gives, held weakly by the schema, so that a load finds the set of
 * 100,000 blocks that share one schema once.
 */
class DefSets {
public:
  static constexpr const char *kExtName = "coredcc.CustomPropertyDefs";
  explicit DefSets(Runtime *rt) : rt_(rt)
  {
  }
  /** The set of `parts`: one alive with equal definitions and data, or a new one. Null for
   * no definitions. InvalidArgument for definitions FieldLayout refuses (data past 64 KiB). */
  Result<DefSetPtr> intern(SetParts parts);
  /**
   * The set a payload of `schema` reads into (null for one with no definition this build
   * reads), and whether it is new: the fields whose meta is a definition custom properties
   * take (checkNewDef's rules), the last of a name winning. The rest are read as unread
   * fields. `in` gives the definitions (fieldDefs) when the schema wasn't met before.
   */
  Result<DefSetPtr> forSchema(const SchemaPtr &schema, BlockReader &in);
  /** Sets alive now. */
  int liveCount();
  /** Entries the two tables hold, some of sets or schemas that are gone: for tests. */
  int tableSize() const
  {
    return entries_ + int(bySchema_.size());
  }
  /** A layout of no fields, for an attachment that has only unread fields. */
  const FieldLayout &emptyLayout();

  /** What forSchema did: for the benchmark. */
  struct Stats {
    uint64_t lookups = 0, misses = 0, nanos = 0;
  };
  const Stats &stats() const
  {
    return stats_;
  }

private:
  /* Drops the entries whose set is gone. */
  void sweep();
  Result<DefSetPtr> readSet(const SchemaPtr &schema, BlockReader &in);
  Runtime *rt_;
  litestl::util::Map<uint64_t, litestl::util::Vector<std::weak_ptr<const DefSet>>> byHash_;
  int entries_ = 0;
  int sweepAt_ = 64;
  struct BySchema {
    std::weak_ptr<const PayloadSchema> schema;
    std::weak_ptr<const DefSet> set;
    bool none = false; /* no definition: no set */
  };
  litestl::util::Map<const void *, BySchema> bySchema_;
  int schemaSweepAt_ = 64;
  std::optional<FieldLayout> empty_;
  Stats stats_;
};

/** One property's value: a value of its definition, or Undefined while it is unset. An
 * unset property reads as its definition's default, or as Undefined when the definition is
 * Optional. */
struct Slot {
  /** Into the data's set. */
  const PropertyDef *def = nullptr;
  PropValue value;
};

/**
 * The attachment's data: the set, a slot for each of its definitions, in order, and the
 * fields a read couldn't take (BlockReader::fields' unread: of a kind custom properties don't
 * offer, a later build's type, meta that isn't a definition), written back on each save.
 * The attachment stays while it has a definition or an unread field.
 */
struct Data {
  DefSetPtr defs;
  litestl::util::Vector<Slot, 1> slots;
  /** Null for none, which is the common case: 8 bytes, not a Vector's. */
  std::unique_ptr<litestl::util::Vector<BlockEntry>> unread;

  /** The slot of the property named `name`, or null. */
  Slot *find(std::string_view name);
  bool hasUnread() const
  {
    return unread && unread->size() > 0;
  }
  /** A copy, the unread fields included. */
  Data *clone() const;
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

/** The set of `parts` from `lib`'s Runtime. */
Result<DefSetPtr> internSet(Library &lib, SetParts parts);
/** Whether `def` can be saved: FieldLayout takes it (its data within the 64 KiB a field's
 * meta holds). */
Status checkSaveable(const Runtime &rt, const PropertyDef &def, const char *who);

/** `def` renamed to `to`; its UI name follows when it was the one its name gave. */
PropertyDef renamedDef(const PropertyDef &def, std::string_view to);

/* The three edits of SetParts. An edited definition loses the data a file gave it: what a
 * newer build said of it no longer holds once it is edited here. */
void appendDef(SetParts &parts, const PropertyDef &def);
void removeAt(SetParts &parts, int i);
void renameAt(SetParts &parts, int i, std::string_view to);

/** The structs and the attachment type (api.cc, data.cc). */
Status registerStructs(Runtime &rt);
Status registerAttachment(Runtime &rt);

/* The attachment's payload (io.cc). */
/** Writes `data` as fields of its set's schema, its unread fields first. */
Status writeData(Runtime &rt, const Data &data, BlockWriter &out);
/** Reads a payload into a new Data, on the heap: an error, with nothing made, for one it
 * can't read (no schema, bytes that don't fit it, past the load's limit). */
Result<Data *> readData(Runtime &rt, BlockReader &in);

} // namespace coredcc::custom
