/* Custom properties: the kinds, the checks of a definition, and the shared sets. */
#include "coredcc/scene/custom/internal.h"

#include "coredcc/base/id.h"
#include "coredcc/base/name_table.h"
#include "coredcc/base/runtime.h"
#include "coredcc/base/text.h"
#include "coredcc/lib/payload_schema.h"
#include "coredcc/lib/read_fields.h"
#include "coredcc/props/def_data.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>

namespace coredcc::custom {

namespace {

constexpr KindInfo kKinds[kKindCount] = {
    {"coredcc.CustomBool", "BOOL", PropKind::Bool, PropKind::Collection},
    {"coredcc.CustomInt", "INT", PropKind::Int, PropKind::Collection},
    {"coredcc.CustomFloat", "FLOAT", PropKind::Float, PropKind::Collection},
    {"coredcc.CustomString", "STRING", PropKind::String, PropKind::Collection},
    {"coredcc.CustomVec2", "VEC2", PropKind::Vec2, PropKind::Collection},
    {"coredcc.CustomVec3", "VEC3", PropKind::Vec3, PropKind::Collection},
    {"coredcc.CustomVec4", "VEC4", PropKind::Vec4, PropKind::Collection},
    {"coredcc.CustomQuat", "QUAT", PropKind::Quat, PropKind::Collection},
    {"coredcc.CustomMat4", "MAT4", PropKind::Mat4, PropKind::Collection},
    {"coredcc.CustomEnum", "ENUM", PropKind::Enum, PropKind::Collection},
    {"coredcc.CustomFlags", "FLAGS", PropKind::Flags, PropKind::Collection},
    {"coredcc.CustomBytes", "BYTES", PropKind::Bytes, PropKind::Collection},
    {"coredcc.CustomBoolList", "LIST", PropKind::List, PropKind::Bool},
    {"coredcc.CustomIntList", "LIST", PropKind::List, PropKind::Int},
    {"coredcc.CustomFloatList", "LIST", PropKind::List, PropKind::Float},
    {"coredcc.CustomStringList", "LIST", PropKind::List, PropKind::String},
    {"coredcc.CustomVec2List", "LIST", PropKind::List, PropKind::Vec2},
    {"coredcc.CustomVec3List", "LIST", PropKind::List, PropKind::Vec3},
    {"coredcc.CustomVec4List", "LIST", PropKind::List, PropKind::Vec4},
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
  return h;
}

const PropValue &dataAt(const litestl::util::Vector<PropValue> &data, int i)
{
  static const PropValue kNone;
  return i < int(data.size()) ? data[i] : kNone;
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
  return info.why.ok() && info.def && !info.laterType && !info.namedEntry && kindOf(*info.def) &&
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
  const litestl::util::Vector<FieldDefInfo> infos = in.fieldDefs();
  /* The fields that become definitions, by index; a later one of a name replaces it. */
  litestl::util::Vector<int> picked;
  for (int i = 0; i < int(infos.size()); i++) {
    if (!takes(infos[i])) {
      continue;
    }
    for (int k = 0; k < int(picked.size()); k++) {
      if (infos[picked[k]].name == infos[i].name) {
        picked.remove_at(k);
        break;
      }
    }
    picked.append(i);
  }
  if (picked.size() == 0) {
    return DefSetPtr();
  }
  /* A set and its layout hold two defs per field: charged, as the slots are. */
  if (!in.charge(uint64_t(picked.size()) * 2 * sizeof(PropertyDef))) {
    return Status::error(StatusCode::OutOfRange, "custom properties: past the load's limit");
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
  const auto from = std::chrono::steady_clock::now();
  stats_.lookups++;
  Result<DefSetPtr> out = DefSetPtr();
  BySchema *seen = bySchema_.lookup_ptr(schema.get());
  DefSetPtr live;
  if (seen && seen->schema.lock() == schema && (seen->none || (live = seen->set.lock()))) {
    out = seen->none ? DefSetPtr() : std::move(live);
  } else {
    stats_.misses++;
    out = readSet(schema, in);
    if (out.ok()) {
      BySchema e{schema, *out, !*out};
      if (seen) {
        *seen = std::move(e);
      } else {
        bySchema_.add(schema.get(), std::move(e));
      }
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
  }
  stats_.nanos += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                               std::chrono::steady_clock::now() - from)
                               .count());
  return out;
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

Status checkSaveable(const Runtime &rt, const PropertyDef &def, const char *who)
{
  litestl::util::Vector<PropertyDef> one;
  one.append(def);
  Result<FieldLayout> layout = FieldLayout::make(rt, kCustomPropertiesType, std::move(one));
  if (layout.ok()) {
    return Status();
  }
  return Status::error(layout.status().code(),
                       (std::string(who) + ": " + layout.status().message()).c_str());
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
  if (i < int(parts.data.size())) {
    parts.data[i] = PropValue();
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
