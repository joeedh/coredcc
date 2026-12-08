/* Commands with list, struct and bytes inputs and outputs: they run, aren't remembered,
 * are written as literals, and show in a UI by their parts. */
#include "command_fixture.h"

#include "coredcc/api/format.h"
#include "coredcc/base/text.h"
#include "coredcc/command/list_commands.h"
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
          .input(facesDef()
                     .access(PropAccess::SaveLastValue)
                     .defaultValue(PropValue::ofList({})))
          .input(stopDef().defaultValue(stopDef().defaultValue()))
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

/* A count range from 1 without a default: a member refuses its empty default, while a
 * command input or output, which must be given or set, is required (script-inputs O5). */
static void test_count_range_without_default()
{
  Setup s;
  ApiRegistry &reg = s.w.rt.ext<ApiRegistry>();
  ApiStruct st("compound.Ranged");
  st.add(PropertyDef(facesDef()).countRange(1, 8),
         ValueAccessor{[](const PointerRef &, Context &) { return PropValue::ofList({}); }, {}});
  Result<const ApiStruct *> added = reg.add(std::move(st));
  test_assert(!added.ok() && hasText(added.status(), "bad default value"));
  /* Nor does a struct value whose field has one, as a member. */
  litestl::util::Vector<PropertyDef> fields;
  fields.append(PropertyDef(facesDef()).countRange(1, 8));
  ApiStruct holder("compound.Holder");
  holder.add(PropertyDef::structProp("holder", fields),
             ValueAccessor{[](const PointerRef &, Context &) { return PropValue(); }, {}});
  added = reg.add(std::move(holder));
  test_assert(!added.ok() && hasText(added.status(), "bad default value"));

  Result<const CommandDef *> made = addNativeCommand<TakeFaces>(
      s.w.rt,
      CommandDef("compound.ranged")
          .input(PropertyDef(facesDef()).countRange(1, 8))
          .input(PropertyDef::structProp("stop", fields))
          .output(PropertyDef::listProp("picked", PropertyDef::intProp("face")).countRange(1, 8)));
  test_assert(made.ok());
  const CommandDef &def = **made;
  test_assert(hasText(s.ex.canRun(s.ctx, def, def.newInputs()), "needs input 'faces'"));
  PropertyBag in = def.newInputs();
  const int64_t ids[2] = {3, 7};
  test_assert(in.set("faces", PropValue::ofInts(ids)).ok());
  test_assert(hasText(s.ex.canRun(s.ctx, def, in), "needs input 'stop'"));
  litestl::util::Vector<PropValue::Field> f;
  test_assert(in.set("stop", PropValue::ofStruct(std::move(f))).ok());
  /* Refused for the field's count, which is met before the missing field is. */
  test_assert(hasText(s.ex.canRun(s.ctx, def, in), "stop.faces: 0 items"));
  litestl::util::Vector<PropValue::Field> given;
  given.append({litestl::util::string("faces"), PropValue::ofInts(ids)});
  test_assert(in.set("stop", PropValue::ofStruct(std::move(given))).ok());
  Result<PropertyBag> out = s.ex.run(s.ctx, def, in);
  test_assert(out.ok() && out->get("picked")->listSize() == 2);
  test_assert(in.set("faces", PropValue::ofList({})).code() == StatusCode::OutOfRange);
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
  /* A value that isn't of its def is an error, not a failed check, at any depth. */
  litestl::util::Vector<PropValue> strings;
  strings.append(PropValue::ofString("x"));
  test_assert(hasText(formatLiteral(rt, facesDef(), PropValue::ofList(std::move(strings))).status(),
                      "faces[0]: a String isn't a value of a Int"));
  test_assert(!formatLiteral(rt, PropertyDef::intProp("n"), PropValue::ofString("x")).ok());
  test_assert(!formatLiteral(rt, facesDef(), PropValue::ofInt(1)).ok());
  test_assert(!formatLiteral(rt, stopDef(), PropValue::ofInts({})).ok());
  test_assert(!formatLiteral(rt, small, PropValue::ofInt(1)).ok());
}

