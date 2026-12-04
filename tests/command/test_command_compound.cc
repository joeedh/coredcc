/* Commands with list, struct and bytes inputs and outputs: they run, aren't remembered,
 * have no literal form yet, and show in a UI by their parts. */
#include "command_fixture.h"

#include "coredcc/api/format.h"

#include <cstring>
#include <string>

test_init;

static PropValue g_faces;
static PropValue g_stop;

struct TakeFaces {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    g_faces = *ctx.inputs()->get("faces");
    g_stop = *ctx.inputs()->get("stop");
    return ctx.outputs()->set("picked", g_faces);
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
  static lbt::Struct<TakeFaces> *defineBindings()
  {
    auto *st = new lbt::Struct<TakeFaces>("compound::TakeFaces", sizeof(TakeFaces));
    BIND_COMMAND_CORE(st);
    return st;
  }
};

static bool hasText(const Status &s, const char *needle)
{
  if (strstr(s.message(), needle)) {
    return true;
  }
  fprintf(stderr, "message was: %s\n", s.message());
  return false;
}

static PropertyDef facesDef()
{
  return PropertyDef::listProp("faces", PropertyDef::intProp("face"));
}

static PropertyDef stopDef()
{
  litestl::util::Vector<PropertyDef> fields;
  fields.append(PropertyDef::floatProp("position").range(0, 1));
  fields.append(PropertyDef::intProp("weight").defaultValue(PropValue::ofInt(2)));
  return PropertyDef::structProp("stop", std::move(fields));
}

static void test_run_and_remember()
{
  Setup s;
  Result<const CommandDef *> made = addNativeCommand<TakeFaces>(
      s.w.rt,
      CommandDef("compound.take")
          .input(facesDef().access(PropAccess::SaveLastValue))
          .input(stopDef())
          .input(PropertyDef::intProp("amount"))
          .output(PropertyDef::listProp("picked", PropertyDef::intProp("face"))));
  test_assert(made.ok());
  const CommandDef &def = **made;

  PropertyBag in = def.newInputs();
  const int64_t ids[3] = {3, 7, 12};
  test_assert(in.set("faces", PropValue::ofInts(ids)).ok());
  test_assert(in.set("amount", PropValue::ofInt(5)).ok());
  litestl::util::Vector<PropValue::Field> f;
  f.append({litestl::util::string("position"), PropValue::ofFloat(0.25)});
  test_assert(in.set("stop", PropValue::ofStruct(std::move(f))).ok());
  Result<PropertyBag> out = s.ex.run(s.ctx, def, in);
  test_assert(out.ok() && g_faces.listSize() == 3);
  test_assert(out->get("picked") && out->get("picked")->sharesPayload(g_faces));
  /* The struct arrived whole, with the field it didn't name at its default. */
  test_assert(g_stop.structSize() == 2 && *g_stop.field("weight") == PropValue::ofInt(2));

  /* The scalar is remembered and the set isn't, whatever its def asks for: the next
   * run without one gets the empty list, not 3, 7 and 12 again. */
  const LastUsedStore &lu = s.w.rt.ext<LastUsedStore>();
  test_assert(lu.get(def, "amount") && lu.get(def, "amount")->asInt() == 5);
  test_assert(!lu.get(def, "faces") && !lu.get(def, "stop"));
  test_assert(lu.serialize().find("faces") == std::string::npos);
  /* Nor can one be put there by hand. */
  LastUsedStore &store = s.w.rt.ext<LastUsedStore>();
  test_assert(!store.set(def, "faces", PropValue::ofInts(ids)).ok() && !lu.get(def, "faces"));
  g_faces = PropValue();
  test_assert(invoke(s.ctx, "compound.take()").ok());
  test_assert(g_faces.type() == PropValue::Type::List && g_faces.listSize() == 0);

  /* A wrong item is refused where the inputs are set, and names the place. */
  PropertyBag bad = def.newInputs();
  litestl::util::Vector<PropValue> items;
  items.append(PropValue::ofInt(1));
  items.append(PropValue::ofString("two"));
  test_assert(hasText(bad.set("faces", PropValue::ofList(std::move(items))), "faces[1]"));

  /* No literal form yet, in either direction. */
  Result<PropertyBag> text = invoke(s.ctx, "compound.take(faces=[1, 2])");
  test_assert(text.status().code() == StatusCode::Unsupported &&
              hasText(text.status(), "List values have no literal form"));
  test_assert(formatLiteral(s.w.rt, facesDef(), PropValue::ofInts(ids)).status().code() ==
              StatusCode::Unsupported);
  test_assert(formatLiteral(s.w.rt, stopDef(), stopDef().defaultValue()).status().code() ==
              StatusCode::Unsupported);
  test_assert(formatLiteral(s.w.rt, PropertyDef::bytesProp("b"), PropValue::ofBytes({}))
                  .status()
                  .code() == StatusCode::Unsupported);
  /* The globals would hold their payloads past the leak check. */
  g_faces = PropValue();
  g_stop = PropValue();
}

static void test_display()
{
  const UnitSettings units;
  const int64_t ids[3] = {3, 7, 12};
  test_assert(formatValue(facesDef(), PropValue::ofInts(ids), units) == "[3, 7, 12]");
  test_assert(formatValue(facesDef(), PropValue::ofInts({}), units) == "[]");
  /* Items show as their def shows them: an enum by its name. */
  const PropertyDef modes = PropertyDef::listProp(
      "modes",
      PropertyDef::enumProp("mode").item("SMOOTH", 0, "Smooth").item("SHARP", 1, "Sharp Edges"));
  litestl::util::Vector<PropValue> m;
  m.append(PropValue::ofEnum(1));
  m.append(PropValue::ofEnum(0));
  test_assert(formatValue(modes, PropValue::ofList(std::move(m)), units) ==
              "[Sharp Edges, Smooth]");
  /* Long lists are cut. */
  litestl::util::Vector<PropValue> many;
  for (int i = 0; i < 70; i++) {
    many.append(PropValue::ofInt(i));
  }
  const std::string cut = formatValue(facesDef(), PropValue::ofList(std::move(many)), units);
  test_assert(cut.find("63, ... (70 items)]") != std::string::npos);
  const std::string st = formatValue(stopDef(), stopDef().defaultValue(), units);
  test_assert(st.find("position: ") == 1 && st.find(", weight: 2}") != std::string::npos);
  const uint8_t raw[3] = {1, 2, 3};
  test_assert(formatValue(PropertyDef::bytesProp("key"), PropValue::ofBytes(raw), units) ==
              "3 bytes");
  /* What a person types into a field isn't read as one of the three. */
  test_assert(parseValue(facesDef(), "1, 2", units).status().code() ==
              StatusCode::Unsupported);
  test_assert(parseValue(stopDef(), "x", units).status().code() == StatusCode::Unsupported);
  test_assert(parseValue(PropertyDef::bytesProp("b"), "00", units).status().code() ==
              StatusCode::Unsupported);
}

int main()
{
  test_run_and_remember();
  test_display();
  return test_end();
}
