/* The test app's WASM module (retired plan 2026-11-20-p1-application-spine, "P1f
 * step 6"): one host object owning a Runtime, a Library, a small root struct, an
 * executor and a LinearHistory, bound with coredcc's bindings. The NW.js test app
 * (apps/testapp) and the TS spike (tests/wasm/spike.test.ts) both drive it. */
#include "coredcc/testapp/host.h"
#include "coredcc/api/change_bus.h"
#include "coredcc/api/ref_text.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/json_writer.h"
#include "coredcc/base/kit.h"
#include "coredcc/bind/foreign_command.h"
#include "coredcc/bind/graph_facades.h"
#include "coredcc/bind/manager.h"
#include "coredcc/bind/path_reader.h"
#include "coredcc/command/executor.h"
#include "coredcc/command/last_used.h"
#include "coredcc/drive/drive.h"
#include "coredcc/drive/driver_list.h"
#include "coredcc/graph/commands.h"
#include "coredcc/graph/kind.h"
#include "coredcc/graph/provider.h"
#include "coredcc/lib/library.h"
#include "coredcc/scene/commands.h"
#include "coredcc/scene/geometry_buffers.h"
#include "coredcc/testapp/box_row.h"
#include "coredcc/testapp/boxes.h"
#include "coredcc/testapp/fields.h"
#include "coredcc/testapp/items.h"
#include "coredcc/testapp/notes.h"
#include "coredcc/tool/builtins.h"
#include "coredcc/tool/manager.h"
#include "coredcc/tool/settings.h"

#include "litestl/binding/binding.h"
#include "litestl/binding/manager.h"
#include "litestl/util/alloc.h"

#include "litestl/binding/foreign.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
#include <thread>
#define TESTAPP_HAS_THREADS 1
#endif

