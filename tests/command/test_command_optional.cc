/* Optional members, paths into Undefined values, the list commands, the override and cell
 * checks of ApiRegistry::add, and what the executor and LastUsedStore keep of a bag's
 * states (plan 13 O2, docs/plans/2026-12-02-optional-props.md §4.2, §4.5). */
#include "command_fixture.h"

#include "coredcc/command/last_used.h"

#include <cstring>
#include <string>

test_init;

using litestl::util::Vector;

namespace {

PropertyDef optional(PropertyDef d)
{
  return d.access(PropAccess::Optional);
}

bool hasCode(const Status &s, StatusCode code)
{
  if (s.code() != code) {
    fprintf(stderr, "wanted code %d, got '%s'\n", int(code), s.ok() ? "ok" : s.message());
  }
  return s.code() == code;
}

template <class T> bool hasCode(const Result<T> &r, StatusCode code)
{
  return hasCode(r.status(), code);
}

PropValue structOf(std::initializer_list<std::pair<const char *, PropValue>> fields)
{
  Vector<PropValue::Field> f;
  for (const auto &[name, value] : fields) {
    f.append({litestl::util::string(name), value});
  }
  return PropValue::ofStruct(std::move(f));
}

/* An Optional member of each kind a value can be, with a value that isn't its default. */
struct Kind {
  PropertyDef def;
  PropValue value;
};

Vector<Kind> kinds()
{
  Vector<PropertyDef> fields;
  fields.append(PropertyDef::floatProp("position"));
  double m[16] = {};
  m[0] = 2;
  const int64_t ints[2] = {1, 2};
  const uint8_t bytes[2] = {1, 2};
  Vector<Kind> out;
  out.append({PropertyDef::boolProp("b"), PropValue::ofBool(true)});
  out.append({PropertyDef::intProp("i"), PropValue::ofInt(7)});
  out.append({PropertyDef::floatProp("f"), PropValue::ofFloat(0.5)});
  out.append({PropertyDef::stringProp("s"), PropValue::ofString("x")});
  out.append(
      {PropertyDef::enumProp("e").item("A", 0).item("B", 1), PropValue::ofEnum(1)});
  out.append(
      {PropertyDef::flagsProp("fl").item("A", 1).item("B", 2), PropValue::ofFlags(2)});
  out.append({PropertyDef::vecProp("v2", 2), PropValue::ofVec2(1, 2)});
  out.append({PropertyDef::vecProp("v3", 3), PropValue::ofVec3(1, 2, 3)});
  out.append({PropertyDef::vecProp("v4", 4), PropValue::ofVec4(1, 2, 3, 4)});
  out.append(
      {PropertyDef::mat4Prop("m"), PropValue::ofComponents(PropValue::Type::Mat4, m)});
  out.append({PropertyDef::quatProp("q"), PropValue::ofQuat(0, 0, 1, 0)});
  out.append(
      {PropertyDef::listProp("l", PropertyDef::intProp("n")), PropValue::ofInts(ints)});
  out.append({PropertyDef::structProp("st", std::move(fields)),
              structOf({{"position", PropValue::ofFloat(2)}})});
  out.append({PropertyDef::bytesProp("by"), PropValue::ofBytes(bytes)});
  for (Kind &k : out) {
    k.def.access(PropAccess::Optional);
  }
  return out;
}

/* A ramp: stops with a required position, an Optional tint and a weight with a default.
 */
PropertyDef rampDef()
{
  Vector<PropertyDef> stop;
  stop.append(PropertyDef::floatProp("position"));
  stop.append(optional(PropertyDef::vecProp("tint", 3)));
  stop.append(PropertyDef::intProp("weight").defaultValue(PropValue::ofInt(2)));
  Vector<PropertyDef> ramp;
  ramp.append(
      PropertyDef::listProp("stops", PropertyDef::structProp("stop", std::move(stop))));
  return PropertyDef::structProp("ramp", std::move(ramp));
}

/* The members' values, by name: what a host's struct would hold. */
Vector<std::pair<std::string, PropValue>> g_values;

PropValue *slot(const std::string &name)
{
  for (auto &[n, v] : g_values) {
    if (n == name) {
      return &v;
    }
  }
  return nullptr;
}

ValueAccessor stored(const std::string &name)
{
  ValueAccessor a;
  a.get = [name](const PointerRef &, Context &) { return *slot(name); };
  a.set = [name](const PointerRef &, Context &, const PropValue &v) {
    *slot(name) = v;
    return Status();
  };
  return a;
}

/* A Context whose root is `test.Optionals`: a member of each Optional kind, `ramp`, a
 * plain Int `n`, and `broken`, which isn't Optional and reads Undefined. */
struct OptWorld {
  Setup s;
  Context ctx;
  static inline int data = 0;

