/* Custom properties: the kinds, the checks of a definition, and the shared sets. */
#include "coredcc/scene/custom/internal.h"

#include "coredcc/api/struct.h"
#include "coredcc/base/id.h"
#include "coredcc/base/name_table.h"
#include "coredcc/base/runtime.h"
#include "coredcc/base/text.h"
#include "coredcc/lib/payload_migrators.h"
#include "coredcc/lib/registry.h"
#include "coredcc/lib/payload_schema.h"
#include "coredcc/lib/read_fields.h"
#include "coredcc/props/def_data.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <unordered_map>

namespace coredcc::custom {

namespace {

constexpr PropKind kNone = PropKind::Collection;
constexpr KindInfo kKinds[kKindCount] = {
    {"coredcc.CustomBool", "BOOL", PropKind::Bool, kNone, nullptr},
    {"coredcc.CustomInt", "INT", PropKind::Int, kNone, nullptr},
    {"coredcc.CustomFloat", "FLOAT", PropKind::Float, kNone, nullptr},
    {"coredcc.CustomString", "STRING", PropKind::String, kNone, nullptr},
    {"coredcc.CustomVec2", "VEC2", PropKind::Vec2, kNone, nullptr},
    {"coredcc.CustomVec3", "VEC3", PropKind::Vec3, kNone, nullptr},
    {"coredcc.CustomVec4", "VEC4", PropKind::Vec4, kNone, nullptr},
    {"coredcc.CustomQuat", "QUAT", PropKind::Quat, kNone, nullptr},
    {"coredcc.CustomMat4", "MAT4", PropKind::Mat4, kNone, nullptr},
    {"coredcc.CustomEnum", "ENUM", PropKind::Enum, kNone, nullptr},
    {"coredcc.CustomFlags", "FLAGS", PropKind::Flags, kNone, nullptr},
    {"coredcc.CustomBytes", "BYTES", PropKind::Bytes, kNone, nullptr},
    {"coredcc.CustomBoolList", "LIST", PropKind::List, PropKind::Bool, "BOOL"},
    {"coredcc.CustomIntList", "LIST", PropKind::List, PropKind::Int, "INT"},
    {"coredcc.CustomFloatList", "LIST", PropKind::List, PropKind::Float, "FLOAT"},
    {"coredcc.CustomStringList", "LIST", PropKind::List, PropKind::String, "STRING"},
    {"coredcc.CustomVec2List", "LIST", PropKind::List, PropKind::Vec2, "VEC2"},
    {"coredcc.CustomVec3List", "LIST", PropKind::List, PropKind::Vec3, "VEC3"},
    {"coredcc.CustomVec4List", "LIST", PropKind::List, PropKind::Vec4, "VEC4"},
    {"coredcc.CustomPointerList", "LIST", PropKind::List, PropKind::Pointer, "POINTER"},
    {"coredcc.CustomPointer", "POINTER", PropKind::Pointer, kNone, nullptr},
};

uint64_t textHash(uint64_t h, const litestl::util::string &s)
{
  return foldHash(h, detail::fnv1a64(std::string_view(s.c_str(), size_t(s.size()))));
}

uint64_t doubleBits(double d)
{
  uint64_t bits;
  memcpy(&bits, &d, sizeof(bits));
  return bits;
}

/* A hash of what sameAs compares, or enough of it: equal defs hash alike. */
uint64_t defHash(const PropertyDef &d)
{
  uint64_t h = foldHash(uint64_t(d.kind()), uint64_t(d.subtype()));
  h = textHash(h, d.apiName());
  h = textHash(h, d.uiName());
  h = textHash(h, d.description());
  h = foldHash(h, uint64_t(d.access()));
  h = foldHash(h, d.defaultValue().computeHash());
  if (const NumericMeta *m = d.numeric()) {
    for (double x : {m->hardMin, m->hardMax, m->softMin, m->softMax, m->step}) {
      h = foldHash(h, doubleBits(x));
    }
    h = foldHash(h, uint64_t(m->unit));
  }
  if (const EnumMeta *m = d.enumMeta()) {
    for (const EnumItem &item : m->items) {
      h = foldHash(textHash(h, item.key), uint64_t(item.value));
    }
  }
  if (const ListMeta *m = d.listMeta(); m && m->item) {
    h = foldHash(h, defHash(*m->item));
  }
  if (const TargetMeta *t = d.target()) {
    h = foldHash(h, t->target.value);
  }
  return h;
}

const PropValue &dataAt(const litestl::util::Vector<PropValue> &data, int i)
{
  static const PropValue kAbsent{};
  return i < int(data.size()) ? data[i] : kAbsent;
}

bool sameParts(const DefSet &set, const SetParts &parts)
{
  if (set.size() != int(parts.defs.size())) {
    return false;
  }
  for (int i = 0; i < set.size(); i++) {
    if (!set.def(i).sameAs(parts.defs[i]) || !(dataAt(set.data, i) == dataAt(parts.data, i))) {
      return false;
    }
  }
  return true;
}

/* Whether a field's def is one custom properties take, as `add` would. */
bool takes(const FieldDefInfo &info)
{
  return info.why.ok() && info.def && !info.isLaterType && !info.isNamedEntry && kindOf(*info.def) &&
         checkNewDef(nullptr, *info.def, "custom properties").ok();
}

} // namespace

const KindInfo &kindInfo(Kind k)
{
  return kKinds[int(k)];
}

std::optional<Kind> kindOf(const PropertyDef &def)
{
  const ListMeta *list = def.listMeta();
  const PropKind item = list && list->item ? list->item->kind() : PropKind::Collection;
  for (int i = 0; i < kKindCount; i++) {
    if (kKinds[i].prop == def.kind() && kKinds[i].item == item) {
      return Kind(i);
    }
  }
  return std::nullopt;
}

bool holdsPointers(Kind k)
{
  return kKinds[int(k)].prop == PropKind::Pointer || kKinds[int(k)].item == PropKind::Pointer;
}

int64_t kindKey(Kind k)
{
  return k == Kind::Pointer                     ? kPointerKindKey
         : kKinds[int(k)].prop == PropKind::List ? kListKindKey
                                                 : int64_t(k);
}

std::optional<Kind> kindOfKeys(int64_t kind, int64_t itemKind)
{
  if (kind == kListKindKey) {
    const int64_t lists = int64_t(Kind::PointerList) - int64_t(Kind::BoolList) + 1;
    return itemKind >= 0 && itemKind < lists ? std::optional<Kind>(Kind(int(Kind::BoolList) + itemKind))
                                             : std::nullopt;
  }
  if (kind == kPointerKindKey && itemKind < 0) {
    return Kind::Pointer;
  }
  if (itemKind >= 0 || kind < 0 || kind >= kListKindKey) {
    return std::nullopt;
  }
  return Kind(kind);
}

StructId pointerTarget(const PropertyDef &def)
{
  const ListMeta *list = def.listMeta();
  const PropertyDef &holder = list && list->item ? *list->item : def;
  const TargetMeta *t = holder.kind() == PropKind::Pointer ? holder.target() : nullptr;
  return t ? t->target : StructId();
}

static bool isBlockStruct(Runtime &rt, StructId target)
{
  const ApiRegistry &api = rt.ext<ApiRegistry>();
  bool found = false;
  rt.ext<BlockTypeRegistry>().forEach([&](const BlockTypeRegistry::Entry &e) {
    found = found || (e.info.dataStruct && api.isA(e.info.dataStruct, target));
  });
  return found;
}

Status checkTarget(Runtime &rt, const PropertyDef &def, const char *who)
{
  const std::optional<Kind> kind = kindOf(def);
  if (!kind || !holdsPointers(*kind)) {
    return Status();
  }
  const StructId target = pointerTarget(def);
  if (!rt.ext<ApiRegistry>().find(target)) {
    return Status::error(StatusCode::NotFound,
                         (std::string(who) + ": '" + def.apiName().c_str() +
                          "': its target struct isn't registered")
                             .c_str());
  }
  if (!isBlockStruct(rt, target)) {
    return Status::error(StatusCode::InvalidArgument,
                         (std::string(who) + ": '" + def.apiName().c_str() +
                          "': a custom pointer names a block, and no block type's struct is, or "
                          "inherits from, its target struct")
                             .c_str());
  }
  return Status();
}

int DefSet::indexOf(std::string_view name) const
{
  return layout.indexOf(name);
}

SetParts DefSet::parts() const
{
  SetParts p;
  p.defs.reserve_exact(size_t(size()));
  for (int i = 0; i < size(); i++) {
    p.defs.append(def(i));
  }
  p.data = data;
  p.names = names;
  return p;
}

Result<DefSetPtr> DefSets::intern(SetParts parts)
{
  if (parts.defs.size() == 0) {
    return DefSetPtr();
  }
  bool anyData = false;
  for (const PropValue &v : parts.data) {
    anyData = anyData || !v.isUndefined();
  }
  if (!anyData) {
    parts.data.clear();
    parts.names.reset();
  }
  uint64_t h = uint64_t(parts.defs.size());
  for (int i = 0; i < int(parts.defs.size()); i++) {
    h = foldHash(h, defHash(parts.defs[i]));
    h = foldHash(h, dataAt(parts.data, i).computeHash());
  }
  litestl::util::Vector<std::weak_ptr<const DefSet>> *bucket = byHash_.lookup_ptr(h);
  if (bucket) {
    for (int i = 0; i < int(bucket->size());) {
      if (DefSetPtr live = (*bucket)[i].lock()) {
        if (sameParts(*live, parts)) {
          return live;
        }
        i++;
      } else {
        bucket->remove_at(i);
        entries_--;
      }
    }
  }
  /* The definitions move into the layout, which holds them for the set. */
  Result<FieldLayout> layout =
      FieldLayout::make(*rt_,
                        kCustomPropertiesType,
                        std::move(parts.defs),
                        std::span<const PropValue>(parts.data.data(), size_t(parts.data.size())),
                        parts.names.get());
  if (!layout.ok()) {
    return Status::error(layout.status().code(),
                         (std::string("custom properties: ") + layout.status().message()).c_str());
  }
  auto made = std::make_shared<DefSet>();
  made->layout = std::move(layout).value();
  made->data = std::move(parts.data);
  made->names = std::move(parts.names);
  made->hash = h;
  bucket = byHash_.lookup_ptr(h); /* make() may not touch the map, but stay safe */
  if (!bucket) {
    byHash_.add(h, {});
    bucket = byHash_.lookup_ptr(h);
  }
  bucket->append(std::weak_ptr<const DefSet>(made));
  if (++entries_ >= sweepAt_) {
    sweep(); /* entries of sets that are gone, in other buckets */
  }
  return DefSetPtr(std::move(made));
}

Result<DefSetPtr> DefSets::readSet(const SchemaPtr &schema, BlockReader &in)
{
  const auto pastLimit = []() {
    return Status::error(StatusCode::OutOfRange, "custom properties: past the load's limit");
  };
  const litestl::io::RecordType &type = schema->type();
  uint64_t metaBytes = 0;
  for (int i = 0; i < type.fieldCount(); i++) {
    metaBytes += uint64_t(type.field(i).meta().size());
  }
  /* fieldDefs makes a def per field before any is picked: charged first. */
  if (!in.charge(uint64_t(type.fieldCount()) * kReadCostPerField + 2 * metaBytes)) {
    return pastLimit();
  }
  const litestl::util::Vector<FieldDefInfo> infos = in.fieldDefs();
  /* The fields that become definitions, by index; a later one of a name replaces it (its
   * place becomes -1), found by name, not by a scan. */
  litestl::util::Vector<int> picked;
  std::unordered_map<std::string_view, int> byName;
  for (int i = 0; i < int(infos.size()); i++) {
    if (!takes(infos[i]) || (!pointers_ && holdsPointers(*kindOf(*infos[i].def)))) {
      continue;
    }
    const std::string_view name(infos[i].name.c_str(), size_t(infos[i].name.size()));
    if (auto seen = byName.find(name); seen != byName.end()) {
      picked[seen->second] = -1;
    }
    byName[name] = int(picked.size());
    picked.append(i);
  }
  litestl::util::Vector<int> kept;
  for (int i : picked) {
    if (i >= 0) {
      kept.append(i);
    }
  }
  picked = std::move(kept);
  if (picked.size() == 0) {
    return DefSetPtr();
  }
  /* What the set will hold: charged before it is made. */
  if (!in.charge(setCost(int(picked.size()), uint64_t(schema->bytes().size())))) {
    return pastLimit();
  }
  SetParts parts;
  auto names = std::make_shared<NameTable>();
  for (int i : picked) {
    parts.defs.append(*infos[i].def);
    PropValue data;
    if (infos[i].ignored) {
      /* Parts of a newer build's: the value as read, to write back. */
      Result<PropValue> v = defValueFromBytes(schema->type().field(i).meta(), *rt_, names.get());
      if (!v.ok()) {
        return v.status();
      }
      data = std::move(v).value();
    }
    parts.data.append(std::move(data));
  }
  if (names->bytes() > 0) {
    parts.names = std::move(names);
  }
  return intern(std::move(parts));
}

Result<DefSetPtr> DefSets::forSchema(const SchemaPtr &schema, BlockReader &in)
{
  std::chrono::steady_clock::time_point from;
  if (stats_) {
    from = std::chrono::steady_clock::now();
    stats_->lookups++;
  }
  Result<DefSetPtr> out = DefSetPtr();
  BySchema *seen = bySchema_.lookup_ptr(schema.get());
  DefSetPtr live;
  if (seen && seen->schema.lock() == schema && (seen->none || (live = seen->set.lock()))) {
    out = seen->none ? DefSetPtr() : std::move(live);
  } else {
    if (stats_) {
      stats_->misses++;
    }
    out = readSet(schema, in);
    if (out.ok()) {
      remember(schema, *out);
    }
  }
  if (stats_) {
    stats_->nanos += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                  std::chrono::steady_clock::now() - from)
                                  .count());
  }
  return out;
}