namespace testapp {

using namespace coredcc;
namespace lbt = litestl::binding::types;

namespace {

/* testapp.echo: gives back what it is given, for values that only commands carry so far
 * (a list, a struct value, bytes, a list of pointers). `count` is how many faces there
 * were. */
struct EchoCommand {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    for (const char *name : {"faces", "stops", "key", "modes", "targets"}) {
      CDCC_TRY(ctx.outputs()->set(name, *ctx.inputs()->get(name)));
    }
    return ctx.outputs()->set(
        "count", PropValue::ofInt(int64_t(ctx.inputs()->get("faces")->listSize())));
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
  static lbt::Struct<EchoCommand> *defineBindings()
  {
    auto *st = new lbt::Struct<EchoCommand>("testapp::EchoCommand", sizeof(EchoCommand));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};

Status registerEcho(Runtime &rt)
{
  CommandDef def("testapp.echo");
  for (const bool output : {false, true}) {
    litestl::util::Vector<PropertyDef> stop;
    stop.append(PropertyDef::floatProp("position").range(0, 1));
    stop.append(PropertyDef::enumProp("mode").item("KEEP", 0).item("NEGATE", 1));
    stop.append(PropertyDef::floatProp("tint").access(PropAccess::Optional));
    const PropertyDef defs[5] = {
        PropertyDef::listProp("faces", PropertyDef::intProp("face")),
        PropertyDef::listProp("stops", PropertyDef::structProp("stop", std::move(stop))),
        PropertyDef::bytesProp("key").maxSize(1 << 20),
        PropertyDef::listProp(
            "modes", PropertyDef::enumProp("mode").item("KEEP", 0).item("NEGATE", 1)),
        /* An item whose target is gone is absent, so a Pointer item is Optional. */
        PropertyDef::listProp(
            "targets",
            PropertyDef::pointerProp("target", StructId::of(kSceneObjectStruct))
                .access(PropAccess::Optional)),
    };
    for (const PropertyDef &d : defs) {
      /* An input left out is the empty value (docs/optional-audit.md). */
      output ? def.output(d) : def.input(PropertyDef(d).defaultValue(d.defaultValue()));
    }
  }
  def.output(PropertyDef::intProp("count"));
  return addNativeCommand<EchoCommand>(rt, std::move(def)).status();
}

/* A compiled kind, `testapp.shader`, for scripts to make networks of: `testapp.shader.mix`
 * (a and b to value) and `testapp.shader.out` (surface, and no outputs). */
Status registerShaderKind(Runtime &rt)
{
  constexpr const char *kKind = "testapp.shader";
  CDCC_TRY(rt.ext<GraphKindRegistry>().add(kKind));
  NodeTypeRegistry &types = rt.ext<NodeTypeRegistry>();
  NodeTypeDef mix("testapp.shader.mix");
  mix.kind(kKind)
      .input(PropertyDef::floatProp("a"))
      .input(PropertyDef::floatProp("b"))
      .output("value", "float");
  CDCC_TRY(types.add(std::move(mix)).status());
  NodeTypeDef out("testapp.shader.out");
  out.kind(kKind).input(PropertyDef::floatProp("surface"));
  return types.add(std::move(out)).status();
}

} // namespace

/* The context root: `count`, `strength`, and one member of each other value kind, with
 * the items (items.h). */
struct Data {
  int count = 0;
  double strength = 0.5;
  bool enabled = true;
  litestl::util::string label;
  double offset[3] = {0, 0, 0};
  int mode = 0;
  uint32_t flags = 0;
  int64_t big = 0;
  /** `level` goes to `count`; `focus` is one of the items. */
  double level = 0;
  int64_t focus = 0;
  RefCell active{RefKind::Weak};
  /* A list of struct values, a list of numbers, and bytes. */
  PropValue stops = PropValue::ofList({});
  litestl::util::Vector<double> weights;
  litestl::util::Vector<uint8_t> blob;
};

inline const StructId kData = StructId::of("TestApp");

/* The graphs, by name. */
CollectionAccessor graphsAccessor()
{
  const StructId type = StructId::of(kGraphDefType);
  auto find = [type](Context &ctx, const std::function<bool(const Datablock &)> &want) {
    PointerRef r;
    const Library &lib = *ctx.library();
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      if (!r.data && graphDefOf(lib, h) && want(b)) {
        r.data = graphDefOf(lib, h);
        r.type = type;
        r.owner = OwnerKey::ofBlock(b.id());
      }
    });
    return r;
  };
  CollectionAccessor c;
  c.length = [](const PointerRef &, Context &ctx) {
    int64_t n = 0;
    ctx.library()->forEach([&](BlockHandle h, const Datablock &) {
      n += graphDefOf(*ctx.library(), h) != nullptr;
    });
    return n;
  };
  c.at = [find](const PointerRef &, Context &ctx, int64_t i) {
    return find(ctx, [i](const Datablock &) mutable { return i-- == 0; });
  };
  c.lookup = [find](const PointerRef &, Context &ctx, const KeySegment &key) {
    return find(ctx, [&key](const Datablock &b) { return b.name() == key.text; });
  };
  c.keyOf = [](const PointerRef &, Context &ctx, const PointerRef &item) {
    const Library &lib = *ctx.library();
    return KeySegment::stringKey(lib.get(lib.find(item.owner.block))->name().c_str());
  };
  c.itemStruct = type;
  return c;
}

/**
 * Everything one document needs, owned in destruction order: the context, executor and
 * history go before the Library and the Runtime (bind/foreign_command.h, "Teardown").
 * Scripts get one of these instead of separate objects, whose GC order is undefined.
 */
class Host {
public:
  explicit Host(bool items) : lib_(&rt_), ctx_(makeContext(items))
  {
    ctx_.setExecutor(&ex_);
    ctx_.setTools(&tools_);
  }
  ~Host()
  {
    tools_.shutdown(ctx_);
    ctx_.setTools(nullptr);
    if (!ex_.clearHistory(ctx_).ok()) {
      history_.clear(); /* an interactive command is open: Busy */
    }
    rt_.takeStickyError().ignore(); /* a script discard that threw during clear() */
  }
  Host(const Host &) = delete;
  Host &operator=(const Host &) = delete;

