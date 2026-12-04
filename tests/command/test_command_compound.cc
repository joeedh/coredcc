/* Commands with list, struct and bytes inputs and outputs: they run, aren't remembered,
 * are written as literals, and show in a UI by their parts. */
#include "command_fixture.h"

#include "coredcc/api/format.h"
#include "coredcc/parse/invocation.h"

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

  /* By text: a sequence is a list for a List input, in either bracket. */
  test_assert(invoke(s.ctx, "compound.take(faces=[1, 2] stop={weight=5})").ok());
  const int64_t two[2] = {1, 2};
  test_assert(g_faces == PropValue::ofInts(two));
  test_assert(*g_stop.field("weight") == PropValue::ofInt(5) &&
              *g_stop.field("position") == PropValue::ofFloat(0));
  test_assert(invoke(s.ctx, "compound.take(faces=(4 5 6))").ok() && g_faces.listSize() == 3);
  test_assert(invoke(s.ctx, "compound.take(faces=[])").ok() && g_faces.listSize() == 0);
  Result<PropertyBag> text = invoke(s.ctx, "compound.take(faces=[1, x])");
  test_assert(hasText(text.status(), "faces[1]: expected a number, got 'x'"));
  text = invoke(s.ctx, "compound.take(faces=3)");
  test_assert(hasText(text.status(), "faces: expected a list, as [a, b], got a number"));
  text = invoke(s.ctx, "compound.take(stop={positon=1})");
  test_assert(hasText(text.status(), "stop: no field \"positon\"") &&
              text.status().suggestions().size() > 0);
  text = invoke(s.ctx, "compound.take(stop={position=(1, 2)})");
  test_assert(hasText(text.status(), "stop.position: expected a single value, not a tuple"));
  text = invoke(s.ctx, "compound.take(stop=[1])");
  test_assert(hasText(text.status(), "expected a struct, as {name=value}, got a sequence"));
  text = invoke(s.ctx, "compound.take(amount=[1])");
  test_assert(hasText(text.status(), "expected a single value, not a tuple"));
  text = invoke(s.ctx, "compound.take(amount={a=1})");
  test_assert(hasText(text.status(), "expected a single value, not a struct"));
  text = invoke(s.ctx, "compound.take(amount=x'00')");
  test_assert(hasText(text.status(), "expected a single value, not bytes"));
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

