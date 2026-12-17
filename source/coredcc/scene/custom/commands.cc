/* core.customProperty.add, .edit, .remove and .rename (plan §4.9). Their undo keeps the sets
 * of definitions before and after, by pointer, the one slot a removal took out, and the one
 * value an edit changed; undo and redo put those back in place (install), so the other
 * properties' values stay as they are, a write made outside the history included. */
#include "coredcc/scene/custom/internal.h"

#include "coredcc/api/struct.h"
#include "coredcc/base/kit.h"
#include "coredcc/command/block_edits.h"
#include "coredcc/command/history_block.h"
#include "coredcc/command/literal.h"
#include "coredcc/props/def_data.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"
#include "litestl/util/map.h"

#include <cmath>
#include <iterator>
#include <limits>
#include <string>

namespace coredcc::custom {

namespace lbt = litestl::binding::types;

namespace {

enum class Op : uint8_t { Add, Remove, Rename, Edit };

const char *commandOf(Op op)
{
  return op == Op::Add      ? kAddCustomPropertyCommand
         : op == Op::Remove ? kRemoveCustomPropertyCommand
         : op == Op::Edit   ? kEditCustomPropertyCommand
                            : kRenameCustomPropertyCommand;
}

Status inputError(const char *input, const std::string &why)
{
  return Status::error(StatusCode::InvalidArgument, (std::string(input) + ": " + why).c_str());
}

std::string_view stringInput(Context &ctx, const char *name)
{
  const litestl::util::string *s = ctx.inputs()->get(name)->tryString();
  return s ? std::string_view(s->c_str(), size_t(s->size())) : std::string_view();
}

bool given(Context &ctx, const char *name)
{
  return !ctx.inputs()->get(name)->isUndefined();
}

/* The `block` input, which may have custom properties edited now. */
Result<BlockHandle> targetBlock(Context &ctx, Op op)
{
  Result<BlockHandle> h = detail::blockInput(ctx);
  if (!h.ok()) {
    return h;
  }
  CDCC_TRY(checkBlock(*ctx.library(), *h, commandOf(op)));
  return h;
}

/* The `name` input, as a property the block has. */
Status checkHas(const DefSet *set, std::string_view name)
{
  if (set && set->indexOf(name) >= 0) {
    return Status();
  }
  return Status::error(
      StatusCode::NotFound,
      ("name: the block has no custom property '" + std::string(name) + "'").c_str());
}

constexpr const char *kNumericInputs[] = {"hardMin", "hardMax", "softMin", "softMax",
                                           "step", "precision", "unit", "displayUnit"};

double floatInput(Context &ctx, const char *name, double absent)
{
  const PropValue *v = ctx.inputs()->get(name);
  return v->isUndefined() ? absent : v->asFloat();
}

/* The definition add's inputs describe. The rules between inputs are here, as canRun
 * checks them: the bag conforms each input alone. */
Result<PropertyDef> definitionOf(Context &ctx)
{
  const int64_t kindKey = ctx.inputs()->get("kind")->asEnum();
  const bool list = kindKey == kListKindKey;
  if (list != given(ctx, "itemKind")) {
    return inputError("itemKind", list ? "a LIST needs its item kind"
                                       : "only a LIST has an item kind");
  }
  const std::optional<Kind> found =
      kindOfKeys(kindKey, list ? ctx.inputs()->get("itemKind")->asEnum() : -1);
  if (!found) {
    return inputError("kind", "not a kind custom properties take");
  }
  const Kind kind = *found;
  const KindInfo &info = kindInfo(kind);
  const std::string name(stringInput(ctx, "name"));
  CDCC_TRY(checkName(name, "name"));
  const bool pointers = holdsPointers(kind);
  if (given(ctx, "target") != pointers) {
    return inputError("target", pointers ? "a POINTER, or a LIST of them, needs its target struct"
                                         : "only a POINTER, or a LIST of them, has a target");
  }
  if (pointers && given(ctx, "default")) {
    return inputError("default", "a POINTER, or a LIST of them, has no default");
  }
  StructId target;
  if (pointers) {
    const std::string_view struct_ = stringInput(ctx, "target");
    target = StructId::of(struct_);
    if (!ctx.runtime().ext<ApiRegistry>().find(target)) {
      return Status::error(StatusCode::NotFound,
                           ("target: no struct '" + std::string(struct_) + "' is registered").c_str());
    }
  }
  /* What the numeric inputs, the subtype and the items describe: a list's item. */
  PropertyDef inner = info.item == PropKind::Pointer
                          ? PropertyDef::pointerProp("item", target).access(PropAccess::Optional)
                      : info.prop == PropKind::Pointer
                          ? PropertyDef::pointerProp(name, target).access(PropAccess::Optional)
                      : list ? PropertyDef(info.item, "item")
                             : PropertyDef(info.prop, name);
  for (const char *input : kNumericInputs) {
    if (given(ctx, input) && !inner.numeric()) {
      return inputError(input, kNumericOnly);
    }
  }
  if (inner.numeric()) {
    constexpr double kInf = std::numeric_limits<double>::infinity();
    if (given(ctx, "hardMin") || given(ctx, "hardMax")) {
      inner.range(floatInput(ctx, "hardMin", -kInf), floatInput(ctx, "hardMax", kInf));
    }
    if (given(ctx, "softMin") || given(ctx, "softMax")) {
      inner.softRange(floatInput(ctx, "softMin", -kInf), floatInput(ctx, "softMax", kInf));
    }
    if (given(ctx, "step")) {
      inner.step(ctx.inputs()->get("step")->asFloat());
    }
    if (given(ctx, "precision")) {
      inner.precision(int(ctx.inputs()->get("precision")->asInt()));
    }
    if (given(ctx, "unit") || given(ctx, "displayUnit")) {
      inner.unit(given(ctx, "unit") ? UnitFamily(ctx.inputs()->get("unit")->asEnum())
                                    : UnitFamily::None,
                 stringInput(ctx, "displayUnit"));
    }
  }
  if (given(ctx, "subtype")) {
    inner.subtype(PropSubtype(ctx.inputs()->get("subtype")->asEnum()));
  }
  const bool items = info.prop == PropKind::Enum || info.prop == PropKind::Flags;
  if (given(ctx, "items") != items) {
    return inputError("items", items ? "an ENUM or FLAGS needs its items"
                                     : "only an ENUM or FLAGS has items");
  }
  if (items) {
    const PropValue &keys = *ctx.inputs()->get("items");
    if (info.prop == PropKind::Flags && keys.listSize() > size_t(kMaxFlagsItems)) {
      return inputError("items", "FLAGS have at most 63 items");
    }
    for (int i = 0; i < int(keys.listSize()); i++) {
      const PropValue key = keys.listItem(size_t(i));
      inner.item(key.asString().c_str(), info.prop == PropKind::Flags ? int64_t(uint64_t(1) << i) : i);
    }
  }
  PropertyDef def = list ? PropertyDef::listProp(name, inner) : inner;
  /* The same without a hard range: a default it would clamp is refused, not changed. */
  PropertyDef open = inner;
  if (open.numeric()) {
    constexpr double kInf = std::numeric_limits<double>::infinity();
    open.range(-kInf, kInf);
  }
  open = list ? PropertyDef::listProp(name, open) : open;
  if (given(ctx, "uiName")) {
    def.uiName(stringInput(ctx, "uiName"));
  }
  def.description(stringInput(ctx, "description"));
  const bool optional = given(ctx, "optional") && ctx.inputs()->get("optional")->asBool();
  if (optional) {
    if (given(ctx, "default")) {
      return inputError("default", "an Optional property has no default");
    }
    def.access(PropAccess::Optional);
  }
  if (given(ctx, "default")) {
    Result<PropValue> v = parseLiteralText(ctx.runtime(), def, stringInput(ctx, "default"));
    if (!v.ok()) {
      return Status::error(v.status().code(),
                           (std::string("default: ") + v.status().message()).c_str());
    }
    Result<PropValue> unclamped =
        parseLiteralText(ctx.runtime(), open, stringInput(ctx, "default"));
    if (!unclamped.ok() || *unclamped != *v) {
      return inputError("default", "outside the range (min, max)");
    }
    def.defaultValue(std::move(v).value());
  }
  return def;
}

/* What edit's inputs give. */
DefEdit editOf(Context &ctx)
{
  DefEdit e;
  const auto text = [&](const char *name, std::optional<std::string> &out) {
    if (given(ctx, name)) {
      out = std::string(stringInput(ctx, name));
    }
  };
  const auto number = [&](const char *name, std::optional<double> &out) {
    if (given(ctx, name)) {
      out = ctx.inputs()->get(name)->asFloat();
    }
  };
  text("uiName", e.uiName);
  text("description", e.description);
  text("displayUnit", e.displayUnit);
  text("default", e.defaultText);
  number("hardMin", e.hardMin);
  number("hardMax", e.hardMax);
  number("softMin", e.softMin);
  number("softMax", e.softMax);
  number("step", e.step);
  if (given(ctx, "precision")) {
    e.precision = ctx.inputs()->get("precision")->asInt();
  }
  if (given(ctx, "subtype")) {
    e.subtype = PropSubtype(ctx.inputs()->get("subtype")->asEnum());
  }
  if (given(ctx, "unit")) {
    e.unit = UnitFamily(ctx.inputs()->get("unit")->asEnum());
  }
  if (given(ctx, "optional")) {
    e.optional = ctx.inputs()->get("optional")->asBool();
  }
  if (given(ctx, "items")) {
    const PropValue &keys = *ctx.inputs()->get("items");
    e.items.emplace();
    for (size_t i = 0; i < keys.listSize(); i++) {
      e.items->push_back(keys.listItem(i).asString().c_str());
    }
  }
  if (given(ctx, "clear")) {
    e.clear = uint32_t(ctx.inputs()->get("clear")->asFlags());
  }
  return e;
}

/* What a run found, for canRun and exec: the sets before and after. Making `after` checks
 * that a save can write it (FieldLayout takes the definitions), once for both. */
struct Plan {
  BlockHandle block;
  DefSetPtr before, after;
};

Result<Plan> plan(Context &ctx, Op op)
{
  Result<BlockHandle> h = targetBlock(ctx, op);
  if (!h.ok()) {
    return h.status();
  }
  Library &lib = *ctx.library();
  Plan p;
  p.block = *h;
  p.before = setOf(lib, *h);
  const std::string_view name = stringInput(ctx, "name");
  SetParts parts;
  if (p.before) {
    parts = p.before->parts();
  }
  switch (op) {
  case Op::Add: {
    Result<PropertyDef> def = definitionOf(ctx);
    if (!def.ok()) {
      return def.status();
    }
    CDCC_TRY(checkNewDef(p.before.get(), *def, kAddCustomPropertyCommand));
    CDCC_TRY(checkTarget(ctx.runtime(), *def, kAddCustomPropertyCommand));
    CDCC_TRY(checkUnreadName(lib, *h, def->apiName().c_str(), kAddCustomPropertyCommand));
    appendDef(parts, *def);
    break;
  }
  case Op::Remove:
    CDCC_TRY(checkHas(p.before.get(), name));
    removeAt(parts, p.before->indexOf(name));
    break;
  case Op::Edit: {
    CDCC_TRY(checkHas(p.before.get(), name));
    CDCC_TRY(checkUnreadName(lib, *h, name, kEditCustomPropertyCommand));
    const int i = p.before->indexOf(name);
    Result<EditedDef> edited = editDef(ctx.runtime(), parts, i, editOf(ctx));
    CDCC_TRY(edited.status());
    const Slot *slot = dataOf(lib, *h)->find(name);
    CDCC_TRY(carriedValue(*slot->def, edited->def, slot->value).status());
    replaceAt(parts, i, std::move(edited).value());
    break;
  }
  case Op::Rename: {
    CDCC_TRY(checkHas(p.before.get(), name));
    const std::string_view to = stringInput(ctx, "to");
    CDCC_TRY(checkName(to, "to"));
    if (to == name) {
      return inputError("to", "is the property's name already: a rename to it changes nothing");
    }
    if (p.before->indexOf(to) >= 0) {
      return Status::error(StatusCode::AlreadyExists,
                           ("to: the block has a custom property '" + std::string(to) + "'")
                               .c_str());
    }
    CDCC_TRY(checkUnreadName(lib, *h, to, kRenameCustomPropertyCommand));
    renameAt(parts, p.before->indexOf(name), to);
    break;
  }
  }
  Result<DefSetPtr> after = internSet(lib, std::move(parts));
  if (!after.ok()) {
    return after.status();
  }
  p.after = std::move(after).value();
  if (op == Op::Edit && p.after == p.before) {
    return Status::error(StatusCode::InvalidArgument,
                         (std::string(kEditCustomPropertyCommand) + ": '" + std::string(name) +
                          "' is as asked already: the edit changes nothing")
                             .c_str());
  }
  return p;
}

/* One command of the four. */
template <Op op> struct DefsCommand {
  HistoryBlock block;
  DefSetPtr before, after;
  /* Remove's or edit's property, or rename's old name; and rename's new one. */
  litestl::util::string name, to;
  /* Remove's slot, while the property isn't on the block. */
  std::optional<KeptSlot> kept;
  /* The value edit changed. */
  std::optional<EditedValue> edited;
  /* The blocks the kept slot's pointers name, pinned (history pins) until the discard, so
   * that a target deleted while the property is gone comes back with the undo. */
  litestl::util::Vector<HistoryBlock> pins;

  void pinKept(Library &lib)
  {
    if (!kept || !kept->cells) {
      return;
    }
    /* A list can name 100,000 blocks. */
    litestl::util::Map<BlockId, bool> pinned;
    for (const HistoryBlock &p : pins) {
      pinned.add(p.id(), true);
    }
    for (const RefCell &c : kept->cells->cells()) {
      if (c.isNull() || pinned.lookup_ptr(c.target)) {
        continue;
      }
      if (const BlockHandle h = lib.find(c.target)) {
        pinned.add(c.target, true);
        pins.append(HistoryBlock(lib, h));
      }
    }
  }

  Moves moves(bool forward)
  {
    Moves m;
    if (op == Op::Rename) {
      m.renamedFrom = forward ? name.c_str() : to.c_str();
      m.renamedTo = forward ? to.c_str() : name.c_str();
    }
    if (op == Op::Remove) {
      m.keptName = name.c_str();
      m.kept = &kept;
    }
    if (op == Op::Edit) {
      m.editedName = name.c_str();
      m.edited = &edited;
      m.forward = forward;
    }
    return m;
  }
  Status canRun(Context &ctx) const
  {
    return plan(ctx, op).status();
  }
  Status exec(Context &ctx)
  {
    Result<Plan> p = plan(ctx, op);
    if (!p.ok()) {
      return p.status();
    }
    Library &lib = *ctx.library();
    block = HistoryBlock(lib, p->block);
    before = p->before;
    after = p->after;
    name = litestl::util::string(std::string(stringInput(ctx, "name")).c_str());
    if (op == Op::Rename) {
      to = litestl::util::string(std::string(stringInput(ctx, "to")).c_str());
    }
    Moves m = moves(true);
    m.strict = true;
    CDCC_TRY(install(lib, p->block, before, after, m));
    pinKept(lib);
    return Status();
  }
  Status apply(Context &ctx, bool forward)
  {
    Result<Library *> lib = detail::libraryOf(ctx, block.library());
    if (!lib.ok()) {
      return lib.status();
    }
    CDCC_TRY(install(**lib, block.get(), forward ? before : after, forward ? after : before,
                     moves(forward)));
    pinKept(**lib);
    return Status();
  }
  void undo(Context &ctx)
  {
    if (Status s = apply(ctx, false); !s.ok()) {
      ctx.runtime().setStickyError(std::move(s));
    }
  }
  Status redo(Context &ctx)
  {
    return apply(ctx, true);
  }
  /* Only whether the document is there. What the block has now isn't asked: an earlier
   * step of the same undo or redo may change it (bring the block or the attachment back,
   * or the definitions this step expects). The act fails if they aren't there by then. */
  Status check(Context &ctx) const
  {
    Result<Library *> lib = detail::libraryOf(ctx, block.library());
    if (lib.ok()) {
      return Status();
    }
    return !block.library() ? Status::error(StatusCode::HistoryLost, lib.status().message())
                            : lib.status();
  }
  Status checkUndo(Context &ctx) const
  {
    return check(ctx);
  }
  Status checkRedo(Context &ctx) const
  {
    return check(ctx);
  }
  /* The sets are shared, and counted where they were made: not here. */
  uint64_t byteSize() const
  {
    uint64_t n = sizeof(*this) + uint64_t(name.size() + to.size()) +
                 uint64_t(pins.size()) * sizeof(HistoryBlock);
    if (kept) {
      n += sizeof(KeptSlot) + uint64_t(kept->value.deepBytes());
      if (kept->cells) {
        n += sizeof(RefCells) + uint64_t(kept->cells->size()) * sizeof(RefCell);
      }
    }
    if (edited) {
      n += uint64_t(edited->was.deepBytes() + edited->now.deepBytes());
    }
    return n;
  }
  /* Destroys no attachment data: the sets are shared, and a kept slot is the record's. */
  void discard()
  {
    block.release();
    before.reset();
    after.reset();
    kept.reset();
    edited.reset();
    pins.clear();
  }
  static lbt::Struct<DefsCommand> *defineBindings()
  {
    static lbt::Struct<DefsCommand> *st = nullptr;
    if (!st) {
      litestl::alloc::PermanentGuard guard;
      const char *names[] = {"coredcc::AddCustomPropertyCommand",
                             "coredcc::RemoveCustomPropertyCommand",
                             "coredcc::RenameCustomPropertyCommand",
                             "coredcc::EditCustomPropertyCommand"};
      st = new lbt::Struct<DefsCommand>(names[int(op)], sizeof(DefsCommand));
      BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
      BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
      BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
      BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
      BIND_STRUCT_METHOD(st, checkUndo, MARGS("ctx"));
      BIND_STRUCT_METHOD(st, checkRedo, MARGS("ctx"));
      BIND_STRUCT_METHOD(st, byteSize, MARGS());
      BIND_STRUCT_METHOD(st, discard, MARGS());
    }
    return st;
  }
};

constexpr PropAccess kFlat = PropAccess::Optional | PropAccess::NotRemembered;

PropertyDef nameInput(const char *name, const char *text)
{
  return PropertyDef::stringProp(name).description(text).access(PropAccess::NotRemembered);
}

PropertyDef kindInput()
{
  PropertyDef d = PropertyDef::enumProp("kind");
  for (int i = 0; i < int(kListKindKey); i++) {
    d.item(kindInfo(Kind(i)).key, i);
  }
  return d.item("LIST", kListKindKey)
      .item("POINTER", kPointerKindKey)
      .description("What the property holds")
      .access(PropAccess::NotRemembered);
}

PropertyDef itemKindInput()
{
  PropertyDef d = PropertyDef::enumProp("itemKind");
  for (int i = int(Kind::BoolList); i <= int(Kind::PointerList); i++) {
    d.item(kindInfo(Kind(i)).itemKey, i - int(Kind::BoolList));
  }
  return d.description("What a LIST's items are").access(kFlat);
}

PropertyDef subtypeInput()
{
  static constexpr const char *kKeys[] = {"NONE", "COLOR", "COLOR_GAMMA", "ANGLE",
                                         "DISTANCE", "FACTOR", "PERCENTAGE", "TIME",
                                         "DIRECTION", "EULER", "XYZ", "FILE_PATH",
                                         "PASSWORD"};
  PropertyDef d = PropertyDef::enumProp("subtype");
  for (int i = 0; i < int(std::size(kKeys)); i++) {
    d.item(kKeys[i], i);
  }
  return d.description("What the value means, for a UI (of a list: its items)").access(kFlat);
}

PropertyDef unitInput()
{
  PropertyDef d = PropertyDef::enumProp("unit");
  for (int i = 0; i < kUnitFamilyCount; i++) {
    d.item(defdata::unitKey(UnitFamily(i)), i); /* the keys a def file has */
  }
  return d.description("The unit family of a numeric kind, by its def-data key").access(kFlat);
}

/* The inputs of add and edit that say what a definition holds. */
void defInputs(CommandDef &def)
{
  def.input(PropertyDef::stringProp("uiName").uiName("UI Name").access(kFlat))
      .input(PropertyDef::stringProp("description").access(kFlat))
      .input(subtypeInput())
      .input(PropertyDef::boolProp("optional")
                 .description("Whether it may have no value; then it has no default")
                 .access(kFlat))
      .input(PropertyDef::floatProp("hardMin").description("The hard range").access(kFlat))
      .input(PropertyDef::floatProp("hardMax").access(kFlat))
      .input(PropertyDef::floatProp("softMin").description("A UI's range").access(kFlat))
      .input(PropertyDef::floatProp("softMax").access(kFlat))
      .input(PropertyDef::floatProp("step").access(kFlat))
      .input(PropertyDef::intProp("precision")
                 .description("Decimals a UI shows")
                 .range(0, 15)
                 .access(kFlat))
      .input(unitInput())
      .input(PropertyDef::stringProp("displayUnit")
                 .description("The unit of the family that a UI shows: cm")
                 .access(kFlat))
      .input(PropertyDef::listProp("items", PropertyDef::stringProp("item"))
                 .description("The keys of an ENUM or FLAGS, in order")
                 .access(kFlat))
      .input(PropertyDef::stringProp("default")
                 .description("A literal of the property: 0.5, (1, 0, 0), A, \"A|B\"")
                 .access(kFlat));
}

PropertyDef blockInput()
{
  return PropertyDef::pointerProp("block", StructId())
      .description("The block whose custom properties change");
}

} // namespace

} // namespace coredcc::custom

