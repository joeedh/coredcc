/* The input `objects` of the commands that take several objects: it must do what the same
 * objects do when they are selected. */
#include "command_doc.h"

#include "coredcc/api/ref_text.h"

test_init;

using namespace scene_test;

namespace {

PropValue text(const std::string &s)
{
  return PropValue::ofString(s.c_str());
}

/* `items`, with `last` behind them. */
PropValue with(const PropValue &items, PropValue last)
{
  Vector<PropValue> all;
  for (size_t i = 0; i < items.listSize(); i++) {
    all.append(items.listItem(i));
  }
  all.append(std::move(last));
  return PropValue::ofList(std::move(all));
}

PropValue refTo(const BlockId &id)
{
  StableRef ref;
  ref.owner = OwnerKey::ofBlock(id);
  return PropValue::ofPointer(ref);
}

std::string names(CommandDoc &d, const Vector<BlockHandle> &handles)
{
  std::string s;
  for (BlockHandle h : handles) {
    s += d.lib->get(h)->name().c_str();
  }
  return s;
}

std::string selected(CommandDoc &d)
{
  return names(d, d.sc().selected(*d.lib));
}

struct Case {
  const char *command;
  std::vector<std::pair<const char *, PropValue>> inputs;
};

/* Objects a, b (under a), c (under b), e, f, with a selection that is none of those
 * named. */
struct Five : CommandDoc {
  BlockHandle a, b, c, e, f;
  Five()
  {
    a = object("a", 1);
    b = object("b", 2);
    c = object("c", 3);
    e = object("e", 4);
    f = object("f", 5);
    setParent(b, a);
    setParent(c, b);
    select({f});
  }
  Result<PropertyBag> runCase(const Case &k, const PropValue *objects)
  {
    const CommandDef *def = rt.ext<CommandRegistry>().find(k.command);
    PropertyBag bag = def->newInputs();
    for (const auto &[name, value] : k.inputs) {
      must(bag.set(name, value));
    }
    if (objects) {
      must(bag.set("objects", *objects));
    }
    return ex->run(*ctx, *def, std::move(bag));
  }
};

std::vector<Case> cases()
{
  return {
      {kUnlinkSceneCommand, {}},
      {kSetObjectParentCommand, {}},
      {kSetObjectParentCommand, {{"keepWorld", PropValue::ofBool(false)}}},
      {kSetObjectTransformTypeCommand, {{"type", text(kMatrixTransform)}}},
      {kSetObjectRotationModeCommand,
       {{"mode", PropValue::ofEnum(trs::kQuaternionMode)}}},
      {kApplyObjectDeltaCommand, {{"vector", PropValue::ofVec3(1, 2, 3)}}},
      {kDeleteObjectCommand, {}},
      {kDeleteObjectCommand, {{"keepChildrenWorld", PropValue::ofBool(false)}}},
  };
}

void testSameAsSelected()
{
  for (const Case &k : cases()) {
    for (int which = 0; which < 4; which++) {
      Five s, n;
      const auto pick = [which](Five &d) {
        return which == 0   ? std::vector<BlockHandle>{d.c, d.a}
               : which == 1 ? std::vector<BlockHandle>{d.b}
               : which == 2 ? std::vector<BlockHandle>{d.e, d.b, d.c}
                            : std::vector<BlockHandle>{d.a, d.b, d.c, d.e, d.f};
      };
      Vector<BlockId> chosen;
      for (BlockHandle h : pick(s)) {
        chosen.append(s.idOf(h));
      }
      s.sc().setSelection(*s.lib, s.scene, chosen);
      Vector<BlockHandle> twice;
      for (int pass = 0; pass < 2; pass++) {
        for (BlockHandle h : pick(n)) {
          twice.append(h);
        }
      }
      const PropValue named = n.refsTo(twice); /* each twice */
      const std::string before = n.describe();
      Result<PropertyBag> x = s.runCase(k, nullptr), y = n.runCase(k, &named);
      test_assert(x.ok() && y.ok());
      if (!x.ok() || !y.ok()) {
        fprintf(
            stderr, "%s: %s %s\n", k.command, x.status().message(), y.status().message());
        continue;
      }
      for (const char *out : {"count", "approximate"}) {
        const PropValue *p = x->get(out), *q = y->get(out);
        test_assert(!p == !q && (!p || p->asInt() == q->asInt()));
      }
      /* The documents differ in their ids only. */
      const std::string after = n.describe();
      for (int i = 0; i < 5; i++) {
        const BlockHandle hs = (&s.a)[i], hn = (&n.a)[i];
        const bool live = s.lib->get(hs)->state() == BlockState::Live;
        test_assert(live == (n.lib->get(hn)->state() == BlockState::Live));
        if (!live) {
          continue;
        }
        test_assert(s.obj(hs).channels == n.obj(hn).channels);
        test_assert(s.obj(hs).transformTypeId() == n.obj(hn).transformTypeId());
        const BlockHandle ps = s.lib->resolveRef(s.obj(hs).parent.cell());
        const BlockHandle pn = n.lib->resolveRef(n.obj(hn).parent.cell());
        test_assert(!ps == !pn &&
                    (!ps || s.lib->get(ps)->name() == n.lib->get(pn)->name()));
      }
      test_assert(names(s, s.sc().objects(*s.lib)) == names(n, n.sc().objects(*n.lib)));
      test_assert(after != before);
      for (int i = 0; i < 2; i++) {
        n.undo();
        test_assert(CommandDoc::liveOnly(n.describe()) == CommandDoc::liveOnly(before));
        n.redo();
        test_assert(CommandDoc::liveOnly(n.describe()) == CommandDoc::liveOnly(after));
      }
    }
  }
}

void testRefusals()
{
  std::vector<Case> all = cases();
  all.push_back({kSelectSceneCommand, {{"mode", PropValue::ofEnum(0)}}});
  all.push_back({kSelectSceneCommand, {{"mode", PropValue::ofEnum(3)}}});
  for (const Case &k : all) {
    Five d;
    const BlockHandle outside = d.loose("outside"), shape = d.shapeBlock("shape", 1.0),
                      gone = d.object("gone");
    const BlockId goneBlock = d.idOf(gone);
    const std::string goneId = formatBlockId(d.rt, goneBlock);
    must(d.lib->markDeleted(gone));
    const PropValue good = d.refsTo({d.a, d.e});
    BlockId unknown = d.idOf(d.a);
    unknown.local.lo ^= 0x5555;
    StableRef prefs;
    prefs.owner = OwnerKey::ofRuntime(7);
    struct Bad {
      PropValue objects;
      StatusCode code;
      std::string message;
    };
    const Bad bad[] = {
        /* An absent item, and a ref that isn't into a block, with their places. */
        {with(good, PropValue()),
         StatusCode::InvalidArgument,
         "objects[2]: no block is given"},
        {with(d.refsTo({d.a}), PropValue::ofPointer(prefs)),
         StatusCode::InvalidArgument,
         "objects[1]: not a block"},
        {with(good, refTo(unknown)),
         StatusCode::NotFound,
         formatBlockId(d.rt, unknown)},
        {with(good, refTo(goneBlock)), StatusCode::NotFound, goneId},
        {d.refsTo({d.a, d.e, outside}),
         StatusCode::FailedPrecondition,
         "'outside': isn't in"},
        {d.refsTo({shape, d.a, d.e}), StatusCode::FailedPrecondition, "'shape': isn't in"},
    };
    for (const Bad &b : bad) {
      const std::string before = d.describe();
      const int steps = d.history->size();
      const Status s = d.runCase(k, &b.objects).status();
      if (!isError(s, b.code, b.message.c_str())) {
        fprintf(stderr,
                "%s(%s): %s\n",
                k.command,
                b.objects.toString().c_str(),
                s.message());
      }
      test_assert(isError(s, b.code, b.message.c_str()));
      test_assert(d.describe() == before && d.history->size() == steps);
    }
    if (strcmp(k.command, kSelectSceneCommand) != 0) {
      const PropValue none = d.refsTo({});
      test_assert(isError(
          d.runCase(k, &none).status(), StatusCode::FailedPrecondition, "objects"));
    }
  }
}

void testSelect()
{
  Five d;
  enum { kSet, kAdd, kRemove, kToggle, kAll, kNone };
  const auto select = [&](int m, const PropValue &objects) {
    d.cycle(kSelectSceneCommand, {{"mode", PropValue::ofEnum(m)}, {"objects", objects}});
    return selected(d);
  };
  test_assert(select(kSet, d.refsTo({d.e, d.a, d.e})) == "ea");
  test_assert(select(kAdd, d.refsTo({d.f, d.a, d.c})) == "eafc");
  test_assert(select(kRemove, d.refsTo({d.f, d.b, d.e})) == "ac");
  test_assert(select(kToggle, d.refsTo({d.c, d.b, d.c})) == "ab");
  test_assert(select(kAdd, d.refsTo({})) == "ab" && select(kSet, d.refsTo({})).empty());
  /* ALL and NONE don't read it. */
  const PropValue absent = with(d.refsTo({}), PropValue());
  test_assert(select(kAll, absent) == "abcef" && select(kNone, absent).empty());

  d.obj(d.b).flags = ObjectFlags::Unselectable;
  test_assert(select(kSet, d.refsTo({d.a, d.b})) == "a");
  const PropertyBag selectOut = d.ok(kSelectSceneCommand,
                                     {{"mode", PropValue::ofEnum(kSet)},
                                      {"objects", d.refsTo({d.b, d.a, d.b, d.c})}});
  test_assert(selectOut.get("skipped")->asInt() == 1);
  test_assert(select(kRemove, d.refsTo({d.a, d.b, d.c})).empty());
  test_assert(isError(d.fails(kSelectSceneCommand,
                              {{"object", d.ptr(d.a)}, {"objects", d.refsTo({d.a})}}),
                      StatusCode::InvalidArgument,
                      "both"));
}

/* What the gesture command gets at its start, and parents named in the same list. */
void testOthers()
{
  Five d;
  const CommandDef *def = d.rt.ext<CommandRegistry>().find(kDragObjectDeltaCommand);
  PropertyBag in = def->newInputs();
  must(in.set("objects", d.refsTo({d.e, d.a})));
  must(d.ex->beginInteractive(*d.ctx, *def, std::move(in)));
  TransformDelta delta;
  delta.basis = quatd(0, 0, 0, 1);
  delta.vector = double3(10, 0, 0);
  must(d.ex->interactiveCommand()->as<ApplyDelta>()->update(*d.ctx, delta));
  must(d.ex->commit(*d.ctx));
  d.evaluate();
  test_assert(d.isAt(d.a, 11) && d.isAt(d.e, 14) && d.isAt(d.f, 5));
  d.undo();
  d.evaluate();
  test_assert(d.isAt(d.a, 1) && d.isAt(d.e, 4));

  test_assert(
      isError(d.fails(kSetObjectParentCommand,
                      {{"parent", d.ptr(d.c)}, {"objects", d.refsTo({d.e, d.a})}}),
              StatusCode::FailedPrecondition,
              "'c': is below one of the objects"));
  d.cycle(kSetObjectParentCommand,
          {{"parent", d.ptr(d.c)}, {"objects", d.refsTo({d.e})}});
  test_assert(d.lib->resolveRef(d.obj(d.e).parent.cell()) == d.c && selected(d) == "f");

  /* As an invocation's text: a list of references. */
  const std::string f = formatBlockId(d.rt, d.idOf(d.f));
  const std::string ref = formatRef(d.rt, d.refsTo({d.f}).listItem(0).asPointer());
  must(invoke(*d.ctx, "core.object.applyDelta(vector=(0, 0, 7) objects=[\"" + ref + "\"])")
           .status());
  d.evaluate();
  test_assert(d.isAt(d.f, 5, 0, 7) && d.isAt(d.a, 1));
  /* The next one is about the selection again, though it gets the vector. */
  d.select({d.a});
  must(invoke(*d.ctx, "core.object.applyDelta").status());
  d.evaluate();
  test_assert(d.isAt(d.f, 5, 0, 7) && d.isAt(d.a, 1, 0, 7));
  /* And the ids as text, which `objects` was before it was a list: read for one release
   * (the A2 plan, section 3.10). What isn't ids is refused, with the input's name. */
  must(invoke(*d.ctx, "core.object.applyDelta(vector=(0, 0, 1) objects=\"" + f + "\")")
           .status());
  d.evaluate();
  test_assert(d.isAt(d.f, 5, 0, 8));
  for (const std::string &bad : {std::string("nonsense"), f + ",", f + ";;" + f}) {
    const Status s =
        invoke(*d.ctx, "core.object.applyDelta(vector=(0, 0, 1) objects=\"" + bad + "\")")
            .status();
    test_assert(isError(s, StatusCode::InvalidArgument, "objects: expected a list"));
  }
  must(invoke(*d.ctx, "core.scene.select(mode=SET objects=\"\")").status());
  test_assert(selected(d).empty());
}

/* The parent a record names, before or after, stays while the record does, though nothing
 * else holds it: the next purge would otherwise free it, and the undo or the redo would
 * write a parent that doesn't exist. */
void testPurgeKeepsParent()
{
  const auto leaveScene = [](CommandDoc &d, BlockHandle h) {
    must(d.sc().remove(*d.lib, d.scene, d.idOf(h)).status());
  };
  const auto parentOf = [](CommandDoc &d, BlockHandle h) {
    return d.lib->resolveRef(d.obj(h).parent.cell());
  };
  for (const bool redo : {false, true}) {
    CommandDoc d;
    const BlockHandle p = d.object("p"), c = d.object("c");
    const BlockId id = d.idOf(p);
    /* Undo needs the parent it had; redo the one it gets. */
    if (!redo) {
      d.setParent(c, p);
    }
    d.ok(kSetObjectParentCommand,
         {{"parent", redo ? d.ptr(p) : PropValue()}, {"objects", d.refsTo({c})}});
    if (redo) {
      d.undo();
    }
    test_assert(!parentOf(d, c));
    leaveScene(d, p);
    test_assert(d.lib->collect().ok() && d.lib->find(id));
    must(redo ? d.ex->redo(*d.ctx) : d.ex->undo(*d.ctx));
    test_assert(d.lib->find(id) && parentOf(d, c) == d.lib->find(id));
    /* And no longer. */
    d.setParent(c, BlockHandle());
    d.history->clear();
    test_assert(d.lib->collect().ok() && !d.lib->find(id));
  }
  /* The same with nothing done outside the history: the unlink held the parent, until
   * the budget dropped it. */
  CommandDoc d;
  const BlockHandle p = d.object("p"), c = d.object("c");
  const BlockId id = d.idOf(p);
  d.setParent(c, p);
  d.ok(kUnlinkSceneCommand, {{"objects", d.refsTo({p})}});
  d.ok(kSetObjectParentCommand, {{"objects", d.refsTo({c})}});
  d.history->setMemoryBudget(1);
  d.ok(kPurgeBlockCommand);
  test_assert(d.lib->find(id));
}

} // namespace

int main()
{
  testSameAsSelected();
  testRefusals();
  testSelect();
  testOthers();
  testPurgeKeepsParent();
  return test_end();
}
