/* Replacing and removing node types of compiled kinds: NodeTypeRegistry::replace and
 * remove, and what a def does when a type goes. */
#include "coredcc/graph/node_type.h"

#include "coredcc/base/kit.h"
#include "coredcc/command/command.h"
#include "coredcc/graph/api.h"
#include "coredcc/graph/def.h"
#include "coredcc/lib/library.h"

#include "litestl/util/alloc.h"

#include <string>

namespace coredcc {

void GraphDef::typeRemoved(const NodeType &type)
{
  bool any = false;
  for (GraphNode *n = first_; n; n = n->next_) {
    if (n->type_ != &type) {
      continue;
    }
    for (NodeValue &v : n->params_) {
      v.value = storedParam(*n, v); /* a number says nothing without the enum */
    }
    n->inputs_ = type.inputInfos;
    n->outputs_ = type.outputInfos;
    n->type_ = nullptr;
    untyped_++;
    any = true;
  }
  if (!any) {
    return;
  }
  refsVersion_ = rt_.nextVersion();
  if (Library *lib = lib_.get()) {
    lib->noteRefsChanged(refOwner(*lib));
  }
}

Status NodeTypeRegistry::checkChange(std::string_view name, const char *what) const
{
  const std::string call =
      "NodeTypeRegistry::" + std::string(what) + "(" + std::string(name) + ")";
  const NodeType *type = find(name);
  if (!type) {
    return unknown(name);
  }
  if (type->kind.size() == 0) {
    return Status::error(StatusCode::FailedPrecondition,
                         (call + ": it isn't of a compiled kind, and only types of "
                                 "those can be replaced or removed")
                             .c_str());
  }
  CDCC_TRY(rt_.kits().checkChange(kExtName, name, call));
  if (const CommandRegistry *commands = rt_.findExt<CommandRegistry>()) {
    return commands->checkIdle(call.c_str());
  }
  return rt_.busyIfEvaluating(call.c_str());
}

Result<NodeType *> NodeTypeRegistry::buildReplacement(const NodeTypeDef &def) const
{
  const char *name = def.name_.c_str();
  CDCC_TRY(checkChange(name, "replace"));
  const NodeType *old = find(name);
  const std::string where = std::string("node type '") + name + "'";
  if (!(old->kind == def.kind_)) {
    return Status::error(StatusCode::FailedPrecondition,
                         (where + " is of the kind '" + old->kind.c_str() +
                          "', and what would replace it is of another: remove it first")
                             .c_str());
  }
  if (def.kernel_) {
    return Status::error(
        StatusCode::InvalidArgument,
        (where + " has a kernel: a type of a compiled kind has none").c_str());
  }
  Result<NodeType *> type = build(def, true);
  if (!type.ok()) {
    return type;
  }
  if (Status s = detail::checkReplaceNodeStructs(rt_, **type); !s.ok()) {
    litestl::alloc::Delete(*type);
    return s;
  }
  return type;
}

Status NodeTypeRegistry::checkReplaceType(const NodeTypeDef &def) const
{
  Result<NodeType *> type = buildReplacement(def);
  if (type.ok()) {
    litestl::alloc::Delete(*type);
  }
  return type.status();
}

void NodeTypeRegistry::takeFromNodes(const NodeType &type)
{
  for (GraphDef *d = defs_; d; d = d->nextDef_) {
    d->typeRemoved(type);
  }
}

Result<const NodeType *> NodeTypeRegistry::replace(NodeTypeDef def)
{
  Result<NodeType *> made = buildReplacement(def);
  if (!made.ok()) {
    return made.status();
  }
  NodeType *type = *made;
  NodeType *old = const_cast<NodeType *>(find(type->name.c_str()));
  takeFromNodes(*old);
  detail::replaceNodeStructs(rt_, *type);
  for (int i = 0; i < int(types_.size()); i++) {
    if (types_[i] == old) {
      types_[i] = type;
      byId_.add_overwrite(TypeId::of(typeIdName(type->name.c_str())).value, type);
    }
  }
  retired_.append(old);
  changed();
  type->stamp = type->kernelStamp = stamp_;
  for (GraphDef *d = defs_; d; d = d->nextDef_) {
    d->typeAdded(*type);
  }
  return static_cast<const NodeType *>(type);
}

Status NodeTypeRegistry::checkRemove(std::string_view name) const
{
  CDCC_TRY(checkChange(name, "remove"));
  return detail::checkRemoveNodeStructs(rt_, name);
}

Status NodeTypeRegistry::remove(std::string_view name)
{
  CDCC_TRY(checkRemove(name));
  NodeType *old = const_cast<NodeType *>(find(name));
  takeFromNodes(*old);
  detail::removeNodeStructs(rt_, old->name.c_str());
  for (int i = 0; i < int(types_.size()); i++) {
    if (types_[i] == old) {
      types_.remove_at(i);
      break;
    }
  }
  byId_.remove(TypeId::of(typeIdName(old->name.c_str())).value);
  rt_.kits().releaseOwner(kExtName, old->name.c_str());
  retired_.append(old);
  changed();
  return Status();
}

} // namespace coredcc