  OptWorld() : ctx(rootOf(s))
  {
    ctx.setExecutor(&s.ex);
  }

  static Context rootOf(Setup &s)
  {
    g_values.clear();
    ApiStruct st("test.Optionals");
    for (const Kind &k : kinds()) {
      g_values.append({k.def.apiName().c_str(), PropValue()});
      st.add(k.def, stored(k.def.apiName().c_str()));
    }
    const PropertyDef ramp = rampDef();
    g_values.append({"ramp", ramp.defaultValue()});
    st.add(ramp, stored("ramp"));
    g_values.append({"n", PropValue::ofInt(0)});
    st.add(PropertyDef::intProp("n"), stored("n"));
    g_values.append({"broken", PropValue()});
    st.add(PropertyDef::intProp("broken"), stored("broken"));
    ApiRegistry &reg = s.w.rt.ext<ApiRegistry>();
    test_assert(reg.add(std::move(st)).ok());
    test_assert(reg.addRuntimeOwner("optionals",
                                    StructId::of("test.Optionals"),
                                    []() { return static_cast<void *>(&data); })
                    .ok());
    return Context(&s.w.rt, &s.w.lib, reg.runtimeOwner("optionals"));
  }
};

} // namespace

static void test_members()
{
  OptWorld w;
  Context &ctx = w.ctx;
  for (const Kind &k : kinds()) {
    const std::string name = k.def.apiName().c_str();
    const PropValue want = *coerce(k.def, k.value);
    /* It reads Undefined while unset, and round-trips it through setValue and undo. */
    test_assert(getValue(ctx, name)->isUndefined());
    test_assert(setValueUndo(ctx, name, k.value).ok() && *getValue(ctx, name) == want);
    test_assert(setValueUndo(ctx, name, PropValue()).ok() &&
                getValue(ctx, name)->isUndefined());
    test_assert(w.s.ex.undo(ctx).ok() && *getValue(ctx, name) == want);
    test_assert(w.s.ex.undo(ctx).ok() && getValue(ctx, name)->isUndefined());
    test_assert(w.s.ex.redo(ctx).ok() && w.s.ex.redo(ctx).ok() &&
                getValue(ctx, name)->isUndefined());
  }
  /* A def that isn't Optional refuses it, and a getter that gives it is an error. */
  test_assert(hasCode(setValue(ctx, "n", PropValue()), StatusCode::InvalidArgument));
  test_assert(hasCode(getValue(ctx, "broken"), StatusCode::Internal));
}