void DefSets::wrote(const DefSetPtr &set)
{
  const SchemaPtr &schema = set->layout.schema();
  const BySchema *seen = bySchema_.lookup_ptr(schema.get());
  if (!seen || seen->schema.lock() != schema) {
    remember(schema, set);
  }
}

void DefSets::remember(const SchemaPtr &schema, const DefSetPtr &set)
{
  bySchema_.add_overwrite(schema.get(), BySchema{schema, set, !set});
  if (int(bySchema_.size()) >= schemaSweepAt_) {
    litestl::util::Vector<const void *> gone;
    for (const void *const &key : bySchema_.keys()) {
      if (bySchema_.lookup_ptr(key)->schema.expired()) {
        gone.append(key);
      }
    }
    for (const void *key : gone) {
      bySchema_.remove(key);
    }
    schemaSweepAt_ = std::max(64, 2 * int(bySchema_.size()));
  }
}

const FieldLayout &DefSets::emptyLayout()
{
  if (!empty_) {
    Result<FieldLayout> made =
        FieldLayout::make(*rt_, kCustomPropertiesType, litestl::util::Vector<PropertyDef>());
    CDCC_CHECK(made.ok(), "custom properties: a layout of no fields");
    empty_ = std::move(made).value();
  }
  return *empty_;
}

