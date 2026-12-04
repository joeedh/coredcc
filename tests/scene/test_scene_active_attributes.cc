/* Active attributes (A3b, stage B1): the functions, the command core.attribute.setActive
 * with its undo, redo and folding, the names by path, and the writes that are refused. */
#include "command_doc.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/api/resolve.h"
#include "coredcc/bind/catalog.h"
#include "coredcc/command/attachment_commands.h"
#include "coredcc/command/block_commands.h"
#include "coredcc/scene/active_attributes.h"
#include "coredcc/scene/render_geometry.h"

#include <cstring>
#include <functional>
#include <string>

test_init;

using namespace scene_test;

namespace {

/* Data that carries geometry, of no triangles: test.Geo. */
struct Geo {
  double version() const
  {
    return 1.0;
  }
  Status fill(GeometrySink &sink) const
  {
    return sink.begin(0, 0);
  }
  static lbt::Struct<Geo> *defineBindings()
  {
    auto *st = new lbt::Struct<Geo>("test::Geo", sizeof(Geo));
    BIND_STRUCT_METHOD(st, version, MARGS());
    BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
    return st;
  }
};

const TypeId kActive = TypeId::of(kActiveAttributesType);

/* A document with an object in the scene whose data is a test.Geo block. */
struct ActiveDoc : CommandDoc {
  BlockHandle object_, geo;
  const std::string path = "scene.objects[0].data.activeAttributes.";

  ActiveDoc()
  {
    addSlotType("test.Geo");
    must(registerImpl<RenderGeometry, Geo>(rt, "test.Geo"));
    ApiStruct st("test.Geo");
    st.parent(StructId::of(kObjectDataStruct));
    must(rt.ext<ApiRegistry>().add(std::move(st)).status());
    geo = addSlot<Geo>("test.Geo", "G");
    object_ = object("O");
    must(lib->writeRef(obj(object_).data.cell(), idOf(geo)));
  }
  std::string active(GeometryRole role)
  {
    return std::string(activeAttribute(*lib, geo, role));
  }
  bool attached()
  {
    return lib->hasAttachment(geo, kActive);
  }
  /* The command, on the geometry block. */
  Result<PropertyBag> set(const char *role, const char *name)
  {
    return run(kSetActiveAttributeCommand,
               {{"block", ptr(geo)},
                {"role", PropValue::ofEnum(!strcmp(role, "UV") ? 0 : !strcmp(role, "COLOR") ? 1 : 2)},
                {"set", PropValue::ofString(name)}});
  }
  std::string read(const char *member)
  {
    Result<PropValue> v = getValue(*ctx, path + member);
    must(v.status());
    return v->asString().c_str();
  }
};

} // namespace

static void test_functions()
{
  ActiveDoc d;
  test_assert(d.active(GeometryRole::Uv).empty() && !d.attached());
  /* An empty name on a block without names does nothing. */
  must(setActiveAttribute(*d.lib, d.geo, GeometryRole::Uv, ""));
  test_assert(!d.attached());

  must(setActiveAttribute(*d.lib, d.geo, GeometryRole::Uv, "lightmap"));
  test_assert(d.attached() && d.active(GeometryRole::Uv) == "lightmap");
  /* The tangents are those of the UV set. */
  test_assert(d.active(GeometryRole::Tangent) == "lightmap");
  test_assert(d.active(GeometryRole::Color).empty() && d.active(GeometryRole::None).empty());
  must(setActiveAttribute(*d.lib, d.geo, GeometryRole::Normal, "hard"));
  must(setActiveAttribute(*d.lib, d.geo, GeometryRole::Uv, ""));
  test_assert(d.attached() && d.active(GeometryRole::Normal) == "hard");
  /* The last name gone: no attachment. */
  must(setActiveAttribute(*d.lib, d.geo, GeometryRole::Normal, ""));
  test_assert(!d.attached());

  test_assert(setActiveAttribute(*d.lib, d.geo, GeometryRole::Tangent, "x").code() ==
              StatusCode::InvalidArgument);
  test_assert(setActiveAttribute(*d.lib, d.geo, GeometryRole::None, "x").code() ==
              StatusCode::InvalidArgument);
  test_assert(setActiveAttribute(*d.lib, BlockHandle(), GeometryRole::Uv, "x").code() ==
              StatusCode::NotFound);
  /* A name with a colon is kept as given. */
  must(setActiveAttribute(*d.lib, d.geo, GeometryRole::Color, "a:b"));
  test_assert(d.active(GeometryRole::Color) == "a:b");
  /* One with a NUL is refused: a file couldn't hold it. */
  test_assert(setActiveAttribute(*d.lib, d.geo, GeometryRole::Uv, std::string_view("a\0b", 3))
                  .code() == StatusCode::InvalidArgument);
  test_assert(setActiveAttribute(*d.lib, d.geo, GeometryRole::Uv, std::string_view("\0", 1))
                  .code() == StatusCode::InvalidArgument);
  test_assert(d.active(GeometryRole::Uv).empty());
}