  Context &context()
  {
    return ctx_;
  }
  Runtime &runtime()
  {
    return rt_;
  }
  LinearHistory &history()
  {
    return history_;
  }
  /** A change to `strength` in C++, as a simulation would make. */
  void nudge()
  {
    data_.strength += 0.125;
    rt_.ext<ChangeBus>().notify(ctx_.root().owner, "strength");
  }
  CommandExecutor &executor()
  {
    return ex_;
  }
  /** The buffers the test app keeps for `object`, as a renderer would: made on first use,
   * wanting `normal`, `uv`, `color` and a `weight` of its own (0.5 where there is none). */
  GeometryBuffers &geometryOf(BlockHandle object)
  {
    return *keptGeometry(object).buffers;
  }
  /** One update of `object`'s buffers, from `block`, which carries its geometry. */
  Status updateGeometry(BlockHandle object, BlockHandle block)
  {
    KeptGeometry &kept = keptGeometry(object);
    kept.block = block;
    return kept.buffers->update(ctx_, block);
  }
  /** A renderer's frame: every kept buffer is brought up to date from the block of its
   * last updateGeometry. How many failed. */
  int32_t updateAllGeometry()
  {
    int32_t failed = 0;
    for (KeptGeometry &kept : geometry_) {
      failed += !kept.buffers->update(ctx_, kept.block).ok();
    }
    return failed;
  }

  static const lbt::Struct<Host> *defineBindings()
  {
    static lbt::Struct<Host> *st = nullptr;
    if (!st) {
      litestl::alloc::PermanentGuard guard;
      st = new lbt::Struct<Host>("testapp::Host", sizeof(Host));
    }
    return st;
  }

private:
  struct KeptGeometry {
    BlockHandle object;
    /* The block its geometry came from, the last time. */
    BlockHandle block;
    std::unique_ptr<GeometryBuffers> buffers;
  };
  KeptGeometry &keptGeometry(BlockHandle object)
  {
    for (KeptGeometry &kept : geometry_) {
      if (kept.object == object) {
        return kept;
      }
    }
    GeometryAttribute wanted[4];
    const char *names[4] = {"normal", "uv", "color", "weight"};
    const int counts[4] = {3, 2, 4, 1};
    for (int i = 0; i < 4; i++) {
      wanted[i].name = names[i];
      wanted[i].componentCount = counts[i];
    }
    wanted[3].fill[0] = 0.5f;
    auto buffers = std::make_unique<GeometryBuffers>();
    CDCC_CHECK(buffers->init(wanted).ok(), "testapp: making geometry buffers");
    geometry_.push_back(KeptGeometry{object, object, std::move(buffers)});
    return geometry_.back();
  }

  /* The test app's own registrations are the kit `testapp`, as a host's should be. */
  Context makeContext(bool items)
  {
    KitDef def("testapp");
    def.uiName("Test App").registerFn([this, items](Runtime &) {
      registerAll(items);
      return Status();
    });
    CDCC_CHECK(rt_.kits().add(std::move(def)).ok(), "testapp: loading its kit");
    return Context(&rt_, &lib_, rt_.ext<ApiRegistry>().runtimeOwner("testapp"));
  }

