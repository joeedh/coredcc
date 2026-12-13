/* What a datapath write posts to change listeners: the aspects its member says
 * (ApiMember::posts, A7 plan stage W1), through setValue and the core.property.set
 * command, its undo and redo. Watchers, graph kernels and the scene evaluator. */
#include "../scene/command_doc.h"

#include "coredcc/graph/instance.h"

#include "../graph/graph_fixture.h"

test_init;

using namespace scene_test;

namespace {

constexpr ChangeAspects kClientBit = 1u << 16;

int g_reads = 0;

struct TaggedSub {
  double other = 0.0;
  double plain = 0.0;
};

/* A host object (Transformable) with members of each tag. */
struct Tagged {
  ObjectInfo info;
  ChannelBlock channels;
  double other = 0.0, client = 0.0, zero = 0.0, plain = 0.0, dyn = 0.0;
  double vec[3] = {0.0, 0.0, 0.0};
  PropValue sv;
  Vector<double> weights;
  TaggedSub sub;
  TaggedSub items[2];
  /* Written by a ValueAccessor with `save`, and a Pointer member with a cell. */
  double saved = 0.0;
  RefCell link;

  void read(ObjectInfo &out, ChannelBlock &c) const
  {
    g_reads++;
    out = info;
    c = channels;
  }
  Status writeChannels(const ChannelBlock &c)
  {
    channels = c;
    return Status();
  }
  static lbt::Struct<Tagged> *defineBindings()
  {
    auto *st = new lbt::Struct<Tagged>("test::Tagged", sizeof(Tagged));
    BIND_STRUCT_METHOD(st, read, MARGS("info", "channels"));
    BIND_STRUCT_METHOD(st, writeChannels, MARGS("channels"));
    return st;
  }
};

const StructId kSub = StructId::of("test.TaggedSub");

/* PlainProvider, which also reports `link`. */
struct TaggedProvider {
  void *data(const Datablock &b) const
  {
    return static_cast<Slot *>(b.clientData())->data;
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    v.visit(static_cast<Tagged *>(static_cast<Slot *>(b.clientData())->data)->link);
  }
  void destroy(const Datablock &b)
  {
    Slot *s = static_cast<Slot *>(b.clientData());
    s->free(s->data);
    litestl::alloc::Delete(s);
  }
  static lbt::Struct<TaggedProvider> *defineBindings()
  {
    auto *st =
        new lbt::Struct<TaggedProvider>("test::TaggedProvider", sizeof(TaggedProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    return st;
  }
};

PropertyDef svDef()
{
  Vector<PropertyDef> fields;
  fields.append(PropertyDef::floatProp("a"));
  fields.append(PropertyDef::floatProp("b"));
  return PropertyDef::structProp("sv", std::move(fields));
}

/* Registers test.Tagged, a block type whose struct inherits coredcc.SceneObject. */
void addTaggedType(Runtime &rt)
{
  must(registerImpl<BlockProvider, TaggedProvider>(rt, "test.Tagged#provider"));
  Result<Owned<BlockProvider>> p = own<BlockProvider>(
      rt, "test.Tagged#provider", litestl::alloc::New<TaggedProvider>("provider"));
  must(p.status());
  BlockTypeInfo info;
  info.name = "test.Tagged";
  info.client = ClientId::of(kCoredccClient);
  info.dataStruct = StructId::of("test.Tagged");
  info.storage = BlockStorage::Transient;
  must(rt.ext<BlockTypeRegistry>().add(info, std::move(p).value()).status());
  must(registerImpl<Transformable, Tagged>(rt, "test.Tagged"));

  ApiRegistry &api = rt.ext<ApiRegistry>();
  ApiStruct sub("test.TaggedSub");
  sub.addField(PropertyDef::floatProp("other"), &TaggedSub::other).posts(kOtherAspect);
  sub.addField(PropertyDef::floatProp("plain"), &TaggedSub::plain);
  must(api.add(std::move(sub)).status());

  ApiStruct st("test.Tagged");
  st.parent(StructId::of(kSceneObjectStruct));
  st.addField(PropertyDef::floatProp("other"), &Tagged::other).posts(kOtherAspect);
  st.addField(PropertyDef::floatProp("client"), &Tagged::client).posts(kClientBit);
  st.addField(PropertyDef::floatProp("zero"), &Tagged::zero).posts(0);
  st.addField(PropertyDef::floatProp("plain"), &Tagged::plain);
  st.addField(PropertyDef::floatProp("dyn"), &Tagged::dyn)
      .dynamic(
          [](PropertyDef &def, const PointerRef &, Context &) { def.range(-100, 100); })
      .posts(kOtherAspect);
  st.addField(PropertyDef::vecProp("vec", 3), &Tagged::vec).posts(kOtherAspect);
  st.addField(svDef(), &Tagged::sv).posts(kOtherAspect);
  st.addField(PropertyDef::listProp("weights", PropertyDef::floatProp("w")),
              &Tagged::weights)
      .posts(kOtherAspect);
  PointerAccessor in;
  in.target = kSub;
  in.get = [](const PointerRef &self, Context &) {
    return PointerRef{&static_cast<Tagged *>(self.data)->sub, kSub, OwnerKey()};
  };
  st.addPointer(PropertyDef::pointerProp("sub", kSub), std::move(in));
  CollectionAccessor items;
  items.itemStruct = kSub;
  items.length = [](const PointerRef &, Context &) { return int64_t(2); };
  items.at = [](const PointerRef &self, Context &, int64_t i) {
    return PointerRef{&static_cast<Tagged *>(self.data)->items[i], kSub, OwnerKey()};
  };
  items.lookup = [](const PointerRef &self, Context &, const KeySegment &key) {
    const std::string_view k = key.text.c_str();
    const int i = k == "a" ? 0 : k == "b" ? 1 : -1;
    if (i < 0) {
      return PointerRef();
    }
    return PointerRef{&static_cast<Tagged *>(self.data)->items[i], kSub, OwnerKey()};
  };
  items.keyOf = [](const PointerRef &self, Context &, const PointerRef &item) {
    const bool first = item.data == &static_cast<Tagged *>(self.data)->items[0];
    return KeySegment::stringKey(first ? "a" : "b");
  };
  st.addCollection(PropertyDef::collectionProp("items", kSub), std::move(items));
  /* Undo puts back what `save` kept: SetProperty's restore branch. */
  ValueAccessor saved;
  saved.get = [](const PointerRef &self, Context &) {
    return PropValue::ofFloat(static_cast<Tagged *>(self.data)->saved);
  };
  saved.set = [](const PointerRef &self, Context &, const PropValue &v) {
    static_cast<Tagged *>(self.data)->saved = v.asFloat();
    return Status();
  };
  saved.save = [](const PointerRef &self, Context &) {
    const double was = static_cast<Tagged *>(self.data)->saved;
    ValueAccessor::Stored out;
    out.restore = [was](const PointerRef &at, Context &) {
      static_cast<Tagged *>(at.data)->saved = was;
      return Status();
    };
    out.bytes = sizeof(double);
    return out;
  };
  st.add(PropertyDef::floatProp("saved"), std::move(saved)).posts(kOtherAspect);
  /* A link to a test.Shape block, in a cell: undo to a block that isn't Live writes it. */
  PointerAccessor link;
  link.target = StructId::of("test.Shape");
  link.get = [](const PointerRef &self, Context &ctx) {
    const BlockHandle h = ctx.library()->resolveRef(static_cast<Tagged *>(self.data)->link);
    return h ? detail::blockRoot(ctx, h) : PointerRef();
  };
  link.set = [](const PointerRef &self, Context &ctx, const PointerRef &target) {
    Library &lib = *ctx.library();
    return lib.writeRef(lib.find(self.owner.block),
                        static_cast<Tagged *>(self.data)->link,
                        target.owner.block);
  };
  link.cell = [](const PointerRef &self, Context &) {
    return &static_cast<Tagged *>(self.data)->link;
  };
  st.addPointer(PropertyDef::pointerProp("link", StructId::of("test.Shape"))
                    .access(PropAccess::Optional),
                std::move(link))
      .posts(kOtherAspect);
  must(api.add(std::move(st)).status());
}

struct Heard {
  std::string member;
  ChangeAspects aspects;
};

/* A scene document with a test.Tagged object T, and what change listeners hear of it. */
struct TaggedDoc : CommandDoc {
  BlockHandle tagged;
  std::vector<Heard> heard;
  ScopedConnection listener;

  TaggedDoc() : CommandDoc([](Runtime &r, ApiStruct &) { addTaggedType(r); })
  {
    tagged = addSlot<Tagged>("test.Tagged", "T");
    Tagged &t = raw();
    t.info.transformType = TypeId::of(kTrsTransform);
    t.channels = trs->defaults();
    t.sv = svDef().defaultValue();
    t.weights.append(1.0);
    t.weights.append(2.0);
    must(sc().add(*lib, scene, tagged));
    listener = rt.ext<ChangeBus>().addChangeListener([this](const BusChange &c) {
      if (c.owner && *c.owner == OwnerKey::ofBlock(idOf(tagged))) {
        heard.push_back(Heard{std::string(c.member), c.aspects});
      }
    });
  }
  Tagged &raw()
  {
    return *static_cast<Tagged *>(slot(tagged).data);
  }
  static std::string at(const char *member)
  {
    return std::string("scene.objects[\"T\"].") + member;
  }
  /* Exactly one change of T was heard since the last call: `member`'s, with `aspects`. */
  bool heardOnly(const char *what, const char *member, ChangeAspects aspects)
  {
    const bool ok =
        heard.size() == 1 && heard[0].member == member && heard[0].aspects == aspects;
    if (!ok) {
      fprintf(stderr,
              "%s: heard %d changes of T, not one of %s with %#x:",
              what,
              int(heard.size()),
              member,
              unsigned(aspects));
      for (const Heard &h : heard) {
        fprintf(stderr, " %s %#x", h.member.c_str(), unsigned(h.aspects));
      }
      fprintf(stderr, "\n");
    }
    heard.clear();
    return ok;
  }
};

struct Case {
  const char *path;   /* below T */
  const char *member; /* the member that resolves, and is posted */
  ChangeAspects aspects;
  PropValue value;
};

std::vector<Case> cases(double v)
{
  return {
      {"other", "other", kOtherAspect, PropValue::ofFloat(v)},
      {"client", "client", kClientBit, PropValue::ofFloat(v)},
      {"zero", "zero", 0, PropValue::ofFloat(v)},
      {"plain", "plain", kAllAspects, PropValue::ofFloat(v)},
      {"dyn", "dyn", kOtherAspect, PropValue::ofFloat(v)},
      {"vec", "vec", kOtherAspect, PropValue::ofVec3(v, v, v)},
      /* Below a member: a component, a field of a struct value, an item of a list. */
      {"vec[1]", "vec", kOtherAspect, PropValue::ofFloat(v)},
      {"sv.a", "sv", kOtherAspect, PropValue::ofFloat(v)},
      {"weights[0]", "weights", kOtherAspect, PropValue::ofFloat(v)},
      /* Through a pointer and a collection: the member says, the owner is T. */
      {"sub.other", "other", kOtherAspect, PropValue::ofFloat(v)},
      {"sub.plain", "plain", kAllAspects, PropValue::ofFloat(v)},
      {"items[\"b\"].other", "other", kOtherAspect, PropValue::ofFloat(v)},
      {"items[\"b\"].plain", "plain", kAllAspects, PropValue::ofFloat(v)},
  };
}

void testSetValue()
{
  TaggedDoc d;
  for (const Case &c : cases(3.0)) {
    must(setValue(*d.ctx, TaggedDoc::at(c.path), c.value));
    test_assert(d.heardOnly(c.path, c.member, c.aspects));
  }
  test_assert(d.raw().other == 3.0 && d.raw().vec[1] == 3.0 &&
              d.raw().items[1].other == 3.0);
}

/* core.property.set by setValueUndo and by runSetProperty, its undo and its redo. */
void testCommand()
{
  TaggedDoc d;
  double v = 1.0;
  for (const Case &c : cases(0.0)) {
    for (bool direct : {false, true}) {
      Case k = c;
      v += 1.0;
      k.value = c.value.type() == PropValue::Type::Vec3 ? PropValue::ofVec3(v, v, v)
                                                        : PropValue::ofFloat(v);
      const int before = d.history->size();
      if (direct) {
        Result<Path> p = parsePath(TaggedDoc::at(c.path));
        must(p.status());
        must(runSetProperty(*d.ctx, *p, k.value));
      } else {
        must(setValueUndo(*d.ctx, TaggedDoc::at(c.path), k.value));
      }
      test_assert(d.history->size() == before + 1);
      test_assert(
          d.heardOnly(direct ? "runSetProperty" : "setValueUndo", c.member, c.aspects));
      d.undo();
      test_assert(d.heardOnly("undo", c.member, c.aspects));
      d.redo();
      test_assert(d.heardOnly("redo", c.member, c.aspects));
    }
  }
}

/* The restore branch of core.property.set's undo and redo (a member with `save`), and the
 * cell branch (a Pointer member with a cell whose old target isn't Live). */
void testRestoreAndCell()
{
  TaggedDoc d;
  must(setValueUndo(*d.ctx, TaggedDoc::at("saved"), PropValue::ofFloat(4.0)));
  test_assert(d.heardOnly("saved: setValueUndo", "saved", kOtherAspect));
  d.undo();
  test_assert(d.raw().saved == 0.0 && d.heardOnly("saved: undo", "saved", kOtherAspect));
  d.redo();
  test_assert(d.raw().saved == 4.0 && d.heardOnly("saved: redo", "saved", kOtherAspect));

  /* T links a block that is missing: a placeholder, not Live. */
  const BlockId lostId{ClientId::of(kCoredccClient), d.rt.newLocalId()};
  PlaceholderInfo info;
  info.reason = PlaceholderReason::MissingBlock;
  must(d.lib->addPlaceholder(lostId, info).status());
  must(d.lib->writeRef(d.tagged, d.raw().link, lostId));
  const BlockHandle shape = d.shapeBlock("S", 1.0);
  d.heard.clear();
  must(setValueUndo(*d.ctx, TaggedDoc::at("link"), d.ptr(shape)));
  test_assert(d.raw().link.target == d.idOf(shape));
  test_assert(d.heardOnly("link: setValueUndo", "link", kOtherAspect));
  d.undo();
  test_assert(d.raw().link.target == lostId); /* written through the cell */
  test_assert(d.heardOnly("link: undo", "link", kOtherAspect));
  d.redo();
  test_assert(d.raw().link.target == d.idOf(shape));
  test_assert(d.heardOnly("link: redo", "link", kOtherAspect));
}

/* A watcher of each member fires, whatever the member posts. */
void testWatchers()
{
  TaggedDoc d;
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  std::vector<ScopedConnection> watchers;
  std::vector<int> fired;
  const std::vector<Case> all = cases(5.0);
  fired.resize(all.size());
  for (size_t i = 0; i < all.size(); i++) {
    Result<ScopedConnection> w =
        bus.watch(*d.ctx,
                  TaggedDoc::at(all[i].path),
                  [&fired, i](const PropValue &, const Status &) { fired[i]++; });
    must(w.status());
    watchers.push_back(std::move(w).value());
  }
  bus.flush();
  for (size_t i = 0; i < all.size(); i++) {
    must(setValue(*d.ctx, TaggedDoc::at(all[i].path), all[i].value));
    bus.flush();
    if (fired[i] != 1) {
      fprintf(stderr, "the watcher of %s fired %d times\n", all[i].path, fired[i]);
    }
    test_assert(fired[i] == 1);
  }
}

BlockId g_block;
ChangeAspects g_aspects = kAllAspects;
int g_runs = 0;

Status followKernel(NodeExecContext &ctx)
{
  g_runs++;
  ctx.useBlock(g_block, g_aspects);
  return ctx.setOutput(0, GraphValue::ofFloat(1.0));
}

/* A kernel that follows T with every aspect runs again after a write to `other`; one that
 * follows Positions only doesn't. */
void testKernels(bool incremental)
{
  TaggedDoc d;
  must(registerGraphBlocks(d.rt));
  NodeTypeDef t("t.follow");
  t.output("value", "float");
  fixture::addType<followKernel>(d.rt, t, "t.follow");
  g_block = d.idOf(d.tagged);
  for (ChangeAspects aspects : {kAllAspects, ChangeAspects(InvalidateKinds::Positions)}) {
    g_aspects = aspects;
    GraphDef def(&d.rt, d.lib.get());
    GraphInstance inst(&d.rt, d.lib.get(), &def);
    inst.setIncremental(incremental);
    const SocketPath path = SocketPath::of(fixture::add(def, "t.follow"), "value");
    const auto runs = [&] {
      g_runs = 0;
      must(inst.evaluate(path));
      return g_runs;
    };
    test_assert(runs() == 1 && runs() == 0);
    must(setValue(
        *d.ctx, TaggedDoc::at("other"), PropValue::ofFloat(double(aspects & 7))));
    const int ran = runs();
    if (ran != (aspects == kAllAspects ? 1 : 0)) {
      fprintf(stderr, "a kernel of aspects %#x ran %d times\n", unsigned(aspects), ran);
    }
    test_assert(ran == (aspects == kAllAspects ? 1 : 0));
    /* An untagged member is every aspect: both run. */
    must(setValue(
        *d.ctx, TaggedDoc::at("plain"), PropValue::ofFloat(double(aspects & 7))));
    test_assert(runs() == 1);
  }
}

/* W2 isn't built: a write to a kOtherAspect member still makes the evaluator read T. */
void testEvaluator()
{
  TaggedDoc d;
  d.evaluate();
  g_reads = 0;
  d.evaluate();
  test_assert(g_reads == 0);
  must(setValue(*d.ctx, TaggedDoc::at("other"), PropValue::ofFloat(9.0)));
  d.evaluate();
  if (g_reads == 0) {
    fprintf(stderr, "the evaluator didn't read T again\n");
  }
  test_assert(g_reads > 0);
}

} // namespace

int main()
{
  testSetValue();
  testCommand();
  testRestoreAndCell();
  testWatchers();
  testKernels(true);
  testKernels(false);
  testEvaluator();
  return test_end();
}
