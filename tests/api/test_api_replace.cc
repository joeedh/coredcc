/* Replacing and removing API structs: what is refused, and what paths, watchers and the
 * static resolver see afterwards. */
#include "scene_fixture.h"

#include "coredcc/api/static_resolve.h"
#include "coredcc/base/kit.h"

#include <string>

test_init;

using namespace fixture;

namespace {

bool hasCode(const Status &s, StatusCode code, const char *part = "")
{
  if (s.code() != code) {
    printf("got %s\n", s.toString().c_str());
  }
  return s.code() == code && hasMsg(s, part);
}

/* What the instances of `Panel` are, and the structs that inherit from it. */
struct Panel {
  double width = 3;
  double height = 4;
};

ApiStruct panelDef(bool second = false)
{
  ApiStruct st("Panel");
  if (second) {
    st.addField(PropertyDef::floatProp("height"), &Panel::height);
    st.addField(PropertyDef::floatProp("width").range(0, 10), &Panel::width);
  } else {
    st.addField(PropertyDef::floatProp("width"), &Panel::width);
  }
  return st;
}

struct PanelWorld {
  Panel panel;
  World w;
  ApiRegistry &reg = w.rt.ext<ApiRegistry>();
  Context ctx;

  PanelWorld() : ctx(&w.rt, &w.lib, addRoot())
  {
  }
  PointerRef addRoot()
  {
    test_assert(reg.add(panelDef()).ok());
    ApiStruct root("PanelRoot");
    PointerAccessor a;
    a.target = StructId::of("Panel");
    a.get = [this](const PointerRef &self, Context &) {
      PointerRef r = self;
      r.data = &panel;
      r.type = StructId::of("Panel");
      return r;
    };
    root.addPointer(PropertyDef::pointerProp("panel", StructId::of("Panel")),
                    std::move(a));
    test_assert(reg.add(std::move(root)).ok());
    test_assert(reg.addRuntimeOwner("panelRoot",
                                    StructId::of("PanelRoot"),
                                    [this]() { return static_cast<void *>(&panel); })
                    .ok());
    return reg.runtimeOwner("panelRoot");
  }
};

void testReplace()
{
  PanelWorld p;
  Context &ctx = p.ctx;
  ChangeBus &bus = p.w.rt.ext<ChangeBus>();
  int widths = 0, defs = 0;
  Result<ScopedConnection> c = bus.watch(
      ctx,
      *parsePath("panel.width"),
      [&](const PropValue &, const Status &) { widths++; },
      [&]() { defs++; });
  test_assert(c.ok());
  StaticResolver paths(p.w.rt);
  const StructId root = StructId::of("PanelRoot"), panel = StructId::of("Panel");
  test_assert(!paths.resolve(root, "panel.height").ok());
  const ApiStruct *old = p.reg.find(panel);
  const int count = p.reg.structCount();
  const uint64_t changes = p.reg.changes();

  const Result<const ApiStruct *> made = p.reg.replace(panelDef(true));
  test_assert(made.ok() && p.reg.find(panel) == *made && *made != old);
  test_assert(p.reg.structCount() == count && p.reg.changes() > changes);
  test_assert(old->memberCount() == 1 && old->findOwn("width")); /* still there to read */
  test_assert(*getValue(ctx, "panel.height") == PropValue::ofFloat(4));
  test_assert(paths.resolve(root, "panel.height").ok());
  test_assert(setValue(ctx, "panel.width", PropValue::ofFloat(3)).ok());
  bus.flush();
  test_assert(widths == 0 && defs == 1); /* the value is the same, and its range isn't */
  test_assert(p.reg.validate().ok());

  /* Another parent, wrong members, and a name that isn't registered. */
  test_assert(hasCode(p.reg.replace(panelDef().parent(kScene)).status(),
                      StatusCode::InvalidArgument,
                      "parent"));
  ApiStruct twice = panelDef();
  twice.addField(PropertyDef::floatProp("width"), &Panel::height);
  test_assert(!p.reg.checkReplace(twice).ok());
  test_assert(hasCode(p.reg.replace(ApiStruct("Panels")).status(), StatusCode::NotFound));
  test_assert(p.reg.find(panel) == *made);
}

void testRemove()
{
  PanelWorld p;
  const StructId panel = StructId::of("Panel"), child = StructId::of("PanelChild");
  ApiStruct st("PanelChild");
  st.parent(panel);
  st.addField(PropertyDef::floatProp("depth"), &Panel::height);
  test_assert(p.reg.add(std::move(st)).ok());
  test_assert(hasCode(
      p.reg.remove(panel), StatusCode::FailedPrecondition, "parent of 'PanelChild'"));
  test_assert(hasCode(p.reg.remove(StructId::of("PanelRoot")),
                      StatusCode::FailedPrecondition,
                      "runtime owner"));
  /* A replacement is checked against the structs that inherit from it. */
  ApiStruct wrong = panelDef();
  wrong.add(PropertyDef::intProp("depth"),
            ValueAccessor{[](const PointerRef &, Context &) { return PropValue(); }, {}});
  const Status s = p.reg.replace(std::move(wrong)).status();
  test_assert(!s.ok() && hasMsg(s, "depth"));

  StaticResolver paths(p.w.rt);
  test_assert(paths.resolve(StructId::of("PanelRoot"), "panel.depth").ok());
  const int count = p.reg.structCount();
  test_assert(p.reg.checkRemove(child).ok() && p.reg.remove(child).ok());
  test_assert(!p.reg.find(child) && p.reg.structCount() == count - 1);
  test_assert(!paths.resolve(StructId::of("PanelRoot"), "panel.depth").ok());
  test_assert(hasCode(p.reg.remove(child), StatusCode::NotFound));
  test_assert(p.reg.remove(panel).ok() && !getValue(p.ctx, "panel.width").ok());
  /* The name can be registered again. */
  test_assert(p.reg.add(panelDef(true)).ok());
  test_assert(*getValue(p.ctx, "panel.height") == PropValue::ofFloat(4));
}

void testOwner()
{
  PanelWorld p;
  Runtime &rt = p.w.rt;
  const auto kit = [&](const char *name) {
    KitDef def(name);
    def.registerFn([](Runtime &) { return Status(); });
    Result<const Kit *> k = rt.kits().add(std::move(def));
    test_assert(k.ok());
    return *k;
  };
  const Kit *one = kit("test.one"), *two = kit("test.two");
  const StructId owned = StructId::of("Owned");
  const auto def = []() {
    ApiStruct st("Owned");
    st.addField(PropertyDef::floatProp("width"), &Panel::width);
    return st;
  };
  {
    KitScope scope(rt, one);
    test_assert(p.reg.add(def()).ok());
  }
  test_assert(hasCode(p.reg.remove(owned), StatusCode::FailedPrecondition));
  {
    KitScope scope(rt, two);
    test_assert(hasCode(p.reg.replace(def()).status(), StatusCode::FailedPrecondition));
    test_assert(
        hasCode(p.reg.replace(panelDef()).status(), StatusCode::FailedPrecondition));
  }
  {
    KitScope scope(rt, one);
    test_assert(p.reg.replace(def()).ok() && p.reg.remove(owned).ok());
  }
  {
    KitScope scope(rt, two);
    test_assert(p.reg.add(def()).ok());
  }
  test_assert(rt.kits().ownerOf<ApiRegistry>("Owned") == two);
}

} // namespace

int main()
{
  testReplace();
  testRemove();
  testOwner();
  return test_end();
}