  void registerAll(bool items)
  {
    registerItems(rt_);
    if (items) {
      addItems(lib_);
    }
    ApiRegistry &reg = rt_.ext<ApiRegistry>();
    ApiStruct s("TestApp");
    s.addField(PropertyDef::intProp("count"), &Data::count);
    s.addField(PropertyDef::floatProp("strength")
                   .range(0, 1)
                   .icon("bolt")
                   .description("How strong"),
               &Data::strength);
    s.addField(PropertyDef::boolProp("enabled"), &Data::enabled);
    s.addField(PropertyDef::stringProp("label"), &Data::label);
    s.addField(PropertyDef::vecProp("offset", 3), &Data::offset);
    s.addField(PropertyDef::enumProp("mode").item("OBJECT", 0).item("EDIT", 1),
               &Data::mode);
    s.addField(PropertyDef::flagsProp("flags")
                   .item("SELECT", 1, "Select", "Can be selected", "cursor")
                   .item("HIDE", 2)
                   .ui(PropUi{true, false, SliderStyle::Default, false}),
               &Data::flags);
    CDCC_CHECK(registerGraphCommands(rt_).ok(), "testapp: registering graphs");
    CDCC_CHECK(registerShaderKind(rt_).ok(), "testapp: registering its shader kind");
    s.addCollection(PropertyDef::collectionProp("graphs", StructId::of(kGraphDefType)),
                    graphsAccessor());
    s.addField(PropertyDef::intProp("big"), &Data::big);
    {
      litestl::util::Vector<PropertyDef> stop;
      stop.append(PropertyDef::floatProp("position").range(0, 1));
      stop.append(PropertyDef::enumProp("mode").item("KEEP", 0).item("NEGATE", 1));
      s.addField(PropertyDef::listProp(
                     "stops", PropertyDef::structProp("stop", std::move(stop))),
                 &Data::stops);
      s.addField(PropertyDef::listProp("weights", PropertyDef::floatProp("weight")),
                 &Data::weights);
      s.addField(PropertyDef::bytesProp("blob").maxSize(1 << 16), &Data::blob);
    }
    addItemMembers(s, data_.active);
    s.addField(PropertyDef::floatProp("level").range(0, 1).dynamic(
                   [](PropertyDef &d, const void *owner) {
                     const int n = owner ? static_cast<const Data *>(owner)->count : 1;
                     d.range(0, std::max(1, n));
                   }),
               &Data::level);
    s.addField(PropertyDef::enumProp("focus").item("NONE", 0).ui(
                   PropUi{false, true, SliderStyle::Default, false}),
               &Data::focus)
        .dynamic([](PropertyDef &d, const PointerRef &, Context &ctx) {
          addItemKeys(d, ctx);
        });
    rt_.ext<LastUsedStore>().addCollectionTo(s);
    rt_.ext<ToolSettingsStore>().addCollectionTo(s);
    CDCC_CHECK(registerSceneCommands(rt_).ok(), "testapp: registering scenes");
    CDCC_CHECK(registerDriveTypes(rt_).ok(), "testapp: registering drivers");
    addDriverGraphsMember(s);
    CDCC_CHECK(registerToolBuiltins(rt_).ok(), "testapp: registering tools");
    CDCC_CHECK(registerEcho(rt_).ok(), "testapp: registering its echo command");
    registerBoxes(rt_);
    registerBoxRow(rt_);
    registerFieldsBlocks(rt_);
    registerNotes(rt_);
    PointerAccessor scene;
    scene.target = StructId::of(kSceneType);
    scene.get = [](const PointerRef &, Context &ctx) {
      return coredcc::detail::blockRoot(ctx, ctx.scene());
    };
    s.addPointer(
        PropertyDef::pointerProp("scene", scene.target).access(PropAccess::Optional),
        std::move(scene));
    /* A list of pointers that is computed at each read: nothing keeps it, so it needs no
     * cells, and it has no setter. */
    ValueAccessor objects;
    objects.get = [](const PointerRef &, Context &ctx) {
      litestl::util::Vector<PropValue> refs;
      const Library *lib = ctx.library();
      const Scene *in = lib ? Scene::of(*lib, ctx.scene()) : nullptr;
      if (in) {
        for (BlockHandle h : in->objects(*lib)) {
          refs.append(coredcc::detail::pointerTo(*lib, h));
        }
      }
      return PropValue::makeList(std::move(refs)).value();
    };
    s.add(PropertyDef::listProp(
              "sceneObjects",
              PropertyDef::pointerProp("object", StructId::of(kSceneObjectStruct))
                  .access(PropAccess::Optional)),
          std::move(objects));
    addEvaluated(s);
    CDCC_CHECK(reg.add(std::move(s)).ok(), "testapp: registering the root struct");
    Data *data = &data_;
    CDCC_CHECK(
        reg.addRuntimeOwner("testapp", kData, [data]() { return (void *)data; }).ok(),
        "testapp: registering the root owner");
  }

