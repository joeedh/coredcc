/* The layouts of coredcc.Object's payload (scene/object_layouts.h): record names, the typed
 * and numbered layouts, read plans and waiting plans, and the table of plans. */
#include "io_doc.h"

#include "coredcc/lib/payload_access.h"
#include "coredcc/scene/object_layouts.h"

#include <string>

test_init;

using namespace scene_test;
using detail::ObjectReadPlanPtr;
using detail::parseObjectRecord;

namespace {

/* A payload of `layout` with the type's name in its own field, and each channel at its
 * default. */
BlockPayload payloadOf(IoDoc &d, const FieldLayout &layout, const char *type)
{
  ValuesView v;
  v.values.resize(size_t(layout.size()));
  v.cellOf.resize(size_t(layout.size()));
  for (int i = 0; i < layout.size(); i++) {
    if (detail::objectFieldOf(layout.def(i).apiName().c_str()) < 0) {
      v.values[i] = layout.def(i).defaultValue();
    }
  }
  v.values[layout.indexOf("transformType")] = PropValue::ofString(type);
  BlockWriter out(*d.lib);
  out.fields(layout, v);
  Result<BlockPayload> p = PayloadAccess::take(out, 2);
  must(p.status());
  return *p;
}

Result<ObjectReadPlanPtr> planOf(IoDoc &d, const BlockPayload &p)
{
  BlockReader in(*d.lib, p);
  return d.rt.ext<ObjectLayouts>().planFor(in.schema(), in);
}

/* A transform type `name` with one channel `channel` of kind Float, at `version`. */
void addType(IoDoc &d, const char *name, const char *channel, uint32_t version = 0)
{
  const std::string implName = std::string(name) + "#impl";
  must(registerImpl<TransformModel, FnModel>(d.rt, implName.c_str()));
  FnModel *m = litestl::alloc::New<FnModel>("FnModel");
  m->fn = [](const EvalContext &, const TransformState &p) { return p; };
  Result<Owned<TransformModel>> owned = own<TransformModel>(d.rt, implName.c_str(), m);
  must(owned.status());
  TransformTypeInfo info;
  info.name = name;
  info.version = version;
  info.channels.append(PropertyDef::floatProp(channel));
  must(d.rt.ext<TransformRegistry>().add(std::move(info), std::move(owned).value()).status());
}

bool named(const PropertyDef &def, const char *name)
{
  return strcmp(def.apiName().c_str(), name) == 0;
}

const TransformType &typeOf(IoDoc &d, const char *name)
{
  const TransformType *t = d.rt.ext<TransformRegistry>().find(std::string_view(name));
  test_assert(t != nullptr);
  return *t;
}

} // namespace

/* Names are parsed from the right: the version is the digits after the last ':'. */
static void testNames()
{
  auto typed = [](const char *s, const char *type, uint32_t version) {
    const std::optional<detail::ObjectRecordName> n = parseObjectRecord(s);
    return n && !n->numbered && n->type == type && n->version == version;
  };
  test_assert(parseObjectRecord("coredcc.Object") && parseObjectRecord("coredcc.Object")->numbered);
  test_assert(typed("coredcc.Object:core.transform.trs:0", "core.transform.trs", 0));
  test_assert(typed("coredcc.Object:a:b:12", "a:b", 12));
  test_assert(typed("coredcc.Object:::7", ":", 7));
  test_assert(typed("coredcc.Object:t:2147483647", "t", 2147483647u));
  test_assert(detail::objectRecordName("a:b", 12) == "coredcc.Object:a:b:12");
  for (const char *bad : {"coredcc.Objec",
                          "coredcc.Objects",
                          "coredcc.Object:",
                          "coredcc.Object:t",
                          "coredcc.Object:t:",
                          "coredcc.Object::0",
                          "coredcc.Object:t:01",
                          "coredcc.Object:t:00",
                          "coredcc.Object:t:-1",
                          "coredcc.Object:t:+1",
                          "coredcc.Object:t:1x",
                          "coredcc.Object:t:2147483648",
                          "coredcc.Object:t:99999999999",
                          "coredcc.Object.t:0",
                          "other.Object:t:0"})
  {
    test_assert(!parseObjectRecord(bad));
  }
}

