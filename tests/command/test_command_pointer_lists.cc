/* Lists and structs that hold pointers, as values nothing stores: a command's inputs and
 * outputs, an invocation's arguments, and a member that is computed. What would store one
 * refuses it. */
#include "command_fixture.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/lib/bag_refs.h"
#include "coredcc/lib/block_list.h"
#include "coredcc/parse/invocation.h"

#include <cstring>
#include <string>

test_init;

static PropValue g_picks;
static PropValue g_link;

struct TakePicks {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    g_picks = *ctx.inputs()->get("picks");
    g_link = *ctx.inputs()->get("link");
    return ctx.outputs()->set("picked", g_picks);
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
  static lbt::Struct<TakePicks> *defineBindings()
  {
    auto *st = new lbt::Struct<TakePicks>("pointer_lists::TakePicks", sizeof(TakePicks));
    BIND_COMMAND_CORE(st);
    return st;
  }
};

static PropertyDef optPtr(const char *name, StructId target)
{
  return PropertyDef::pointerProp(name, target).access(PropAccess::Optional);
}

static PropertyDef picksDef(const char *name = "picks")
{
  return PropertyDef::listProp(name, optPtr("pick", kIdBase));
}

static PropertyDef linkDef()
{
  litestl::util::Vector<PropertyDef> fields;
  fields.append(optPtr("target", kIdBase));
  fields.append(PropertyDef::intProp("weight").defaultValue(PropValue::ofInt(1)));
  return PropertyDef::structProp("link", std::move(fields));
}

static StableRef meshRef(World &w, int i, StructId type = kMesh)
{
  StableRef r;
  r.owner = OwnerKey::ofBlock(w.meshId(i));
  r.type = type;
  return r;
}

static PropValue listOf(std::initializer_list<PropValue> items)
{
  litestl::util::Vector<PropValue> all;
  for (const PropValue &v : items) {
    all.append(v);
  }
  return PropValue::ofList(std::move(all));
}

/* The value of the one argument of `x(a=<literal>)`. */
static RawValue rawOf(const std::string &literal)
{
  Result<Invocation> inv = parseInvocation("x(a=" + literal + ")");
  test_assert(inv.ok() && inv->args.size() == 1);
  return inv.ok() ? inv->args[0].value : RawValue();
}

/* Whether `v` is a pointer to mesh `i`, typed as `type`. */
static bool isMesh(World &w, const PropValue &v, int i, StructId type)
{
  const StableRef *r = v.tryPointer();
  return r && sameTarget(*r, meshRef(w, i)) && r->type == type;
}

static void test_defs()
{
  World w;
  w.rt.ext<ApiRegistry>(); /* it fills the struct hierarchy that coerce narrows by */
  const PropertyDef picks = picksDef();
  const PropertyDef link = linkDef();
  test_assert(picks.validate().ok() && link.validate().ok());
  test_assert(picks.holdsPointer() && link.holdsPointer());
  /* A Pointer item that isn't Optional is still refused. */
  test_assert(
      !PropertyDef::listProp("l", PropertyDef::pointerProp("p", kIdBase)).validate().ok());
  /* The defaults: no items, and a struct without its pointer. */
  test_assert(picks.defaultValue().listSize() == 0);
  test_assert(link.defaultValue().structSize() == 1 &&
              !link.defaultValue().field("target"));

  /* An absent item is Undefined in its place. */
  const PropValue given =
      listOf({PropValue::ofPointer(meshRef(w, 0, kIdBase)), PropValue()});
  Result<PropValue> plain = coerce(picks, given);
  test_assert(plain.ok() && plain->listSize() == 2 && plain->listItem(1).isUndefined());
  test_assert(isMesh(w, plain->listItem(0), 0, kIdBase));
  /* A ref typed as its own struct needs the Runtime, which knows what it inherits from;
   * one without a type is taken as it is. */
  const PropValue typed = listOf({PropValue::ofPointer(meshRef(w, 1))});
  test_assert(coerce(picks, typed).status().code() == StatusCode::TypeMismatch);
  Result<PropValue> narrow = coerce(w.rt, picks, typed);
  test_assert(narrow.ok() && isMesh(w, narrow->listItem(0), 1, kIdBase));
  test_assert(
      coerce(picks, listOf({PropValue::ofPointer(meshRef(w, 1, StructId()))})).ok());
  /* Another struct is refused with or without it, and the error names the place. */
  const PropValue wrong =
      listOf({PropValue(), PropValue::ofPointer(meshRef(w, 0, kTool))});
  Status s = coerce(w.rt, picks, wrong).status();
  test_assert(s.code() == StatusCode::TypeMismatch && hasMsg(s, "picks[1]"));
  test_assert(hasMsg(coerce(picks, listOf({PropValue::ofInt(3)})).status(), "picks[0]"));
  /* In a struct: an absent pointer field is left out. */
  litestl::util::Vector<PropValue::Field> fields;
  fields.append({"target", PropValue::ofPointer(meshRef(w, 0))});
  Result<PropValue> linked = coerce(w.rt, link, PropValue::ofStruct(std::move(fields)));
  test_assert(linked.ok() && isMesh(w, *linked->field("target"), 0, kIdBase) &&
              linked->field("weight")->asInt() == 1);
  Result<PropValue> bare = coerce(w.rt, link, PropValue::ofStruct({}));
  test_assert(bare.ok() && !bare->field("target") && bare->structSize() == 1);
}

