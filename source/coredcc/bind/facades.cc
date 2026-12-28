#include "coredcc/bind/facades.h"

#include "coredcc/api/format.h"
#include "coredcc/api/ref_text.h"
#include "coredcc/api/resolve.h"
#include "coredcc/base/text.h"
#include "coredcc/bind/detail.h"
#include "coredcc/bind/foreign_command.h"
#include "coredcc/bind/snapshot_command.h"
#include "coredcc/bind/foreign_object.h"
#include "coredcc/bind/meta.h"
#include "coredcc/command/executor.h"
#include "coredcc/command/set_property.h"
#include "coredcc/graph/node_type.h"
#include "coredcc/parse/invocation.h"
#include "coredcc/props/units.h"
#include "coredcc/scene/transform.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <cstring>
#include <optional>
#include <string>
#include <string_view>

namespace coredcc::script {

namespace lbt = litestl::binding::types;
using detail::error;
using detail::failed;
using detail::ok;
using detail::slotGate;
using detail::view;

namespace {

Status wrongType(const PropValue &v, const char *want)
{
  return error(StatusCode::InvalidArgument,
               std::string("expected a ") + want + " value, not " +
                   propValueTypeName(v.type()));
}

Status notInSlot(const char *what)
{
  return error(StatusCode::FailedPrecondition,
               std::string(what) + ": only inside a command's slots");
}

ValueResult lookup(const PropertyBag &bag, const string &name)
{
  const PropValue *v = bag.get(view(name));
  if (v) {
    return ok<ValueResult>(*v);
  }
  Status err =
      error(StatusCode::NotFound, std::string("no property '") + name.c_str() + "'");
  Suggester sg(view(name));
  for (int i = 0; i < bag.size(); i++) {
    sg.consider(bag.def(i).apiName().c_str());
  }
  sg.addTo(err);
  return failed<ValueResult>(std::move(err));
}

} // namespace

/* ---- gates ---- */

Status detail::kernelGate(Context &ctx, const char *what)
{
  if (inForeignSlot(ctx.runtime(), coredcc::detail::ifaceDesc<GraphKernel>())) {
    return error(StatusCode::Busy,
                 std::string(what) + ": not from a script kernel (only its "
                                     "node's inputs, params and outputs)");
  }
  if (inForeignSlot(ctx.runtime(), coredcc::detail::ifaceDesc<TransformModel>())) {
    return error(StatusCode::Busy,
                 std::string(what) + ": not from a script's transform model "
                                     "(only what its slot is given)");
  }
  if (inForeignSlot(ctx.runtime(), coredcc::detail::ifaceDesc<ObjectModel>())) {
    return error(StatusCode::Busy,
                 std::string(what) + ": not from a script's object type "
                                     "(only what its slot is given)");
  }
  return Status();
}

namespace {

/* The innermost frame is `slot` of the interface named `iface`. By name, as
 * inForeignSlot does: tool/ isn't a dependency of the gate's callers. */
bool frameIs(const ForeignBindings::Frame &f, const char *iface, const char *slot)
{
  return strcmp(f.iface->name.c_str(), iface) == 0 &&
         strcmp(f.method->name.c_str(), slot) == 0;
}

/* The slots of tools in which a script may do what its top level may. */
bool toolEventSlot(const ForeignBindings::Frame &f)
{
  return frameIs(f, "coredcc::Tool", "activate") ||
         frameIs(f, "coredcc::Tool", "onEvent") ||
         frameIs(f, "coredcc::Tool", "settingsChanged") ||
         frameIs(f, "coredcc::Modal", "onEvent") ||
         frameIs(f, "coredcc::Gizmo", "beginDrag");
}

bool allows(std::initializer_list<const char *> allowed, const char *slot)
{
  for (const char *a : allowed) {
    if (strcmp(a, slot) == 0) {
      return true;
    }
  }
  return false;
}

} // namespace

Status detail::slotGate(Context &ctx,
                        const char *what,
                        std::initializer_list<const char *> allowed,
                        Gate kind)
{
  CDCC_TRY(kernelGate(ctx, what));
  const ForeignBindings *fb = ctx.runtime().findExt<ForeignBindings>();
  const ForeignBindings::Frame *frame = fb ? fb->currentFrame() : nullptr;
  if (!frame || kind == Gate::Read || toolEventSlot(*frame) ||
      (allows(allowed, "undo") &&
       (frameIs(*frame, "coredcc::TransformableElements", "setPositions") ||
        frameIs(*frame, "coredcc::StrokeBrush", "begin") ||
        frameIs(*frame, "coredcc::StrokeBrush", "apply") ||
        frameIs(*frame, "coredcc::StrokeBrush", "undo"))) ||
      (allowed.size() > 0 &&
       inForeignSlot(ctx.runtime(), coredcc::detail::ifaceDesc<Command>(), allowed)))
  {
    return Status();
  }
  std::string where;
  for (const char *a : allowed) {
    where += std::string(where.empty() ? "" : ", ") + a;
  }
  return error(StatusCode::Busy,
               std::string(what) + ": not from a script's " + frame->iface->name.c_str() +
                   "." + frame->method->name.c_str() +
                   (where.empty() ? std::string(" (only outside script slots)")
                                  : " (only from a command's " + where + ")"));
}

namespace {

/* The slots that run in the middle of an evaluation or a read. */
bool modelSlot(const ForeignBindings::Frame &f)
{
  const char *iface = f.iface->name.c_str();
  return strcmp(iface, "coredcc::ObjectModel") == 0 ||
         strcmp(iface, "coredcc::TransformModel") == 0 ||
         strcmp(iface, "coredcc::GraphKernel") == 0;
}

/* Under these a host's write is refused, however many frames lie between. */
bool noWriteUnder(const ForeignBindings::Frame &f)
{
  const char *iface = f.iface->name.c_str();
  return strcmp(iface, "coredcc::StrokeBrush") == 0 ||
         (strcmp(iface, "coredcc::Command") == 0 && strcmp(f.method->name.c_str(), "exec") != 0);
}

Status hostRefusal(const char *what, const ForeignBindings::Frame &f)
{
  return error(StatusCode::Busy,
               std::string(what) + ": not from inside a script's " + f.iface->name.c_str() +
                   "." + f.method->name.c_str());
}

} // namespace

Status hostGate(Context &ctx, const char *what, HostGate kind)
{
  const ForeignBindings *fb = ctx.runtime().findExt<ForeignBindings>();
  if (!fb || fb->callDepth() == 0) {
    return Status();
  }
  const std::span<const ForeignBindings::Frame> frames = fb->frames();
  for (const ForeignBindings::Frame &f : frames) {
    if (modelSlot(f) || (kind == HostGate::Write && noWriteUnder(f))) {
      return hostRefusal(what, f);
    }
  }
  const ForeignBindings::Frame &top = frames.back();
  if (kind == HostGate::Read || toolEventSlot(top) || frameIs(top, "coredcc::Command", "exec")) {
    return Status();
  }
  return hostRefusal(what, top);
}

Result<PropertyBag>
detail::runCommand(Context &ctx, const CommandDef &def, PropertyBag inputs)
{
  CommandExecutor *ex = ctx.executor();
  return ex->running() ? ex->runSub(ctx, def, std::move(inputs))
                       : ex->run(ctx, def, std::move(inputs));
}

/* ---- Status ---- */

Status newErrorStatus(StatusCode code, const string &message)
{
  const bool valid =
      code != StatusCode::Ok && uint32_t(code) <= uint32_t(kLastStatusCode);
  return Status::error(valid ? code : StatusCode::InvalidArgument, message.c_str());
}

string statusText(const Status &s)
{
  return s.toString();
}

/* ---- PropValue ---- */

PropValue makeBool(bool v)
{
  return PropValue::ofBool(v);
}
PropValue makeInt(int64_t v)
{
  return PropValue::ofInt(v);
}
PropValue makeFloat(double v)
{
  return PropValue::ofFloat(v);
}
ValueResult makeString(const string &v)
{
  return ok<ValueResult>(PropValue::ofString(view(v)));
}
PropValue makeVec2(double x, double y)
{
  return PropValue::ofVec2(x, y);
}
PropValue makeVec3(double x, double y, double z)
{
  return PropValue::ofVec3(x, y, z);
}
PropValue makeVec4(double x, double y, double z, double w)
{
  return PropValue::ofVec4(x, y, z, w);
}
PropValue makeQuat(double x, double y, double z, double w)
{
  return PropValue::ofQuat(x, y, z, w);
}
ValueResult
makeMat4(const PropValue &a, const PropValue &b, const PropValue &c, const PropValue &d)
{
  double m[16];
  int n = 0;
  for (const PropValue *column : {&a, &b, &c, &d}) {
    if (column->type() != PropValue::Type::Vec4) {
      return failed<ValueResult>(wrongType(*column, "Vec4"));
    }
    for (int i = 0; i < 4; i++) {
      m[n++] = column->component(i);
    }
  }
  return ok<ValueResult>(PropValue::ofComponents(PropValue::Type::Mat4, m));
}
PropValue makeFlags(int64_t bits)
{
  return PropValue::ofFlags(uint64_t(bits));
}
PropValue makeUndefined()
{
  return PropValue();
}
ValueResult makePointer(Context &ctx, const string &text)
{
  Result<StableRef> ref = parseRef(ctx.runtime(), view(text));
  return ref.ok() ? ok<ValueResult>(PropValue::ofPointer(std::move(ref).value()))
                  : failed<ValueResult>(ref.status());
}

BoolResult readBool(const PropValue &v)
{
  std::optional<bool> b = v.tryBool();
  return b ? ok<BoolResult>(*b) : failed<BoolResult>(wrongType(v, "Bool"));
}
IntResult readInt(const PropValue &v)
{
  std::optional<int64_t> i = v.tryInt();
  return i ? ok<IntResult>(*i) : failed<IntResult>(wrongType(v, "Int"));
}
FloatResult readFloat(const PropValue &v)
{
  std::optional<double> d = v.tryFloat();
  return d ? ok<FloatResult>(*d) : failed<FloatResult>(wrongType(v, "Float"));
}
StringResult readString(const PropValue &v)
{
  const string *s = v.tryString();
  return s ? ok<StringResult>(*s) : failed<StringResult>(wrongType(v, "String"));
}
FloatResult readComponent(const PropValue &v, int32_t i)
{
  const int n = v.componentCount();
  if (i < 0 || i >= n) {
    return failed<FloatResult>(error(StatusCode::OutOfRange,
                                     "component " + std::to_string(i) + " of a " +
                                         propValueTypeName(v.type()) +
                                         " value, which has " + std::to_string(n)));
  }
  return ok<FloatResult>(v.component(i));
}
IntResult readEnum(const PropValue &v)
{
  std::optional<int64_t> e = v.tryEnum();
  return e ? ok<IntResult>(*e) : failed<IntResult>(wrongType(v, "Enum"));
}
IntResult readFlags(const PropValue &v)
{
  std::optional<uint64_t> f = v.tryFlags();
  return f ? ok<IntResult>(int64_t(*f)) : failed<IntResult>(wrongType(v, "Flags"));
}
StringResult pointerText(Context &ctx, const PropValue &v)
{
  const StableRef *ref = v.tryPointer();
  return ref ? ok<StringResult>(string(formatRef(ctx.runtime(), *ref).c_str()))
             : failed<StringResult>(wrongType(v, "Pointer"));
}
static Result<UnitFamily> familyOf(const string &name)
{
  const std::optional<UnitFamily> f =
      unitFamilyOfName(name.size() > 0 ? view(name) : "None");
  return f ? Result<UnitFamily>(*f)
           : error(StatusCode::InvalidArgument,
                   std::string("'") + name.c_str() + "' is no unit family");
}
StringResult
formatUnit(double value, const string &family, const string &unit, int32_t precision)
{
  Result<UnitFamily> f = familyOf(family);
  return f.ok() ? ok<StringResult>(
                      string(units::format(value, *f, view(unit), precision).c_str()))
                : failed<StringResult>(f.status());
}
FloatResult parseUnit(const string &text, const string &family, const string &unit)
{
  Result<UnitFamily> f = familyOf(family);
  Result<double> v = f.ok() ? units::parse(view(text), *f, view(unit)) : f.status();
  return v.ok() ? ok<FloatResult>(*v) : failed<FloatResult>(v.status());
}
string valueText(const PropValue &v)
{
  return string(v.toString().c_str());
}

/* ---- PropertyBag ---- */

ValueResult bagGet(const PropertyBag &bag, const string &name)
{
  return lookup(bag, name);
}
int32_t bagSize(const PropertyBag &bag)
{
  return bag.size();
}
StringResult bagName(const PropertyBag &bag, int32_t i)
{
  if (i < 0 || i >= bag.size()) {
    return failed<StringResult>(error(StatusCode::OutOfRange,
                                      "entry " + std::to_string(i) + " of a bag of " +
                                          std::to_string(bag.size())));
  }
  return ok<StringResult>(bag.def(i).apiName());
}

/* ---- the running command's bags ---- */

ValueResult commandInput(Context &ctx, const string &name)
{
  if (Status s = detail::kernelGate(ctx, "commandInput"); !s.ok()) {
    return failed<ValueResult>(std::move(s));
  }
  if (!ctx.inputs()) {
    return failed<ValueResult>(notInSlot("commandInput"));
  }
  return lookup(*ctx.inputs(), name);
}
Status setCommandOutput(Context &ctx, const string &name, const PropValue &value)
{
  CDCC_TRY(detail::kernelGate(ctx, "setCommandOutput"));
  if (!ctx.outputs()) {
    return notInSlot("setCommandOutput");
  }
  return ctx.outputs()->set(view(name), value);
}
ValueResult commandOutput(Context &ctx, const string &name)
{
  if (Status s = detail::kernelGate(ctx, "commandOutput"); !s.ok()) {
    return failed<ValueResult>(std::move(s));
  }
  if (!ctx.outputs()) {
    return failed<ValueResult>(notInSlot("commandOutput"));
  }
  return lookup(*ctx.outputs(), name);
}

/* ---- datapaths and commands ---- */

StringResult resolvePath(Context &ctx, const string &path)
{
  if (Status s = detail::kernelGate(ctx, "resolvePath"); !s.ok()) {
    return failed<StringResult>(std::move(s));
  }
  Result<ResolvedPath> r = resolve(ctx, view(path));
  return r.ok() ? ok<StringResult>(string(pathKindName(*r)))
                : failed<StringResult>(r.status());
}
StringResult pathMeta(Context &ctx, const string &path)
{
  if (Status s = detail::kernelGate(ctx, "pathMeta"); !s.ok()) {
    return failed<StringResult>(std::move(s));
  }
  Result<std::string> r = coredcc::pathMeta(ctx, view(path));
  return r.ok() ? ok<StringResult>(string(r->c_str())) : failed<StringResult>(r.status());
}
Result<std::string> detail::keysOf(const PropertyDef &def, const PropValue &v)
{
  const EnumMeta *meta = def.enumMeta();
  if (!meta) {
    return error(StatusCode::InvalidArgument, "no items");
  }
  if (const std::optional<int64_t> number = v.tryEnum()) {
    const EnumItem *item = meta->findValue(*number);
    return item ? Result<std::string>(std::string(item->key.c_str()))
                : error(StatusCode::NotFound, "no item is " + std::to_string(*number));
  }
  uint64_t bits = v.tryFlags().value_or(0);
  std::string keys;
  for (const EnumItem &item : meta->items) {
    const uint64_t bit = uint64_t(item.value);
    if (bit != 0 && (bits & bit) == bit) {
      keys += std::string(keys.empty() ? "" : "|") + item.key.c_str();
      bits &= ~bit;
    }
  }
  return bits == 0 ? Result<std::string>(keys)
                   : error(StatusCode::NotFound, "a flag bit has no item");
}
StringResult valueKeys(Context &ctx, const string &path, const PropValue &v)
{
  if (!v.tryEnum() && !v.tryFlags()) {
    return failed<StringResult>(wrongType(v, "Enum or Flags"));
  }
  if (Status s = detail::kernelGate(ctx, "valueKeys"); !s.ok()) {
    return failed<StringResult>(std::move(s));
  }
  Result<PropertyDef> def = getMeta(ctx, view(path));
  if (!def.ok()) {
    return failed<StringResult>(def.status());
  }
  if (!def->enumMeta()) {
    return failed<StringResult>(error(
        StatusCode::InvalidArgument, std::string("'") + path.c_str() + "' has no items"));
  }
  Result<std::string> keys = detail::keysOf(*def, v);
  return keys.ok() ? ok<StringResult>(string(keys->c_str()))
                   : failed<StringResult>(keys.status());
}
ValueResult getValue(Context &ctx, const string &path)
{
  if (Status s = detail::kernelGate(ctx, "getValue"); !s.ok()) {
    return failed<ValueResult>(std::move(s));
  }
  Result<PropValue> r = coredcc::getValue(ctx, view(path));
  return r.ok() ? ok<ValueResult>(std::move(r).value()) : failed<ValueResult>(r.status());
}
StringResult formatValue(Context &ctx, const string &path)
{
  if (Status s = detail::kernelGate(ctx, "formatValue"); !s.ok()) {
    return failed<StringResult>(std::move(s));
  }
  Result<std::string> r = coredcc::formatValue(ctx, view(path));
  return r.ok() ? ok<StringResult>(string(r->c_str())) : failed<StringResult>(r.status());
}
StringResult formatValueAs(Context &ctx, const string &path, const PropValue &value)
{
  if (Status s = detail::kernelGate(ctx, "formatValueAs"); !s.ok()) {
    return failed<StringResult>(std::move(s));
  }
  Result<std::string> r = coredcc::formatValueAs(ctx, view(path), value);
  return r.ok() ? ok<StringResult>(string(r->c_str())) : failed<StringResult>(r.status());
}
ValueResult parseValue(Context &ctx, const string &path, const string &text)
{
  if (Status s = detail::kernelGate(ctx, "parseValue"); !s.ok()) {
    return failed<ValueResult>(std::move(s));
  }
  Result<PropValue> r = coredcc::parseValue(ctx, view(path), view(text));
  return r.ok() ? ok<ValueResult>(std::move(r).value()) : failed<ValueResult>(r.status());
}
static Status setUndo(Context &ctx,
                      const char *what,
                      const string &path,
                      const PropValue &value,
                      uint64_t gesture)
{
  CommandExecutor *ex = ctx.executor();
  if (!ex) {
    return error(StatusCode::FailedPrecondition,
                 std::string(what) +
                     ": the context has no executor (writeValue writes unrecorded)");
  }
  /* From exec it becomes a sub-command; from any other slot it would push. */
  CDCC_TRY(slotGate(ctx, what, {"exec"}));
  return setValueUndo(ctx, view(path), value, gesture);
}
Status setValue(Context &ctx, const string &path, const PropValue &value)
{
  return setUndo(ctx, "setValue", path, value, 0);
}
IntResult beginGesture(Context &ctx)
{
  if (Status s = detail::kernelGate(ctx, "beginGesture"); !s.ok()) {
    return failed<IntResult>(std::move(s));
  }
  return ok<IntResult>(int64_t(coredcc::beginGesture(ctx.runtime())));
}
Status cancelGesture(Context &ctx, int64_t gesture)
{
  return coredcc::cancelGesture(ctx, uint64_t(gesture));
}
Status
setValueGesture(Context &ctx, const string &path, const PropValue &value, int64_t gesture)
{
  if (!isGesture(ctx.runtime(), uint64_t(gesture))) {
    return error(StatusCode::InvalidArgument,
                 "setValueGesture: " + std::to_string(gesture) +
                     " isn't from beginGesture");
  }
  return setUndo(ctx, "setValueGesture", path, value, uint64_t(gesture));
}
Status writeValue(Context &ctx, const string &path, const PropValue &value)
{
  /* Elsewhere (canRun, discard, make) no record would own the change. writeInteractive
   * writes into the open command, which owns it. */
  CDCC_TRY(slotGate(ctx, "writeValue", {"exec", "undo", "redo", "writeInteractive"}));
  Result<ResolvedPath> rp = resolveForWrite(ctx, view(path));
  if (!rp.ok()) {
    return rp.status();
  }
  if (keepsPointers(*rp)) {
    /* A script reads only the live view, so what it writes back could have lost links. */
    return Status::error(StatusCode::Unsupported,
                         ("writeValue: '" + std::string(view(path)) +
                          "' keeps pointers in a list or struct: set it with setValue "
                          "from exec, which is undone for the command")
                             .c_str());
  }
  return coredcc::setValue(ctx, *rp, value);
}
Status willChange(Context &ctx, const string &path)
{
  CDCC_TRY(slotGate(ctx, "willChange", {"exec"}));
  BlockSnapshot *snap = detail::runningSnapshot(ctx);
  if (!snap) {
    return error(StatusCode::FailedPrecondition,
                 "willChange: only from the exec of a command defined with snapshotUndo");
  }
  Result<ResolvedPath> rp = resolve(ctx, view(path));
  if (!rp.ok()) {
    return rp.status();
  }
  const OwnerKey &owner = rp->canonical.owner;
  if (owner.kind != OwnerKey::Kind::Block || !ctx.library()) {
    const std::string p(view(path));
    const bool pointer = rp->kind == ResolvedPath::Kind::Member &&
                         rp->member->def().kind() == PropKind::Pointer;
    return error(StatusCode::InvalidArgument,
                 "willChange: '" + p + "' isn't in a block" +
                     (pointer ? ". For the block it points to, name a member of that: '" +
                                    p + ".<member>'"
                              : ": undo it in the command's own undo"));
  }
  return snap->willChange(ctx, ctx.library()->find(owner.block));
}
Status changedNothing(Context &ctx)
{
  CDCC_TRY(detail::kernelGate(ctx, "changedNothing"));
  if (!inForeignSlot(ctx.runtime(),
                     coredcc::detail::ifaceDesc<Command>(),
                     {"exec", "finishInteractive"}))
  {
    return error(StatusCode::FailedPrecondition,
                 "changedNothing: only from a command's exec or finishInteractive");
  }
  ctx.setChangedNothing(true);
  return Status();
}
BagResult invoke(Context &ctx, const string &invocation)
{
  if (Status s = slotGate(ctx, "invoke", {"exec"}); !s.ok()) {
    return failed<BagResult>(std::move(s));
  }
  CommandExecutor *ex = ctx.executor();
  if (!inForeignCall(ctx.runtime()) || !ex) {
    Result<PropertyBag> r = coredcc::invoke(ctx, view(invocation));
    return r.ok() ? ok<BagResult>(std::move(r).value()) : failed<BagResult>(r.status());
  }
  /* From a script command's exec: a sub-command, as setValue is. */
  Result<Invocation> inv = parseInvocation(view(invocation));
  if (!inv.ok()) {
    return failed<BagResult>(inv.status());
  }
  Runtime &rt = ctx.runtime();
  const CommandDef *def = rt.ext<CommandRegistry>().find(inv->command.c_str());
  if (!def) {
    return failed<BagResult>(rt.ext<CommandRegistry>().unknown(inv->command.c_str()));
  }
  Result<PropertyBag> inputs = inputsFromInvocation(ctx, *def, *inv);
  if (!inputs.ok()) {
    return failed<BagResult>(inputs.status());
  }
  Result<PropertyBag> r = detail::runCommand(ctx, *def, std::move(inputs).value());
  return r.ok() ? ok<BagResult>(std::move(r).value()) : failed<BagResult>(r.status());
}
Status undo(Context &ctx)
{
  CDCC_TRY(slotGate(ctx, "undo", {}));
  if (!ctx.executor()) {
    return error(StatusCode::FailedPrecondition, "undo: the context has no executor");
  }
  return ctx.executor()->undo(ctx);
}
Status redo(Context &ctx)
{
  CDCC_TRY(slotGate(ctx, "redo", {}));
  if (!ctx.executor()) {
    return error(StatusCode::FailedPrecondition, "redo: the context has no executor");
  }
  return ctx.executor()->redo(ctx);
}
/* The executor's group calls, gated as undo is. */
static Status withGroups(Context &ctx,
                         const char *what,
                         Status (CommandExecutor::*fn)(Context &))
{
  CDCC_TRY(slotGate(ctx, what, {}));
  if (!ctx.executor()) {
    return error(StatusCode::FailedPrecondition,
                 std::string(what) + ": the context has no executor");
  }
  return (ctx.executor()->*fn)(ctx);
}
Status beginGroup(Context &ctx, const string &label)
{
  CDCC_TRY(slotGate(ctx, "beginGroup", {}));
  if (!ctx.executor()) {
    return error(StatusCode::FailedPrecondition, "beginGroup: the context has no executor");
  }
  return ctx.executor()->beginGroup(ctx, view(label));
}
Status endGroup(Context &ctx)
{
  return withGroups(ctx, "endGroup", &CommandExecutor::endGroup);
}
Status rewindGroup(Context &ctx)
{
  return withGroups(ctx, "rewindGroup", &CommandExecutor::rewindGroup);
}
int32_t groupDepth(Context &ctx)
{
  return ctx.executor() ? int32_t(ctx.executor()->groupDepth()) : 0;
}
static BoolResult historyCan(Context &ctx, const char *what, bool undo)
{
  if (Status s = detail::kernelGate(ctx, what); !s.ok()) {
    return failed<BoolResult>(std::move(s));
  }
  CommandExecutor *ex = ctx.executor();
  if (!ex) {
    return failed<BoolResult>(error(StatusCode::FailedPrecondition,
                                    std::string(what) + ": the context has no executor"));
  }
  UndoHistory *h = ex->history();
  return ok<BoolResult>(h && (undo ? h->canUndo() : h->canRedo()));
}
BoolResult canUndo(Context &ctx)
{
  return historyCan(ctx, "canUndo", true);
}
BoolResult canRedo(Context &ctx)
{
  return historyCan(ctx, "canRedo", false);
}
HistoryStateResult historyState(Context &ctx)
{
  if (Status s = detail::kernelGate(ctx, "historyState"); !s.ok()) {
    return failed<HistoryStateResult>(std::move(s));
  }
  CommandExecutor *ex = ctx.executor();
  if (!ex) {
    return failed<HistoryStateResult>(
        error(StatusCode::FailedPrecondition, "historyState: the context has no executor"));
  }
  const HistoryState s = ex->history() ? ex->history()->state() : HistoryState();
  HistoryStateResult r;
  r.value.serial = double(s.serial);
  r.value.undoId = double(s.undoId);
  r.value.redoId = double(s.redoId);
  r.value.oldestId = double(s.oldestId);
  return r;
}
StringResult historyNotice(Context &ctx)
{
  if (Status s = detail::kernelGate(ctx, "historyNotice"); !s.ok()) {
    return failed<StringResult>(std::move(s));
  }
  CommandExecutor *ex = ctx.executor();
  if (!ex) {
    return failed<StringResult>(error(StatusCode::FailedPrecondition,
                                      "historyNotice: the context has no executor"));
  }
  const std::string notice(ex->history() ? ex->history()->lastNotice()
                                         : std::string_view());
  return ok<StringResult>(string(notice.c_str()));
}

const litestl::binding::types::Struct<HistoryIds> *HistoryIds::defineBindings()
{
  static litestl::binding::types::Struct<HistoryIds> *st = nullptr;
  if (!st) {
    litestl::alloc::PermanentGuard guard;
    st = new litestl::binding::types::Struct<HistoryIds>("coredcc::HistoryIds",
                                                         sizeof(HistoryIds));
    BIND_STRUCT_DEFAULT_CONSTRUCTOR(st);
    BIND_STRUCT_COPY_CONSTRUCTOR(st);
    BIND_STRUCT_MEMBER(st, serial);
    BIND_STRUCT_MEMBER(st, undoId);
    BIND_STRUCT_MEMBER(st, redoId);
    BIND_STRUCT_MEMBER(st, oldestId);
  }
  return st;
}

/* ---- result struct descriptors ---- */

CDCC_RESULT_BINDINGS(BoolResult)
CDCC_RESULT_BINDINGS(HistoryStateResult)
CDCC_RESULT_BINDINGS(IntResult)
CDCC_RESULT_BINDINGS(FloatResult)
CDCC_RESULT_BINDINGS(StringResult)
CDCC_RESULT_BINDINGS(ValueResult)
CDCC_RESULT_BINDINGS(BagResult)

} // namespace coredcc::script