/* What the feature review found (docs/reports/feature-report-active-attributes). */
static void test_review()
{
  {
    /* Undo and redo put back the name a step changed, and leave the others: a host may
     * have written those since, with no undo. */
    ActiveDoc d;
    must(d.set("UV", "a").status());
    must(d.set("UV", "b").status());
    must(setActiveAttribute(*d.lib, d.geo, GeometryRole::Color, "paint"));
    d.undo();
    test_assert(d.active(GeometryRole::Uv) == "a" && d.active(GeometryRole::Color) == "paint");
    d.redo();
    test_assert(d.active(GeometryRole::Uv) == "b" && d.active(GeometryRole::Color) == "paint");
  }
  {
    /* The attachment taken off by core.block.detach, between steps of this command. */
    ActiveDoc d;
    must(detail::registerAttachmentCommands(d.rt));
    must(d.set("UV", "a").status());
    must(d.run(kDetachBlockCommand,
               {{"block", d.ptr(d.geo)}, {"type", PropValue::ofString(kActiveAttributesType)}})
             .status());
    test_assert(!d.attached() && d.active(GeometryRole::Uv).empty());
    must(d.set("COLOR", "paint").status());
    d.undo();
    test_assert(!d.attached());
    d.undo();
    test_assert(d.active(GeometryRole::Uv) == "a" && d.active(GeometryRole::Color).empty());
    d.undo();
    test_assert(!d.attached());
    d.redo();
    d.redo();
    d.redo();
    test_assert(d.active(GeometryRole::Color) == "paint" && d.active(GeometryRole::Uv).empty());
  }
  {
    /* One step that clears a name and sets another: undone and redone, the block keeps
     * its attachment throughout, since names are set before names are cleared. */
    ActiveDoc d;
    must(d.set("UV", "a").status());
    const uint64_t gesture = beginGesture(d.rt);
    must(setValueUndo(*d.ctx, d.path + "uvSet", PropValue::ofString(""), gesture));
    must(setValueUndo(*d.ctx, d.path + "colorSet", PropValue::ofString("b"), gesture));
    int comings = 0;
    ScopedConnection listening =
        d.rt.ext<ChangeBus>().addChangeListener([&](const BusChange &change) {
          comings += change.member == "attachments";
        });
    d.undo();
    test_assert(d.active(GeometryRole::Uv) == "a" && d.active(GeometryRole::Color).empty());
    d.redo();
    test_assert(d.active(GeometryRole::Uv).empty() && d.active(GeometryRole::Color) == "b");
    test_assert(comings == 0);
  }
  {
    /* A deleted block comes back with its names. */
    ActiveDoc d;
    must(d.set("NORMAL", "hard").status());
    must(d.lib->writeRef(d.obj(d.object_).data.cell(), BlockId()));
    must(d.run(kDeleteBlockCommand, {{"block", d.ptr(d.geo)}}).status());
    d.undo();
    test_assert(d.active(GeometryRole::Normal) == "hard");
  }
  {
    /* An attachment of this type that the build couldn't read is left alone: nothing
     * reads it, and nothing writes over it. */
    ActiveDoc d;
    OpaqueAttachment unread;
    unread.typeName = kActiveAttributesType;
    unread.payload.version = 99;
    must(d.lib->attachOpaque(d.geo, unread));
    test_assert(d.attached() && d.active(GeometryRole::Uv).empty());
    test_assert(d.read("uvSet").empty());
    Status s = d.set("UV", "a").status();
    test_assert(s.code() == StatusCode::FailedPrecondition && strstr(s.message(), "can't be read"));
    test_assert(setActiveAttribute(*d.lib, d.geo, GeometryRole::Uv, "a").code() ==
                StatusCode::FailedPrecondition);
    test_assert(d.history->size() == 0);
  }
}