/* Struct members of the three kinds: read and written whole by path, undone, watched. */
static void test_members()
{
  Setup s;
  Context &ctx = s.ctx;
  const auto stopOf = [](double position, PropValue mode) {
    litestl::util::Vector<PropValue::Field> f;
    f.append({litestl::util::string("position"), PropValue::ofFloat(position)});
    f.append({litestl::util::string("mode"), std::move(mode)});
    return PropValue::ofStruct(std::move(f));
  };
  const auto listOf = [](std::initializer_list<PropValue> items) {
    litestl::util::Vector<PropValue> v;
    for (const PropValue &p : items) {
      v.append(p);
    }
    return PropValue::ofList(std::move(v));
  };
  /* A member that keeps its value: what is read is what the def made of what was set. */
  test_assert(getValue(ctx, "tool.stops")->listSize() == 0);
  test_assert(
      setValue(ctx, "tool.stops", listOf({stopOf(0.25, PropValue::ofString("NEGATE"))})).ok());
  Result<PropValue> stops = getValue(ctx, "tool.stops");
  test_assert(stops.ok() && stops->listSize() == 1);
  const PropValue first = stops->listItem(0);
  test_assert(first.structSize() == 4 && *first.field("mode") == PropValue::ofEnum(1));
  test_assert(*first.field("color") == PropValue::ofVec3(0, 0, 0));
  /* Two reads share the payload the member keeps. */
  test_assert(getValue(ctx, "tool.stops")->sharesPayload(*stops));
  test_assert(stops->sharesPayload(s.w.tool.stops));
  /* A value the def refuses leaves the member as it was, and names the place. */
  Status bad = setValue(ctx, "tool.stops", listOf({stopOf(0.5, PropValue::ofString("UP"))}));
  test_assert(hasText(bad, "stops[0].mode") && getValue(ctx, "tool.stops")->sharesPayload(*stops));

  /* Vectors in the struct, made into values at each read. */
  const double w[3] = {0.5, 1.5, 2};
  test_assert(setValue(ctx, "tool.weights", PropValue::ofNumbers(w)).ok());
  test_assert(s.w.tool.weights.size() == 3 && s.w.tool.weights[2] == 2.0);
  test_assert(*getValue(ctx, "tool.weights") == PropValue::ofNumbers(w));
  test_assert(setValue(ctx, "tool.weights", PropValue::ofVec2(7, 8)).ok()); /* a script's array */
  test_assert(s.w.tool.weights.size() == 2 && s.w.tool.weights[0] == 7.0);
  const int64_t ids[2] = {5, -6};
  test_assert(setValue(ctx, "tool.ids", PropValue::ofInts(ids)).ok());
  test_assert(s.w.tool.ids.size() == 2 && s.w.tool.ids[1] == -6);
  test_assert(*getValue(ctx, "tool.ids") == PropValue::ofInts(ids));
  /* An Int that the field's type can't hold is refused, and the field keeps what it had. */
  const int64_t wide[2] = {1, int64_t(1) << 40};
  test_assert(setValue(ctx, "tool.ids", PropValue::ofInts(wide)).code() ==
              StatusCode::OutOfRange);
  test_assert(s.w.tool.ids.size() == 2 && s.w.tool.ids[0] == 5);
  test_assert(setValue(ctx, "tool.tags", listOf({PropValue::ofString("a"), PropValue::ofString("")}))
                  .ok());
  test_assert(s.w.tool.tags.size() == 2 && strcmp(s.w.tool.tags[0].c_str(), "a") == 0);
  test_assert(getValue(ctx, "tool.tags")->listItem(1) == PropValue::ofString(""));
  const uint8_t raw[3] = {1, 2, 3};
  test_assert(setValue(ctx, "tool.blob", PropValue::ofBytes(raw)).ok());
  test_assert(s.w.tool.blob.size() == 3 && s.w.tool.blob[2] == 3);
  test_assert(*getValue(ctx, "tool.blob") == PropValue::ofBytes(raw));
  /* The other item types of a vector field. */
  litestl::util::Vector<PropValue> bits;
  bits.append(PropValue::ofBool(true));
  bits.append(PropValue::ofInt(0)); /* which a Bool takes */
  test_assert(setValue(ctx, "tool.bits", PropValue::ofList(std::move(bits))).ok());
  test_assert(s.w.tool.bits.size() == 2 && s.w.tool.bits[0] && !s.w.tool.bits[1]);
  test_assert(getValue(ctx, "tool.bits")->listItem(0) == PropValue::ofBool(true));
  const int64_t wide64[2] = {int64_t(1) << 40, -1};
  test_assert(setValue(ctx, "tool.pair", PropValue::ofInts(wide64)).ok());
  test_assert(s.w.tool.pair[0] == int64_t(1) << 40 &&
              *getValue(ctx, "tool.pair") == PropValue::ofInts(wide64));
  test_assert(setValue(ctx, "tool.pair", PropValue::ofInts({})).ok());
  test_assert(setValue(ctx, "tool.scratch", PropValue::ofVec2(0.5, 0.25)).ok());
  test_assert(s.w.tool.scratch.size() == 2 && s.w.tool.scratch[1] == 0.25f);
  test_assert(getValue(ctx, "tool.scratch")->listItem(0) == PropValue::ofFloat(0.5));
  test_assert(setValue(ctx, "tool.scratch", PropValue::ofNumbers({})).ok());
  uint8_t big[17] = {};
  test_assert(hasText(setValue(ctx, "tool.blob", PropValue::ofBytes(big)), "17 bytes"));
  test_assert(setValue(ctx, "tool.blob", PropValue::ofBytes({})).ok() && s.w.tool.blob.size() == 0);
  test_assert(!setValue(ctx, "tool.weights", PropValue::ofBytes(raw)).ok());

  /* With undo: one step each, and the old value comes back whole. */
  const PropValue two = listOf({stopOf(0, PropValue::ofEnum(0)), stopOf(1, PropValue::ofEnum(1))});
  test_assert(setValueUndo(ctx, "tool.stops", two).ok());
  test_assert(getValue(ctx, "tool.stops")->listSize() == 2);
  test_assert(setValueUndo(ctx, "tool.weights", PropValue::ofNumbers(w)).ok());
  test_assert(s.ex.undo(ctx).ok() && s.w.tool.weights.size() == 2);
  test_assert(s.ex.undo(ctx).ok() && *getValue(ctx, "tool.stops") == *stops);
  test_assert(s.ex.redo(ctx).ok() && getValue(ctx, "tool.stops")->listSize() == 2);
  test_assert(s.ex.redo(ctx).ok() && s.w.tool.weights.size() == 3);

  /* A watcher hears a change of the whole value, and not a set of an equal one. */
  ChangeBus &bus = s.w.rt.ext<ChangeBus>();
  int heard = 0;
  PropValue last;
  Result<ScopedConnection> watch =
      bus.watch(ctx, "tool.weights", [&](const PropValue &v, const Status &) {
        heard++;
        last = v;
      });
  test_assert(watch.ok());
  bus.flush();
  const int before = heard;
  test_assert(setValue(ctx, "tool.weights", PropValue::ofNumbers(w)).ok());
  bus.flush();
  test_assert(heard == before); /* the same numbers */
  test_assert(setValue(ctx, "tool.weights", PropValue::ofVec2(1, 2)).ok());
  bus.flush();
  test_assert(heard == before + 1 && last.listSize() == 2);
  last = PropValue();
  /* The values the fixture holds are freed before the leak check. */
  s.w.tool.stops = PropValue();
}

