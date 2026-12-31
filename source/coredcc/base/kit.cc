#include "coredcc/base/kit.h"

#include "coredcc/base/runtime.h"
#include "coredcc/base/text.h"

#include "litestl/util/alloc.h"

#include <utility>

namespace coredcc {

using litestl::util::string;

namespace {

/* Dotted, each part [a-z][a-z0-9_]*. */
bool isKitId(std::string_view s)
{
  bool partStart = true;
  for (const char c : s) {
    if (c == '.') {
      if (partStart) {
        return false;
      }
      partStart = true;
      continue;
    }
    const bool lower = c >= 'a' && c <= 'z';
    const bool later = (c >= '0' && c <= '9') || c == '_';
    if (!(lower || (later && !partStart))) {
      return false;
    }
    partStart = false;
  }
  return !partStart;
}

bool isCoreId(std::string_view s)
{
  return s == "core" || s.substr(0, 5) == "core.";
}

std::string sv(const string &s)
{
  return std::string(s.c_str());
}

Status error(StatusCode code, const std::string &message)
{
  return Status::error(code, message.c_str());
}

string ownerKey(std::string_view registry, std::string_view name)
{
  std::string key(registry);
  key += '\n';
  key += name;
  return lsString(key);
}

const char *kIdForm = "dotted lower-case parts, each [a-z][a-z0-9_]*";

} // namespace

KitDef::KitDef(std::string_view id) : name_(lsString(id))
{
}

KitDef &KitDef::version(uint32_t v)
{
  version_ = v;
  return *this;
}

KitDef &KitDef::uiName(std::string_view s)
{
  uiName_ = lsString(s);
  return *this;
}

KitDef &KitDef::description(std::string_view s)
{
  description_ = lsString(s);
  return *this;
}

KitDef &KitDef::dependency(std::string_view id, uint32_t minVersion)
{
  dependencies_.append(KitDependency{lsString(id), minVersion});
  return *this;
}

KitDef &KitDef::needs(std::string_view feature)
{
  needs_.append(lsString(feature));
  return *this;
}

KitDef &KitDef::registerFn(KitRegisterFn fn)
{
  registerFn_ = std::move(fn);
  return *this;
}

const char *kitStateName(KitState state)
{
  switch (state) {
  case KitState::Loading:
    return "Loading";
  case KitState::Loaded:
    return "Loaded";
  case KitState::Failed:
    return "Failed";
  }
  return "?";
}

KitRegistry::KitRegistry(Runtime *rt) : rt_(*rt)
{
  KitDef def("core");
  def.uiName("coredcc").description("What coredcc itself registers.");
  Kit *core = litestl::alloc::New<Kit>("coredcc::Kit", std::move(def));
  core->state_ = KitState::Loaded;
  kits_.append(core);
  byName_.add(core->name(), core);
}

KitRegistry::~KitRegistry()
{
  for (Kit *kit : kits_) {
    litestl::alloc::Delete(kit);
  }
}

const Kit *KitRegistry::find(std::string_view id) const
{
  Kit *const *found = byName_.lookup_ptr(lsString(id));
  return found ? *found : nullptr;
}

const Kit *KitRegistry::loadingKit() const
{
  for (const Kit *kit : kits_) {
    if (kit->state() == KitState::Loading) {
      return kit;
    }
  }
  return nullptr;
}

Status KitRegistry::checkDef(const KitDef &def) const
{
  const std::string id = sv(def.name());
  if (!isKitId(id)) {
    return error(StatusCode::InvalidArgument, "kit id '" + id + "' is not " + kIdForm);
  }
  if (isCoreId(id)) {
    return error(StatusCode::InvalidArgument,
                 "kit id '" + id + "': 'core' and ids under 'core.' are coredcc's");
  }
  if (def.versionNumber() == 0) {
    return error(StatusCode::InvalidArgument, "kit '" + id + "': a version is 1 or more");
  }
  for (int i = 0; i < def.dependencyCount(); i++) {
    const KitDependency &dep = def.dependencyAt(i);
    const std::string depId = sv(dep.name);
    if (!isKitId(depId)) {
      return error(StatusCode::InvalidArgument,
                   "kit '" + id + "': dependency '" + depId + "' is not " + kIdForm);
    }
    if (depId == id) {
      return error(StatusCode::InvalidArgument, "kit '" + id + "' depends on itself");
    }
    if (dep.minVersion == 0) {
      return error(StatusCode::InvalidArgument,
                   "kit '" + id + "': dependency '" + depId +
                       "' needs a least version of 1 or more");
    }
    for (int j = 0; j < i; j++) {
      if (def.dependencyAt(j).name == dep.name) {
        return error(StatusCode::InvalidArgument,
                     "kit '" + id + "' names the dependency '" + depId + "' twice");
      }
    }
  }
  for (int i = 0; i < def.needCount(); i++) {
    const std::string need = sv(def.needAt(i));
    if (!isKitId(need)) {
      return error(StatusCode::InvalidArgument,
                   "kit '" + id + "': host feature '" + need + "' is not " + kIdForm);
    }
  }
  if (const Kit *taken = find(id)) {
    return error(StatusCode::AlreadyExists,
                 "kit '" + id + "' " +
                     (taken->state() == KitState::Failed
                          ? "failed to load earlier, and its id stays taken"
                          : "is loaded already"));
  }
  if (const Kit *loading = loadingKit()) {
    return error(StatusCode::FailedPrecondition,
                 "kit '" + id + "' can't be loaded while kit '" + sv(loading->name()) +
                     "' is loading");
  }
  return Status();
}

Status KitRegistry::checkAvailable(const KitDef &def) const
{
  const std::string id = sv(def.name());
  for (int i = 0; i < def.dependencyCount(); i++) {
    const KitDependency &dep = def.dependencyAt(i);
    const std::string depId = sv(dep.name);
    const Kit *found = find(depId);
    if (!found) {
      return error(StatusCode::FailedPrecondition,
                   "kit '" + id + "' needs kit '" + depId + "', which is not loaded");
    }
    if (found->state() != KitState::Loaded) {
      return error(StatusCode::FailedPrecondition,
                   "kit '" + id + "' needs kit '" + depId + "', which failed to load");
    }
    if (found->def().versionNumber() < dep.minVersion) {
      return error(StatusCode::FailedPrecondition,
                   "kit '" + id + "' needs kit '" + depId + "' at version " +
                       std::to_string(dep.minVersion) + " or later, and version " +
                       std::to_string(found->def().versionNumber()) + " is loaded");
    }
  }
  for (int i = 0; i < def.needCount(); i++) {
    const std::string need = sv(def.needAt(i));
    if (!hasHostFeature(need)) {
      return error(StatusCode::Unsupported,
                   "kit '" + id + "' needs the host feature '" + need +
                       "', which this host doesn't have");
    }
  }
  return Status();
}

void KitRegistry::refuse(const KitDef &def, const Status &reason)
{
  RefusedKit entry{def.name(), def.versionNumber(), reason};
  for (RefusedKit &old : refused_) {
    if (old.name == def.name()) {
      old = std::move(entry);
      return;
    }
  }
  refused_.push_back(std::move(entry));
}

Result<Kit *> KitRegistry::load(KitDef def)
{
  CDCC_TRY(checkDef(def));
  if (Status s = checkAvailable(def); !s.ok()) {
    refuse(def, s);
    return s;
  }
  for (size_t i = 0; i < refused_.size(); i++) {
    if (refused_[i].name == def.name()) {
      refused_.erase(refused_.begin() + ptrdiff_t(i));
      break;
    }
  }
  Kit *kit = litestl::alloc::New<Kit>("coredcc::Kit", std::move(def));
  kits_.append(kit);
  byName_.add(kit->name(), kit);
  scopes_.append(Scope{kit, true, false});
  return kit;
}

Result<const Kit *> KitRegistry::begin(KitDef def)
{
  if (def.hasRegisterFn()) {
    return error(StatusCode::InvalidArgument,
                 "kit '" + sv(def.name()) +
                     "': begin takes a def with no registration function; use add");
  }
  Result<Kit *> kit = load(std::move(def));
  if (!kit.ok()) {
    return kit.status();
  }
  return static_cast<const Kit *>(*kit);
}

Status KitRegistry::end(const Kit *kit, Status status)
{
  const Scope *top = innermost();
  if (!kit || !top) {
    return Status::error(StatusCode::FailedPrecondition, "no kit is loading");
  }
  if (top->kit != kit || !top->loading) {
    return error(StatusCode::FailedPrecondition,
                 "kit '" + sv(kit->name()) +
                     "' can't end here: it is not loading, or a scope opened after it "
                     "began is still open");
  }
  Kit *mine = top->kit;
  scopes_.pop_back();
  mine->state_ = status.ok() ? KitState::Loaded : KitState::Failed;
  mine->error_ = status;
  return status;
}

Result<const Kit *> KitRegistry::add(KitDef def)
{
  if (!def.hasRegisterFn()) {
    return error(StatusCode::InvalidArgument,
                 "kit '" + sv(def.name()) + "' has no registration function");
  }
  Result<Kit *> loaded = load(std::move(def));
  if (!loaded.ok()) {
    return loaded.status();
  }
  Kit *kit = *loaded;
  /* A copy: the function may not outlive the def, but it must outlive its own call. */
  const KitRegisterFn fn = kit->def_.registerFn_;
  Status ran = fn(rt_);
  CDCC_TRY(end(kit, std::move(ran)));
  return static_cast<const Kit *>(kit);
}

Status KitRegistry::addHostFeature(std::string_view name)
{
  if (!isKitId(name)) {
    return error(StatusCode::InvalidArgument,
                 "host feature '" + std::string(name) + "' is not " + kIdForm);
  }
  if (!hasHostFeature(name)) {
    features_.emplace_back(name);
  }
  return Status();
}

bool KitRegistry::hasHostFeature(std::string_view name) const
{
  for (const std::string &f : features_) {
    if (f == name) {
      return true;
    }
  }
  return false;
}

int KitRegistry::openScope(const Kit *kit, bool derived)
{
  Kit *mine = nullptr;
  if (kit) {
    Kit *const *found = byName_.lookup_ptr(kit->name());
    CDCC_CHECK(found && *found == kit, "a kit scope for a kit of another Runtime");
    mine = *found;
  }
  scopes_.append(Scope{mine, false, derived});
  return int(scopes_.size());
}

Status KitRegistry::closeScope(int scope)
{
  if (scope <= 0 || scope != int(scopes_.size())) {
    return Status::error(StatusCode::FailedPrecondition,
                         "kit scopes close innermost first: this one is not the "
                         "innermost open scope");
  }
  if (innermost()->loading) {
    return Status::error(StatusCode::FailedPrecondition,
                         "a loading kit's scope is closed by ending the kit");
  }
  scopes_.pop_back();
  return Status();
}

Status KitRegistry::checkOwner(std::string_view registry, std::string_view name) const
{
  const Scope *top = innermost();
  if (!strict_ || (top && (top->kit || top->derived))) {
    return Status();
  }
  return error(StatusCode::FailedPrecondition,
               std::string(registry) + ": '" + std::string(name) +
                   "' is registered outside a kit, which this host doesn't allow "
                   "(strict kits)");
}

void KitRegistry::recordOwner(std::string_view registry, std::string_view name)
{
  const string key = ownerKey(registry, name);
  if (owners_.contains(key)) {
    return;
  }
  const Scope *top = innermost();
  Kit *kit = top ? top->kit : nullptr;
  owners_.add(key, kit);
  Kit::OwnedEntry entry{std::string(registry), std::string(name)};
  (kit ? kit->owned_ : unowned_).push_back(std::move(entry));
}

Status KitRegistry::checkChange(std::string_view registry,
                                std::string_view name,
                                std::string_view call) const
{
  CDCC_TRY(checkOwner(registry, name));
  const Kit *owner = ownerOf(registry, name);
  if (owner == current()) {
    return Status();
  }
  std::string why = "no kit owns it, and a kit's scope is open";
  if (owner) {
    why = "it belongs to the kit '" + std::string(owner->name().c_str()) +
          "', whose scope isn't the open one (KitScope)";
  }
  return Status::error(StatusCode::FailedPrecondition,
                       (std::string(call) + ": " + why).c_str());
}

void KitRegistry::releaseOwner(std::string_view registry, std::string_view name)
{
  const string key = ownerKey(registry, name);
  Kit *const *found = owners_.lookup_ptr(key);
  if (!found) {
    return;
  }
  std::vector<Kit::OwnedEntry> &list = *found ? (*found)->owned_ : unowned_;
  std::erase_if(list, [&](const Kit::OwnedEntry &entry) {
    return entry.registry == registry && entry.name == name;
  });
  owners_.remove(key);
}

const Kit *KitRegistry::ownerOf(std::string_view registry, std::string_view name) const
{
  Kit *const *found = owners_.lookup_ptr(ownerKey(registry, name));
  return found ? *found : nullptr;
}

void KitRegistry::forEachOwned(const Kit &kit, const EntryFn &fn) const
{
  for (const Kit::OwnedEntry &entry : kit.owned_) {
    fn(entry.registry, entry.name);
  }
}

void KitRegistry::forEachUnowned(const EntryFn &fn) const
{
  for (const Kit::OwnedEntry &entry : unowned_) {
    fn(entry.registry, entry.name);
  }
}

Status KitRegistry::validate() const
{
  if (scopes_.size() > 0) {
    const Kit *kit = current();
    return error(StatusCode::FailedPrecondition,
                 "a kit scope is open" +
                     (kit ? " (kit '" + sv(kit->name()) + "')" : std::string()));
  }
  for (const Kit *kit : kits_) {
    if (kit->state() == KitState::Loading) {
      return error(StatusCode::FailedPrecondition,
                   "kit '" + sv(kit->name()) + "' is still loading");
    }
    if (kit->state() == KitState::Failed) {
      return error(StatusCode::FailedPrecondition,
                   "kit '" + sv(kit->name()) +
                       "' failed to load: " + kit->error().message());
    }
  }
  return Status();
}

KitScope::KitScope(Runtime &rt, const Kit *kit, bool derived)
    : kits_(rt.kits()), scope_(kits_.openScope(kit, derived))
{
}

KitScope::~KitScope()
{
  const Status closed = kits_.closeScope(scope_);
  CDCC_CHECK(closed.ok(), "a KitScope ended while a scope opened inside it is open");
}

CoreKitScope::CoreKitScope(Runtime &rt) : KitScope(rt, rt.kits().core())
{
}

DerivedKitScope::DerivedKitScope(Runtime &rt, const Kit *parentOwner)
    : KitScope(rt, parentOwner, true)
{
}

} // namespace coredcc