static void test_command()
{
  ActiveDoc d;
  /* On a block without the attachment: one step, undone and redone. */
  const int before = d.history->size();
  must(d.set("UV", "lightmap").status());
  test_assert(d.history->size() == before + 1 && d.active(GeometryRole::Uv) == "lightmap");
  d.undo();
  test_assert(!d.attached() && d.active(GeometryRole::Uv).empty());
  d.redo();
  test_assert(d.attached() && d.active(GeometryRole::Uv) == "lightmap");
  d.undo();
  d.redo();
  test_assert(d.active(GeometryRole::Uv) == "lightmap");

  /* On a block with it. */
  must(d.set("COLOR", "paint").status());
  must(d.set("UV", "detail").status());
  d.undo();
  test_assert(d.active(GeometryRole::Uv) == "lightmap" && d.active(GeometryRole::Color) == "paint");
  d.redo();
  test_assert(d.active(GeometryRole::Uv) == "detail");

  /* Clearing the last name detaches, and undo attaches again. */
  must(d.set("COLOR", "").status());
  must(d.set("UV", "").status());
  test_assert(!d.attached());
  d.undo();
  test_assert(d.attached() && d.active(GeometryRole::Uv) == "detail");
  d.redo();
  test_assert(!d.attached());

  /* An omitted `set` clears: it doesn't take the last name used. An omitted role is UV. */
  must(d.set("UV", "again").status());
  must(d.run(kSetActiveAttributeCommand, {{"block", d.ptr(d.geo)}}).status());
  test_assert(d.active(GeometryRole::Uv).empty());

  /* A block that carries no geometry is refused: the object, and nothing. */
  Status s = d.run(kSetActiveAttributeCommand,
                   {{"block", d.ptr(d.object_)}, {"set", PropValue::ofString("x")}})
                 .status();
  test_assert(s.code() == StatusCode::FailedPrecondition && strstr(s.message(), "geometry"));
  test_assert(!d.run(kSetActiveAttributeCommand, {{"set", PropValue::ofString("x")}}).ok());
  test_assert(!d.lib->hasAttachment(d.object_, kActive));

  /* The type has no `create`: attaching it by name is refused. */
  must(detail::registerAttachmentCommands(d.rt));
  s = d.run(kAttachBlockCommand,
            {{"block", d.ptr(d.geo)}, {"type", PropValue::ofString(kActiveAttributesType)}})
          .status();
  test_assert(s.code() == StatusCode::Unsupported && !d.attached());
}

static void test_path()
{
  ActiveDoc d;
  /* It resolves and reads empty without the attachment. */
  test_assert(d.read("uvSet").empty() && d.read("colorSet").empty());
  test_assert(!d.attached());

  /* A write with undo is the command: one step, with a redo. */
  const int before = d.history->size();
  must(setValueUndo(*d.ctx, d.path + "uvSet", PropValue::ofString("lightmap")));
  test_assert(d.history->size() == before + 1 && d.read("uvSet") == "lightmap");
  test_assert(d.active(GeometryRole::Uv) == "lightmap");
  d.undo();
  test_assert(d.read("uvSet").empty() && !d.attached());
  d.redo();
  test_assert(d.read("uvSet") == "lightmap");
  must(setValueUndo(*d.ctx, d.path + "normalSet", PropValue::ofString("hard")));
  test_assert(d.active(GeometryRole::Normal) == "hard");

  /* A write without undo is refused, and changes nothing. */
  Status raw = setValue(*d.ctx, d.path + "uvSet", PropValue::ofString("other"));
  test_assert(raw.code() == StatusCode::FailedPrecondition && d.read("uvSet") == "lightmap");
  raw = setValue(*d.ctx, d.path + "colorSet", PropValue::ofString("first"));
  test_assert(!raw.ok() && d.read("colorSet").empty());

  /* The member says it can be written. */
  Result<PropertyDef> meta = getMeta(*d.ctx, d.path + "uvSet");
  must(meta.status());
  test_assert(!meta->hasAccess(PropAccess::ReadOnly));
  must(resolveForWrite(*d.ctx, d.path + "uvSet").status());
}