void DefSets::sweep()
{
  litestl::util::Vector<uint64_t> hashes, empty;
  for (const uint64_t &hash : byHash_.keys()) {
    hashes.append(hash);
  }
  entries_ = 0;
  for (uint64_t hash : hashes) {
    litestl::util::Vector<std::weak_ptr<const DefSet>> &bucket = *byHash_.lookup_ptr(hash);
    for (int i = 0; i < int(bucket.size());) {
      if (bucket[i].expired()) {
        bucket.remove_at(i);
      } else {
        i++;
      }
    }
    entries_ += int(bucket.size());
    if (bucket.size() == 0) {
      empty.append(hash);
    }
  }
  for (uint64_t hash : empty) {
    byHash_.remove(hash);
  }
  sweepAt_ = entries_ * 2 > 64 ? entries_ * 2 : 64;
}

int DefSets::liveCount()
{
  sweep();
  return entries_;
}

Result<DefSetPtr> internSet(Library &lib, SetParts parts)
{
  return lib.runtime().ext<DefSets>().intern(std::move(parts));
}


Status checkName(std::string_view name, const char *who)
{
  if (isIdentifier(name)) {
    return Status();
  }
  return Status::error(StatusCode::InvalidArgument,
                       (std::string(who) + ": a custom property's name is an identifier, not '" +
                        std::string(name) + "'")
                           .c_str());
}

