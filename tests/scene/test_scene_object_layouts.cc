/* The layouts of coredcc.Object's payload (scene/object_layouts.h): record names, the typed
 * and numbered layouts, read plans and stored layouts, and the table of plans. */
#include "io_doc.h"

#include "coredcc/lib/payload_access.h"
#include "coredcc/scene/object_layouts.h"

#include <string>

test_init;

using namespace scene_test;
using detail::ObjectReadPlanPtr;
using detail::parseObjectRecord;

namespace {

/* Values by field, given back as set. */
class ValuesView final : public FieldView {
public:
  explicit ValuesView(int n)
  {
    values.resize(size_t(n));
  }
  Vector<PropValue> values;
  int count() const override
  {
    return int(values.size());
  }
  bool isSet(int i) const override
  {
    return !values[i].isUndefined();
  }
  PropValue stored(int i) const override
  {
    return values[i];
  }
  std::span<const RefCell> cells(int) const override
  {
    return {};
  }
  bool set(int i, const PropValue &v) override
  {
    values[i] = v;
    return true;
  }
  void unset(int i) override
  {
    values[i] = PropValue();
  }
};

/* A payload of `layout` with the type's name in its own field, and each channel at its
 * default. */
BlockPayload payloadOf(IoDoc &d, const FieldLayout &layout, const char *type)
{
  ValuesView v(layout.size());
  v.values[detail::kObjTransformType] = PropValue::ofString(type);
  for (int i = detail::kObjOwnFields; i < layout.size(); i++) {
    v.values[i] = layout.def(i).defaultValue();
  }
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

/* The typed layout: the own fields, then the type's channels, named for the type and its
 * version. None for a type with a channel named like an own field, or a name too long. */
static void testLayouts()
{
  IoDoc d;
  d.addEveryKind();
  ObjectLayouts &layouts = d.rt.ext<ObjectLayouts>();
  const TransformType &trs = typeOf(d, kTrsTransform);
  std::shared_ptr<const FieldLayout> l = layouts.typed(trs);
  test_assert(l && l == layouts.typed(trs));
  test_assert(l->schema()->type().name() == "coredcc.Object:core.transform.trs:0");
  test_assert(l->size() == detail::kObjOwnFields + int(trs.channelDefs().size()));
  for (int i = 0; i < detail::kObjOwnFields; i++) {
    test_assert(named(l->def(i), detail::objectFieldName(i)));
  }
  test_assert(l->def(detail::kObjOwnFields).apiName() == trs.channelDefs()[0].apiName());
  test_assert(layouts.typed(typeOf(d, "io.type"))->size() ==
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

/* This build's payload reads through the current layout; one whose type isn't registered,
 * or is at another version, through a stored layout of its own schema. */
static void testPlans()
{
  IoDoc d;
  d.addEveryKind();
  ObjectLayouts &layouts = d.rt.ext<ObjectLayouts>();
  const TransformType &every = typeOf(d, "io.type");
  const std::shared_ptr<const FieldLayout> typed = layouts.typed(every);
  const BlockPayload p = payloadOf(d, *typed, "io.type");
  Result<ObjectReadPlanPtr> plan = planOf(d, p);
  test_assert(plan.ok() && (*plan)->current && (*plan)->layout == typed);
  test_assert(!(*plan)->name.numbered && (*plan)->name.type == "io.type");
  test_assert((*plan)->role[detail::kObjFlags] == detail::kObjFlags &&
              (*plan)->role[detail::kObjOwnFields] == -1);
  test_assert((*plan)->channelDef[detail::kObjOwnFields + 1] == 1 &&
              (*plan)->firstChannel[detail::kObjOwnFields + 1] == 1);
  test_assert((*plan)->firstChannel[detail::kObjOwnFields + 5] == 4 + 3); /* after `extra` */
  test_assert(planOf(d, p).value() == *plan); /* the same schema: the same plan */

  /* The type and version this build has, with a field more: a stored layout, which has it. */
  Vector<PropertyDef> more;
  for (int i = 0; i < typed->size(); i++) {
    more.append(typed->def(i));
  }
  more.append(PropertyDef::intProp("later"));
  Result<FieldLayout> longer = FieldLayout::make(d.rt, "coredcc.Object:io.type:0", std::move(more));
  must(longer.status());
  Result<ObjectReadPlanPtr> wider = planOf(d, payloadOf(d, *longer, "io.type"));
  test_assert(wider.ok() && !(*wider)->current && (*wider)->layout->size() == typed->size() + 1);

  /* Another build: io.type at version 1, and a type that isn't there. */
  IoDoc other;
  other.addEveryKind(1);
  Result<ObjectReadPlanPtr> stored = planOf(other, p);
  test_assert(stored.ok() && !(*stored)->current);
  test_assert(sameSchema((*stored)->layout->schema(), typed->schema()));
  test_assert((*stored)->role[detail::kObjParent] == detail::kObjParent);
  IoDoc bare;
  Result<ObjectReadPlanPtr> pending = planOf(bare, p);
  test_assert(pending.ok() && !(*pending)->current && (*pending)->name.type == "io.type");
  test_assert(sameSchema((*pending)->layout->schema(), typed->schema()));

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

/* A stored layout keeps the fields it can hold as values: not one holding a pointer, nor an
 * own field of another kind, nor an earlier field of a repeated name. */
static void testStoredLayout()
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
  test_assert(s.size() == 3 && named(s.def(0), "transformType") &&
              named(s.def(1), "x") && named(s.def(2), "v"));
  test_assert(s.def(1).numeric()->hardMax == 1.0); /* the file's def, with its range */
  test_assert((*plan)->role[0] == detail::kObjTransformType && (*plan)->role[1] == -1);
}

/* Plans of schemas that are gone are swept: the table stays within twice the live ones and
 * 64. */
static void testTableBounded()
{
  IoDoc d;
  ObjectLayouts &layouts = d.rt.ext<ObjectLayouts>();
  int most = 0;
  for (int i = 0; i < 2000; i++) {
    Vector<PropertyDef> defs;
    defs.append(PropertyDef::stringProp("transformType"));
    defs.append(PropertyDef::floatProp(("c" + std::to_string(i)).c_str()));
    Result<FieldLayout> l =
        FieldLayout::make(d.rt, "coredcc.Object:test.many:0", std::move(defs));
    must(l.status());
    test_assert(planOf(d, payloadOf(d, *l, "test.many")).ok());
    most = std::max(most, layouts.tableSize());
  }
  test_assert(most <= 2 * 2 + 64);
}

int main()
{
  testNames();
  testLayouts();
  testPlans();
  testStoredLayout();
  testTableBounded();
  return test_end();
}
