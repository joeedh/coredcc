#include "coredcc/scene/active_attributes.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/api/resolve.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/base/kit.h"
#include "coredcc/command/block_edits.h"
#include "coredcc/command/history_block.h"
#include "coredcc/command/set_property.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/scene/commands.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/render_instances.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <string>

namespace coredcc {

namespace lbt = litestl::binding::types;

namespace {

constexpr int kSlots = 3;
/* The members, by slot. */
constexpr const char *kMembers[kSlots] = {"uvSet", "colorSet", "normalSet"};
constexpr const char *kMemberNames[kSlots] = {"UV Set", "Color Set", "Normal Set"};
constexpr const char *kMemberText[kSlots] = {
    "The set that a bare `uv` means, and whose tangents a bare `tangent` means",
    "The set that a bare `color` means",
    "The set that a bare `normal` means",
};

/* The attachment's data: a set's name for each slot, empty for none. */
struct ActiveAttributes {
  std::string sets[kSlots];

  bool none() const
  {
    return sets[0].empty() && sets[1].empty() && sets[2].empty();
  }
};

const TypeId kType = TypeId::of(kActiveAttributesType);

/* The slot a role reads. Tangents are those of the UV set. */
int slotOf(GeometryRole role)
{
  switch (role) {
  case GeometryRole::Uv:
  case GeometryRole::Tangent:
    return 0;
  case GeometryRole::Color:
    return 1;
  case GeometryRole::Normal:
    return 2;
  case GeometryRole::Face:
  case GeometryRole::None:
    break;
  }
  return -1;
}

constexpr GeometryRole kRoles[kSlots] = {GeometryRole::Uv,
                                         GeometryRole::Color,
                                         GeometryRole::Normal};

struct ActiveAttributesProvider {
  void destroy(void *data)
  {
    litestl::alloc::Delete(static_cast<ActiveAttributes *>(data));
  }
  void *copy(const Datablock &, const void *data, const Datablock &)
  {
    ActiveAttributes *made = litestl::alloc::New<ActiveAttributes>("ActiveAttributes");
    *made = *static_cast<const ActiveAttributes *>(data);
    return made;
  }
  Status serialize(const Datablock &, const void *data, BlockWriter &out) const
  {
    for (const std::string &set : static_cast<const ActiveAttributes *>(data)->sets) {
      out.bytes().str(set);
    }
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    ActiveAttributes *made = litestl::alloc::New<ActiveAttributes>("ActiveAttributes");
    for (std::string &set : made->sets) {
      set = std::string(in.bytes().str());
    }
    if (made->none()) {
      /* No names is no attachment, and coredcc never writes one: the file is damaged, or
       * made by hand. The loader keeps what it can't read as it is. */
      litestl::alloc::Delete(made);
      return Status::error(StatusCode::InvalidArgument, "active attributes with no names");
    }
    in.setData(made);
    return Status();
  }
  Status assign(const Datablock &, void *data, BlockReader &in)
  {
    ActiveAttributes read;
    for (std::string &set : read.sets) {
      set = std::string(in.bytes().str());
    }
    CDCC_TRY(in.finished());
    if (read.none()) {
      return Status::error(StatusCode::InvalidArgument, "active attributes with no names");
    }
    *static_cast<ActiveAttributes *>(data) = std::move(read);
    return Status();
  }
  /* No `create`: core.block.attach would make a block with three empty names, which is
   * "none" a second way. The names are set through setActiveAttribute. */
  static lbt::Struct<ActiveAttributesProvider> *defineBindings()
  {
    static lbt::Struct<ActiveAttributesProvider> *st = nullptr;
    if (!st) {
      litestl::alloc::PermanentGuard guard;
      st = new lbt::Struct<ActiveAttributesProvider>("coredcc::ActiveAttributesProvider",
                                                     sizeof(ActiveAttributesProvider));
      BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
      BIND_STRUCT_METHOD(st, copy, MARGS("from", "data", "to"));
      BIND_STRUCT_METHOD(st, serialize, MARGS("block", "data", "out"));
      BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
      BIND_STRUCT_METHOD(st, assign, MARGS("block", "data", "in"));
    }
    return st;
  }
};

const ActiveAttributes *dataOf(const Library &lib, BlockHandle block)
{
  return static_cast<const ActiveAttributes *>(lib.attachment(block, kType));
}

/* Whether the block's attachment is one this build couldn't read. */
bool unread(const Library &lib, BlockHandle block)
{
  return lib.hasAttachment(block, kType) && !lib.attachment(block, kType);
}

Status unreadError()
{
  return Status::error(StatusCode::FailedPrecondition,
                       "the block's active attributes can't be read (written by a newer "
                       "coredcc, or damaged), and are kept as they are");
}

/* The block a struct instance belongs to: the data block's own struct, or this type's. */
BlockHandle blockOf(const PointerRef &self, Context &ctx)
{
  const Library *lib = ctx.library();
  return lib && self.owner.kind == OwnerKey::Kind::Block ? lib->find(self.owner.block)
                                                         : BlockHandle();
}

} // namespace

std::string_view activeAttribute(const Library &lib, BlockHandle block, GeometryRole role)
{
  const int slot = slotOf(role);
  const ActiveAttributes *data = slot < 0 ? nullptr : dataOf(lib, block);
  return data ? std::string_view(data->sets[slot]) : std::string_view();
}

Status
setActiveAttribute(Library &lib, BlockHandle block, GeometryRole role, std::string_view set)
{
  const int slot = role == GeometryRole::Tangent ? -1 : slotOf(role);
  if (slot < 0) {
    return Status::error(StatusCode::InvalidArgument,
                         "setActiveAttribute: the role is uv, color or normal");
  }
  if (set.find('\0') != std::string_view::npos) {
    /* A file can't hold one, so the name would be another after a save. */
    return Status::error(StatusCode::InvalidArgument,
                         "setActiveAttribute: a set's name can't hold a NUL");
  }
  const Datablock *b = lib.get(block);
  if (!b) {
    return Status::error(StatusCode::NotFound, "setActiveAttribute: no such block");
  }
  if (unread(lib, block)) {
    return unreadError();
  }
  ChangeBus &bus = lib.runtime().ext<ChangeBus>();
  const OwnerKey owner = OwnerKey::ofBlock(b->id());
  ActiveAttributes *data = static_cast<ActiveAttributes *>(lib.attachment(block, kType));
  if (!data) {
    if (set.empty()) {
      return Status(); /* none stays none */
    }
    data = litestl::alloc::New<ActiveAttributes>("ActiveAttributes");
    data->sets[slot] = std::string(set);
    if (Status s = lib.attach(block, kType, data); !s.ok()) {
      litestl::alloc::Delete(data);
      return s;
    }
    bus.notify(owner, "attachments");
    bus.notify(owner, kMembers[slot]);
    return Status();
  }
  if (data->sets[slot] == set) {
    return Status();
  }
  bool last = set.empty();
  for (int other = 0; other < kSlots; other++) {
    last = last && (other == slot || data->sets[other].empty());
  }
  if (!last) {
    data->sets[slot] = std::string(set);
    bus.notify(owner, kMembers[slot]);
    return Status();
  }
  /* The last name goes: no names is no attachment. Detached first, so that a refused
   * detach leaves the name. */
  Result<void *> detached = lib.detach(block, kType);
  if (!detached.ok()) {
    return detached.status();
  }
  litestl::alloc::Delete(static_cast<ActiveAttributes *>(*detached));
  bus.notify(owner, "attachments");
  bus.notify(owner, kMembers[slot]);
  return Status();
}

void resolveGeometryName(const Library &lib,
                         BlockHandle block,
                         std::string_view name,
                         std::string &out)
{
  out.assign(name);
  const GeometryName parsed = parseGeometryName(name);
  if (parsed.role == GeometryRole::None || !parsed.set.empty()) {
    return;
  }
  const std::string_view set = activeAttribute(lib, block, parsed.role);
  if (!set.empty()) {
    out += ':';
    out += set;
  }
}

/* ---- core.attribute.setActive ---- */

namespace {

/* Owns its undo: the names it changed, before and after. Undo and redo put those back
 * through setActiveAttribute, which attaches and detaches as needed, and leave the other
 * names as they are: a host may have written them since, with no undo. */
struct SetActiveAttribute {
  HistoryBlock block;
  std::string before[kSlots], after[kSlots];
  /* Which of them this record changed: one, or more after a fold. */
  bool touched[kSlots] = {false, false, false};
  /* The gesture it was run with by a write by path; 0 for none. */
  uint64_t gesture = 0;

