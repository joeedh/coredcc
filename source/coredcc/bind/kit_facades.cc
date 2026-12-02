#include "coredcc/bind/kit_facades.h"

#include "coredcc/base/json_writer.h"
#include "coredcc/bind/checked.h"
#include "coredcc/bind/detail.h"

#include "litestl/binding/binding.h"
#include "litestl/binding/manager.h"
#include "litestl/util/alloc.h"

#include <string>

namespace coredcc {

void writeKits(JsonWriter &out, const KitRegistry &kits)
{
  out.beginArray();
  for (int i = 0; i < kits.size(); i++) {
    const Kit &kit = kits.at(i);
    const KitDef &def = kit.def();
    out.beginObject();
    out.key("id").string(def.name().c_str());
    out.key("version").integer(def.versionNumber());
    out.key("uiName").string(def.uiNameText().c_str());
    if (def.descriptionText().size() > 0) {
      out.key("description").string(def.descriptionText().c_str());
    }
    out.key("dependencies").beginArray();
    for (int d = 0; d < def.dependencyCount(); d++) {
      out.beginObject();
      out.key("id").string(def.dependencyAt(d).name.c_str());
      out.key("minVersion").integer(def.dependencyAt(d).minVersion);
      out.endObject();
    }
    out.endArray().key("needs").beginArray();
    for (int n = 0; n < def.needCount(); n++) {
      out.string(def.needAt(n).c_str());
    }
    out.endArray();
    out.key("state").string(kitStateName(kit.state()));
    if (!kit.error().ok()) {
      out.key("error").string(kit.error().message());
    }
    out.endObject();
  }
  out.endArray();
}

} // namespace coredcc