static void test_parts_of_nothing()
{
  OptWorld w;
  Context &ctx = w.ctx;
  /* A component or a key of an Undefined member: NotFound to read, and nothing to write
   * a part of. */
  for (const char *path : {"v3[0]", "q[3]", "e[B]", "fl[A]"}) {
    test_assert(hasCode(getValue(ctx, path), StatusCode::NotFound));
    test_assert(hasCode(setValue(ctx, path, PropValue::ofBool(true)),
                        StatusCode::FailedPrecondition));
  }
  const Status s = setValue(ctx, "v3[1]", PropValue::ofFloat(1));
  test_assert(strstr(s.message(), "'v3' has no value to change a part of") != nullptr);
  /* Paths into an Undefined list or struct value. */
  for (const char *path : {"l.length", "l[0]", "st.position"}) {
    test_assert(hasCode(getValue(ctx, path), StatusCode::NotFound));
  }
  test_assert(hasCode(setValue(ctx, "l[0]", PropValue::ofInt(1)),
                      StatusCode::FailedPrecondition));
  test_assert(hasCode(setValue(ctx, "st.position", PropValue::ofFloat(1)),
                      StatusCode::FailedPrecondition));
  /* The list commands refuse it: an Undefined list isn't an empty one. */
  test_assert(hasCode(invoke(ctx, "core.list.insert(path=\"l\")"),
                      StatusCode::FailedPrecondition));
  test_assert(hasCode(invoke(ctx, "core.list.remove(path=\"l\")"),
                      StatusCode::FailedPrecondition));
  test_assert(setValue(ctx, "l", PropValue::ofList({})).ok());
  test_assert(invoke(ctx, "core.list.insert(path=\"l\")").ok() &&
              *getValue(ctx, "l.length") == PropValue::ofInt(1));
  /* Once it has values, its parts are there. */
  test_assert(setValue(ctx, "v3", PropValue::ofVec3(1, 2, 3)).ok() &&
              *getValue(ctx, "v3[2]") == PropValue::ofFloat(3));
  test_assert(setValue(ctx, "e", PropValue::ofEnum(1)).ok() &&
              *getValue(ctx, "e[B]") == PropValue::ofBool(true));
}

static void test_absent_fields()
{
  OptWorld w;
  Context &ctx = w.ctx;
  Vector<PropValue> stops;
  stops.append(structOf({{"position", PropValue::ofFloat(0.5)}}));
  test_assert(
      setValue(ctx, "ramp", structOf({{"stops", PropValue::ofList(std::move(stops))}}))
          .ok());
  /* An absent Optional field: NotFound to read, and added in the def's order by a write.
   */
  test_assert(hasCode(getValue(ctx, "ramp.stops[0].tint"), StatusCode::NotFound));
  test_assert(setValueUndo(ctx, "ramp.stops[0].tint", PropValue::ofVec3(1, 0, 0)).ok());
  PropValue stop = *getValue(ctx, "ramp.stops[0]");
  test_assert(stop.structSize() == 3 && strcmp(stop.structName(1).c_str(), "tint") == 0 &&
              *stop.field("tint") == PropValue::ofVec3(1, 0, 0));
  test_assert(*getValue(ctx, "ramp.stops[0].tint[0]") == PropValue::ofFloat(1));
  /* Undo takes it away again. */
  test_assert(w.s.ex.undo(ctx).ok() &&
              getValue(ctx, "ramp.stops[0]")->fieldIndex("tint") < 0);
  test_assert(w.s.ex.redo(ctx).ok() &&
              getValue(ctx, "ramp.stops[0]")->fieldIndex("tint") == 1);
  /* Undefined leaves an Optional field out, and is refused for any other. */
  test_assert(setValue(ctx, "ramp.stops[0].tint", PropValue()).ok() &&
              getValue(ctx, "ramp.stops[0]")->fieldIndex("tint") < 0);
  test_assert(hasCode(setValue(ctx, "ramp.stops[0].position", PropValue()),
                      StatusCode::InvalidArgument));
  /* A component of an absent field has no value to change. */
  test_assert(hasCode(setValue(ctx, "ramp.stops[0].tint[0]", PropValue::ofFloat(1)),
                      StatusCode::FailedPrecondition));
  /* An item that core.list.insert adds has no Optional field: the item def's default. */
  test_assert(invoke(ctx, "core.list.insert(path=\"ramp.stops\")").ok());
  stop = *getValue(ctx, "ramp.stops[1]");
  test_assert(stop.structSize() == 2 && stop.fieldIndex("tint") < 0 &&
              stop.fieldIndex("position") == 0 && stop.fieldIndex("weight") == 1);
}