Status checkNewDef(const DefSet *set, const PropertyDef &def, const char *who)
{
  const std::string name = def.apiName().c_str();
  const auto fail = [&](StatusCode code, const std::string &why) {
    return Status::error(code, (std::string(who) + ": '" + name + "': " + why).c_str());
  };
  CDCC_TRY(checkName(name, who));
  if (!kindOf(def)) {
    const ListMeta *list = def.listMeta();
    const std::string kind =
        list && list->item ? std::string("a List of ") + propKindName(list->item->kind())
                           : std::string("a ") + propKindName(def.kind());
    return fail(StatusCode::Unsupported, "a custom property can't be " + kind);
  }
  if (def.isDynamic() || def.isFromContext()) {
    return fail(StatusCode::InvalidArgument,
                "a custom property's definition has no dynamic hook and no fromContext");
  }
  if (def.hasAccess(PropAccess::ReadOnly) || def.hasAccess(PropAccess::NoUndo)) {
    return fail(StatusCode::InvalidArgument, "a custom property can't be ReadOnly or NoUndo");
  }
  if (def.hasItemsAtRunTime()) {
    return fail(StatusCode::InvalidArgument, "a custom property's definition has its items");
  }
  if (holdsPointers(*kindOf(def)) && !pointerTarget(def)) {
    return fail(StatusCode::InvalidArgument, "a custom property's pointer names its target struct");
  }
  if (def.kind() == PropKind::Pointer && !def.isOptional()) {
    return fail(StatusCode::InvalidArgument, "a custom property's pointer is Optional");
  }
  if (Status s = def.validate(DefUse::Any); !s.ok()) {
    return Status::error(s.code(), (std::string(who) + ": " + s.message()).c_str());
  }
  if (set && set->indexOf(name) >= 0) {
    return fail(StatusCode::AlreadyExists, "the block has a custom property of that name");
  }
  return Status();
}

