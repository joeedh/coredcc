#pragma once

/** \file
 * Custom properties inside coredcc_scene: the kinds, the shared sets of definitions, the
 * attachment's data, and the one change of definitions that the C++ calls and the
 * commands' exec, undo and redo all make (install).
 */

#include "coredcc/lib/block_io.h"
#include "coredcc/lib/field_layout.h"
#include "coredcc/lib/ref_cells.h"
#include "coredcc/scene/custom_properties.h"

#include "litestl/util/map.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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
  PointerList,
  Pointer,
};
inline constexpr int kKindCount = 21;

struct KindInfo {
  /** The item struct: "coredcc.CustomFloat". */
  const char *structName;
  /** The key of the `kind` member, and of add's `kind` input: "FLOAT"; "LIST" for every
   * list. */
  const char *key;
  PropKind prop;
  /** A list's item kind; Collection for a kind that isn't a list. */
  PropKind item;
  /** A list's key in add's `itemKind` input: "FLOAT"; null for a kind that isn't a list. */
  const char *itemKey;
};
const KindInfo &kindInfo(Kind k);
/** The kind of a definition, or none for one custom properties don't take. */
std::optional<Kind> kindOf(const PropertyDef &def);
/** Whether the kind's value holds pointers into blocks, which its slot keeps cells for. */
bool holdsPointers(Kind k);

/**
 * The value of the `kind` member and of add's `kind` input: the kinds that aren't lists
 * by their order (BOOL 0 … BYTES 11), then LIST (kListKindKey) for every list, then
 * POINTER (kPointerKindKey).
 */
int64_t kindKey(Kind k);
/** The kind add's `kind` and `itemKind` inputs name (`itemKind` -1 for none), or none:
 * `itemKind` counts the lists' items in kKinds' order (BOOL 0 … VEC4 6, POINTER 7). */
std::optional<Kind> kindOfKeys(int64_t kind, int64_t itemKind);

/** The value of `add`'s `kind` input for LIST, past the kinds that aren't lists. */
inline constexpr int64_t kListKindKey = 12;
/** The value of `add`'s `kind` input for POINTER. */
inline constexpr int64_t kPointerKindKey = 13;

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
  /** A payload of `set`'s own schema was written (a save's, a snapshot's): its read finds
   * the set without reading the definitions again. */
  void wrote(const DefSetPtr &set);
  /** Sets alive now. */
  int liveCount();
  /** Entries the two tables hold, some of sets or schemas that are gone: for tests. */
  int tableSize() const
  {
    return entries_ + int(bySchema_.size());
  }
  /** A layout of no fields, for an attachment that has only unread fields. */
  const FieldLayout &emptyLayout();
  /** For tests that emulate a build before stage U3, which read no kind that holds pointers:
   * false keeps such fields unread. Only schemas met after the call. */
  void readPointers(bool on)
  {
    pointers_ = on;
  }

  /** What forSchema did, counted into `stats` while it is set (the benchmark's, and tests'):
   * a read outside them pays no clock. */
  struct Stats {
    uint64_t lookups = 0, misses = 0, nanos = 0;
  };
  void countInto(Stats *stats)
  {
    stats_ = stats;
  }

  /**
   * What a load is charged for a set it makes of `defs` definitions from a schema of
   * `schemaBytes`: the set, its layout (the definitions, the schema made again, the name
   * index) and its table entries. Measured, with a margin, by test_scene_custom_hostile's
   * "test_set_charge".
   */
  static uint64_t setCost(int defs, uint64_t schemaBytes)
  {
    return kSetBase + uint64_t(defs) * kSetPerDef + 4 * schemaBytes;
  }
  static constexpr uint64_t kSetBase = 2048;
  static constexpr uint64_t kSetPerDef = sizeof(PropertyDef) + 512;
  /** fieldDefs' def of a field, made before any is picked, and dropped after. */
  static constexpr uint64_t kReadCostPerField = sizeof(PropertyDef) + 128;

