#include "coredcc/graph/kind.h"

#include "coredcc/base/kit.h"
#include "coredcc/base/text.h"

namespace coredcc {

GraphKindRegistry::GraphKindRegistry(Runtime *rt) : rt_(*rt)
{
}

bool GraphKindRegistry::isKindName(std::string_view s)
{
  if (s.empty()) {
    return true;
  }
  while (true) {
    const size_t dot = s.find('.');
    if (!isIdentifier(s.substr(0, dot))) {
      return false;
    }
    if (dot == std::string_view::npos) {
      return true;
    }
    s.remove_prefix(dot + 1);
  }
}

std::string GraphKindRegistry::describe(std::string_view kind)
{
  return kind.empty() ? std::string("the evaluated kind")
                      : "kind '" + std::string(kind) + "'";
}

Status GraphKindRegistry::add(std::string_view name, GraphUpgradeFn upgrade)
{
  CDCC_TRY(rt_.busyIfEvaluating("adding a graph kind"));
  if (name.empty() || !isKindName(name)) {
    return Status::error(
        StatusCode::InvalidArgument,
        ("graph kind '" + std::string(name) + "': the name must be dotted identifiers")
            .c_str());
  }
  if (has(name)) {
    return Status::error(
        StatusCode::AlreadyExists,
        ("graph kind '" + std::string(name) + "' is registered already").c_str());
  }
  CDCC_TRY(rt_.kits().checkOwner(kExtName, name));
  kinds_.append(Kind{lsString(name), upgrade});
  rt_.kits().recordOwner(kExtName, name);
  stamp_ = rt_.touch();
  return Status();
}

bool GraphKindRegistry::has(std::string_view name) const
{
  if (name.empty()) {
    return true;
  }
  for (const Kind &k : kinds_) {
    if (name == k.name.c_str()) {
      return true;
    }
  }
  return false;
}

GraphUpgradeFn GraphKindRegistry::upgradeOf(std::string_view name) const
{
  for (const Kind &k : kinds_) {
    if (name == k.name.c_str()) {
      return k.upgrade;
    }
  }
  return nullptr;
}

Status GraphKindRegistry::unknown(std::string_view name) const
{
  Status s = Status::error(StatusCode::NotFound,
                           ("no graph kind '" + std::string(name) + "'").c_str());
  Suggester sg(name);
  for (const Kind &k : kinds_) {
    sg.consider(k.name.c_str());
  }
  sg.addTo(s);
  return s;
}

Status GraphKindRegistry::notEvaluated(std::string_view kind) const
{
  const std::string text =
      has(kind) ? "a graph of kind '" + std::string(kind) + "' is compiled, not evaluated"
                : "a graph of kind '" + std::string(kind) +
                      "' can't be evaluated: the kind isn't registered, and a kind "
                      "that isn't is compiled";
  return Status::error(StatusCode::FailedPrecondition, text.c_str());
}

Status GraphKindRegistry::validate() const
{
  for (int i = 0; i < int(kinds_.size()); i++) {
    const litestl::util::string &name = kinds_[i].name;
    bool twice = false;
    for (int j = 0; j < i; j++) {
      twice |= name == kinds_[j].name;
    }
    if (twice || name.size() == 0 || !isKindName(name.c_str())) {
      return Status::error(StatusCode::Internal,
                           (std::string("graph kind '") + name.c_str() +
                            "' isn't registered consistently")
                               .c_str());
    }
  }
  return Status();
}

} // namespace coredcc
