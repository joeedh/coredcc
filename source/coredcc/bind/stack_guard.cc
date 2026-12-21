#include "coredcc/bind/stack_guard.h"

#include "coredcc/bind/foreign_object.h"
#include "coredcc/command/command.h"
#include "coredcc/tool/stroke.h"
#include "coredcc/tool/tool.h"

#include <cstdint>
#include <cstring>
#include <string>

namespace coredcc::script {

namespace lbt = litestl::binding::types;

namespace {

bool named(const lbt::Method *m, const char *name)
{
  return strcmp(m->name.c_str(), name) == 0;
}

} // namespace

bool isCleanupSlot(const lbt::_StructBase *iface, const lbt::Method *m)
{
  if (iface == coredcc::detail::ifaceDesc<Command>()) {
    return named(m, "discard") || named(m, "byteSize");
  }
  if (iface == coredcc::detail::ifaceDesc<Tool>()) {
    return named(m, "deactivate");
  }
  if (iface == coredcc::detail::ifaceDesc<Modal>()) {
    return named(m, "end");
  }
  if (iface == coredcc::detail::ifaceDesc<StrokeBrush>()) {
    return named(m, "byteSize");
  }
  if (iface == coredcc::detail::ifaceDesc<ObjectModel>()) {
    return named(m, "release");
  }
  return false;
}

void cleanupResult(const lbt::Method *m, void *ret)
{
  if (named(m, "byteSize")) {
    const uint64_t zero = 0;
    memcpy(ret, &zero, sizeof(zero));
  }
}

StackVerdict checkScriptStack(const void *frame,
                              const void *floor,
                              const lbt::_StructBase *iface,
                              const lbt::Method *m)
{
  if (!floor) {
    return StackVerdict::Call;
  }
  const auto at = reinterpret_cast<uintptr_t>(frame);
  const auto low = reinterpret_cast<uintptr_t>(floor);
  /* The usual case first: no slot name is compared while there is stack to spare. */
  if (at >= low + kScriptStackReserve) {
    return StackVerdict::Call;
  }
  if (isCleanupSlot(iface, m)) {
    return at < low ? StackVerdict::Skip : StackVerdict::Call;
  }
  return StackVerdict::Refuse;
}

Status stackRefusal(int depth)
{
  return Status::error(StatusCode::OutOfRange,
                       ("too little stack left to call into a script (" +
                        std::to_string(depth) + " calls deep)")
                           .c_str());
}

} // namespace coredcc::script