private:
  /* Drops the entries whose set is gone. */
  void sweep();
  Result<DefSetPtr> readSet(const SchemaPtr &schema, BlockReader &in);
  /* The set `schema` reads into (null: none), and a sweep of gone schemas now and then. */
  void remember(const SchemaPtr &schema, const DefSetPtr &set);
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
  Stats *stats_ = nullptr;
  bool pointers_ = true;
};

/** The kind of RefCell a custom property's pointer keeps: as a block's own Optional
 * pointer (OptRef). */
inline constexpr RefKind kCellKind = RefKind::OptStrong;

/** One property's value: a value of its definition, or Undefined while it is unset. An
 * unset property reads as its definition's default, or as Undefined when the definition is
 * Optional. A kind that holds pointers keeps their cells beside it (Data::cells). */
struct Slot {
  /** Into the data's set. */
  const PropertyDef *def = nullptr;
  PropValue value;
};

/** The cells of a slot of a kind that holds pointers into blocks (holdsPointers), which are
 * the truth for which block each names (lib/ref_cells.h): for a list of pointers, one per
 * pointer into a block that the slot's value holds, made again at each write. */
using SlotCells = std::unique_ptr<RefCells>;
/** A copy of `cells`, or null. */
SlotCells copyCells(const SlotCells &cells);
/** The cells of a new, unset slot of `def`: null for a kind without pointers, none for a
 * list of pointers, and one null cell for a pointer, which is then the whole truth. */
SlotCells newCells(const PropertyDef &def);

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
  std::unique_ptr<UnreadFields> unread;
  /** By slot index, the cells of each slot whose kind holds pointers, null for the others;
   * null when the set has no such kind. Beside the slots, not in them, so a property of
   * another kind costs nothing for it (plan §8: 5 scalars under 512 bytes). */
  std::unique_ptr<std::vector<SlotCells>> cells;
  /** A list of pointers' live view, kept from one read to the next while the Library's
   * epoch doesn't move (a block deleted or brought back, a reference written: each moves it)
   * and its slot isn't written. Without it, each read of `xs[0]` or `xs.length` would check
   * the struct of every item. By slot index; null until a list is read. */
  struct LiveView {
    const Library *lib = nullptr;
    uint64_t epoch = 0;
    PropValue value;
  };
  mutable std::unique_ptr<std::vector<LiveView>> liveViews;

  /** The slot of the property named `name`, or null. */
  Slot *find(std::string_view name);
  bool hasUnread() const
  {
    return unread && unread->size() > 0;
  }
  /** A copy, the unread fields and the cells included. */
  Data *clone() const;

  /** `s`'s cells (a slot of this data), or null for a kind without pointers. */
  RefCells *cellsOf(const Slot &s) const;
  /** Makes the cells of the slots whose kind holds pointers, empty; `slots` are made. */
  void makeCells();
  /** Whether `s` is set: its value isn't Undefined; of a pointer, its cell isn't null. */
  bool isSet(const Slot &s) const;
  /** Sets `s`'s value (coerced by the definition; Undefined unsets) and its cells. Of a
   * pointer, only the cell, and `value` stays Undefined. */
  void put(Slot &s, const PropValue &v);
  /** The stored view of `s`: every link, also to a block that isn't Live; Undefined while
   * it is unset. */
  PropValue stored(const Slot &s) const;
  /** The live view treats a link as absent if its block isn't Live, or has another struct
   * than the definition's target. A list's live view is cached (`liveViews`). */
  PropValue live(const Library &lib, const Slot &s) const;
  /** A list's live view, made (live() keeps it). */
  PropValue liveOfList(const Library &lib, const Slot &s, const RefCells &c) const;
  /** Forgets the kept live views: the slots or their cells changed wholesale. */
  void forgetLiveViews() const
  {
    liveViews.reset();
  }
};

/** A slot an undo step holds while the property isn't on the block: a removed one, with the
 * cells of its pointers (Data::cells), which the step pins the blocks of. */
struct KeptSlot {
  litestl::util::string name;
  Kind kind = Kind::Bool;
  PropValue value;
  SlotCells cells;
};