/* The typed layout: the type's channels, then the own fields, named for the type and its
 * version. None for a type with a channel named like an own field, or a name too long. */
static void testLayouts()
{
  IoDoc d;
  d.addEveryKind();
  ObjectLayouts &layouts = d.rt.ext<ObjectLayouts>();
  const TransformType &trs = typeOf(d, kTrsTransform);
  std::shared_ptr<const FieldLayout> l = layouts.typed(trs)->layout;
  test_assert(l && layouts.typed(trs) == layouts.typed(trs) && layouts.typed(trs)->current);
  test_assert(l->schema()->type().name() == "coredcc.Object:core.transform.trs:0");
  const int channels = int(trs.channelDefs().size());
  test_assert(l->size() == detail::kObjOwnFields + channels);
  for (int i = 0; i < detail::kObjOwnFields; i++) {
    test_assert(named(l->def(channels + i), detail::objectFieldName(i)));
  }
  test_assert(l->def(0).apiName() == trs.channelDefs()[0].apiName());
  test_assert(layouts.typed(typeOf(d, "io.type"))->layout->size() ==
              detail::kObjOwnFields + int(everyKind(0).channels.size()));

  addType(d, "test.flagged", "flags");
  test_assert(!layouts.typed(typeOf(d, "test.flagged")));
  const std::string longName = "test." + std::string(1100, 'x');
  addType(d, longName.c_str(), "x", 3);
  test_assert(!layouts.typed(typeOf(d, longName.c_str())));
  const std::string fits = "test." + std::string(990, 'y');
  addType(d, fits.c_str(), "x", 3);
  test_assert(layouts.typed(typeOf(d, fits.c_str())) != nullptr);

  const std::shared_ptr<const FieldLayout> &n = layouts.numbered();
  test_assert(n->schema()->type().name() == "coredcc.Object" &&
              n->size() == detail::kObjOwnFields + 1 && named(n->def(6), "channels"));
}

/* A payload of a type registered at its version reads through the current layout, whatever
 * its schema; one of a type that isn't, or is at another version, through a waiting plan. */
static void testPlans()
{
  IoDoc d;
  d.addEveryKind();
  ObjectLayouts &layouts = d.rt.ext<ObjectLayouts>();
  const TransformType &every = typeOf(d, "io.type");
  const std::shared_ptr<const FieldLayout> typed = layouts.typed(every)->layout;
  const int channels = int(every.channelDefs().size());
  const BlockPayload p = payloadOf(d, *typed, "io.type");
  Result<ObjectReadPlanPtr> plan = planOf(d, p);
  test_assert(plan.ok() && (*plan)->current && *plan == layouts.typed(every) &&
              (*plan)->typeOf == &every);
  test_assert(!(*plan)->name.numbered && (*plan)->name.type == "io.type");
  test_assert((*plan)->role[channels + detail::kObjFlags] == detail::kObjFlags &&
              (*plan)->role[0] == -1);
  test_assert((*plan)->channelDef[1] == 1 && (*plan)->firstChannel[1] == 1);
  test_assert((*plan)->firstChannel[5] == 4 + 3); /* after `extra` */
  test_assert((*plan)->channelDef[channels] == -1);
  test_assert(planOf(d, p).value() == *plan);

  /* The type and version this build has, with a field more: the current plan still. */
  Vector<PropertyDef> more;
  for (int i = 0; i < typed->size(); i++) {
    more.append(typed->def(i));
  }
  more.append(PropertyDef::intProp("later"));
  Result<FieldLayout> longer = FieldLayout::make(d.rt, "coredcc.Object:io.type:0", std::move(more));
  must(longer.status());
  Result<ObjectReadPlanPtr> wider = planOf(d, payloadOf(d, *longer, "io.type"));
  test_assert(wider.ok() && *wider == *plan);

  /* Another build: io.type at version 1, and a type that isn't there. Each waits, with the
   * own fields alone under the record's name. (A type of the name and version with other
   * channels reads through its own current plan.) */
  IoDoc variant;
  variant.addEveryKind(1);
  test_assert(planOf(variant, p).value()->current);
  IoDoc other;
  addType(other, "io.type", "x", 1);
  Result<ObjectReadPlanPtr> waiting = planOf(other, p);
  test_assert(waiting.ok() && !(*waiting)->current && !(*waiting)->name.numbered);
  test_assert((*waiting)->layout->size() == detail::kObjOwnFields);
  test_assert(std::string_view((*waiting)->layout->typeName().c_str()) ==
              "coredcc.Object:io.type:0");
  test_assert((*waiting)->role[detail::kObjParent] == detail::kObjParent);
  IoDoc bare;
  Result<ObjectReadPlanPtr> pending = planOf(bare, p);
  test_assert(pending.ok() && !(*pending)->current && (*pending)->name.type == "io.type");
  test_assert(pending->get() != waiting->get()); /* each Runtime its own */

  /* Numbered. */
  const BlockPayload n = payloadOf(d, *layouts.numbered(), "x");
  Result<ObjectReadPlanPtr> numbered = planOf(d, n);
  test_assert(numbered.ok() && (*numbered)->name.numbered &&
              (*numbered)->layout == layouts.numbered() && (*numbered)->role[6] == -1);

  /* A record name that isn't an object's fails the read. */
  Vector<PropertyDef> defs;
  defs.append(PropertyDef::stringProp("transformType"));
  Result<FieldLayout> wrong = FieldLayout::make(d.rt, "coredcc.Object:t:01", std::move(defs));
  must(wrong.status());
  test_assert(planOf(d, payloadOf(d, *wrong, "t")).status().code() ==
              StatusCode::InvalidArgument);
}