  static Result<BlockHandle> target(Context &ctx)
  {
    Result<BlockHandle> h = detail::blockInput(ctx);
    if (!h.ok()) {
      return h;
    }
    const Library &lib = *ctx.library();
    if (!lib.query<RenderGeometry>(*h) && !lib.query<RenderInstances>(*h)) {
      return Status::error(
          StatusCode::FailedPrecondition,
          "block: the block carries no render geometry and no instances (an object's are "
          "its data block's, unless the object carries its own)");
    }
    if (unread(lib, *h)) {
      return unreadError();
    }
    return h;
  }
  /* The role given; UV, the first, for none. */
  static int64_t roleInput(Context &ctx)
  {
    return ctx.inputs()->get("role")->tryEnum().value_or(0);
  }
  Status canRun(Context &ctx) const
  {
    CDCC_TRY(target(ctx).status());
    const int64_t role = roleInput(ctx);
    return role >= 0 && role < kSlots
               ? Status()
               : Status::error(StatusCode::InvalidArgument,
                               "role: the role is UV, COLOR or NORMAL");
  }
  Status exec(Context &ctx)
  {
    CDCC_TRY(canRun(ctx));
    const BlockHandle h = *target(ctx);
    Library &lib = *ctx.library();
    block = HistoryBlock(lib, h);
    const int slot = int(roleInput(ctx));
    touched[slot] = true;
    before[slot] = std::string(activeAttribute(lib, h, kRoles[slot]));
    /* No `set` clears. */
    const litestl::util::string *set = ctx.inputs()->get("set")->tryString();
    CDCC_TRY(setActiveAttribute(
        lib,
        h,
        kRoles[slot],
        set ? std::string_view(set->c_str(), size_t(set->size())) : std::string_view()));
    after[slot] = std::string(activeAttribute(lib, h, kRoles[slot]));
    return Status();
  }
  Status apply(Context &ctx, const std::string *names)
  {
    Result<Library *> lib = detail::libraryOf(ctx, block.library());
    if (!lib.ok()) {
      return lib.status();
    }
    /* Names that are set come before names that are cleared, so that a block with a name
     * before and after doesn't lose its attachment in between. */
    for (const bool clears : {false, true}) {
      for (int slot = 0; slot < kSlots; slot++) {
        if (touched[slot] && names[slot].empty() == clears) {
          CDCC_TRY(setActiveAttribute(**lib, block.get(), kRoles[slot], names[slot]));
        }
      }
    }
    return Status();
  }
  void undo(Context &ctx)
  {
    if (Status s = apply(ctx, before); !s.ok()) {
      ctx.runtime().setStickyError(std::move(s));
    }
  }
  Status redo(Context &ctx)
  {
    return apply(ctx, after);
  }
  /* Only whether the document is there. What the block has now isn't asked: an earlier
   * step of the same undo or redo may change it (bring the block back, take an unread
   * attachment off). */
  Status check(Context &ctx) const
  {
    Result<Library *> lib = detail::libraryOf(ctx, block.library());
    if (lib.ok()) {
      return Status();
    }
    /* Gone for good, or only a Context of another document: that one can pass. */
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
  /* Writes of one gesture to one block fold: a name typed letter by letter is one step. */
  uint64_t foldKey() const
  {
    if (gesture == 0) {
      return 0;
    }
    const uint64_t k = (block.id().local.hi * 0x9E3779B97F4A7C15ull) ^ block.id().local.lo ^
                       (gesture * 0xC2B2AE3D27D4EB4Full);
    return k ? k : 1;
  }
  bool foldFrom(Command next)
  {
    SetActiveAttribute *n = next.as<SetActiveAttribute>();
    if (!n || n->gesture != gesture || !(n->block.id() == block.id())) {
      return false;
    }
    for (int slot = 0; slot < kSlots; slot++) {
      if (!n->touched[slot]) {
        continue;
      }
      if (!touched[slot]) {
        touched[slot] = true;
        before[slot] = n->before[slot];
      }
      after[slot] = n->after[slot];
    }
    return true;
  }
  uint64_t byteSize() const
  {
    uint64_t bytes = sizeof(*this);
    for (int slot = 0; slot < kSlots; slot++) {
      bytes += before[slot].size() + after[slot].size();
    }
    return bytes;
  }
  void discard()
  {
    block.release();
  }
  static lbt::Struct<SetActiveAttribute> *defineBindings()
  {
    static lbt::Struct<SetActiveAttribute> *st = nullptr;
    if (!st) {
      litestl::alloc::PermanentGuard guard;
      st = new lbt::Struct<SetActiveAttribute>("coredcc::SetActiveAttributeCommand",
                                               sizeof(SetActiveAttribute));
      BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
      BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
      BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
      BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
      BIND_STRUCT_METHOD(st, checkUndo, MARGS("ctx"));
      BIND_STRUCT_METHOD(st, checkRedo, MARGS("ctx"));
      BIND_STRUCT_METHOD(st, byteSize, MARGS());
      BIND_STRUCT_METHOD(st, discard, MARGS());
      BIND_STRUCT_METHOD(st, foldKey, MARGS());
      BIND_STRUCT_METHOD(st, foldFrom, MARGS("next"));
    }
    return st;
  }
};

/* A write of a name by path, with undo: it runs the command, with the gesture, so that
 * the write is one step with a redo whatever the block's type does for its own members. */
Status writeByPath(int slot,
                   Context &ctx,
                   const ResolvedPath &rp,
                   const PropValue &value,
                   uint64_t gestureId)
{
  Runtime &rt = ctx.runtime();
  CDCC_TRY(registerActiveAttributeCommands(rt));
  const BlockHandle h = blockOf(rp.ptr, ctx);
  if (!h) {
    return Status::error(StatusCode::FailedPrecondition,
                         "active attributes: the path leads to no block");
  }
  const CommandDef *def = rt.ext<CommandRegistry>().find(kSetActiveAttributeCommand);
  PropertyBag inputs = def->newInputs();
  CDCC_TRY(inputs.set("block", detail::pointerTo(*ctx.library(), h)));
  CDCC_TRY(inputs.set("role", PropValue::ofEnum(slot)));
  CDCC_TRY(inputs.set("set", value));
  SetActiveAttribute *impl =
      litestl::alloc::New<SetActiveAttribute>("coredcc::SetActiveAttributeCommand");
  impl->gesture = gestureId;
  Result<Owned<Command>> cmd =
      own<Command>(rt, std::string(kSetActiveAttributeCommand) + "#impl", impl);
  if (!cmd.ok()) {
    return cmd.status();
  }
  return runUndoable(ctx, *def, std::move(cmd).value(), gestureId, std::move(inputs))
      .status();
}

ApiStruct activeAttributesStruct()
{
  ApiStruct st(kActiveAttributesType);
  st.uiName("Active Attributes");
  for (int slot = 0; slot < kSlots; slot++) {
    ValueAccessor names;
    names.get = [slot](const PointerRef &self, Context &ctx) {
      const Library *lib = ctx.library();
      const std::string_view set = lib ? activeAttribute(*lib, blockOf(self, ctx), kRoles[slot])
                                       : std::string_view();
      return PropValue::ofString(set);
    };
    /* There to say the member can be written. A write without undo is refused: one that
     * attached or detached outside the history would break the undo of earlier steps. */
    names.set = [](const PointerRef &, Context &, const PropValue &) {
      return Status::error(StatusCode::FailedPrecondition,
                           "an active attribute is written with undo (setValueUndo, or "
                           "core.attribute.setActive)");
    };
    st.add(PropertyDef::stringProp(kMembers[slot])
               .uiName(kMemberNames[slot])
               .description(kMemberText[slot]),
           std::move(names))
        .undoHandler([slot](Context &ctx,
                            const ResolvedPath &rp,
                            const Path &,
                            const PropValue &value,
                            uint64_t gestureId) {
          return writeByPath(slot, ctx, rp, value, gestureId);
        });
  }
  return st;
}

} // namespace

Status registerActiveAttributeCommands(Runtime &rt)
{
  CoreKitScope kitScope(rt);
  CommandDef def(kSetActiveAttributeCommand);
  def.uiName("Set Active Attribute")
      .description("Says which named set of a block a bare uv, color or normal means")
      .flags(CommandFlags::RerunSafe)
      .input(PropertyDef::pointerProp("block", StructId()))
      .input(PropertyDef::enumProp("role")
                 .item("UV", 0)
                 .item("COLOR", 1)
                 .item("NORMAL", 2)
                 .access(PropAccess::Optional | PropAccess::NotRemembered))
      .input(PropertyDef::stringProp("set").access(PropAccess::Optional |
                                                   PropAccess::NotRemembered));
  return detail::addCommandOnce<SetActiveAttribute>(rt, std::move(def));
}

Status detail::registerActiveAttributes(Runtime &rt)
{
  CoreKitScope kitScope(rt);
  AttachmentTypeRegistry &types = rt.ext<AttachmentTypeRegistry>();
  if (types.find(kType)) {
    return Status();
  }
  CDCC_TRY(rt.ext<ApiRegistry>().add(activeAttributesStruct()).status());
  const std::string impl = std::string(kActiveAttributesType) + "#provider";
  CDCC_TRY((registerImpl<AttachmentProvider, ActiveAttributesProvider>(rt, impl)));
  Result<Owned<AttachmentProvider>> provider = own<AttachmentProvider>(
      rt, impl, litestl::alloc::New<ActiveAttributesProvider>("provider"));
  if (!provider.ok()) {
    return provider.status();
  }
  AttachmentTypeInfo info;
  info.name = kActiveAttributesType;
  /* No dataStruct: `attachments` doesn't list it, so the names keep one address, the
   * data block's `activeAttributes` (the attachments plan, §3). */
  info.payloadVersion = 1;
  info.onDuplicate = DuplicatePolicy::Copy;
  return types.add(std::move(info), std::move(provider).value()).status();
}

void detail::addActiveAttributesMember(ApiStruct &data)
{
  PointerAccessor names;
  names.target = StructId::of(kActiveAttributesType);
  /* It answers for the block, whether or not the block has the attachment: the members
   * find it by the owner, and read empty without it. So the path always resolves. */
  names.get = [](const PointerRef &self, Context &) {
    return PointerRef{self.data, StructId::of(kActiveAttributesType), OwnerKey()};
  };
  data.addPointer(PropertyDef::pointerProp(kActiveAttributesMember, names.target)
                      .uiName("Active Attributes")
                      .description("Which named set a bare uv, color or normal means"),
                  std::move(names));
}

} // namespace coredcc