namespace coredcc {

using namespace custom;

Status registerCustomPropertyCommands(Runtime &rt)
{
  CoreKitScope kitScope(rt);
  CommandDef add(kAddCustomPropertyCommand);
  add.uiName("Add Custom Property")
      .description("Defines a property on a block, unset")
      .flags(CommandFlags::RerunSafe)
      .input(blockInput())
      .input(nameInput("name", "An identifier"))
      .input(kindInput())
      .input(itemKindInput())
      .input(PropertyDef::stringProp("target")
                 .description("The struct a POINTER, or a LIST of them, points to: "
                              "coredcc.Object")
                 .access(kFlat));
  defInputs(add);
  CDCC_TRY(detail::addCommandOnce<DefsCommand<Op::Add>>(rt, std::move(add)));

  CommandDef edit(kEditCustomPropertyCommand);
  edit.uiName("Edit Custom Property")
      .description("Changes parts of a property a user defined on a block; those not given "
                   "stay, and so does its value")
      .flags(CommandFlags::RerunSafe)
      .input(blockInput())
      .input(nameInput("name", "The property's name"))
      .input(PropertyDef::flagsProp("clear")
                 .item("HARD_MIN", kClearHardMin)
                 .item("HARD_MAX", kClearHardMax)
                 .item("SOFT_MIN", kClearSoftMin)
                 .item("SOFT_MAX", kClearSoftMax)
                 .item("DEFAULT", kClearDefault)
                 .description("Parts to take away")
                 .access(kFlat));
  defInputs(edit);
  CDCC_TRY(detail::addCommandOnce<DefsCommand<Op::Edit>>(rt, std::move(edit)));

  CommandDef remove(kRemoveCustomPropertyCommand);
  remove.uiName("Remove Custom Property")
      .description("Removes a property a user defined on a block, and its value")
      .flags(CommandFlags::RerunSafe)
      .input(blockInput())
      .input(nameInput("name", "The property's name"));
  CDCC_TRY(detail::addCommandOnce<DefsCommand<Op::Remove>>(rt, std::move(remove)));

  CommandDef rename(kRenameCustomPropertyCommand);
  rename.uiName("Rename Custom Property")
      .description("Renames a property a user defined on a block; its value stays")
      .flags(CommandFlags::RerunSafe)
      .input(blockInput())
      .input(nameInput("name", "The property's name"))
      .input(nameInput("to", "The new name, an identifier"));
  return detail::addCommandOnce<DefsCommand<Op::Rename>>(rt, std::move(rename));
}

} // namespace coredcc