  Runtime rt_;
  Library lib_;
  Data data_;
  LinearHistory history_;
  CommandExecutor ex_{&rt_, &history_};
  Context ctx_;
  ToolManager tools_{rt_};
  std::vector<KeptGeometry> geometry_;
};

Host *create()
{
  return litestl::alloc::New<Host>("testapp::Host", true);
}
/** A document without blocks, to load into. */
void destroy(Host *h)
{
  litestl::alloc::Delete(h);
}
Host *createEmpty()
{
  return litestl::alloc::New<Host>("testapp::Host", false);
}
Context *context(Host &h)
{
  return &h.context();
}
void nudge(Host &h)
{
  h.nudge();
}
int32_t historySize(Host &h)
{
  return h.history().size();
}
int32_t watched(Host &h)
{
  return script::watchedCount(h.context());
}
int32_t graphInstances(Host &h)
{
  return script::graphInstanceCount(h.context());
}
int32_t liveInstances(Host &h)
{
  const script::ForeignBindings *fb = h.runtime().findExt<script::ForeignBindings>();
  return fb ? fb->liveInstances() : 0;
}
/** What is allocated, by everything: for tests of what is given back. */
int32_t liveBytes()
{
  return int32_t(litestl::alloc::getMemorySize());
}
/** The Runtime's and the history's invariants, and that no command is still running:
 * called between commands, a running executor means one was abandoned mid-run. */
Status validate(Host &h)
{
  if (h.executor().running()) {
    return Status::error(StatusCode::Internal, "the executor is still running a command");
  }
  CDCC_TRY(h.runtime().validateAll());
  return h.history().validate();
}

/** A new block of fields (plan A5, F4), as block id text. */
litestl::util::string addFieldsBlock(Host &h, const litestl::util::string &label, double size)
{
  return litestl::util::string(createFieldsBlock(h.context(), label.c_str(), size).c_str());
}

/** A new box data block (TA3), as pointer text for core.object.new's `data`. */
litestl::util::string addBox(Host &h, double half)
{
  return litestl::util::string(createBox(h.context(), half).c_str());
}

namespace {

BlockHandle objectOf(Host &h, const litestl::util::string &object)
{
  Result<StableRef> ref = parseRef(h.runtime(), std::string_view(object.c_str()));
  const Library *lib = h.context().library();
  return ref.ok() && lib && ref->owner.kind == OwnerKey::Kind::Block ? lib->find(ref->owner.block)
                                                                    : BlockHandle();
}

/* `Runs`: GeometryRuns, or a span of runs. */
template <typename Runs> void writeRuns(JsonWriter &w, const Runs &runs)
{
  w.beginArray();
  for (const GeometryRun &r : runs) {
    w.beginArray().unsignedInteger(r.first).unsignedInteger(r.count).endArray();
  }
  w.endArray();
}

} // namespace

/**
 * Brings the test app's buffers for `object` (pointer text) up to date, as a renderer's
 * frame would, and describes them in JSON: `code` and `message` of the update's Status,
 * `sticky` (whether it left a sticky error, which is taken), `valid`, the counts, what
 * changed (`changed`, `changedAll`, `resized`, and the runs `positions`, `indices` and each
 * attribute's `changed`), which attributes were `given`, `bounds`, `skipped`,
 * `approximated`, and `invalid`, the message of GeometryBuffers::validate. The changed
 * lists are cleared after they are read, as an uploader would.
 *
 * Of the materials: the `names`, `namesChanged`, the changed triangles `materials`, and
 * what a renderer draws. `groups` has the number, the first index and the index count of
 * each, and `groupedAll` and `grouped` say what to upload of the indices in that order.
 */