static const CommandDef *addTake(Runtime &rt)
{
  Result<const CommandDef *> made = addNativeCommand<TakePicks>(
      rt,
      CommandDef("pointer_lists.take")
          .input(picksDef().defaultValue(PropValue::ofList({})))
          .input(linkDef().defaultValue(linkDef().defaultValue()))
          .output(picksDef("picked")));
  test_assert(made.ok());
  return made.ok() ? *made : nullptr;
}

static void test_invocation()
{
  Setup s;
  Runtime &rt = s.w.rt;
  const CommandDef *def = addTake(rt);
  Context &ctx = s.ctx;
  const auto inputs = [&](const std::string &args) {
    Result<Invocation> inv = parseInvocation("pointer_lists.take(" + args + ")");
    test_assert(inv.ok());
    return inputsFromInvocation(ctx, *def, *inv);
  };

  /* An item is a path, a reference's text, or nothing. A path to a Mesh goes into a list
   * of IdBase, typed as that. */
  Result<std::string> text = formatLiteral(
      rt, optPtr("pick", kIdBase), PropValue::ofPointer(meshRef(s.w, 1, kIdBase)));
  test_assert(text.ok());
  Result<PropertyBag> bag = inputs("picks=['objects[0].data', '', " + *text + "]");
  if (!bag.ok()) {
    fprintf(stderr, "%s\n", bag.status().message());
  }
  test_assert(bag.ok());
  if (bag.ok()) {
    const PropValue &picks = *bag->get("picks");
    test_assert(picks.listSize() == 3 && picks.listItem(1).isUndefined());
    test_assert(isMesh(s.w, picks.listItem(0), 0, kIdBase) &&
                isMesh(s.w, picks.listItem(2), 1, kIdBase));
    /* Its literal reads back as the same list. */
    Result<std::string> again = formatLiteral(rt, picksDef(), picks);
    test_assert(again.ok() && strstr(again->c_str(), ", \"\", "));
    Result<PropertyBag> back = inputs("picks=" + *again);
    test_assert(back.ok() && *back->get("picks") == picks);
  }
  /* It runs, and comes out as it went in. */
  Result<PropertyBag> out = invoke(ctx, "pointer_lists.take(picks=['objects[1].data', ''])");
  test_assert(out.ok() && g_picks.listSize() == 2 &&
              isMesh(s.w, g_picks.listItem(0), 1, kIdBase));
  test_assert(out.ok() && *out->get("picked") == g_picks && g_link.structSize() == 1);
  test_assert(canInvoke(ctx, "pointer_lists.take(picks=['objects[1].data'])").ok());

  /* A struct's pointer field: given, left out, and given as nothing. */
  test_assert(
      invoke(ctx, "pointer_lists.take(link={target='objects[0].data' weight=3})").ok());
  test_assert(isMesh(s.w, *g_link.field("target"), 0, kIdBase) &&
              g_link.field("weight")->asInt() == 3);
  test_assert(invoke(ctx, "pointer_lists.take(link={weight=2})").ok() &&
              !g_link.field("target"));
  test_assert(invoke(ctx, "pointer_lists.take(link={target=''})").ok() &&
              !g_link.field("target") && g_link.field("weight")->asInt() == 1);

  /* What isn't a list of pointers to an IdBase, each with its place. */
  struct Bad {
    const char *args;
    const char *says;
  };
  for (const Bad &b : {Bad{"picks=['tool']", "picks[0]"},
                       Bad{"picks=['objects[0].data', 'nope']", "nope"},
                       Bad{"picks=['objects[0].data', 3]", "picks[1]"},
                       Bad{"picks='objects[0].data'", "expected a list"},
                       Bad{"picks=['tool.strength']", "neither a struct nor a pointer"},
                       Bad{"link={target='tool'}", "link.target"},
                       Bad{"link={target=3}", "link.target"}})
  {
    Result<PropertyBag> r = inputs(b.args);
    test_assert(!r.ok() && hasMsg(r.status(), b.says));
    test_assert(!invoke(ctx, std::string("pointer_lists.take(") + b.args + ")").ok());
  }

  /* Without a Context a pointer is a reference's text or nothing, and never a path. A ref
   * typed as a Mesh is taken there too. */
  Result<std::string> meshText = formatLiteral(
      rt, optPtr("pick", StructId()), PropValue::ofPointer(meshRef(s.w, 1)));
  test_assert(meshText.ok() && *meshText != *text);
  Result<PropValue> lit =
      parseLiteral(rt, picksDef(), rawOf("['', " + *meshText + ", ' ']"));
  test_assert(lit.ok() && lit->listSize() == 3 && lit->listItem(0).isUndefined() &&
              isMesh(s.w, lit->listItem(1), 1, kIdBase) &&
              lit->listItem(2).isUndefined());
  test_assert(!parseLiteral(rt, picksDef(), rawOf("['objects[0].data']")).ok());
  test_assert(checkLiteral(rt, picksDef(), rawOf("['']")).ok());
  /* parseArgument is parseLiteral for a def without pointers. */
  Result<PropValue> faces = parseArgument(
      ctx, PropertyDef::listProp("faces", PropertyDef::intProp("f")), rawOf("[1, 2]"));
  test_assert(faces.ok() && faces->listSize() == 2);
  g_picks = PropValue();
  g_link = PropValue();
}

