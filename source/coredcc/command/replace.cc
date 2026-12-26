/* CommandRegistry::replace and remove (docs/plans/2026-12-26-cpp-plugins.md, section 3),
 * and what the executors answer them. */
#include "coredcc/base/kit.h"
#include "coredcc/command/executor.h"
#include "coredcc/command/last_used.h"

#include <string>

namespace coredcc {

int CommandRegistry::generationsOf(CommandId id) const
{
  const int *n = generations_.lookup_ptr(id.value);
  return n ? *n : 0;
}

std::string CommandRegistry::nextImplName(std::string_view id) const
{
  const int next = generationsOf(CommandId::of(id)) + 1;
  const std::string name = std::string(id) + "#impl";
  return next == 1 ? name : name + "@" + std::to_string(next);
}

std::string CommandRegistry::whatBecameOf(const CommandDef &def) const
{
  const bool replaced = byId_.lookup_ptr(def.id().value) != nullptr;
  return "'" + std::string(def.name().c_str()) + "' was " +
         (replaced ? "replaced" : "removed");
}

Status CommandExecutor::busyIfActive(const char *what) const
{
  const auto error = [what](const std::string &why) {
    return Status::error(StatusCode::Busy, (std::string(what) + ": " + why).c_str());
  };
  if (slotDepth_ > 0) { /* or exec runs, which Runtime::blockLatch shows */
    return error("a command is running");
  }
  if (open_) {
    return busy(what);
  }
  return group_ ? error("a group is open") : Status();
}

Status CommandRegistry::checkChange(std::string_view id, const char *what) const
{
  const std::string name(id);
  const std::string call = std::string(what) + "(" + name + ")";
  const auto error = [&call](StatusCode code, const std::string &why) {
    return Status::error(code, (call + ": " + why).c_str());
  };
  if (name.empty()) {
    return error(StatusCode::InvalidArgument, "an empty id");
  }
  if (!byId_.lookup_ptr(CommandId::of(id).value)) {
    if (const Alias *a = aliasOf(CommandId::of(id).value)) {
      return error(StatusCode::InvalidArgument,
                   "an old id of '" + a->current + "' (addAlias): name that one");
    }
    return unknown(id);
  }
  const KitRegistry &kits = rt_.kits();
  CDCC_TRY(kits.checkOwner(kExtName, id));
  const Kit *owner = kits.ownerOf<CommandRegistry>(id);
  if (owner != kits.current()) {
    return error(StatusCode::FailedPrecondition,
                 owner ? "it belongs to the kit '" + std::string(owner->name().c_str()) +
                             "', whose scope isn't the open one (KitScope)"
                       : "no kit owns it, and a kit's scope is open");
  }
  return checkIdle(call.c_str());
}

Status CommandRegistry::checkIdle(const char *what) const
{
  CDCC_TRY(rt_.busyIfEvaluating(what));
  for (const CommandExecutor *ex : executors_->all) {
    CDCC_TRY(ex->busyIfActive(what));
  }
  /* A slot of a record that a history undoes or redoes without an executor. */
  return rt_.blockLatch() ? Status::error(StatusCode::Busy,
                                          (std::string(what) + ": a command is running").c_str())
                          : Status();
}

Status CommandRegistry::checkReplace(const CommandDef &def) const
{
  CDCC_TRY(checkChange(def.name().c_str(), "replace"));
  return checkBags(def);
}

Result<const CommandDef *> CommandRegistry::replace(CommandDef def)
{
  CDCC_TRY(checkReplace(def));
  CDCC_TRY(checkImpl(def));
  CommandDef *old = *byId_.lookup_ptr(def.id().value);
  if (LastUsedStore *used = rt_.findExt<LastUsedStore>()) {
    used->putAway(*old); /* its values are text now, which the new def reads by name */
  }
  CommandDef *stored = store(std::move(def));
  for (CommandDef *&d : defs_) {
    d = d == old ? stored : d;
  }
  byId_.add_overwrite(stored->id().value, stored);
  old->retired_ = true;
  retired_.push_back(old);
  return static_cast<const CommandDef *>(stored);
}

Status CommandRegistry::remove(std::string_view id)
{
  CDCC_TRY(checkChange(id, "remove"));
  const uint64_t key = CommandId::of(id).value;
  CommandDef *old = *byId_.lookup_ptr(key);
  if (LastUsedStore *used = rt_.findExt<LastUsedStore>()) {
    used->putAway(*old);
  }
  for (int i = 0; i < int(defs_.size()); i++) {
    if (defs_[i] == old) {
      defs_.remove_at(i);
      break;
    }
  }
  byId_.remove(key);
  old->retired_ = true;
  retired_.push_back(old);
  rt_.kits().releaseOwner(kExtName, id);
  return Status();
}

} // namespace coredcc
