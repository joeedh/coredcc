#include "coredcc/bind/catalog.h"

#include "coredcc/api/struct.h"
#include "coredcc/base/json_writer.h"
#include "coredcc/base/kit.h"
#include "coredcc/bind/detail.h"
#include "coredcc/bind/kit_facades.h"
#include "coredcc/bind/meta.h"
#include "coredcc/command/command.h"
#include "coredcc/command/last_used.h"

namespace coredcc {

namespace {

void text(JsonWriter &out, const char *key, const litestl::util::string &s)
{
  if (s.size() > 0) {
    out.key(key).string(s.c_str());
  }
}

void writeMember(JsonWriter &out, Runtime &rt, const ApiStruct &s, const ApiMember &m)
{
  out.beginObject();
  out.key("kind").string(propKindName(m.def().kind()));
  out.key("readOnly").boolean(m.readOnly());
  if (m.isDynamic()) {
    out.key("dynamic").boolean(true);
  }
  if (m.kind() == MemberKind::Pointer && !m.pointer().target) {
    out.key("targets").beginArray();
    for (StructId id : m.pointer().candidates) {
      if (const char *name = rt.nameOf(id)) {
        out.string(name);
      }
    }
    out.endArray();
  }
  if (m.kind() == MemberKind::Collection) {
    const CollectionAccessor &c = m.collection();
    out.key("active").boolean(bool(c.active));
    /* `.active` can be empty: its activeMember is Optional, or there is none to say. */
    const ApiMember *am =
        c.active && c.activeMember.size() > 0
            ? rt.ext<ApiRegistry>().findMember(s.id(), c.activeMember.c_str())
            : nullptr;
    if (c.active && (!am || am->def().isOptional())) {
      out.key("activeOptional").boolean(true);
    }
  }
  writePropertyMeta(out, rt, m.def());
  out.endObject();
}

/* `kit`: the id of the kit that owns the entry `name` of `Registry`, if one does. */
template <class Registry>
void writeKit(JsonWriter &out, const Runtime &rt, const litestl::util::string &name)
{
  if (const Kit *kit = rt.kits().ownerOf<Registry>(name.c_str())) {
    out.key("kit").string(kit->name().c_str());
  }
}

void writeStruct(JsonWriter &out, Runtime &rt, const ApiStruct &s)
{
  out.beginObject();
  out.key("name").string(s.name().c_str());
  writeKit<ApiRegistry>(out, rt, s.name());
  out.key("uiName").string(s.uiNameText().c_str());
  text(out, "description", s.descriptionText());
  if (const char *parent = s.parentId() ? rt.nameOf(s.parentId()) : nullptr) {
    out.key("parent").string(parent);
  }
  out.key("members").beginArray();
  for (int i = 0; i < s.memberCount(); i++) {
    if (!s.member(i).def().hasAccess(PropAccess::Private)) {
      writeMember(out, rt, s, s.member(i));
    }
  }
  out.endArray().endObject();
}

/* A command's input (writeInputMeta) or output (writePropertyMeta). */
void writeDef(JsonWriter &out, const Runtime &rt, const PropertyDef &def, bool input)
{
  if (!def.hasAccess(PropAccess::Private)) {
    out.beginObject();
    out.key("kind").string(propKindName(def.kind()));
    if (def.isDynamic()) {
      out.key("dynamic").boolean(true);
    }
    input ? writeInputMeta(out, rt, def) : writePropertyMeta(out, rt, def);
    out.endObject();
  }
}

void writeCommand(JsonWriter &out, const Runtime &rt, const CommandDef &def)
{
  static constexpr struct {
    CommandFlags flag;
    const char *name;
  } kFlags[] = {
      {CommandFlags::NoUndo, "NoUndo"},
      {CommandFlags::UndoBarrier, "UndoBarrier"},
      {CommandFlags::Interactive, "Interactive"},
  };
  out.beginObject();
  out.key("id").string(def.name().c_str());
  writeKit<CommandRegistry>(out, rt, def.name());
  out.key("uiName").string(def.uiNameText().c_str());
  text(out, "description", def.descriptionText());
  text(out, "icon", def.iconText());
  out.key("flags").beginArray();
  for (const auto &f : kFlags) {
    if (def.has(f.flag)) {
      out.string(f.name);
    }
  }
  out.endArray();
  out.key("inputs").beginArray();
  for (int i = 0; i < def.inputCount(); i++) {
    writeDef(out, rt, def.inputDef(i), true);
  }
  out.endArray().key("outputs").beginArray();
  for (int i = 0; i < def.outputCount(); i++) {
    writeDef(out, rt, def.outputDef(i), false);
  }
  out.endArray().endObject();
}

} // namespace

std::string apiCatalog(Context &ctx)
{
  Runtime &rt = ctx.runtime();
  const ApiRegistry &reg = rt.ext<ApiRegistry>();
  const CommandRegistry &commands = rt.ext<CommandRegistry>();
  JsonWriter out;
  out.beginObject();
  if (const ApiStruct *root = reg.find(ctx.root().type)) {
    out.key("root").string(root->name().c_str());
  }
  out.key("kits");
  writeKits(out, rt.kits());
  out.key("structs").beginArray();
  const StructId defaults = LastUsedStore::baseStruct();
  for (int i = 0; i < reg.structCount(); i++) {
    if (reg.structAt(i).parentId() != defaults) {
      writeStruct(out, rt, reg.structAt(i));
    }
  }
  /* These are registered when they are first used, so in any order. */
  for (int i = 0; i < commands.size(); i++) {
    if (!commands.at(i).has(CommandFlags::Private)) {
      if (const StructId id = rt.ext<LastUsedStore>().itemStruct(commands.at(i))) {
        writeStruct(out, rt, *reg.find(id));
      }
    }
  }
  out.endArray().key("commands").beginArray();
  for (int i = 0; i < commands.size(); i++) {
    if (!commands.at(i).has(CommandFlags::Private)) {
      writeCommand(out, rt, commands.at(i));
    }
  }
  out.endArray().endObject();
  return out.take();
}

namespace script {

StringResult apiCatalog(Context &ctx)
{
  if (Status s = detail::kernelGate(ctx, "apiCatalog"); !s.ok()) {
    return detail::failed<StringResult>(std::move(s));
  }
  return detail::ok<StringResult>(string(coredcc::apiCatalog(ctx).c_str()));
}

} // namespace script
} // namespace coredcc