namespace {

ValueAccessor constant(PropValue v)
{
  ValueAccessor a;
  a.get = [v](const PointerRef &, Context &) { return v; };
  return a;
}

PointerAccessor nowhere(StructId target)
{
  PointerAccessor a;
  a.get = [](const PointerRef &, Context &) { return PointerRef(); };
  a.target = target;
  return a;
}

/* Registers `base` and `child`, one after the other in the order given. */
Status pair(ApiStruct base, ApiStruct child, bool baseFirst)
{
  Runtime rt;
  ApiRegistry &reg = rt.ext<ApiRegistry>();
  child.parent(base.id());
  if (baseFirst) {
    CDCC_TRY(reg.add(std::move(base)).status());
    return reg.add(std::move(child)).status();
  }
  CDCC_TRY(reg.add(std::move(child)).status());
  CDCC_TRY(reg.add(std::move(base)).status());
  return reg.validate();
}

} // namespace

static void test_overrides()
{
  const StructId kT = StructId::of("o.T"), kOther = StructId::of("o.Other");
  for (const bool baseFirst : {true, false}) {
    /* Optional differs, either way. */
    for (const bool baseOptional : {true, false}) {
      ApiStruct base("o.Base"), child("o.Child");
      PropertyDef x = PropertyDef::intProp("x");
      base.add(baseOptional ? optional(x) : x, constant(PropValue::ofInt(1)));
      child.add(baseOptional ? x : optional(x), constant(PropValue::ofInt(1)));
      const Status s = pair(std::move(base), std::move(child), baseFirst);
      test_assert(hasCode(s, StatusCode::InvalidArgument) &&
                  strstr(s.message(), "member 'x' overrides an inherited one") !=
                      nullptr);
    }
    /* The kind differs. */
    {
      ApiStruct base("o.Base"), child("o.Child");
      base.add(PropertyDef::intProp("x"), constant(PropValue::ofInt(1)));
      child.add(PropertyDef::floatProp("x"), constant(PropValue::ofFloat(1)));
      test_assert(hasCode(pair(std::move(base), std::move(child), baseFirst),
                          StatusCode::InvalidArgument));
    }
    /* The target is another struct's. */
    {
      ApiStruct base("o.Base"), child("o.Child");
      base.addPointer(PropertyDef::pointerProp("p", kT), nowhere(kT));
      child.addPointer(PropertyDef::pointerProp("p", kOther), nowhere(kOther));
      test_assert(hasCode(pair(std::move(base), std::move(child), baseFirst),
                          StatusCode::InvalidArgument));
    }
    /* What they share is fine, with a grandchild below too. */
    {
      Runtime rt;
      ApiRegistry &reg = rt.ext<ApiRegistry>();
      ApiStruct base("o.Base"), child("o.Child"), grand("o.Grand");
      for (ApiStruct *s : {&base, &child, &grand}) {
        s->add(optional(PropertyDef::intProp("x")), constant(PropValue::ofInt(1)));
        s->addPointer(PropertyDef::pointerProp("p", kT), nowhere(kT));
      }
      child.parent(base.id());
      grand.parent(child.id());
      if (baseFirst) {
        test_assert(reg.add(std::move(base)).ok() && reg.add(std::move(child)).ok() &&
                    reg.add(std::move(grand)).ok());
      } else {
        test_assert(reg.add(std::move(grand)).ok() && reg.add(std::move(child)).ok() &&
                    reg.add(std::move(base)).ok());
      }
      test_assert(reg.validate().ok());
    }
    /* A grandchild registered first is checked against the grandparent. */
    {
      Runtime rt;
      ApiRegistry &reg = rt.ext<ApiRegistry>();
      ApiStruct base("o.Base"), child("o.Child"), grand("o.Grand");
      base.add(PropertyDef::intProp("x"), constant(PropValue::ofInt(1)));
      grand.add(optional(PropertyDef::intProp("x")), constant(PropValue::ofInt(1)));
      child.parent(base.id());
      grand.parent(child.id());
      test_assert(reg.add(std::move(grand)).ok() && reg.add(std::move(child)).ok());
      test_assert(
          hasCode(reg.add(std::move(base)).status(), StatusCode::InvalidArgument));
    }
  }
}

