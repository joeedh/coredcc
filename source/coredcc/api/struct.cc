#include "coredcc/api/struct.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/base/kit.h"
#include "coredcc/base/text.h"

#include <cstring>
#include <string>

namespace coredcc {

bool ApiMember::readOnly() const
{
  if (def_.hasAccess(PropAccess::ReadOnly)) {
    return true;
  }
  switch (kind()) {
  case MemberKind::Value:
    return !value_.set;
  case MemberKind::Pointer:
    return !pointer_.set;
  case MemberKind::Collection:
    return true;
  }
  return true;
}

ApiStruct::ApiStruct(std::string_view name)
    : id_(StructId::of(name)), name_(lsString(name)),
      uiName_(lsString(uiNameFromApiName(name)))
{
}

ApiStruct &ApiStruct::uiName(std::string_view s)
{
  uiName_ = lsString(s);
  return *this;
}

ApiStruct &ApiStruct::description(std::string_view s)
{
  description_ = lsString(s);
  return *this;
}

ApiStruct &ApiStruct::parent(StructId parent)
{
  parent_ = parent;
  return *this;
}

ApiMember &ApiStruct::add(PropertyDef def, ValueAccessor accessor)
{
  CDCC_CHECK(def.kind() != PropKind::Pointer && def.kind() != PropKind::Collection,
             "add takes value members; use addPointer or addCollection");
  ApiMember m(std::move(def));
  m.value_ = std::move(accessor);
  members_.append(std::move(m));
  return members_.last();
}

ApiMember &ApiStruct::addPointer(PropertyDef def, PointerAccessor accessor)
{
  CDCC_CHECK(def.kind() == PropKind::Pointer, "addPointer takes a pointerProp def");
  if (!accessor.target && def.target()->target && !accessor.refine) {
    accessor.target = def.target()->target;
  }
  ApiMember m(std::move(def));
  m.pointer_ = std::move(accessor);
  members_.append(std::move(m));
  return members_.last();
}

ApiMember &ApiStruct::addCollection(PropertyDef def, CollectionAccessor accessor)
{
  CDCC_CHECK(def.kind() == PropKind::Collection,
             "addCollection takes a collectionProp def");
  if (!accessor.itemStruct) {
    accessor.itemStruct = def.target()->target;
  }
  ApiMember m(std::move(def));
  m.collection_ = std::move(accessor);
  members_.append(std::move(m));
  return members_.last();
}

const ApiMember *ApiStruct::findOwn(std::string_view name) const
{
  for (const ApiMember &m : members_) {
    if (name == m.name()) {
      return &m;
    }
  }
  return nullptr;
}

/* ---- registry ---- */

namespace {

/* What member `m` of `st` must keep of `base`, the member of the same name in a struct it
 * inherits from: its kind, its target or a subtype of it, and Optional. Otherwise a
 * path through the parent's name would mean two things. */
Status checkOverride(const ApiRegistry &reg,
                     const ApiStruct &st,
                     const ApiMember &m,
                     const ApiMember &base)
{
  const PropertyDef &a = m.def();
  const PropertyDef &b = base.def();
  const char *why = nullptr;
  if (a.kind() != b.kind()) {
    why = "is of another kind";
  } else if (a.isOptional() != b.isOptional()) {
    why = b.isOptional() ? "isn't Optional, as that one is"
                         : "is Optional, and that one isn't";
  } else if (a.target() && b.target() && b.target()->target &&
             !(a.target()->target && reg.isA(a.target()->target, b.target()->target)))
  {
    why = "has a target that isn't that one's or a subtype of it";
  }
  return why ? Status::error(StatusCode::InvalidArgument,
                             ("struct '" + std::string(st.name().c_str()) +
                              "': member '" + m.name() +
                              "' overrides an inherited one, and " + why)
                                 .c_str())
             : Status();
}

} // namespace

ApiRegistry::ApiRegistry(Runtime *rt) : rt_(*rt)
{
  rt->ext<StructHierarchy>().isA = [this](StructId type, StructId base) {
    return isA(type, base);
  };
}

ApiRegistry::~ApiRegistry()
{
  /* The hierarchy was made first, so it is destroyed after this. */
  if (StructHierarchy *h = rt_.findExt<StructHierarchy>()) {
    h->isA = nullptr;
  }
  for (ApiStruct *s : structs_) {
    litestl::alloc::Delete(s);
  }
  for (ApiStruct *s : retired_) {
    litestl::alloc::Delete(s);
  }
}

Status ApiRegistry::checkMembers(const ApiStruct &st)
{
  const std::string sname = st.name().c_str();
  auto fail = [&sname](const std::string &why) {
    return Status::error(StatusCode::InvalidArgument,
                         ("struct '" + sname + "': " + why).c_str());
  };
  for (int i = 0; i < st.memberCount(); i++) {
    const ApiMember &m = st.member(i);
    const std::string mname = m.name();
    CDCC_TRY(m.def().validate());
    for (int j = 0; j < i; j++) {
      if (mname == st.member(j).name()) {
        return fail("member '" + mname + "' is defined twice");
      }
    }
    if (mname == "length" || mname == "active") {
      /* They would shadow the collection pseudo-members on paths. */
      return fail("'" + mname + "' is reserved for collections");
    }
    switch (m.kind()) {
    case MemberKind::Value:
      if (!m.value().get) {
        return fail("member '" + mname + "' has no getter");
      }
      if (m.value().set && m.def().holdsPointer() && !m.value().getStored) {
        /* What keeps them has cells, and links that `get` can't show (bag_refs.h). */
        return fail("member '" + mname +
                    "' holds pointers in a list or struct: a settable one needs a getStored");
      }
      break;
    case MemberKind::Pointer:
      if (!m.pointer().get) {
        return fail("pointer '" + mname + "' has no getter");
      }
      if (m.pointer().cell && !m.def().isOptional()) {
        /* A weak cell reads empty once its target is deleted. */
        return fail("pointer '" + mname + "' has a cell, so it must be Optional");
      }
      if (m.pointer().anyBlock) {
        if (m.pointer().target || m.pointer().refine || m.pointer().candidates.size() > 0 ||
            m.pointer().address)
        {
          return fail("pointer '" + mname +
                      "' points to any block: it has no target, refine, candidates or "
                      "address");
        }
        break;
      }
      if (!m.pointer().target &&
          (!m.pointer().refine || m.pointer().candidates.size() == 0))
      {
        return fail("pointer '" + mname +
                    "' needs a static target, or a refine with declared candidates");
      }
      break;
    case MemberKind::Collection: {
      const CollectionAccessor &c = m.collection();
      if (!c.length || !c.at || !(c.lookup || c.find) || !c.keyOf) {
        return fail("collection '" + mname +
                    "' needs length, at, lookup (or find) and keyOf");
      }
      if (!c.itemStruct) {
        return fail("collection '" + mname + "' has no item struct");
      }
      break;
    }
    }
  }
  return Status();
}

Result<const ApiStruct *> ApiRegistry::add(ApiStruct st)
{
  const std::string sname = st.name().c_str();
  CDCC_TRY(rt_.kits().checkOwner(kExtName, sname));
  Result<StructId> id = rt_.registerId<IdDomain::Struct>(sname);
  if (!id.ok()) {
    return id.status();
  }
  if (byId_.lookup_ptr(id->value)) {
    return Status::error(StatusCode::AlreadyExists,
                         ("struct '" + sname + "' is already registered").c_str());
  }
  CDCC_TRY(checkMembers(st));
  CDCC_TRY(checkOverrides(st, awaited_.lookup_ptr(st.id().value) != nullptr));
  ApiStruct *stored = litestl::alloc::New<ApiStruct>("coredcc::ApiStruct", std::move(st));
  structs_.append(stored);
  byId_.add(id->value, stored);
  if (stored->parentId() && !find(stored->parentId())) {
    awaited_.add_overwrite(stored->parentId().value, true);
  }
  changes_++;
  rt_.kits().recordOwner(kExtName, sname);
  return static_cast<const ApiStruct *>(stored);
}

Status
ApiRegistry::checkChange(StructId id, std::string_view name, const char *what) const
{
  const std::string call =
      "ApiRegistry::" + std::string(what) + "(" + std::string(name) + ")";
  const ApiStruct *st = find(id);
  if (!st || (!name.empty() && name != st->name().c_str())) {
    return Status::error(StatusCode::NotFound, (call + ": no such struct").c_str());
  }
  const std::string sname = st->name().c_str();
  CDCC_TRY(rt_.kits().checkChange(kExtName, sname, call));
  CDCC_TRY(rt_.busyIfEvaluating(call.c_str()));
  return rt_.blockLatch()
             ? Status::error(StatusCode::Busy, (call + ": a command is running").c_str())
             : Status();
}

void ApiRegistry::retire(ApiStruct *old)
{
  retired_.append(old);
  changes_++;
  if (ChangeBus *bus = rt_.findExt<ChangeBus>()) {
    bus->bumpEpoch();
  }
}

Status ApiRegistry::checkReplace(const ApiStruct &st) const
{
  CDCC_TRY(checkChange(st.id(), st.name().c_str(), "replace"));
  if (find(st.id())->parentId() != st.parentId()) {
    return Status::error(StatusCode::InvalidArgument,
                         ("struct '" + std::string(st.name().c_str()) +
                          "': the one it would replace has another parent")
                             .c_str());
  }
  CDCC_TRY(checkMembers(st));
  return checkOverrides(st, true);
}

Result<const ApiStruct *> ApiRegistry::replace(ApiStruct st)
{
  CDCC_TRY(checkReplace(st));
  ApiStruct *old = *byId_.lookup_ptr(st.id().value);
  ApiStruct *stored = litestl::alloc::New<ApiStruct>("coredcc::ApiStruct", std::move(st));
  for (ApiStruct *&s : structs_) {
    s = s == old ? stored : s;
  }
  byId_.add_overwrite(stored->id().value, stored);
  retire(old);
  return static_cast<const ApiStruct *>(stored);
}

Status ApiRegistry::checkRemove(StructId id) const
{
  CDCC_TRY(checkChange(id, "", "remove"));
  const std::string name = find(id)->name().c_str();
  for (const ApiStruct *s : structs_) {
    if (s->parentId() == id) {
      return Status::error(StatusCode::FailedPrecondition,
                           ("struct '" + name + "' is the parent of '" +
                            s->name().c_str() + "': remove that one first")
                               .c_str());
    }
  }
  for (const auto &pair : owners_) {
    if (pair.value.type == id) {
      return Status::error(StatusCode::FailedPrecondition,
                           ("struct '" + name + "' is that of a runtime owner").c_str());
    }
  }
  return Status();
}

Status ApiRegistry::remove(StructId id)
{
  CDCC_TRY(checkRemove(id));
  ApiStruct *old = *byId_.lookup_ptr(id.value);
  for (int i = 0; i < int(structs_.size()); i++) {
    if (structs_[i] == old) {
      structs_.remove_at(i);
      break;
    }
  }
  byId_.remove(id.value);
  rt_.kits().releaseOwner(kExtName, old->name().c_str());
  retire(old);
  return Status();
}

const ApiMember *ApiRegistry::inherited(const ApiStruct &st, std::string_view name) const
{
  return st.parentId() ? findMember(st.parentId(), name) : nullptr;
}

Status ApiRegistry::checkOverrides(const ApiStruct &st, bool below) const
{
  for (int i = 0; i < st.memberCount(); i++) {
    if (const ApiMember *base = inherited(st, st.member(i).name())) {
      CDCC_TRY(checkOverride(*this, st, st.member(i), *base));
    }
  }
  if (!below) {
    return Status();
  }
  /* The members of each struct that inherits from it, against `st`'s and those above. */
  for (const ApiStruct *child : structs_) {
    bool inherits = false;
    const ApiStruct *s = child;
    for (int depth = 0; depth < 64 && s && !inherits; depth++) {
      inherits = s->parentId() == st.id();
      s = find(s->parentId());
    }
    for (int i = 0; inherits && i < child->memberCount(); i++) {
      const ApiMember &m = child->member(i);
      const ApiMember *base = st.findOwn(m.name());
      base = base ? base : inherited(st, m.name());
      if (base) {
        CDCC_TRY(checkOverride(*this, *child, m, *base));
      }
    }
  }
  return Status();
}

const ApiStruct *ApiRegistry::find(StructId id) const
{
  ApiStruct *const *s = byId_.lookup_ptr(id.value);
  return s ? *s : nullptr;
}

const ApiMember *ApiRegistry::findMember(StructId type, std::string_view name) const
{
  /* Bounded, in case of a parent cycle. */
  for (int depth = 0; depth < 64 && type; depth++) {
    const ApiStruct *s = find(type);
    if (!s) {
      return nullptr;
    }
    if (const ApiMember *m = s->findOwn(name)) {
      return m;
    }
    type = s->parentId();
  }
  return nullptr;
}

bool ApiRegistry::isA(StructId type, StructId base) const
{
  for (int depth = 0; depth < 64 && type; depth++) {
    if (type == base) {
      return true;
    }
    const ApiStruct *s = find(type);
    type = s ? s->parentId() : StructId();
  }
  return false;
}

Status ApiRegistry::unknownMember(StructId type, std::string_view name) const
{
  const ApiStruct *s = find(type);
  Status err = Status::error(StatusCode::NotFound,
                             ("no member '" + std::string(name) + "' in " +
                              (s ? s->name().c_str() : "an unregistered struct"))
                                 .c_str());
  Suggester sg(name);
  for (int depth = 0; depth < 64 && s; depth++) {
    for (int i = 0; i < s->memberCount(); i++) {
      sg.consider(s->member(i).name());
    }
    s = find(s->parentId());
  }
  sg.addTo(err);
  return err;
}

Result<OwnerKey> ApiRegistry::addRuntimeOwner(std::string_view name,
                                              StructId type,
                                              litestl::util::function<void *()> data)
{
  Result<TypeId> id =
      rt_.registerId<IdDomain::Type>(kOwnerNamePrefix + std::string(name));
  if (!id.ok()) {
    return id.status();
  }
  if (owners_.lookup_ptr(id->value)) {
    return Status::error(
        StatusCode::AlreadyExists,
        ("runtime owner '" + std::string(name) + "' is registered").c_str());
  }
  owners_.add(id->value, Owner{type, std::move(data)});
  return OwnerKey::ofRuntime(id->value);
}

PointerRef ApiRegistry::runtimeOwner(const OwnerKey &owner) const
{
  if (owner.kind != OwnerKey::Kind::Runtime) {
    return PointerRef();
  }
  const Owner *o = owners_.lookup_ptr(owner.nameHash);
  if (!o) {
    return PointerRef();
  }
  return PointerRef{o->data(), o->type, owner};
}

PointerRef ApiRegistry::runtimeOwner(std::string_view name) const
{
  return runtimeOwner(
      OwnerKey::ofRuntime(TypeId::of(kOwnerNamePrefix + std::string(name)).value));
}

namespace {

/* A collection's activeMember must be a settable pointer to its items, in the same
 * struct. */
Status validateActive(const ApiRegistry &reg, const ApiStruct &st, const ApiMember &list)
{
  const CollectionAccessor &c = list.collection();
  if (c.activeMember.size() == 0) {
    return Status();
  }
  const ApiMember *m = reg.findMember(st.id(), c.activeMember.c_str());
  const char *why = nullptr;
  if (!c.active) {
    why = "without `active`";
  } else if (!m || !m->pointer().set) {
    why = "which isn't a settable pointer of the struct";
  } else {
    const StructId target = m->pointer().target;
    bool fits =
        target && (reg.isA(c.itemStruct, target) || reg.isA(target, c.itemStruct));
    for (StructId t : m->pointer().candidates) {
      fits = fits || reg.isA(t, c.itemStruct);
    }
    why = fits ? nullptr : "which points to another struct";
  }
  return why ? Status::error(StatusCode::InvalidArgument,
                             ("struct '" + std::string(st.name().c_str()) +
                              "': collection '" + list.name() +
                              "' has the activeMember '" + c.activeMember.c_str() +
                              "', " + why)
                                 .c_str())
             : Status();
}

} // namespace

Status ApiRegistry::validate() const
{
  if (int(byId_.size()) != int(structs_.size())) {
    return Status::error(StatusCode::Internal, "ApiRegistry: index and list differ");
  }
  for (const ApiStruct *s : structs_) {
    if (find(s->id()) != s) {
      return Status::error(StatusCode::Internal, "ApiRegistry: a struct isn't indexed");
    }
    for (int i = 0; i < s->memberCount(); i++) {
      if (s->member(i).kind() == MemberKind::Collection) {
        CDCC_TRY(validateActive(*this, *s, s->member(i)));
      }
      if (const ApiMember *base = inherited(*s, s->member(i).name())) {
        CDCC_TRY(checkOverride(*this, *s, s->member(i), *base));
      }
    }
  }
  return Status();
}

} // namespace coredcc