litestl::util::string geometryUpdate(Host &h, const litestl::util::string &object)
{
  const BlockHandle handle = objectOf(h, object);
  Context &ctx = h.context();
  const Library *lib = ctx.library();
  const GeometryOwner owner = lib ? geometryOwner(*lib, handle) : GeometryOwner();
  const Status s = h.updateGeometry(handle, owner ? owner.block : handle);
  GeometryBuffers &g = h.geometryOf(handle);
  const bool sticky = h.runtime().hasStickyError();
  h.runtime().takeStickyError().ignore();
  const Status invalid = g.validate();

  JsonWriter w;
  w.beginObject();
  w.key("code").integer(int64_t(s.code()));
  w.key("message").string(s.ok() ? "" : s.message());
  w.key("sticky").boolean(sticky);
  w.key("invalid").string(invalid.ok() ? "" : invalid.message());
  w.key("valid").boolean(g.valid());
  w.key("vertices").unsignedInteger(g.vertexCount());
  w.key("indexCount").unsignedInteger(g.indexCount());
  w.key("changed").boolean(g.changed());
  w.key("changedAll").boolean(g.changedAll());
  w.key("resized").boolean(g.resized());
  w.key("positions");
  writeRuns(w, g.changedPositions());
  w.key("indices");
  writeRuns(w, g.changedIndices());
  w.key("attributes").beginArray();
  for (int i = 0; i < g.attributeCount(); i++) {
    w.beginObject();
    w.key("name").string(g.attributeInfo(i).name.c_str());
    w.key("given").boolean(g.attributeGiven(i));
    w.key("changed");
    writeRuns(w, g.changedAttribute(i));
    w.endObject();
  }
  w.endArray();
  w.key("bounds").beginArray();
  for (int k = 0; k < 6; k++) {
    w.number(k < 3 ? g.bounds().min[k] : g.bounds().max[k - 3]);
  }
  w.endArray();
  w.key("names").beginArray();
  for (const litestl::util::string &name : g.materialNames()) {
    w.string(name.c_str());
  }
  w.endArray();
  w.key("namesChanged").boolean(g.materialNamesChanged());
  w.key("materials");
  writeRuns(w, g.changedMaterials());
  const GroupedIndices grouped = g.groupedIndices();
  w.key("groups").beginArray();
  for (const MaterialGroup &group : grouped.groups) {
    w.beginArray().unsignedInteger(group.material).unsignedInteger(group.firstIndex);
    w.unsignedInteger(group.indexCount).endArray();
  }
  w.endArray();
  w.key("groupedAll").boolean(grouped.changedAll);
  w.key("grouped");
  writeRuns(w, grouped.changed);
  w.key("skipped").unsignedInteger(g.skipped());
  w.key("approximated").unsignedInteger(g.approximated());
  w.endObject();
  g.clearChanged();
  return litestl::util::string(w.take().c_str());
}

/** geometryUpdate behind script::hostGate(Read), as a host's render is: from inside a
 * script's model slot it updates nothing, and gives only `code` and `message`. */
litestl::util::string geometryUpdateGated(Host &h, const litestl::util::string &object)
{
  const Status s =
      script::hostGate(h.context(), "testapp::geometryUpdateGated", script::HostGate::Read);
  if (s.ok()) {
    return geometryUpdate(h, object);
  }
  JsonWriter w;
  w.beginObject();
  w.key("code").integer(int64_t(s.code()));
  w.key("message").string(s.message());
  w.endObject();
  return litestl::util::string(w.take().c_str());
}

/** A renderer's frame over every object geometryUpdate was called for: each buffer is
 * brought up to date, and nothing is reported but how many failed. For timing the poll. */
int32_t geometryUpdateAll(Host &h)
{
  const int32_t failed = h.updateAllGeometry();
  h.runtime().takeStickyError().ignore();
  return failed;
}