void appendDef(SetParts &parts, const PropertyDef &def)
{
  parts.defs.append(def);
  if (parts.data.size() > 0) {
    parts.data.append(PropValue());
  }
}

void removeAt(SetParts &parts, int i)
{
  parts.defs.remove_at(i);
  if (i < int(parts.data.size())) {
    parts.data.remove_at(i);
  }
}

void renameAt(SetParts &parts, int i, std::string_view to)
{
  parts.defs[i] = renamedDef(parts.defs[i], to);
  if (i >= int(parts.data.size()) || parts.data[i].isUndefined()) {
    return;
  }
  /* A rename doesn't change what the definition means: a newer build's parts stay, with the
   * name rewritten, and the UI name as the def's (a missing one means the name itself). */
  PropValue &data = parts.data[i];
  const litestl::util::string &ui = parts.defs[i].uiName();
  Status s = fieldedit::setField(data, "name", PropValue::ofString(std::string(to).c_str()));
  if (s.ok() && (data.field("uiName") || std::string_view(ui.c_str()) != to)) {
    s = fieldedit::setField(data, "uiName", PropValue::ofString(ui.c_str()));
  }
  if (!s.ok()) {
    data = PropValue();
  }
}

PropertyDef renamedDef(const PropertyDef &def, std::string_view to)
{
  PropertyDef out = def;
  const bool derived =
      strcmp(out.uiName().c_str(), uiNameFromApiName(def.apiName().c_str()).c_str()) == 0;
  out.apiName(to);
  if (derived) {
    out.uiName(""); /* derived from the new name */
  }
  return out;
}

} // namespace coredcc::custom
