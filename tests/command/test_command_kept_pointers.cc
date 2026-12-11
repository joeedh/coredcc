/* Pointers that a block keeps inside a list or struct (A2 stage P1b), through the API:
 * the two views, the check of a written pointer's target, undo, and the list commands. */
#include "kept_fixture.h"

test_init;

static void test_registry()
{
  World w;
  ApiRegistry &reg = w.rt.ext<ApiRegistry>();
  ApiStruct bare("KeptBare");
  bare.add(materialsDef(), kept("materials", false));
  Status s = reg.add(std::move(bare)).status();
  test_assert(s.code() == StatusCode::InvalidArgument &&
              hasMsg(s, "'materials' holds pointers in a list or struct: a settable one"));
  ApiStruct both("KeptBoth");
  ValueAccessor two = kept("materials");
  two.save = [](const PointerRef &, Context &) { return ValueAccessor::Stored(); };
  both.add(materialsDef(), std::move(two));
  /* Both: undo uses `save` (A5 U3, for a member that can be unset). */
  test_assert(reg.add(std::move(both)).ok());
  ApiStruct fine("KeptFine");
  fine.add(materialsDef(), kept("materials"));
  test_assert(reg.add(std::move(fine)).ok());
}

static void test_views_and_targets()
{
  PaletteWorld f;
  /* The bag itself takes a pointer typed as a subtype with the Runtime, and not without. */
  const int at = f.data->bag.indexOf("materials");
  test_assert(f.data->refs.setAt(f.data->bag, at, listOf({f.to(f.a)})).code() ==
              StatusCode::TypeMismatch);
  test_assert(f.data->refs.setAt(f.s.w.rt, f.data->bag, at, listOf({f.to(f.a)})).ok() &&
              f.data->refs.cellCount("materials") == 1);
  /* A whole value. A pointer typed as its own struct becomes one of the place's target. */
  const uint64_t epoch = f.lib.epoch();
  test_assert(
      setValue(f.ctx, "materials", listOf({f.to(f.a), PropValue(), f.to(f.b)})).ok());
  test_assert(f.lib.epoch() != epoch && f.lib.usersOf(f.a).size() == 1);
  const PropValue set = f.live("materials");
  test_assert(f.is(set, {f.a, {}, f.b}) && set.listItem(0).tryPointer()->type == kIdBase);
  test_assert(f.data->refs.cellCount("materials") == 2);

  /* What isn't of the target, by its type and by what it resolves to. */
  Status s = setValue(f.ctx, "materials", listOf({f.to(f.a), f.to(f.b, kTool)}));
  test_assert(s.code() == StatusCode::TypeMismatch && hasMsg(s, "materials[1]"));
  StableRef object;
  object.owner = OwnerKey::ofBlock(f.s.w.objectId(0));
  object.type = kIdBase;
  s = setValue(f.ctx, "materials", listOf({f.to(f.a), PropValue::ofPointer(object)}));
  test_assert(s.code() == StatusCode::TypeMismatch &&
              hasMsg(s, "materials[1]: resolve: the target is of another struct type"));
  s = setValue(f.ctx, "materials[2]", PropValue::ofPointer(object));
  test_assert(s.code() == StatusCode::TypeMismatch && hasMsg(s, "materials[2]"));
  /* A ref with no type is taken by the def as it is, and what it leads to is still looked
   * at. */
  object.type = StructId();
  s = setValue(f.ctx, "materials", listOf({f.to(f.a), PropValue::ofPointer(object)}));
  test_assert(s.code() == StatusCode::TypeMismatch &&
              hasMsg(s, "materials[1]: the target is of the wrong struct type"));
  test_assert(f.is(f.stored("materials"), {f.a, {}, f.b}));

  /* A deleted target: absent in the live view, in its place; kept in the stored one. */
  test_assert(f.lib.markDeleted(f.b).ok());
  test_assert(f.is(f.live("materials"), {f.a, {}, {}}));
  test_assert(f.is(f.stored("materials"), {f.a, {}, f.b}));
  test_assert(f.live("materials[2]").isUndefined() && f.is(f.stored("materials[2]"), {f.b}));
  test_assert(f.live("materials.length") == PropValue::ofInt(3));

  /* A new pointer to a block that isn't Live is refused. One the member has already is
   * taken, wherever it is put. */
  test_assert(f.lib.markDeleted(f.c).ok());
  s = setValue(f.ctx, "materials", listOf({f.to(f.b), f.to(f.c)}));
  test_assert(s.code() == StatusCode::NotFound && hasMsg(s, "materials[1]: "));
  test_assert(setValue(f.ctx, "materials", listOf({f.to(f.b), f.to(f.a)})).ok());
  test_assert(f.is(f.stored("materials"), {f.b, f.a}) && f.is(f.live("materials"), {{}, f.a}));
  test_assert(f.lib.restoreFromHistory(f.c).ok());

  /* A write of one item starts from the stored view, so b's link is still there; and it
   * narrows as a whole value does. */
  test_assert(setValue(f.ctx, "materials[1]", f.to(f.c)).ok());
  test_assert(f.is(f.stored("materials"), {f.b, f.c}));
  test_assert(f.stored("materials[1]").tryPointer()->type == kIdBase);
  test_assert(setValue(f.ctx, "materials[1]", f.to(f.c, kTool)).code() ==
              StatusCode::TypeMismatch);
  /* Undefined makes an item absent. */
  test_assert(setValue(f.ctx, "materials[1]", PropValue()).ok());
  test_assert(f.is(f.stored("materials"), {f.b, {}}) &&
              f.data->refs.cellCount("materials") == 1);

  /* setStoredValue takes what setValue refuses: it puts back what was read. */
  test_assert(f.lib.markDeleted(f.a).ok());
  Result<ResolvedPath> rp = resolveForWrite(f.ctx, "materials");
  test_assert(rp.ok() && keepsPointers(*rp));
  test_assert(setValue(f.ctx, *rp, listOf({f.to(f.a)})).code() == StatusCode::NotFound);
  test_assert(setStoredValue(f.ctx, *rp, listOf({f.to(f.a)})).ok());
  test_assert(f.is(f.stored("materials"), {f.a}) && f.is(f.live("materials"), {{}}));
  test_assert(f.lib.restoreFromHistory(f.a).ok() && f.lib.restoreFromHistory(f.b).ok());
  test_assert(f.is(f.live("materials"), {f.a}));
  /* "Already has" is by the target: a ref that was given with no type, and is given again
   * with one once its block is deleted, is the same link. */
  test_assert(setValue(f.ctx, *rp, listOf({f.to(f.b, StructId())})).ok());
  test_assert(f.lib.markDeleted(f.b).ok());
  test_assert(setValue(f.ctx, *rp, listOf({f.to(f.b), f.to(f.a)})).ok());
  test_assert(f.is(f.stored("materials"), {f.b, f.a}));
  test_assert(f.lib.restoreFromHistory(f.b).ok());
  Result<ResolvedPath> plain = resolve(f.s.ctx, "tool.count");
  test_assert(plain.ok() && !keepsPointers(*plain));
}