/* A C++ caller sets the list on the inputs. */
static void test_run()
{
  Setup s;
  Runtime &rt = s.w.rt;
  const CommandDef *def = addTake(rt);
  const PropValue typed = listOf({PropValue::ofPointer(meshRef(s.w, 0)),
                                  PropValue(),
                                  PropValue::ofPointer(meshRef(s.w, 1))});
  /* A bag has no Runtime, so a ref typed as a struct that inherits from the item's is
   * narrowed first; one without a type needs nothing. */
  PropertyBag in = def->newInputs();
  test_assert(in.set("picks", typed).code() == StatusCode::TypeMismatch);
  Result<PropValue> narrow = coerce(rt, *def->findInput("picks"), typed);
  test_assert(narrow.ok() && in.set("picks", *narrow).ok());
  Result<PropertyBag> out = s.ex.run(s.ctx, *def, std::move(in));
  test_assert(out.ok() && g_picks.listSize() == 3 && g_picks.listItem(1).isUndefined());
  test_assert(out.ok() && isMesh(s.w, out->get("picked")->listItem(2), 1, kIdBase));
  PropertyBag loose = def->newInputs();
  test_assert(
      loose.set("picks", listOf({PropValue::ofPointer(meshRef(s.w, 0, StructId()))}))
          .ok());
  test_assert(s.ex.run(s.ctx, *def, std::move(loose)).ok() && g_picks.listSize() == 1);
  /* An output is checked as an input is. */
  PropertyBag outs = def->newOutputs();
  test_assert(outs.set("picked", listOf({PropValue::ofInt(1)})).code() ==
              StatusCode::TypeMismatch);
  /* The inputs aren't remembered. */
  test_assert(def->newInputs().get("picks")->listSize() == 0);
  g_picks = PropValue();
  g_link = PropValue();
}

struct PickHost {
  PropValue kept = PropValue::ofList({});
};

/* A member that computes its list at each read is allowed, and read by its parts; one
 * that would keep the list isn't, and neither is a bag in a block. */