/** One array of those buffers as a JSON list: `positions`, `indices`, `materials` (the
 * numbers), `grouped` (the indices by material), or an attribute by its name. `null` for
 * a name they don't have. */
litestl::util::string
geometryValues(Host &h, const litestl::util::string &object, const litestl::util::string &what)
{
  GeometryBuffers &g = h.geometryOf(objectOf(h, object));
  const std::string_view name(what.c_str());
  JsonWriter w;
  const auto whole = [&w](std::span<const uint32_t> numbers) {
    w.beginArray();
    for (uint32_t n : numbers) {
      w.unsignedInteger(n);
    }
    return litestl::util::string(w.endArray().take().c_str());
  };
  if (name == "indices") {
    return whole({g.indices().data(), g.indices().size()});
  }
  if (name == "materials") {
    return whole({g.materials().data(), g.materials().size()});
  }
  if (name == "grouped") {
    return whole(g.groupedIndices().indices);
  }
  const litestl::util::Vector<float> *values = name == "positions" ? &g.positions() : nullptr;
  for (int i = 0; i < g.attributeCount() && !values; i++) {
    if (name == g.attributeInfo(i).name.c_str()) {
      values = &g.attribute(i);
    }
  }
  if (!values) {
    return litestl::util::string(w.null().take().c_str());
  }
  w.beginArray();
  for (float v : *values) {
    w.number(double(v));
  }
  return litestl::util::string(w.endArray().take().c_str());
}

/**
 * Calls `make` of the factory-like host object `h` (`{make() {...}}`) from another
 * thread, and releases `h`. Returns "" when the call succeeded, else its error. Where
 * there are no threads (wasm-st) it calls on this thread and returns "same thread: " and
 * the error. For the test that a foreign call off the main thread fails instead of
 * waiting (P6a R2).
 */
litestl::util::string callSlotOffThread(uint32_t h)
{
  const litestl::binding::types::Method *make =
      script::ForeignFactory::defineBindings()->methods[0];
  litestl::util::string error;
  uint32_t made = 0;
  bool ok = false;
#ifdef TESTAPP_HAS_THREADS
  std::thread worker(
      [&] { ok = litestl::binding::foreign::call(h, make, nullptr, &made, &error); });
  worker.join();
  litestl::util::string where;
#else
  ok = litestl::binding::foreign::call(h, make, nullptr, &made, &error);
  litestl::util::string where("same thread: ");
#endif
  litestl::binding::foreign::release(h);
  return ok ? where : where + error;
}

/**
 * Sends stderr to the file `path`, unbuffered, and returns true if it could. With the
 * shared CRT (/MD) that is the whole process's stderr, not only this module's: the host's
 * and every other DLL's writes go to the file too. For the native test app: the renderer's
 * own stderr reaches no one, so a failed check's message would be lost with it (P6a,
 * native A3).
 */
bool redirectStderr(const litestl::util::string &path)
{
#ifdef _WIN32
  FILE *f = nullptr;
  if (freopen_s(&f, path.c_str(), "w", stderr) != 0) {
    return false;
  }
#else
  if (!std::freopen(path.c_str(), "w", stderr)) {
    return false;
  }
#endif
  return std::setvbuf(stderr, nullptr, _IONBF, 0) == 0;
}

/** Aborts the module, for tests of how the page reports a dead backend. */
void abortForTest()
{
  CDCC_CHECK(false, "testapp::abortForTest");
}

/** The frame address of this call, as a number: a test-only way for a script to read how deep
 * the stack is (docs/plans/2026-12-20-script-call-stack-guard.md, section 3.3). The stack grows
 * down, so a deeper call gives a smaller number. Under WASM it is an address in linear memory. */
double stackAddress()
{
#if defined(_MSC_VER)
  return double(uintptr_t(_AddressOfReturnAddress()));
#else
  return double(uintptr_t(__builtin_frame_address(0)));
#endif
}

/** How many bytes of stack lie between this call's frame and litestl's stack floor, which is
 * where the script engine stops running JS; negative below it; NaN with no floor. */