static void test_cells()
{
  /* A pointer held in a cell can lose its target, so it must be Optional. */
  for (const bool opt : {false, true}) {
    Runtime rt;
    static RefCell cell{RefKind::Weak};
    PointerAccessor a = nowhere(StructId::of("o.T"));
    a.set = [](const PointerRef &, Context &, const PointerRef &) { return Status(); };
    a.cell = [](const PointerRef &, Context &) { return &cell; };
    ApiStruct st("o.Cells");
    PropertyDef p = PropertyDef::pointerProp("held", StructId::of("o.T"));
    st.addPointer(opt ? optional(p) : p, std::move(a));
    const Status s = rt.ext<ApiRegistry>().add(std::move(st)).status();
    test_assert(opt ? s.ok()
                    : strstr(s.message(), "has a cell, so it must be Optional") !=
                          nullptr);
  }
}

namespace {

/* What the last Probe saw of its inputs. */
PropValue g_pivot;
bool g_unset = false;
std::string g_missing;

struct Probe {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    const PropertyBag &in = *ctx.inputs();
    g_pivot = *in.get("pivot");
    g_unset = in.givenUnset(in.indexOf("pivot"));
    g_missing = in.missingRequired();
    return Status();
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
  static lbt::Struct<Probe> *defineBindings()
  {
    auto *st = new lbt::Struct<Probe>("test::Probe", sizeof(Probe));
    BIND_COMMAND_CORE(st);
    return st;
  }
};

} // namespace

static void test_bag_states_in_runs()
{
  Setup s;
  const CommandDef &def = **addNativeCommand<Probe>(
      s.w.rt,
      CommandDef("test.probe")
          .input(optional(PropertyDef::intProp("pivot")))
          .input(rampDef().defaultValue(rampDef().defaultValue())));
  LastUsedStore &lu = s.w.rt.ext<LastUsedStore>();
  test_assert(lu.set(def, "pivot", PropValue::ofInt(5)).ok());
  /* A remembered value fills an input that wasn't given... */
  PropertyBag fresh = def.newInputs();
  lu.apply(def, fresh);
  test_assert(*fresh.get("pivot") == PropValue::ofInt(5) && fresh.wasSet(0));
  /* ...but not one given as unset. */
  PropertyBag unset = def.newInputs();
  test_assert(unset.set("pivot", PropValue()).ok());
  lu.apply(def, unset);
  test_assert(unset.givenUnset(0) && unset.value(0).isUndefined());
  /* The executor's copy of the bag keeps the record of a missing field, so the run is
   * refused on it, by canRun too, naming the field (O3). */
  Vector<PropValue> stops;
  stops.append(structOf({{"weight", PropValue::ofInt(1)}}));
  test_assert(
      unset.set("ramp", structOf({{"stops", PropValue::ofList(std::move(stops))}})).ok());
  const Status refused = s.ex.canRun(s.ctx, def, unset);
  test_assert(hasCode(refused, StatusCode::FailedPrecondition) &&
              strcmp(refused.message(), "'test.probe' needs 'ramp.stops[0].position'") ==
                  0);
  test_assert(hasCode(s.ex.run(s.ctx, def, unset), StatusCode::FailedPrecondition));
  test_assert(!g_unset && g_missing.empty()); /* exec never ran */
  /* And it keeps "given as unset". */
  stops = Vector<PropValue>();
  stops.append(structOf({{"position", PropValue::ofFloat(1)}}));
  test_assert(
      unset.set("ramp", structOf({{"stops", PropValue::ofList(std::move(stops))}})).ok());
  test_assert(s.ex.run(s.ctx, def, unset).ok());
  test_assert(g_pivot.isUndefined() && g_unset && g_missing.empty());
  /* A run that gave it as unset doesn't erase what was remembered. */
  test_assert(*lu.get(def, "pivot") == PropValue::ofInt(5));
  /* Through an invocation, which applies the remembered values first. */
  test_assert(invoke(s.ctx, "test.probe").ok() && g_pivot == PropValue::ofInt(5) &&
              !g_unset);
}

int main()
{
  test_members();
  test_parts_of_nothing();
  test_absent_fields();
  test_overrides();
  test_cells();
  test_bag_states_in_runs();
  g_values = Vector<std::pair<std::string, PropValue>>(); /* before the leak check */
  g_pivot = PropValue();
  return test_end();
}