static void test_members()
{
  World w;
  ApiRegistry &reg = w.rt.ext<ApiRegistry>();
  World *world = &w;
  const auto computed = [world](const PointerRef &, Context &) {
    return listOf({PropValue::ofPointer(meshRef(*world, 0, kIdBase)),
                   PropValue(),
                   PropValue::ofPointer(meshRef(*world, 1, kIdBase))});
  };

  ApiStruct settable("PickSettable");
  ValueAccessor both;
  both.get = computed;
  both.set = [](const PointerRef &, Context &, const PropValue &) { return Status(); };
  settable.add(picksDef(), std::move(both));
  Status s = reg.add(std::move(settable)).status();
  test_assert(s.code() == StatusCode::InvalidArgument &&
              hasMsg(s, "'picks' holds pointers in a list or struct"));
  ApiStruct field("PickField");
  field.addField(picksDef("kept"), &PickHost::kept);
  test_assert(hasMsg(reg.add(std::move(field)).status(), "'kept' holds pointers"));

  ApiStruct host("PickHost");
  ValueAccessor readOnly;
  readOnly.get = computed;
  host.add(picksDef(), std::move(readOnly));
  test_assert(reg.add(std::move(host)).ok());
  PickHost data;
  PickHost *owner = &data;
  test_assert(reg.addRuntimeOwner("picks", StructId::of("PickHost"), [owner]() {
                   return (void *)owner;
                 }).ok());
  Context ctx(&w.rt, &w.lib, reg.runtimeOwner("picks"));
  Result<PropValue> whole = getValue(ctx, "picks");
  test_assert(whole.ok() && whole->listSize() == 3 &&
              isMesh(w, whole->listItem(2), 1, kIdBase));
  test_assert(getValue(ctx, "picks.length")->asInt() == 3);
  Result<PropValue> first = getValue(ctx, "picks[0]");
  test_assert(first.ok() && isMesh(w, *first, 0, kIdBase));
  Result<PropValue> absent = getValue(ctx, "picks[1]");
  test_assert(absent.ok() && absent->isUndefined());
  test_assert(getValue(ctx, "picks[3]").status().code() == StatusCode::OutOfRange);
  /* Nothing follows a pointer inside a value: the caller reads the ref and uses it. */
  test_assert(!getValue(ctx, "picks[0].name").ok());
  test_assert(setValue(ctx, "picks", PropValue::ofList({})).code() ==
              StatusCode::FailedPrecondition);
  test_assert(setValue(ctx, "picks[1]", whole->listItem(0)).code() ==
              StatusCode::FailedPrecondition);
  Result<PropertyDef> meta = getMeta(ctx, "picks[0]");
  test_assert(meta.ok() && meta->kind() == PropKind::Pointer && meta->target() &&
              meta->target()->target == kIdBase);

  /* A block's bag has one cell for a Pointer property, and one for each pointer into a
   * block inside a list (tests/lib/test_kept_pointers.cc). */
  PropertyBag bag;
  test_assert(bag.add(picksDef()).ok() && bag.add(optPtr("one", kIdBase)).ok());
  BagRefs refs;
  test_assert(refs.setAt(bag, 0, *whole).ok() && refs.cellCount("picks") == 2 &&
              !refs.find("picks") && bag.get("picks")->listSize() == 3);
  test_assert(refs.set(bag, "picks", PropValue::ofList({})).ok() &&
              refs.cellCount("picks") == 0);
  test_assert(refs.setAt(bag, 1, whole->listItem(0)).ok() && refs.find("one"));
}

/* A set of blocks as a list of pointers (lib/block_list.h), the walk it is read by, and
 * what a list that conforms costs: nothing is made again. */