/* Paths into a member's value. */
static void test_inside()
{
  Setup s;
  Context &ctx = s.ctx;
  const auto field = [](const char *name, PropValue v) {
    return PropValue::Field{litestl::util::string(name), std::move(v)};
  };
  litestl::util::Vector<PropValue::Field> a, b;
  a.append(field("position", PropValue::ofFloat(0.25)));
  a.append(field("mode", PropValue::ofString("NEGATE")));
  b.append(field("position", PropValue::ofFloat(1)));
  b.append(field("color", PropValue::ofVec3(1, 2, 3)));
  litestl::util::Vector<PropValue> two;
  two.append(PropValue::ofStruct(std::move(a)));
  two.append(PropValue::ofStruct(std::move(b)));
  test_assert(setValue(ctx, "tool.stops", PropValue::ofList(std::move(two))).ok());
  const double w[3] = {0.5, 1.5, 2};
  test_assert(setValue(ctx, "tool.weights", PropValue::ofNumbers(w)).ok());
  const auto get = [&](const char *path) {
    Result<PropValue> v = getValue(ctx, path);
    if (!v.ok()) {
      fprintf(stderr, "%s: %s\n", path, v.status().message());
    }
    return v.ok() ? *v : PropValue();
  };

  /* Reads: an item, a field, a component, an enum's key, a length. */
  test_assert(get("tool.stops[0].position") == PropValue::ofFloat(0.25));
  test_assert(get("tool.stops[1].color") == PropValue::ofVec3(1, 2, 3));
  test_assert(get("tool.stops[1].color[2]") == PropValue::ofFloat(3));
  test_assert(get("tool.stops[0].mode") == PropValue::ofEnum(1));
  test_assert(get("tool.stops[0].mode[NEGATE]") == PropValue::ofBool(true));
  test_assert(get("tool.stops[0].mode[KEEP]") == PropValue::ofBool(false));
  test_assert(get("tool.stops.length") == PropValue::ofInt(2));
  test_assert(get("tool.stops[1]").structSize() == 4);
  test_assert(get("tool.weights[1]") == PropValue::ofFloat(1.5));
  test_assert(get("tool.weights.length") == PropValue::ofInt(3));
  /* An index past the end resolves, since resolving reads nothing, and is found on the
   * read. */
  test_assert(resolve(ctx, "tool.stops[5].position").ok());
  Status past = getValue(ctx, "tool.stops[5].position").status();
  test_assert(past.code() == StatusCode::OutOfRange &&
              hasText(past, "stops: the list has no item 5"));
  /* The address is the member's, as a component's is. */
  test_assert(resolve(ctx, "tool.stops[0].position")->canonical ==
              resolve(ctx, "tool.stops")->canonical);

  /* What doesn't resolve. */
  const auto no = [&](const char *path, StatusCode code, const char *why) {
    Status st = resolve(ctx, path).status();
    return st.code() == code && hasText(st, why);
  };
  Status typo = resolve(ctx, "tool.stops[0].positon").status();
  test_assert(typo.code() == StatusCode::NotFound && typo.suggestions().size() > 0 &&
              hasText(typo, "'stops[0]' has no field 'positon'"));
  test_assert(no("tool.stops.position", StatusCode::InvalidArgument, "is a list"));
  test_assert(no("tool.stops[0][1]", StatusCode::InvalidArgument, "is a struct value"));
  test_assert(no("tool.stops.length.x", StatusCode::InvalidArgument, "nothing can follow"));
  test_assert(no("tool.stops[0].color[3]", StatusCode::OutOfRange, "has 3 components"));
  test_assert(no("tool.stops[0].color[0].x", StatusCode::InvalidArgument, "nothing can"));
  test_assert(no("tool.stops[0].mode[UP]", StatusCode::NotFound, "has no key 'UP'"));
  test_assert(no("tool.stops[0].position[0]", StatusCode::InvalidArgument, "(Float) has no"));
  test_assert(no("tool.weights[0].x", StatusCode::InvalidArgument, "(Float) has no"));
  test_assert(no("tool.weights[\"a\"]", StatusCode::InvalidArgument, "is a list"));

  /* Writes: the whole member is written, with the other items as they were. */
  const PropValue before = get("tool.stops");
  test_assert(setValue(ctx, "tool.stops[0].position", PropValue::ofFloat(0.75)).ok());
  const PropValue after = get("tool.stops");
  test_assert(*after.listItem(0).field("position") == PropValue::ofFloat(0.75));
  test_assert(*after.listItem(0).field("mode") == PropValue::ofEnum(1));
  test_assert(after.listItem(1).sharesPayload(before.listItem(1)));
  test_assert(setValue(ctx, "tool.stops[0].position", PropValue::ofInt(7)).ok());
  test_assert(get("tool.stops[0].position") == PropValue::ofFloat(1)); /* clamped */
  test_assert(setValue(ctx, "tool.stops[1].color[0]", PropValue::ofInt(9)).ok());
  test_assert(get("tool.stops[1].color") == PropValue::ofVec3(9, 2, 3));
  test_assert(setValue(ctx, "tool.stops[0].mode[KEEP]", PropValue::ofBool(true)).ok());
  test_assert(get("tool.stops[0].mode") == PropValue::ofEnum(0));
  test_assert(hasText(setValue(ctx, "tool.stops[0].mode[KEEP]", PropValue::ofBool(false)),
                      "stops[0].mode[KEEP]: an enum key can only be set"));
  test_assert(setValue(ctx, "tool.stops[0].mode", PropValue::ofString("NEGATE")).ok());
  test_assert(get("tool.stops[0].mode") == PropValue::ofEnum(1));
  /* An item whole: the fields it doesn't name get their defaults. */
  litestl::util::Vector<PropValue::Field> c;
  c.append(field("position", PropValue::ofFloat(0.5)));
  test_assert(setValue(ctx, "tool.stops[1]", PropValue::ofStruct(std::move(c))).ok());
  test_assert(get("tool.stops[1].color") == PropValue::ofVec3(0, 0, 0));
  test_assert(setValue(ctx, "tool.weights[0]", PropValue::ofInt(5)).ok());
  test_assert(s.w.tool.weights[0] == 5.0 && s.w.tool.weights.size() == 3);
  /* What a write refuses, with the place. */
  test_assert(setValue(ctx, "tool.stops.length", PropValue::ofInt(3)).code() ==
              StatusCode::FailedPrecondition);
  test_assert(setValue(ctx, "tool.stops[9].position", PropValue::ofFloat(1)).code() ==
              StatusCode::OutOfRange);
  test_assert(hasText(setValue(ctx, "tool.stops[0].position", PropValue::ofString("x")),
                      "stops[0].position: expected Float, got String"));
  test_assert(hasText(setValue(ctx, "tool.stops[1].color[1]", PropValue::ofFloat(NAN)),
                      "stops[1].color"));
  test_assert(hasText(setValue(ctx, "tool.stops[1].color[1]", PropValue::ofString("x")),
                      "stops[1].color[1]: expected a number"));
  test_assert(get("tool.stops[1].color") == PropValue::ofVec3(0, 0, 0));

  /* Metadata is the place's. */
  Result<PropertyDef> meta = getMeta(ctx, "tool.stops[0].position");
  test_assert(meta.ok() && meta->kind() == PropKind::Float && meta->numeric()->hardMax == 1);
  test_assert(getMeta(ctx, "tool.stops[1]")->kind() == PropKind::StructValue);
  test_assert(getMeta(ctx, "tool.stops[0].color[1]")->kind() == PropKind::Float);
  test_assert(getMeta(ctx, "tool.stops[0].mode[KEEP]")->kind() == PropKind::Bool);
  meta = getMeta(ctx, "tool.stops.length");
  test_assert(meta.ok() && meta->kind() == PropKind::Int &&
              meta->hasAccess(PropAccess::ReadOnly));
  /* A place in a read-only member is read-only, and a write there is refused. */
  test_assert(!getMeta(ctx, "tool.stops[0].position")->hasAccess(PropAccess::ReadOnly));
  test_assert(getMeta(ctx, "tool.fixed[0]")->hasAccess(PropAccess::ReadOnly));
  s.w.tool.fixed.append(4);
  test_assert(get("tool.fixed[0]") == PropValue::ofInt(4));
  test_assert(hasText(setValue(ctx, "tool.fixed[0]", PropValue::ofInt(5)), "read-only"));
  test_assert(s.w.tool.fixed[0] == 4);

  /* With undo, one step, which puts the whole member back. */
  const PropValue kept = get("tool.stops");
  test_assert(setValueUndo(ctx, "tool.stops[0].position", PropValue::ofFloat(0.1)).ok());
  test_assert(get("tool.stops[0].position") == PropValue::ofFloat(0.1));
  test_assert(s.ex.undo(ctx).ok() && get("tool.stops") == kept);
  test_assert(s.ex.redo(ctx).ok() && get("tool.stops[0].position") == PropValue::ofFloat(0.1));
  test_assert(s.ex.undo(ctx).ok());

  /* A watcher of a place hears a change there, however it was written, and is told once
   * when the list no longer reaches it. */
  ChangeBus &bus = s.w.rt.ext<ChangeBus>();
  int heard = 0;
  PropValue last;
  Status lastStatus;
  Result<ScopedConnection> watch = bus.watch(
      ctx, "tool.stops[1].position", [&](const PropValue &v, const Status &st) {
        heard++;
        last = v;
        lastStatus = st;
      });
  test_assert(watch.ok());
  bus.flush();
  int base = heard;
  test_assert(setValue(ctx, "tool.stops[0].position", PropValue::ofFloat(0.3)).ok());
  bus.flush();
  test_assert(heard == base); /* another item changed */
  test_assert(setValue(ctx, "tool.stops[1].position", PropValue::ofFloat(0.9)).ok());
  bus.flush();
  test_assert(heard == base + 1 && last == PropValue::ofFloat(0.9));
  litestl::util::Vector<PropValue> one;
  one.append(get("tool.stops[0]"));
  test_assert(setValue(ctx, "tool.stops", PropValue::ofList(std::move(one))).ok());
  bus.flush();
  test_assert(heard == base + 2 && lastStatus.code() == StatusCode::OutOfRange);
  bus.flush();
  test_assert(heard == base + 2);
  /* Told once: not again when the list, still too short, changes its length. */
  test_assert(setValue(ctx, "tool.stops", PropValue::ofList({})).ok());
  bus.flush();
  test_assert(heard == base + 2);
  last = PropValue();

  /* Writes of one gesture to two places of one member are one undo step. */
  litestl::util::Vector<PropValue> pair;
  pair.append(*coerce(*getMeta(ctx, "tool.stops")->listMeta()->item, PropValue::ofStruct({})));
  pair.append(pair[0]);
  test_assert(setValueUndo(ctx, "tool.stops", PropValue::ofList(std::move(pair))).ok());
  const PropValue start = get("tool.stops");
  const uint64_t gesture = beginGesture(s.w.rt);
  test_assert(setValueUndo(ctx, "tool.stops[0].position", PropValue::ofFloat(0.2), gesture).ok());
  test_assert(setValueUndo(ctx, "tool.stops[1].position", PropValue::ofFloat(0.4), gesture).ok());
  test_assert(setValueUndo(ctx, "tool.stops[0].position", PropValue::ofFloat(0.6), gesture).ok());
  test_assert(get("tool.stops[0].position") == PropValue::ofFloat(0.6));
  test_assert(s.ex.undo(ctx).ok() && get("tool.stops") == start);
  test_assert(s.ex.redo(ctx).ok() && get("tool.stops[1].position") == PropValue::ofFloat(0.4));
  /* And a cancelled gesture puts the member back. */
  const uint64_t other = beginGesture(s.w.rt);
  test_assert(setValueUndo(ctx, "tool.stops[1].position", PropValue::ofFloat(0.9), other).ok());
  test_assert(cancelGesture(ctx, other).ok());
  test_assert(get("tool.stops[1].position") == PropValue::ofFloat(0.4));

  /* An undo step counts what its values hold, so the history's budget bounds them. */
  const double many[1000] = {};
  test_assert(setValueUndo(ctx, "tool.weights", PropValue::ofNumbers(many)).ok());
  test_assert(setValueUndo(ctx, "tool.weights[0]", PropValue::ofFloat(1)).ok());
  test_assert(s.history.memoryUsed() >= 2 * 1000 * sizeof(PropValue));
  s.w.tool.stops = PropValue();
}