static void test_structs()
{
  PaletteWorld f;
  litestl::util::Vector<PropValue::Field> link;
  link.append({"target", f.to(f.a)});
  link.append({"weight", PropValue::ofInt(2)});
  test_assert(setValue(f.ctx, "link", PropValue::ofStruct(std::move(link))).ok());
  test_assert(f.is(f.live("link"), {f.a}) && f.is(f.live("link.target"), {f.a}));
  test_assert(setValue(f.ctx, "link.target", f.to(f.b)).ok());
  test_assert(f.lib.markDeleted(f.b).ok());
  /* The field is left out of the live view. A write of another field keeps the link. */
  test_assert(!f.live("link").field("target") && f.is(f.stored("link"), {f.b}));
  test_assert(setValue(f.ctx, "link.weight", PropValue::ofInt(5)).ok());
  test_assert(f.is(f.stored("link"), {f.b}) && *f.stored("link").field("weight") ==
                                                    PropValue::ofInt(5));
  test_assert(f.lib.restoreFromHistory(f.b).ok() && f.is(f.live("link"), {f.b}));

  /* A list of structs: the error names the place, and each row's pointer has a cell. */
  const auto row = [&](const PropValue &to) {
    litestl::util::Vector<PropValue::Field> fields;
    fields.append({"to", to});
    fields.append({"w", PropValue::ofFloat(1)});
    return PropValue::ofStruct(std::move(fields));
  };
  StableRef object;
  object.owner = OwnerKey::ofBlock(f.s.w.objectId(0));
  object.type = kIdBase;
  Status s =
      setValue(f.ctx, "rows", listOf({row(f.to(f.a)), row(PropValue::ofPointer(object))}));
  test_assert(s.code() == StatusCode::TypeMismatch && hasMsg(s, "rows[1].to: "));
  test_assert(setValue(f.ctx, "rows", listOf({row(f.to(f.a)), row(f.to(f.b))})).ok());
  test_assert(f.data->refs.cellCount("rows") == 2 && f.is(f.live("rows[1].to"), {f.b}));
  test_assert(setValue(f.ctx, "rows[0].to", f.to(f.c)).ok() &&
              f.is(f.stored("rows"), {f.c, f.b}));
}

/* A list [a, b] with b deleted: a write of an item and each list command, and their
 * undos, leave b's link where it was. */