static void test_block_lists()
{
  Setup s;
  World &w = s.w;
  Runtime &rt = w.rt;
  rt.ext<ApiRegistry>();
  const BlockId ids[3] = {w.meshId(0), BlockId(), w.meshId(1)};
  const PropValue list = blockList(ids);
  /* Untyped refs, and an absent item for the null id. */
  test_assert(list.listSize() == 3 && list.listItem(1).isUndefined());
  test_assert(isMesh(w, list.listItem(0), 0, StructId()) &&
              isMesh(w, list.listItem(2), 1, StructId()));
  const BlockHandle handles[2] = {w.lib.find(w.meshId(1)), BlockHandle()};
  const PropValue byHandle = blockList(w.lib, handles);
  test_assert(byHandle.listSize() == 2 && isMesh(w, byHandle.listItem(0), 1, StructId()) &&
              byHandle.listItem(1).isUndefined());

  /* blockIdsOf: in order, twice for one given twice; a ref into a block gives the block. */
  StableRef inside = meshRef(w, 0);
  inside.key.append(KeySegment::member("name"));
  Result<litestl::util::Vector<BlockId>> read = blockIdsOf(
      listOf({list.listItem(2), PropValue::ofPointer(inside), list.listItem(2)}), "blocks");
  test_assert(read.ok() && read->size() == 3 && (*read)[0] == w.meshId(1) &&
              (*read)[1] == w.meshId(0) && (*read)[2] == w.meshId(1));
  test_assert(blockIdsOf(listOf({}), "blocks").ok());
  /* What isn't a block is refused with its place, after the name given. */
  Status bad = blockIdsOf(list, "objects").status();
  test_assert(bad.code() == StatusCode::InvalidArgument &&
              hasMsg(bad, "objects[1]: no block is given"));
  StableRef prefs;
  prefs.owner = OwnerKey::ofRuntime(11);
  bad = blockIdsOf(listOf({list.listItem(0), PropValue::ofPointer(prefs)}), "x").status();
  test_assert(bad.code() == StatusCode::InvalidArgument && hasMsg(bad, "x[1]: not a block"));
  bad = blockIdsOf(listOf({PropValue::ofInt(3)}), "x").status();
  test_assert(hasMsg(bad, "x[0]: no block is given"));
  test_assert(blockIdsOf(PropValue::ofString("a;b"), "x").status().code() ==
              StatusCode::InvalidArgument);

  /* The def: any block, so every ref is taken as it is, with or without the Runtime. */
  const PropertyDef def = blockListProp("objects");
  test_assert(def.validate().ok() && def.holdsPointer() &&
              !def.listMeta()->item->target()->target);
  const PropValue mixed = listOf({PropValue::ofPointer(meshRef(w, 0)),
                                  PropValue::ofPointer(meshRef(w, 1, kIdBase)),
                                  PropValue(),
                                  PropValue::ofPointer(inside)});
  Result<PropValue> plain = coerce(def, mixed), with = coerce(rt, def, mixed);
  test_assert(plain.ok() && with.ok() && *plain == mixed && *with == mixed);
  PropertyBag bag;
  test_assert(bag.add(def).ok() && bag.set("objects", mixed).ok());
  test_assert(*bag.get("objects") == mixed);

  /* listEach: each item with its index, by reference, and it stops when told to. */
  size_t seen = 0, sum = 0;
  test_assert(mixed.listEach([&](size_t i, const PropValue &item) {
    seen++;
    sum += i;
    return item.isUndefined() == (i == 2);
  }));
  test_assert(seen == 4 && sum == 6);
  seen = 0;
  test_assert(!mixed.listEach([&](size_t i, const PropValue &) {
    seen++;
    return i < 1;
  }));
  test_assert(seen == 2);
  test_assert(listOf({}).listEach([](size_t, const PropValue &) { return false; }));

  /* A typed item def: a list that conforms comes back as it is, one ref of a subtype
   * retypes that ref and no other, and what doesn't fit is refused with its place even
   * behind items that conform. */
  const PropertyDef picks = picksDef();
  const PropValue base = PropValue::ofPointer(meshRef(w, 0, kIdBase));
  const PropValue conforms = listOf({base, PropValue(), base});
  Result<PropValue> same = coerce(rt, picks, conforms);
  test_assert(same.ok() && *same == conforms);
  Result<PropValue> one =
      coerce(rt, picks, listOf({base, PropValue(), PropValue::ofPointer(meshRef(w, 1))}));
  test_assert(one.ok() && one->listSize() == 3 && one->listItem(0) == base &&
              one->listItem(1).isUndefined() && isMesh(w, one->listItem(2), 1, kIdBase));
  for (const PropValue &last :
       {PropValue::ofPointer(meshRef(w, 1, kTool)), PropValue::ofInt(1)})
  {
    const Status refused = coerce(rt, picks, listOf({base, PropValue(), last})).status();
    test_assert(refused.code() == StatusCode::TypeMismatch && hasMsg(refused, "picks[2]"));
  }
  test_assert(hasMsg(coerce(picks, listOf({base, PropValue::ofPointer(meshRef(w, 1))}))
                         .status(),
                     "picks[1]"));
  /* Inside a struct, and in a list of structs, the same. */
  const PropertyDef links = PropertyDef::listProp("links", linkDef());
  litestl::util::Vector<PropValue::Field> f;
  f.append({"target", PropValue::ofPointer(meshRef(w, 1))});
  f.append({"weight", PropValue::ofInt(2)});
  Result<PropValue> linked = coerce(rt, links, listOf({PropValue::ofStruct(std::move(f))}));
  test_assert(linked.ok() &&
              isMesh(w, *linked->listItem(0).field("target"), 1, kIdBase));

  /* A list given as a default changes after a conforming item: the items before it are
   * kept. */
  const PropertyDef numbers = PropertyDef::listProp("n", PropertyDef::floatProp("x"));
  Result<PropValue> floats =
      coerce(numbers, listOf({PropValue::ofFloat(1.5), PropValue::ofInt(2)}));
  test_assert(floats.ok() && floats->listItem(0).asFloat() == 1.5 &&
              floats->listItem(1).type() == PropValue::Type::Float);

  /* The history's budget counts what a record's inputs and outputs hold: the command
   * gives its `picks` back as `picked`, so twice the list. */
  const CommandDef *take = addTake(rt);
  PropertyBag in = take->newInputs();
  const BlockId many[4] = {w.meshId(0), w.meshId(1), w.meshId(0), w.meshId(1)};
  const PropValue four = blockList(many);
  test_assert(in.set("picks", four).ok());
  const uint64_t before = s.history.memoryUsed();
  test_assert(s.ex.run(s.ctx, *take, std::move(in)).ok());
  test_assert(four.deepBytes() > 4 * sizeof(StableRef) &&
              s.history.memoryUsed() - before >= 2 * four.deepBytes());
  g_picks = PropValue();
  g_link = PropValue();
}