/* core.list.insert, remove and move. */
static void test_list_commands()
{
  Setup s;
  Context &ctx = s.ctx;
  test_assert(registerListCommands(s.w.rt).ok() && registerListCommands(s.w.rt).ok());
  const auto positions = [&]() {
    std::string out;
    const PropValue stops = *getValue(ctx, "tool.stops");
    for (size_t i = 0; i < stops.listSize(); i++) {
      appendDouble(out, stops.listItem(i).field("position")->asFloat());
      out += ' ';
    }
    return out;
  };
  const auto run = [&](const char *invocation) { return invoke(ctx, invocation); };
  /* Insert: the item def's default, at the end unless a place is given. */
  Result<PropertyBag> r = run("core.list.insert(path='tool.stops')");
  test_assert(r.ok() && r->get("index")->asInt() == 0 && positions() == "0 ");
  test_assert(setValue(ctx, "tool.stops[0].position", PropValue::ofFloat(0.5)).ok());
  test_assert(run("core.list.insert(path='tool.stops')").ok() && positions() == "0.5 0 ");
  r = run("core.list.insert(path='tool.stops' index=0)");
  test_assert(r.ok() && r->get("index")->asInt() == 0 && positions() == "0 0.5 0 ");
  /* A copy of another item. */
  r = run("core.list.insert(path='tool.stops' index=3 from=1)");
  test_assert(r.ok() && r->get("index")->asInt() == 3 && positions() == "0 0.5 0 0.5 ");
  test_assert(setValue(ctx, "tool.stops[3].position", PropValue::ofFloat(1)).ok());
  /* Move, and remove. */
  r = run("core.list.move(path='tool.stops' from=3 to=0)");
  test_assert(r.ok() && r->get("index")->asInt() == 0 && positions() == "1 0 0.5 0 ");
  test_assert(run("core.list.move(path='tool.stops' from=0 to=2)").ok() &&
              positions() == "0 0.5 1 0 ");
  test_assert(run("core.list.move(path='tool.stops' from=1 to=1)").ok() &&
              positions() == "0 0.5 1 0 ");
  r = run("core.list.remove(path='tool.stops')"); /* the last */
  test_assert(r.ok() && r->get("index")->asInt() == 3 && positions() == "0 0.5 1 ");
  test_assert(run("core.list.remove(path='tool.stops' index=0)").ok() && positions() == "0.5 1 ");

  /* Each was one undo step. */
  test_assert(s.ex.undo(ctx).ok() && positions() == "0 0.5 1 ");
  test_assert(s.ex.undo(ctx).ok() && positions() == "0 0.5 1 0 ");
  test_assert(s.ex.redo(ctx).ok() && positions() == "0 0.5 1 ");
  test_assert(s.ex.redo(ctx).ok() && positions() == "0.5 1 ");

  /* A list of numbers in a vector field, and a list inside a value. */
  test_assert(run("core.list.insert(path='tool.weights')").ok());
  test_assert(run("core.list.insert(path='tool.weights')").ok() && s.w.tool.weights.size() == 2);
  test_assert(setValue(ctx, "tool.weights[1]", PropValue::ofFloat(4)).ok());
  test_assert(run("core.list.move(path='tool.weights' from=1 to=0)").ok() &&
              s.w.tool.weights[0] == 4.0);
  /* With a prefix, as a layout's command has. */
  Context tool = ctx;
  tool.setPrefix(*parsePath("tool"));
  test_assert(invoke(tool, "core.list.remove(path='weights' index=0)").ok() &&
              s.w.tool.weights.size() == 1);

  /* What they refuse. */
  const auto refused = [&](const char *invocation, StatusCode code, const char *why) {
    Status st = run(invocation).status();
    return st.code() == code && hasText(st, why);
  };
  test_assert(refused("core.list.remove(path='tool.stops' index=2)", StatusCode::OutOfRange,
                      "index 2: 'tool.stops' has 2 items"));
  test_assert(refused("core.list.insert(path='tool.stops' index=3)", StatusCode::OutOfRange,
                      "index 3"));
  test_assert(refused("core.list.insert(path='tool.stops' from=2)", StatusCode::OutOfRange,
                      "from 2"));
  test_assert(refused("core.list.move(path='tool.stops' from=0 to=2)", StatusCode::OutOfRange,
                      "to 2"));
  test_assert(refused("core.list.move(path='tool.stops')", StatusCode::OutOfRange, "from -1"));
  test_assert(refused("core.list.insert(path='tool.strength')", StatusCode::InvalidArgument,
                      "is a Float, not a list"));
  test_assert(refused("core.list.insert(path='tool.stops[0]')", StatusCode::InvalidArgument,
                      "is a StructValue, not a list"));
  test_assert(!run("core.list.insert(path='tool.nope')").ok());
  test_assert(!run("core.list.insert()").ok());
  test_assert(positions() == "0.5 1 "); /* and nothing changed */
  /* An empty list has no last item to remove. */
  test_assert(run("core.list.remove(path='tool.weights')").ok());
  test_assert(refused("core.list.remove(path='tool.weights')", StatusCode::OutOfRange,
                      "has 0 items"));

  /* A list inside a value: a stop's marks. */
  test_assert(run("core.list.insert(path='tool.stops[0].marks')").ok());
  test_assert(run("core.list.insert(path='tool.stops[0].marks')").ok());
  test_assert(*getValue(ctx, "tool.stops[0].marks.length") == PropValue::ofInt(2));
  test_assert(setValue(ctx, "tool.stops[0].marks[1]", PropValue::ofInt(7)).ok());
  test_assert(run("core.list.move(path='tool.stops[0].marks' from=1 to=0)").ok());
  test_assert(*getValue(ctx, "tool.stops[0].marks[0]") == PropValue::ofInt(7));
  test_assert(*getValue(ctx, "tool.stops[1].marks.length") == PropValue::ofInt(0));
  test_assert(s.ex.undo(ctx).ok() &&
              *getValue(ctx, "tool.stops[0].marks[1]") == PropValue::ofInt(7));
  /* The member's count range holds for them, through the write. */
  test_assert(run("core.list.insert(path='tool.pair')").ok());
  test_assert(run("core.list.insert(path='tool.pair')").ok());
  test_assert(refused("core.list.insert(path='tool.pair')", StatusCode::OutOfRange,
                      "3 items, and it takes 0 to 2"));
  /* A read-only member, and one written without undo, are refused. */
  test_assert(refused("core.list.insert(path='tool.fixed')", StatusCode::FailedPrecondition,
                      "read-only"));
  test_assert(refused("core.list.insert(path='tool.scratch')", StatusCode::FailedPrecondition,
                      "written without undo"));
  test_assert(s.w.tool.scratch.size() == 0);
  s.w.tool.stops = PropValue();
}

int main()
{
  test_run_and_remember();
  test_count_range_without_default();
  test_members();
  test_inside();
  test_list_commands();
  test_display();
  test_literals();
  return test_end();
}
