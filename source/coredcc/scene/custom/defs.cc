/* Custom properties: the kinds, the checks of a definition, and the shared sets. */
#include "coredcc/scene/custom/internal.h"

#include "coredcc/base/id.h"
#include "coredcc/base/runtime.h"
#include "coredcc/base/text.h"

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

bool sameDefs(const DefSet &set, const litestl::util::Vector<PropertyDef> &defs)
{
  if (set.defs.size() != defs.size()) {
    return false;
  }
  for (int i = 0; i < int(defs.size()); i++) {
    if (!set.defs[i].sameAs(defs[i])) {
      return false;
    }
  }
  return true;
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
  for (int i = 0; i < int(defs.size()); i++) {
    if (std::string_view(defs[i].apiName().c_str(), size_t(defs[i].apiName().size())) ==
        name)
    {
      return i;
    }
  }
  return -1;
}

DefSetPtr DefSets::intern(litestl::util::Vector<PropertyDef> defs)
{
  if (defs.size() == 0) {
    return nullptr;
  }
  uint64_t h = uint64_t(defs.size());
  for (const PropertyDef &d : defs) {
    h = foldHash(h, defHash(d));
  }
  litestl::util::Vector<std::weak_ptr<const DefSet>> *bucket = byHash_.lookup_ptr(h);
  if (bucket) {
    for (int i = 0; i < int(bucket->size());) {
      if (DefSetPtr live = (*bucket)[i].lock()) {
        if (sameDefs(*live, defs)) {
          return live;
        }
        i++;
      } else {
        bucket->remove_at(i);
        entries_--;
      }
    }
  }
  auto made = std::make_shared<DefSet>();
  made->defs = std::move(defs);
  made->hash = h;
  if (!bucket) {
    byHash_.add(h, {});
    bucket = byHash_.lookup_ptr(h);
  }
  bucket->append(std::weak_ptr<const DefSet>(made));
  if (++entries_ >= sweepAt_) {
    sweep(); /* entries of sets that are gone, in other buckets */
  }
  return made;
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

DefSetPtr internSet(Library &lib, litestl::util::Vector<PropertyDef> defs)
{
  return lib.runtime().ext<DefSets>().intern(std::move(defs));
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
  if (const EnumMeta *m = def.enumMeta(); m && m->atRunTime) {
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