double stackGap()
{
  const void *floor = litestl::binding::foreign::stackFloor();
  if (!floor) {
    return std::nan("");
  }
#if defined(_MSC_VER)
  const uintptr_t here = uintptr_t(_AddressOfReturnAddress());
#else
  const uintptr_t here = uintptr_t(__builtin_frame_address(0));
#endif
  return double(intptr_t(here) - intptr_t(uintptr_t(floor)));
}

/** The compiler and optimisation this build has ("clang-debug", "msvc-optimized"): the stack
 * a test measures depends on both. */
litestl::util::string buildFlavor()
{
#if defined(__clang__)
  const char *compiler = "clang";
#else
  const char *compiler = "msvc";
#endif
#ifdef NDEBUG
  return litestl::util::string(compiler) + "-optimized";
#else
  return litestl::util::string(compiler) + "-debug";
#endif
}

litestl::binding::BindingManager *manager()
{
  static litestl::binding::BindingManager *mgr = nullptr;
  if (!mgr) {
    litestl::alloc::PermanentGuard guard;
    mgr = litestl::alloc::New<litestl::binding::BindingManager>("testapp BindingManager");
    script::addBindings(mgr);
    mgr->add(litestl::binding::Bind<Host>());
    BIND_FUNCTION(mgr, "testapp::create", testapp::create, MARGS()).returnsOwned();
    BIND_FUNCTION(mgr, "testapp::createEmpty", testapp::createEmpty, MARGS())
        .returnsOwned();
    BIND_FUNCTION(mgr, "testapp::nudge", testapp::nudge, MARGS("h"));
    BIND_FUNCTION(mgr, "testapp::context", testapp::context, MARGS("h"));
    BIND_FUNCTION(mgr, "testapp::historySize", testapp::historySize, MARGS("h"));
    BIND_FUNCTION(mgr, "testapp::watched", testapp::watched, MARGS("h"));
    BIND_FUNCTION(mgr, "testapp::graphInstances", testapp::graphInstances, MARGS("h"));
    BIND_FUNCTION(mgr, "testapp::liveInstances", testapp::liveInstances, MARGS("h"));
    BIND_FUNCTION(mgr, "testapp::liveBytes", testapp::liveBytes, MARGS());
    BIND_FUNCTION(mgr, "testapp::validate", testapp::validate, MARGS("h"));
    BIND_FUNCTION(mgr, "testapp::abortForTest", testapp::abortForTest, MARGS());
    BIND_FUNCTION(mgr, "testapp::stackAddress", testapp::stackAddress, MARGS());
    BIND_FUNCTION(mgr, "testapp::stackGap", testapp::stackGap, MARGS());
    BIND_FUNCTION(mgr, "testapp::buildFlavor", testapp::buildFlavor, MARGS());
    BIND_FUNCTION(mgr, "testapp::addBox", testapp::addBox, MARGS("h", "half"));
    BIND_FUNCTION(
        mgr, "testapp::addFieldsBlock", testapp::addFieldsBlock, MARGS("h", "label", "size"));
    BIND_FUNCTION(
        mgr, "testapp::geometryUpdate", testapp::geometryUpdate, MARGS("h", "object"));
    BIND_FUNCTION(mgr,
                  "testapp::geometryUpdateGated",
                  testapp::geometryUpdateGated,
                  MARGS("h", "object"));
    BIND_FUNCTION(
        mgr, "testapp::geometryUpdateAll", testapp::geometryUpdateAll, MARGS("h"));
    BIND_FUNCTION(mgr,
                  "testapp::geometryValues",
                  testapp::geometryValues,
                  MARGS("h", "object", "what"));
    BIND_FUNCTION(
        mgr, "testapp::callSlotOffThread", testapp::callSlotOffThread, MARGS("h"));
    BIND_FUNCTION(mgr, "testapp::redirectStderr", testapp::redirectStderr, MARGS("path"));
    mgr->validate();
  }
  return mgr;
}

} // namespace testapp