namespace coredcc::script {

using detail::error;
using detail::failed;
using detail::ok;
using detail::slotGate;
using detail::view;

namespace {

/* A version from a script: a number that may be anything. 0 is refused by checkDef. */
uint32_t versionOf(int32_t v)
{
  return v > 0 ? uint32_t(v) : 0;
}

} // namespace

KitDef *newKitDef(const string &id)
{
  return litestl::alloc::New<KitDef>("coredcc::KitDef", detail::withoutNul(id));
}

Status kitDefVersion(KitDef &def, int32_t version)
{
  def.version(versionOf(version));
  return Status();
}

Status kitDefUiName(KitDef &def, const string &s)
{
  def.uiName(detail::withoutNul(s));
  return Status();
}

Status kitDefDescription(KitDef &def, const string &s)
{
  def.description(detail::withoutNul(s));
  return Status();
}

Status kitDefDependency(KitDef &def, const string &id, int32_t minVersion)
{
  def.dependency(detail::withoutNul(id), versionOf(minVersion));
  return Status();
}

Status kitDefNeeds(KitDef &def, const string &feature)
{
  def.needs(detail::withoutNul(feature));
  return Status();
}

Status beginKit(Context &ctx, const KitDef &def)
{
  CDCC_TRY(slotGate(ctx, "beginKit", {}));
  return ctx.runtime().kits().begin(def).status();
}

Status endKit(Context &ctx, const string &id, const string &message)
{
  KitRegistry &kits = ctx.runtime().kits();
  const Kit *kit = kits.find(view(id));
  if (!kit) {
    return error(StatusCode::NotFound, "endKit: no kit '" + detail::withoutNul(id) + "'");
  }
  if (kit->state() != KitState::Loading) {
    return error(StatusCode::FailedPrecondition,
                 "endKit: kit '" + detail::withoutNul(id) + "' is not loading");
  }
  Status body = message.size() == 0
                    ? Status()
                    : error(StatusCode::Internal, detail::withoutNul(message));
  Status ended = kits.end(kit, std::move(body));
  /* The body's own error is the caller's to report; only "could not end" is ours. */
  return kit->state() == KitState::Loading ? ended : Status();
}

Status enterKit(Context &ctx, const string &id)
{
  CDCC_TRY(slotGate(ctx, "enterKit", {}));
  KitRegistry &kits = ctx.runtime().kits();
  const Kit *kit = kits.find(view(id));
  if (!kit) {
    return error(StatusCode::NotFound,
                 "enterKit: no kit '" + detail::withoutNul(id) + "'");
  }
  if (kit->state() != KitState::Loaded) {
    return error(StatusCode::FailedPrecondition,
                 "enterKit: kit '" + detail::withoutNul(id) + "' is " +
                     (kit->state() == KitState::Loading ? "still loading"
                                                        : "failed, and can't register"));
  }
  kits.openScope(kit);
  return Status();
}

Status leaveKit(Context &ctx, const string &id)
{
  KitRegistry &kits = ctx.runtime().kits();
  const Kit *current = kits.current();
  if (!current || view(id) != current->name().c_str()) {
    return error(StatusCode::FailedPrecondition,
                 "leaveKit: the innermost kit scope is not one of '" +
                     detail::withoutNul(id) + "'");
  }
  return kits.closeScope(kits.scopeDepth());
}

Status addHostFeature(Context &ctx, const string &name)
{
  CDCC_TRY(slotGate(ctx, "addHostFeature", {}));
  return ctx.runtime().kits().addHostFeature(view(name));
}

Status setStrictKits(Context &ctx)
{
  CDCC_TRY(slotGate(ctx, "setStrictKits", {}));
  ctx.runtime().kits().setStrict();
  return Status();
}

StringResult kitList(Context &ctx)
{
  if (Status s = detail::kernelGate(ctx, "kitList"); !s.ok()) {
    return failed<StringResult>(std::move(s));
  }
  const KitRegistry &kits = ctx.runtime().kits();
  JsonWriter out;
  out.beginObject();
  out.key("kits");
  writeKits(out, kits);
  out.key("refused").beginArray();
  for (int i = 0; i < kits.refusedCount(); i++) {
    const RefusedKit &r = kits.refusedAt(i);
    out.beginObject();
    out.key("id").string(r.name.c_str());
    out.key("version").integer(r.version);
    out.key("reason").string(r.reason.message());
    out.endObject();
  }
  out.endArray().key("hostFeatures").beginArray();
  for (int i = 0; i < kits.hostFeatureCount(); i++) {
    out.string(kits.hostFeatureAt(i));
  }
  out.endArray();
  out.key("strict").boolean(kits.strict());
  out.endObject();
  return ok<StringResult>(string(out.take().c_str()));
}

void addKitBindings(litestl::binding::BindingManager *mgr)
{
  using litestl::binding::Bind;
  litestl::alloc::PermanentGuard guard;
  mgr->add(Bind<KitDef>());

  BIND_FUNCTION(mgr, "coredcc::newKitDef", script::newKitDef, MARGS("id")).returnsOwned();
  BIND_FACADE(
      mgr, "coredcc::kitDefVersion", script::kitDefVersion, MARGS("def", "version"));
  BIND_FACADE(mgr, "coredcc::kitDefUiName", script::kitDefUiName, MARGS("def", "s"));
  BIND_FACADE(
      mgr, "coredcc::kitDefDescription", script::kitDefDescription, MARGS("def", "s"));
  BIND_FACADE(mgr,
              "coredcc::kitDefDependency",
              script::kitDefDependency,
              MARGS("def", "id", "minVersion"));
  BIND_FACADE(mgr, "coredcc::kitDefNeeds", script::kitDefNeeds, MARGS("def", "feature"));
  BIND_FACADE(mgr, "coredcc::beginKit", script::beginKit, MARGS("ctx", "def"));
  BIND_FACADE(mgr, "coredcc::endKit", script::endKit, MARGS("ctx", "id", "error"));
  BIND_FACADE(mgr, "coredcc::enterKit", script::enterKit, MARGS("ctx", "id"));
  BIND_FACADE(mgr, "coredcc::leaveKit", script::leaveKit, MARGS("ctx", "id"));
  BIND_FACADE(
      mgr, "coredcc::addHostFeature", script::addHostFeature, MARGS("ctx", "name"));
  BIND_FACADE(mgr, "coredcc::setStrictKits", script::setStrictKits, MARGS("ctx"));
  BIND_FACADE(mgr, "coredcc::kitList", script::kitList, MARGS("ctx"));
}

} // namespace coredcc::script