/* A waiting plan is made from the record's name alone: no def for any field of the file,
 * whatever it holds. */
static void testWaitingLayout()
{
  IoDoc d;
  Vector<PropertyDef> defs;
  defs.append(PropertyDef::stringProp("transformType"));
  defs.append(PropertyDef::floatProp("flags")); /* an own field of another kind */
  defs.append(PropertyDef::floatProp("x").range(0, 1));
  defs.append(PropertyDef::pointerProp("p", StructId::of(kSceneObjectStruct)));
  defs.append(PropertyDef::vecProp("v", 3));
  Result<FieldLayout> l = FieldLayout::make(d.rt, "coredcc.Object:test.gone:4", std::move(defs));
  must(l.status());
  Result<ObjectReadPlanPtr> plan = planOf(d, payloadOf(d, *l, "test.gone"));
  test_assert(plan.ok() && !(*plan)->current && (*plan)->name.version == 4);
  const FieldLayout &s = *(*plan)->layout;
  test_assert(s.size() == detail::kObjOwnFields);
  for (int i = 0; i < detail::kObjOwnFields; i++) {
    test_assert(named(s.def(i), detail::objectFieldName(i)) && (*plan)->role[i] == i);
  }
  test_assert(s.def(detail::kObjFlags).kind() == PropKind::Int); /* ours, not the file's */
}

/* A waiting plan is held by what waits with it, and by nothing else: 2,000 record names
 * read one after another leave only the one held, the table that finds them stays small,
 * and a record name met again while held finds the same plan. */
static void testNothingKept()
{
  IoDoc d;
  ObjectLayouts &layouts = d.rt.ext<ObjectLayouts>();
  ObjectReadPlanPtr held;
  for (int i = 0; i < 2000; i++) {
    Vector<PropertyDef> defs;
    defs.append(PropertyDef::stringProp("transformType"));
    defs.append(PropertyDef::floatProp("c"));
    const std::string type = "test.many" + std::to_string(i);
    Result<FieldLayout> l =
        FieldLayout::make(d.rt, ("coredcc.Object:" + type + ":0").c_str(), std::move(defs));
    must(l.status());
    const BlockPayload p = payloadOf(d, *l, type.c_str());
    Result<ObjectReadPlanPtr> plan = planOf(d, p);
    test_assert(plan.ok());
    held = i == 0 ? *plan : held;
    test_assert(i > 0 || planOf(d, p).value() == held);
    test_assert(layouts.pendingPlans() <= 2 && layouts.pendingEntries() <= 64);
  }
  test_assert(layouts.pendingPlans() == 1);
  held.reset();
  test_assert(layouts.pendingPlans() == 0);
}

int main()
{
  testNames();
  testLayouts();
  testPlans();
  testWaitingLayout();
  testNothingKept();
  return test_end();
}