/* The ids of blocks as text, which the inputs that are lists of pointers were: an
 * invocation's text still gives them so, for one release (the A2 plan, section 3.10). */
static void test_id_text()
{
  Setup s;
  World &w = s.w;
  Runtime &rt = w.rt;
  rt.ext<ApiRegistry>();
  const BlockId ids[2] = {w.meshId(1), w.meshId(0)};
  const std::string text = formatBlockIds(rt, ids);
  for (const PropertyDef &def : {blockListProp("objects"), picksDef("objects")}) {
    Result<PropValue> v = parseLiteral(rt, def, rawOf("\"" + text + "\""));
    test_assert(v.ok() && v->listSize() == 2 && isMesh(w, v->listItem(0), 1, StructId()) &&
                isMesh(w, v->listItem(1), 0, StructId()));
    Result<PropValue> arg = parseArgument(s.ctx, def, rawOf("'" + text + "'"));
    test_assert(arg.ok() && *arg == *v);
    Result<PropValue> none = parseLiteral(rt, def, rawOf("\"\""));
    test_assert(none.ok() && none->listSize() == 0);
    test_assert(checkLiteral(rt, def, rawOf("\"" + text + "\"")).ok());
    /* What isn't ids says both forms, after the def's name. */
    for (const char *bad : {"\"nonsense\"", "\"a;;b\"", "'scene.objects[0]'"}) {
      const Status st = parseLiteral(rt, def, rawOf(bad)).status();
      test_assert(st.code() == StatusCode::InvalidArgument &&
                  hasMsg(st, "objects: expected a list of references") &&
                  hasMsg(st, "ids of blocks as text"));
    }
    /* Not a string, and not a list: as before. */
    test_assert(hasMsg(parseLiteral(rt, def, rawOf("3")).status(), "expected a list"));
  }
  /* Only for a list of pointers: a list of strings takes no bare string. */
  const PropertyDef names = PropertyDef::listProp("names", PropertyDef::stringProp("n"));
  test_assert(!parseLiteral(rt, names, rawOf("\"" + text + "\"")).ok());
  /* And only text: a String value isn't a list. */
  test_assert(coerce(rt, blockListProp("objects"), PropValue::ofString(text.c_str()))
                  .status()
                  .code() == StatusCode::TypeMismatch);
}

int main()
{
  test_defs();
  test_invocation();
  test_run();
  test_members();
  test_block_lists();
  test_id_text();
  return test_end();
}