static void test_gesture()
{
  ActiveDoc d;
  must(d.set("UV", "start").status());
  const int before = d.history->size();
  const uint64_t gesture = beginGesture(d.rt);
  for (const char *typed : {"l", "li", "lig", "light"}) {
    must(setValueUndo(*d.ctx, d.path + "uvSet", PropValue::ofString(typed), gesture));
  }
  /* One step for the gesture. */
  test_assert(d.history->size() == before + 1 && d.read("uvSet") == "light");
  d.undo();
  test_assert(d.read("uvSet") == "start");
  d.redo();
  test_assert(d.read("uvSet") == "light");

  /* A cancelled gesture puts back the name from before it. */
  const uint64_t second = beginGesture(d.rt);
  must(setValueUndo(*d.ctx, d.path + "uvSet", PropValue::ofString("x"), second));
  must(setValueUndo(*d.ctx, d.path + "uvSet", PropValue::ofString("xy"), second));
  must(cancelGesture(*d.ctx, second));
  test_assert(d.read("uvSet") == "light" && d.history->size() == before + 1);

  /* Two names in one gesture are one step, which puts both back. */
  const uint64_t both = beginGesture(d.rt);
  must(setValueUndo(*d.ctx, d.path + "uvSet", PropValue::ofString("u"), both));
  must(setValueUndo(*d.ctx, d.path + "colorSet", PropValue::ofString("c"), both));
  test_assert(d.history->size() == before + 2);
  d.undo();
  test_assert(d.read("uvSet") == "light" && d.read("colorSet").empty());
  d.redo();
  test_assert(d.read("uvSet") == "u" && d.read("colorSet") == "c");

  /* What doesn't fold: another gesture, and a write with none after a gesture's. */
  const int here = d.history->size();
  const uint64_t third = beginGesture(d.rt), fourth = beginGesture(d.rt);
  must(setValueUndo(*d.ctx, d.path + "uvSet", PropValue::ofString("3"), third));
  must(setValueUndo(*d.ctx, d.path + "uvSet", PropValue::ofString("4"), fourth));
  must(setValueUndo(*d.ctx, d.path + "uvSet", PropValue::ofString("5")));
  must(setValueUndo(*d.ctx, d.path + "uvSet", PropValue::ofString("6")));
  test_assert(d.history->size() == here + 4);
  d.undo();
  d.undo();
  test_assert(d.read("uvSet") == "4");
  d.undo();
  test_assert(d.read("uvSet") == "3");
}

/* The member writes in a Runtime where only the scene's types were registered. */
static void test_types_alone()
{
  Doc d; /* registerSceneTypes, and no commands */
  test_assert(!d.rt.ext<CommandRegistry>().find(kSetActiveAttributeCommand));
  d.addSlotType("test.Geo");
  must(registerImpl<RenderGeometry, Geo>(d.rt, "test.Geo"));
  ApiStruct st("test.Geo");
  st.parent(StructId::of(kObjectDataStruct));
  must(d.rt.ext<ApiRegistry>().add(std::move(st)).status());
  const BlockHandle geo = d.addSlot<Geo>("test.Geo", "G");
  const BlockHandle object = d.object("O");
  must(d.lib->writeRef(d.obj(object).data.cell(), d.idOf(geo)));
  LinearHistory history;
  CommandExecutor ex(&d.rt, &history);
  d.ctx->setExecutor(&ex);
  must(setValueUndo(
      *d.ctx, "scene.objects[0].data.activeAttributes.uvSet", PropValue::ofString("a")));
  test_assert(activeAttribute(*d.lib, geo, GeometryRole::Uv) == "a" && history.size() == 1);
  must(ex.undo(*d.ctx));
  test_assert(activeAttribute(*d.lib, geo, GeometryRole::Uv).empty());
  d.ctx->setExecutor(nullptr);
}