/* Each kind as a literal, there and back. */
static void test_literals()
{
  Setup s;
  const Runtime &rt = s.w.rt;
  const auto raw = [](const std::string &literal) {
    Result<Invocation> inv = parseInvocation("c(v=" + literal + ")");
    test_assert(inv.ok());
    return inv.ok() ? inv->args[0].value : RawValue();
  };
  const auto round = [&](const PropertyDef &def, const PropValue &v, const char *want) {
    Result<std::string> text = formatLiteral(rt, def, v);
    if (!text.ok() || *text != want) {
      fprintf(stderr, "literal was: %s\n", text.ok() ? text->c_str() : text.status().message());
      return false;
    }
    Result<PropValue> back = parseLiteral(rt, def, raw(*text));
    return back.ok() && *back == v;
  };
  const int64_t ids[3] = {3, 7, 12};
  test_assert(round(facesDef(), PropValue::ofInts(ids), "[3, 7, 12]"));
  test_assert(round(facesDef(), PropValue::ofInts({}), "[]"));

  /* A list of structs with every kind of field: a vector is (...), a list [...]. */
  litestl::util::Vector<PropertyDef> fields;
  fields.append(PropertyDef::floatProp("position"));
  fields.append(PropertyDef::vecProp("color", 3));
  fields.append(PropertyDef::enumProp("mode").item("A", 0).item("B", 1));
  fields.append(PropertyDef::flagsProp("flags").item("X", 1).item("Y", 2));
  fields.append(PropertyDef::stringProp("label"));
  fields.append(PropertyDef::boolProp("on"));
  fields.append(PropertyDef::bytesProp("key"));
  fields.append(PropertyDef::listProp("weights", PropertyDef::floatProp("w")));
  const PropertyDef ramp = PropertyDef::listProp(
      "stops", PropertyDef::structProp("stop", std::move(fields)));
  test_assert(ramp.validate().ok());
  const uint8_t key[2] = {0xab, 0x01};
  const double w[2] = {0.5, 2};
  litestl::util::Vector<PropValue::Field> f;
  f.append({litestl::util::string("position"), PropValue::ofFloat(0.25)});
  f.append({litestl::util::string("color"), PropValue::ofVec3(1, 0, 0.5)});
  f.append({litestl::util::string("mode"), PropValue::ofEnum(1)});
  f.append({litestl::util::string("flags"), PropValue::ofFlags(3)});
  f.append({litestl::util::string("label"), PropValue::ofString("a \"b\"")});
  f.append({litestl::util::string("on"), PropValue::ofBool(true)});
  f.append({litestl::util::string("key"), PropValue::ofBytes(key)});
  f.append({litestl::util::string("weights"), PropValue::ofNumbers(w)});
  litestl::util::Vector<PropValue> stops;
  stops.append(PropValue::ofStruct(std::move(f)));
  stops.append(*coerce(*ramp.listMeta()->item, PropValue::ofStruct({})));
  test_assert(round(ramp,
                    PropValue::ofList(std::move(stops)),
                    "[{position=0.25 color=(1, 0, 0.5) mode=B flags=\"X|Y\" label=\"a \\\"b\\\"\" "
                    "on=true key=x\"ab01\" weights=[0.5, 2]}, "
                    "{position=0 color=(0, 0, 0) mode=A flags=0 label=\"\" on=false key=x\"\" "
                    "weights=[]}]"));

  /* A sequence is what the def makes of it. */
  const PropertyDef vec = PropertyDef::vecProp("offset", 3);
  test_assert(*parseLiteral(rt, vec, raw("[0, 0, 1]")) == PropValue::ofVec3(0, 0, 1));
  test_assert(*parseLiteral(rt, vec, raw("(0, 0, 1)")) == PropValue::ofVec3(0, 0, 1));
  test_assert(hasText(parseLiteral(rt, vec, raw("[0, [0], 1]")).status(),
                      "expected a tuple of 3 numbers"));
  test_assert(hasText(parseLiteral(rt, vec, raw("{x=0}")).status(), "expected a tuple of 3"));
  const PropertyDef flags = PropertyDef::flagsProp("modes").item("A", 1).item("B", 2);
  test_assert(*parseLiteral(rt, flags, raw("[A, B]")) == PropValue::ofFlags(3));
  test_assert(*parseLiteral(rt, flags, raw("['A']")) == PropValue::ofFlags(1));
  test_assert(*parseLiteral(rt, flags, raw("[]")) == PropValue::ofFlags(0));
  test_assert(*parseLiteral(rt, flags, raw("\"A|B\"")) == PropValue::ofFlags(3));
  test_assert(hasText(parseLiteral(rt, flags, raw("[A, C]")).status(), "no flag 'C'"));
  test_assert(hasText(parseLiteral(rt, flags, raw("[1]")).status(), "expected flag keys"));
  /* An Enum takes a key, not a sequence of one. */
  const PropertyDef mode = PropertyDef::enumProp("mode").item("A", 0).item("B", 1);
  test_assert(!parseLiteral(rt, mode, raw("[B]")).ok());
  /* A list of lists, and errors that name the place. */
  const PropertyDef grid = PropertyDef::listProp("grid", facesDef());
  Result<PropValue> g = parseLiteral(rt, grid, raw("[[1, 2], [], (3)]"));
  test_assert(g.ok() && g->listSize() == 3 && g->listItem(2).listSize() == 1);
  test_assert(hasText(parseLiteral(rt, grid, raw("[[1], [2, a]]")).status(),
                      "grid[1][1]: expected a number, got 'a'"));
  test_assert(hasText(parseLiteral(rt, grid, raw("[[1], 2]")).status(),
                      "grid[1]: expected a list"));
  /* The def's limits apply to a literal, by coerce. */
  test_assert(hasText(
      parseLiteral(rt, PropertyDef(facesDef()).countRange(0, 1), raw("[1, 2]")).status(),
      "2 items, and it takes 0 to 1"));
  const PropertyDef small = PropertyDef::bytesProp("key").maxSize(1);
  test_assert(hasText(parseLiteral(rt, small, raw("x'0000'")).status(), "2 bytes"));
  test_assert(hasText(parseLiteral(rt, small, raw("'00'")).status(),
                      "expected bytes, as x\"00ff\", got a string"));
  /* checkLiteral agrees, for a layout's validation. */
  test_assert(checkLiteral(rt, facesDef(), raw("[1, 2]")).ok());
  test_assert(!checkLiteral(rt, facesDef(), raw("[1, {}]")).ok());
  /* A value that isn't of its def is an error, not a failed check. */
  test_assert(!formatLiteral(rt, facesDef(), PropValue::ofInt(1)).ok());
  test_assert(!formatLiteral(rt, stopDef(), PropValue::ofInts({})).ok());
  test_assert(!formatLiteral(rt, small, PropValue::ofInt(1)).ok());
}

int main()
{
  test_run_and_remember();
  test_display();
  test_literals();
  return test_end();
}
