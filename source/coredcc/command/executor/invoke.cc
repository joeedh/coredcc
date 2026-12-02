#include "coredcc/command/executor.h"

#include "coredcc/command/last_used.h"
#include "coredcc/command/literal.h"
#include "coredcc/parse/invocation.h"

#include <string>
#include <utility>

namespace coredcc {

Result<PropertyBag>
inputsFromInvocation(Context &ctx, const CommandDef &def, const Invocation &inv)
{
  Runtime &rt = ctx.runtime();
  PropertyBag bag = def.newInputs();
  rt.ext<LastUsedStore>().apply(def, bag);
  /* Those that aren't dynamic first, since the others may depend on them. */
  for (bool dynamic : {false, true}) {
    for (const InvocationArg &arg : inv.args) {
      const int i = bag.indexOf(arg.name.c_str());
      if (i < 0) {
        return detail::unknownInput(def, arg);
      }
      if (bag.def(i).isDynamic() != dynamic) {
        continue;
      }
      const PropertyDef in = bag.resolvedDef(i);
      Result<PropValue> v = in.kind() == PropKind::Pointer
                                ? parsePointer(ctx, in, arg.value)
                                : parseLiteral(rt, in, arg.value);
      if (!v.ok()) {
        return v.status();
      }
      CDCC_TRY(bag.setAt(i, *v));
    }
  }
  return bag;
}

/* What `ctx`'s executor needs for `invocation`. */
static Result<PropertyBag>
bagFor(Context &ctx, const char *what, const Invocation &inv, const CommandDef *&def)
{
  if (!ctx.executor()) {
    return Status::error(StatusCode::FailedPrecondition,
                         (std::string(what) + ": the Context has no executor").c_str());
  }
  Runtime &rt = ctx.runtime();
  def = rt.ext<CommandRegistry>().find(inv.command.c_str());
  if (!def) {
    return rt.ext<CommandRegistry>().unknown(inv.command.c_str());
  }
  return inputsFromInvocation(ctx, *def, inv);
}

Result<PropertyBag> invoke(Context &ctx, std::string_view invocation)
{
  Result<Invocation> inv = parseInvocation(invocation);
  if (!inv.ok()) {
    return inv.status();
  }
  const CommandDef *def = nullptr;
  Result<PropertyBag> inputs = bagFor(ctx, "invoke", *inv, def);
  if (!inputs.ok()) {
    return inputs.status();
  }
  return ctx.executor()->run(ctx, *def, std::move(inputs).value());
}

Result<PropertyBag>
invokeAt(Context &ctx, const Path &prefix, std::string_view invocation)
{
  PrefixScope scope(ctx, prefix.size() > 0 ? &prefix : nullptr);
  return invoke(ctx, invocation);
}

Status canInvoke(Context &ctx, const Invocation &invocation)
{
  const CommandDef *def = nullptr;
  Result<PropertyBag> inputs = bagFor(ctx, "canInvoke", invocation, def);
  return inputs.ok() ? ctx.executor()->canRun(ctx, *def, std::move(inputs).value())
                     : inputs.status();
}

Status canInvoke(Context &ctx, std::string_view invocation)
{
  Result<Invocation> inv = parseInvocation(invocation);
  return inv.ok() ? canInvoke(ctx, *inv) : inv.status();
}

Status canInvokeAt(Context &ctx, const Path &prefix, std::string_view invocation)
{
  PrefixScope scope(ctx, prefix.size() > 0 ? &prefix : nullptr);
  return canInvoke(ctx, invocation);
}

} // namespace coredcc