/* A command without a redo slot, whose exec is the test's to say: test.noRedo. */
std::function<Status(Context &)> g_exec;
struct NoRedo {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    return g_exec(ctx);
  }
  void undo(Context &)
  {
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<NoRedo> *defineBindings()
  {
    auto *st = new lbt::Struct<NoRedo>("test::NoRedo", sizeof(NoRedo));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};

/* A command without `redo` may write a name by path in its exec, as it may any other
 * member: the command the write runs is RerunSafe. Redo runs the exec again. */
static void test_under_no_redo()
{
  ActiveDoc d;
  Result<const CommandDef *> def = addNativeCommand<NoRedo>(d.rt, CommandDef("test.noRedo"));
  must(def.status());
  int execs = 0;
  g_exec = [&](Context &ctx) {
    execs++;
    return setValueUndo(ctx, d.path + "uvSet", PropValue::ofString("made"));
  };
  must(d.ex->run(*d.ctx, **def, (*def)->newInputs()).status());
  test_assert(d.read("uvSet") == "made" && execs == 1);
  d.undo();
  test_assert(d.read("uvSet").empty() && !d.attached());
  d.redo();
  test_assert(d.read("uvSet") == "made" && execs == 2);
  g_exec = nullptr;
}

/* A block type that undoes writes to its own members itself (as UberTopo's complex does,
 * with its journal) would take a write of a name too, and not undo it. The member's own
 * handler comes first. */
static void test_block_type_with_its_own_undo()
{
  CommandDoc d;
  int taken = 0;
  {
    SlotProvider *p = litestl::alloc::New<SlotProvider>("provider");
    p->query = &d.query;
    const std::string impl = "test.Journal#provider";
    must(registerImpl<BlockProvider, SlotProvider>(d.rt, impl));
    Result<Owned<BlockProvider>> owned = own<BlockProvider>(d.rt, impl, p);
    must(owned.status());
    BlockTypeInfo info;
    info.name = "test.Journal";
    info.client = ClientId::of(kCoredccClient);
    info.dataStruct = StructId::of("test.Journal");
    info.storage = BlockStorage::Transient;
    info.setUndo = [&taken](Context &ctx,
                            const ResolvedPath &rp,
                            const Path &,
                            const PropValue &value,
                            uint64_t) {
      taken++;
      return setValue(ctx, rp, value);
    };
    must(d.rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).status());
  }
  must(registerImpl<RenderGeometry, Geo>(d.rt, "test.Journal"));
  ApiStruct st("test.Journal");
  st.parent(StructId::of(kObjectDataStruct));
  must(d.rt.ext<ApiRegistry>().add(std::move(st)).status());
  const BlockHandle geo = d.addSlot<Geo>("test.Journal", "J");
  const BlockHandle object = d.object("O");
  must(d.lib->writeRef(d.obj(object).data.cell(), d.idOf(geo)));

  const int before = d.history->size();
  must(setValueUndo(
      *d.ctx, "scene.objects[0].data.activeAttributes.uvSet", PropValue::ofString("a")));
  test_assert(taken == 0 && d.history->size() == before + 1);
  test_assert(activeAttribute(*d.lib, geo, GeometryRole::Uv) == "a");
  d.undo();
  test_assert(activeAttribute(*d.lib, geo, GeometryRole::Uv).empty());
  d.redo();
  test_assert(activeAttribute(*d.lib, geo, GeometryRole::Uv) == "a");
}

/* A watcher of a name hears each change once, across the attachment coming and going. */
static void test_watcher()
{
  ActiveDoc d;
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  std::vector<std::string> heard;
  Result<ScopedConnection> watch =
      bus.watch(*d.ctx, d.path + "uvSet", [&](const PropValue &v, const Status &s) {
        heard.push_back(s.ok() ? v.asString().c_str() : "error");
      });
  must(watch.status());
  /* Listeners are told of the member, and of `attachments` when the attachment comes or
   * goes. */
  std::vector<std::string> told;
  const OwnerKey owner = OwnerKey::ofBlock(d.idOf(d.geo));
  ScopedConnection listening = bus.addChangeListener([&](const BusChange &change) {
    if (change.owner && *change.owner == owner) {
      told.push_back(std::string(change.member));
    }
  });
  bus.flush();
  test_assert(heard.empty());
  must(d.set("UV", "a").status()); /* attaches */
  test_assert((told == std::vector<std::string>{"attachments", "uvSet"}));
  bus.flush();
  told.clear();
  must(d.set("UV", "b").status());
  test_assert((told == std::vector<std::string>{"uvSet"}));
  must(d.set("UV", "b").status()); /* the same name: nothing to tell */
  test_assert(told.size() == 1);
  bus.flush();
  must(d.set("COLOR", "c").status()); /* another member */
  bus.flush();
  d.undo(); /* the color */
  d.undo(); /* the step that changed nothing */
  d.undo(); /* back to a */
  bus.flush();
  told.clear();
  d.undo(); /* detaches */
  test_assert((told == std::vector<std::string>{"attachments", "uvSet"}));
  bus.flush();
  test_assert((heard == std::vector<std::string>{"a", "b", "a", ""}));
}

/* An agent finds the struct, its members and the command in the catalog. */
static void test_catalog()
{
  ActiveDoc d;
  const std::string catalog = apiCatalog(*d.ctx);
  for (const char *name : {kActiveAttributesType,
                           kSetActiveAttributeCommand,
                           "activeAttributes",
                           "uvSet",
                           "colorSet",
                           "normalSet"})
  {
    if (catalog.find(name) == std::string::npos) {
      fprintf(stderr, "the catalog has no %s\n", name);
    }
    test_assert(catalog.find(name) != std::string::npos);
  }
}

int main()
{
  test_functions();
  test_review();
  test_command();
  test_path();
  test_gesture();
  test_types_alone();
  test_under_no_redo();
  test_block_type_with_its_own_undo();
  test_watcher();
  test_catalog();
  return test_end();
}