/** The value an edit of its definition changed, before and after. */
struct EditedValue {
  PropValue was, now;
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
  /** The property whose definition another replaces in the target, in its place, and whose
   * value is carried over to it (carriedValue). One that can't be is unset, or with
   * `strict` fails the install with nothing changed. */
  std::string_view editedName;
  bool strict = false;
  /** Null, or for the record of an edit. Forward, it is set to the value before and after,
   * or to none when the edit leaves it alone. Backward, a value that is still `now` becomes
   * `was`. */
  std::optional<EditedValue> *edited = nullptr;
  bool forward = true;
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
/** A pointer's target, or a list of pointers' item target; null for other kinds. */
StructId pointerTarget(const PropertyDef &def);
/** Whether `def`'s pointer target is a struct `rt` registers: what `add` asks beyond
 * checkNewDef. A definition read from a file may name one that isn't (plan §5): it is kept,
 * and a write is refused until the struct is there. */
Status checkTarget(Runtime &rt, const PropertyDef &def, const char *who);
/** Whether `name` is a property's name: an identifier. */
Status checkName(std::string_view name, const char *who);
/** AlreadyExists when the block's unread fields (a newer build's) hold `name`: a property
 * of that name would take the newer build's field at the next load, and lose it. */
Status checkUnreadName(const Library &lib, BlockHandle block, std::string_view name, const char *who);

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


/** `def` renamed to `to`; its UI name follows when it was the one its name gave. */
PropertyDef renamedDef(const PropertyDef &def, std::string_view to);

/* The three edits of SetParts. A rename keeps the data a file gave the definition, with its
 * name rewritten; an added definition has none. */
void appendDef(SetParts &parts, const PropertyDef &def);
void removeAt(SetParts &parts, int i);
void renameAt(SetParts &parts, int i, std::string_view to);

/* An edit of a definition in place (edit.cc). */

/** Why a numeric input is refused for another kind. */
inline constexpr const char *kNumericOnly =
    "only for a numeric kind (INT, FLOAT, a vector, QUAT, MAT4, or a list of them)";
/** The most items `add` and `edit` give FLAGS: a script's number has no bit 63. */
inline constexpr int kMaxFlagsItems = 63;

/** DefEdit::clear, and the `clear` input of core.customProperty.edit. */
enum : uint32_t {
  kClearHardMin = 1,
  kClearHardMax = 2,
  kClearSoftMin = 4,
  kClearSoftMax = 8,
  kClearDefault = 16,
};

/** The parts an edit gives; those it doesn't stay. The numeric ones and the subtype are of
 * a list's items, as add's inputs. */
struct DefEdit {
  /** "" for the one its name gives. */
  std::optional<std::string> uiName;
  std::optional<std::string> description;
  std::optional<PropSubtype> subtype;
  std::optional<bool> optional;
  std::optional<double> hardMin, hardMax, softMin, softMax, step;
  std::optional<int64_t> precision;
  std::optional<UnitFamily> unit;
  std::optional<std::string> displayUnit;
  /** All keys, in order. An item whose key stays is the same item. */
  std::optional<std::vector<std::string>> items;
  /** A literal. */
  std::optional<std::string> defaultText;
  /** kClear bits. */
  uint32_t clear = 0;
};

/** A definition edited, and the def data to keep beside it as SetParts does: Undefined and
 * null when it has no part of a newer build's. */
struct EditedDef {
  PropertyDef def;
  PropValue data;
  std::shared_ptr<const NameTable> names;
};
/** The `i`-th definition of `parts` with `e` made to it. InvalidArgument, mostly
 * naming the command's input, for an edit that gives no valid definition. */
Result<EditedDef> editDef(Runtime &rt, const SetParts &parts, int i, const DefEdit &e);
void replaceAt(SetParts &parts, int i, EditedDef edited);
/** A value of `from` as one of `to`, of the same kind: numbers clamped to the range, and
 * Enum and Flags by key. An error for one `to` doesn't take. */
Result<PropValue> carriedValue(const PropertyDef &from, const PropertyDef &to, const PropValue &v);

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