static void test_undo()
{
  PaletteWorld f;
  CommandExecutor &ex = f.s.ex;
  test_assert(setValueUndo(f.ctx, "materials", listOf({f.to(f.a), f.to(f.b)})).ok());
  test_assert(f.lib.markDeleted(f.b).ok());

  test_assert(setValueUndo(f.ctx, "materials[0]", f.to(f.c)).ok());
  test_assert(f.is(f.stored("materials"), {f.c, f.b}));
  test_assert(ex.undo(f.ctx).ok() && f.is(f.stored("materials"), {f.a, f.b}));
  test_assert(ex.redo(f.ctx).ok() && f.is(f.stored("materials"), {f.c, f.b}));
  test_assert(ex.undo(f.ctx).ok() && f.is(f.live("materials"), {f.a, {}}));

  const auto run = [&](const char *invocation) { return invoke(f.ctx, invocation).ok(); };
  test_assert(run("core.list.insert(path='materials' index=0)"));
  test_assert(f.is(f.stored("materials"), {{}, f.a, f.b}));
  test_assert(ex.undo(f.ctx).ok() && f.is(f.stored("materials"), {f.a, f.b}));
  test_assert(run("core.list.insert(path='materials' from=1)"));
  test_assert(f.is(f.stored("materials"), {f.a, f.b, f.b}));
  test_assert(ex.undo(f.ctx).ok() && f.is(f.stored("materials"), {f.a, f.b}));
  test_assert(run("core.list.remove(path='materials' index=0)"));
  test_assert(f.is(f.stored("materials"), {f.b}) && f.is(f.live("materials"), {{}}));
  test_assert(ex.undo(f.ctx).ok() && f.is(f.stored("materials"), {f.a, f.b}));
  test_assert(run("core.list.move(path='materials' from=0 to=1)"));
  test_assert(f.is(f.stored("materials"), {f.b, f.a}));
  test_assert(ex.undo(f.ctx).ok() && f.is(f.stored("materials"), {f.a, f.b}));

  /* The delete undone: b is back in the live view, where it was. */
  test_assert(f.lib.restoreFromHistory(f.b).ok() && f.is(f.live("materials"), {f.a, f.b}));
  test_assert(ex.undo(f.ctx).ok() && f.live("materials").listSize() == 0);
  test_assert(ex.redo(f.ctx).ok() && f.is(f.live("materials"), {f.a, f.b}));
}

static void test_fold_and_pins()
{
  PaletteWorld f;
  CommandExecutor &ex = f.s.ex;
  /* Two writes of one gesture are one record, with one pin for each block they name. */
  const uint64_t g = beginGesture(f.s.w.rt);
  test_assert(setValueUndo(f.ctx, "materials", listOf({f.to(f.a), f.to(f.b)}), g).ok());
  test_assert(
      setValueUndo(f.ctx, "materials", listOf({f.to(f.b), f.to(f.a), f.to(f.c)}), g).ok());
  test_assert(f.s.history.size() == 1);
  test_assert(f.pins(f.a) == 1 && f.pins(f.b) == 1 && f.pins(f.c) == 1);
  /* A list that names a block twice pins it once. */
  test_assert(setValueUndo(f.ctx, "materials", listOf({f.to(f.a), f.to(f.a)})).ok());
  test_assert(f.s.history.size() == 2 && f.pins(f.a) == 2 && f.pins(f.b) == 2);

  /* Only the history names b and c now, and it keeps them for the undo. */
  test_assert(f.lib.usersOf(f.b).size() == 0 && *f.lib.collect() >= 0);
  test_assert(f.lib.get(f.b) && f.lib.get(f.c));
  test_assert(ex.undo(f.ctx).ok() && f.is(f.live("materials"), {f.b, f.a, f.c}));
  test_assert(ex.undo(f.ctx).ok() && f.live("materials").listSize() == 0);
  test_assert(ex.redo(f.ctx).ok() && ex.redo(f.ctx).ok());
  test_assert(f.is(f.live("materials"), {f.a, f.a}));
}

static void test_interactive()
{
  PaletteWorld f;
  test_assert(setValue(f.ctx, "materials", listOf({f.to(f.a)})).ok());
  /* Drag reads the tool, so it runs in the scene's Context; the write is the palette's. */
  test_assert(f.s.ex.beginInteractive(f.s.ctx, *f.s.drag, f.s.drag->newInputs()).ok());
  /* It has no writeInteractive slot, so nothing would record the write. */
  Status s = writeInteractive(f.ctx, "materials", listOf({f.to(f.b)}));
  test_assert(s.code() == StatusCode::Unsupported && hasMsg(s, "keeps pointers"));
  test_assert(writeInteractive(f.ctx, "materials[0]", f.to(f.b)).code() ==
              StatusCode::Unsupported);
  test_assert(f.is(f.live("materials"), {f.a}));
  test_assert(f.s.ex.cancel(f.s.ctx).ok());
}

int main()
{
  test_registry();
  test_views_and_targets();
  test_structs();
  test_undo();
  test_fold_and_pins();
  test_interactive();
  return test_end();
}
