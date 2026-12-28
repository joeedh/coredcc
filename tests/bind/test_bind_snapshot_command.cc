/* Script commands defined with snapshotUndo: coredcc undoes the blocks that their exec
 * names with willChange, and their own undo and redo run after it
 * (retired plan 2026-12-02-block-snapshot-undo §11, stage S4). */
#include "../scene/command_doc.h"
#include "fake_host.h"

#include "coredcc/bind/facades.h"
#include "coredcc/bind/foreign_command.h"
#include "coredcc/bind/run_facades.h"
#include "coredcc/command/snapshot_audit.h"

#include <functional>
#include <new>
#include <string>

using namespace scene_test;
namespace sc = coredcc::script;
using Scripts = fakehost::Host;
using fakehost::Obj;
using litestl::util::string;

test_init;

namespace {

constexpr const char *kCore = "canRun exec undo byteSize discard";
constexpr const char *kAX = "scene.objects[\"a\"].transform.location[0]";
constexpr const char *kBX = "scene.objects[\"b\"].transform.location[0]";

using Slot = std::function<Status(Context &)>;

/* A script's class: what each slot does, and how often it ran. A slot that fails throws,
 * as a script does: the error is the call's. */
struct Script {
  Slot exec, undo, redo, checkUndo, checkRedo, finish;
  int made = 0, undos = 0, redos = 0, discards = 0, writes = 0;
  std::string slots = kCore;
  uint32_t flags = 0;
  bool snapshot = true;
  bool folds = false;

  static bool call(const Slot &f, void **args, string *err)
  {
    Status s = f ? f(*static_cast<Context *>(args[0])) : Status();
    if (!s.ok()) {
      *err = s.message();
    }
    return s.ok();
  }
  static fakehost::Fn status(const Slot &f)
  {
    return [&f](void **args, void *ret, string *err) {
      if (!call(f, args, err)) {
        return false;
      }
      new (ret) Status();
      return true;
    };
  }
  Obj instance()
  {
    Obj o;
    o.methods["canRun"] = [](void **, void *ret, string *) {
      new (ret) Status();
      return true;
    };
    o.methods["exec"] = status(exec);
    o.methods["undo"] = [this](void **args, void *, string *err) {
      undos++;
      return call(undo, args, err);
    };
    o.methods["redo"] = [this](void **args, void *ret, string *err) {
      redos++;
      return status(redo)(args, ret, err);
    };
    o.methods["checkUndo"] = status(checkUndo);
    o.methods["checkRedo"] = status(checkRedo);
    o.methods["finishInteractive"] = status(finish);
    o.methods["writeInteractive"] = [this](void **args, void *ret, string *) {
      writes++;
      new (ret) Status(sc::writeValue(*static_cast<Context *>(args[0]),
                                      *static_cast<const string *>(args[1]),
                                      *static_cast<const PropValue *>(args[2])));
      return true;
    };
    o.methods["byteSize"] = [](void **, void *ret, string *) {
      *static_cast<uint64_t *>(ret) = 16;
      return true;
    };
    o.methods["discard"] = [this](void **, void *, string *) {
      discards++;
      return true;
    };
    return o;
  }
};

/* A scene with objects a and b at x = 1 and 2, and script commands. */
struct ScriptDoc : CommandDoc {
  Scripts &host;
  BlockHandle a, b;
  explicit ScriptDoc(Scripts &h) : host(h)
  {
    a = blockOut(ok("core.object.new", {{"name", PropValue::ofString("a")}}), "object");
    b = blockOut(ok("core.object.new", {{"name", PropValue::ofString("b")}}), "object");
    must(write(*ctx, kAX, 1));
    must(write(*ctx, kBX, 2));
    history->clear();
    rt.ext<SnapshotAudit>().setEnabled(true);
  }
  static Status write(Context &c, const char *path, double v)
  {
    return sc::writeValue(c, path, sc::makeFloat(v));
  }
  double at(const char *path)
  {
    return *sc::getValue(*ctx, path).value.tryFloat();
  }
  Status add(const char *id, Script &k)
  {
    CommandDef *def = sc::newCommandDef(id);
    must(sc::commandDefFlags(*def, k.flags));
    must(sc::commandDefSnapshotUndo(*def, k.snapshot));
    must(sc::commandDefFolds(*def, k.folds));
    Obj factory;
    factory.methods["make"] = [this, &k](void **, void *ret, string *) {
      k.made++;
      *static_cast<uint32_t *>(ret) = host.add(k.instance());
      return true;
    };
    Status s = sc::registerForeignCommand(
        *ctx, *def, host.add(std::move(factory)), k.slots.c_str());
    litestl::alloc::Delete(def);
    return s;
  }
  Status invoke(const char *id)
  {
    return sc::invoke(*ctx, id).status;
  }
  int64_t newGesture()
  {
    return sc::beginGesture(*ctx).value;
  }
  /** Runs `id` under gesture `g`; 0 for none. */
  Status runIn(const char *id, int64_t g)
  {
    sc::RunInputs in = sc::newRunInputs();
    if (g != 0) {
      must(sc::runInputsGesture(in, g));
    }
    return sc::runAt(*ctx, "", id, in, false).status;
  }
  int steps()
  {
    return history->size();
  }
  int findings()
  {
    return rt.ext<SnapshotAudit>().findings();
  }
};

Slot moveA(double v)
{
  return [v](Context &c) {
    CDCC_TRY(sc::willChange(c, kAX));
    return ScriptDoc::write(c, kAX, v);
  };
}

/* Adds `by` to the x of `path`, which it names first. */
Status nudge(Context &c, const char *path, double by)
{
  CDCC_TRY(sc::willChange(c, path));
  return ScriptDoc::write(c, path, *sc::getValue(c, path).value.tryFloat() + by);
}
Slot nudger(const char *path, double by)
{
  return [path, by](Context &c) { return nudge(c, path, by); };
}

/* No undo code: the blocks go back, and forward again without another exec. */
void testPlain()
{
  Scripts host;
  Script k;
  {
    ScriptDoc d(host);
    int execs = 0;
    k.exec = [&](Context &c) {
      execs++;
      CDCC_TRY(sc::willChange(c, "scene.objects[\"a\"]")); /* the object itself */
      CDCC_TRY(sc::willChange(c, kBX));
      CDCC_TRY(ScriptDoc::write(c, kAX, 10));
      return ScriptDoc::write(c, kBX, 20);
    };
    must(d.add("js.move", k));
    must(d.invoke("js.move"));
    test_assert(d.at(kAX) == 10 && d.at(kBX) == 20 && d.history->size() == 1);
    test_assert(d.history->head()->byteSize() > 16);
    for (int i = 0; i < 2; i++) {
      must(d.ex->undo(*d.ctx));
      test_assert(d.at(kAX) == 1 && d.at(kBX) == 2);
      must(d.ex->redo(*d.ctx));
      test_assert(d.at(kAX) == 10 && d.at(kBX) == 20);
    }
    test_assert(execs == 1 && k.undos == 2 && k.redos == 0 && d.findings() == 0);
    must(d.history->validate());
  }
  test_assert(k.discards == k.made && host.allReleasedOnce());
}

/* The script's own undo and redo see the blocks restored. A throw puts them back, and the
 * step can be undone (or redone) later. */
void testOwnUndo()
{
  Scripts host;
  Script k;
  k.slots = std::string(kCore) + " redo";
  ScriptDoc d(host);
  double seen = 0;
  bool fail = false;
  k.exec = moveA(10);
  k.undo = k.redo = [&](Context &) {
    seen = d.at(kAX);
    return fail ? Status::error(StatusCode::Internal, "thrown") : Status();
  };
  must(d.add("js.move", k));
  must(d.invoke("js.move"));
  fail = true;
  test_assert(isError(d.ex->undo(*d.ctx), StatusCode::Internal, "thrown"));
  test_assert(seen == 1 && d.at(kAX) == 10 && d.history->canUndo());
  fail = false;
  must(d.ex->undo(*d.ctx));
  test_assert(d.at(kAX) == 1);
  fail = true;
  test_assert(isError(d.ex->redo(*d.ctx), StatusCode::Internal, "thrown"));
  test_assert(seen == 10 && d.at(kAX) == 1 && d.history->canRedo());
  fail = false;
  must(d.ex->redo(*d.ctx));
  test_assert(d.at(kAX) == 10);
}

/* Its checks come after the snapshot's, and their answer is the command's. */
void testChecks()
{
  Scripts host;
  Script k;
  k.slots = std::string(kCore) + " checkUndo checkRedo";
  ScriptDoc d(host);
  k.exec = moveA(10);
  must(d.add("js.move", k));
  must(d.invoke("js.move"));
  k.checkUndo = k.checkRedo = [](Context &) {
    return Status::error(StatusCode::Internal, "not now");
  };
  test_assert(isError(d.ex->undo(*d.ctx), StatusCode::Internal, "not now"));
  test_assert(d.at(kAX) == 10 && k.undos == 0);
  k.checkUndo = {};
  must(d.ex->undo(*d.ctx));
  test_assert(isError(d.ex->redo(*d.ctx), StatusCode::Internal, "not now"));
  test_assert(d.at(kAX) == 1);
}

/* An exec that fails leaves no change, also after a sub-command. */
void testExecFails()
{
  Scripts host;
  Script k;
  {
    ScriptDoc d(host);
    k.exec = [&](Context &c) {
      CDCC_TRY(moveA(10)(c));
      CDCC_TRY(sc::setValue(c, kAX, sc::makeFloat(11)));
      CDCC_TRY(sc::setValue(c, kBX, sc::makeFloat(12)));
      return Status::error(StatusCode::Internal, "thrown");
    };
    must(d.add("js.move", k));
    test_assert(isError(d.invoke("js.move"), StatusCode::Internal, "thrown"));
    test_assert(d.at(kAX) == 1 && d.at(kBX) == 2 && d.history->size() == 0);
    test_assert(!d.rt.hasStickyError() && k.undos == 0 && k.discards == 1);
  }
  test_assert(host.allReleasedOnce());
}

/* Sub-commands undo themselves: a block only they change needs no willChange, and one
 * that both change goes back through all of its values. */
void testSubCommands()
{
  Scripts host;
  Script k;
  ScriptDoc d(host);
  k.exec = [&](Context &c) {
    CDCC_TRY(moveA(10)(c));
    CDCC_TRY(sc::setValue(c, kAX, sc::makeFloat(1)));
    CDCC_TRY(sc::setValue(c, kBX, sc::makeFloat(12)));
    Status late = sc::willChange(c, kBX);
    test_assert(
        isError(late, StatusCode::FailedPrecondition, "before running sub-commands"));
    return Status();
  };
  must(d.add("js.move", k));
  must(d.invoke("js.move"));
  test_assert(d.at(kAX) == 1 && d.at(kBX) == 12 && d.findings() == 0);
  must(d.ex->undo(*d.ctx));
  test_assert(d.at(kAX) == 1 && d.at(kBX) == 2);
  must(d.ex->redo(*d.ctx));
  test_assert(d.at(kAX) == 1 && d.at(kBX) == 12);
}

/* willChange where it isn't allowed, and for what it can't restore. */
void testWhere()
{
  Scripts host;
  Script k, plain, nested;
  ScriptDoc d(host);
  plain.snapshot = false;
  plain.exec = [](Context &c) { return sc::willChange(c, kAX); };
  must(d.add("js.plain", plain));
  const char *only = "only from the exec of a command defined with snapshotUndo";
  test_assert(isError(d.invoke("js.plain"), StatusCode::Internal, only));
  test_assert(isError(sc::willChange(*d.ctx, kAX), StatusCode::FailedPrecondition, only));
  /* Run from a snapshot command: not into its parent's. */
  nested.exec = [](Context &c) { return sc::invoke(c, "js.plain").status; };
  must(d.add("js.nested", nested));
  test_assert(isError(d.invoke("js.nested"), StatusCode::Internal, only));

  Status pointer, missing, inUndo;
  k.exec = [&](Context &c) {
    pointer = sc::willChange(c, "scene"); /* the root's member */
    missing = sc::willChange(c, "scene.objects[\"none\"]");
    return sc::willChange(c, "scene.name");
  };
  k.undo = [&](Context &c) {
    inUndo = sc::willChange(c, kAX);
    return Status();
  };
  must(d.add("js.move", k));
  must(d.invoke("js.move"));
  test_assert(isError(pointer, StatusCode::InvalidArgument, "'scene.<member>'"));
  test_assert(missing.code() == StatusCode::NotFound);
  must(d.ex->undo(*d.ctx));
  test_assert(inUndo.code() == StatusCode::Busy);
}

/* The audit judges these commands also when they name nothing. */
void testAudit()
{
  Scripts host;
  Script k;
  ScriptDoc d(host);
  d.rt.setWarningHandler([](std::string_view) {});
  k.exec = [](Context &c) { return ScriptDoc::write(c, kAX, 10); };
  must(d.add("js.move", k));
  must(d.invoke("js.move"));
  test_assert(d.findings() == 1);
}

/* A drag: no undo, redo or finish code. Written raw, or through writeInteractive. */
void testInteractive()
{
  for (const bool writes : {false, true}) {
    Scripts host;
    Script k;
    k.flags = uint32_t(CommandFlags::Interactive);
    if (writes) {
      k.slots += " writeInteractive";
    }
    ScriptDoc d(host);
    k.exec = [](Context &c) { return sc::willChange(c, kAX); };
    must(d.add("js.drag", k));
    const auto drag = [&](double v) {
      must(sc::beginInteractiveAt(*d.ctx, "", "js.drag", sc::RunInputs(), false));
      must(sc::writeInteractive(*d.ctx, kAX, sc::makeFloat(v)));
    };
    drag(5);
    must(sc::cancelInteractive(*d.ctx));
    test_assert(d.at(kAX) == 1 && d.history->size() == 0);
    drag(6);
    must(sc::commitInteractive(*d.ctx));
    test_assert(d.at(kAX) == 6 && k.writes == (writes ? 2 : 0));
    must(d.ex->undo(*d.ctx));
    test_assert(d.at(kAX) == 1);
    must(d.ex->redo(*d.ctx));
    test_assert(d.at(kAX) == 6);
  }
  /* A finishInteractive that fails cancels the drag. */
  Scripts host;
  Script k;
  k.flags = uint32_t(CommandFlags::Interactive);
  k.slots += " finishInteractive";
  ScriptDoc d(host);
  k.exec = moveA(5);
  k.finish = [](Context &) { return Status::error(StatusCode::Internal, "thrown"); };
  must(d.add("js.drag", k));
  must(sc::beginInteractiveAt(*d.ctx, "", "js.drag", sc::RunInputs(), false));
  test_assert(isError(sc::commitInteractive(*d.ctx), StatusCode::Internal, "thrown"));
  test_assert(d.at(kAX) == 1 && d.history->size() == 0);
}

/* Refused registrations leave nothing of the command, and the next one works. */
void testRegistration()
{
  Scripts host;
  Script k;
  {
    ScriptDoc d(host);
    k.exec = moveA(10);
    must(d.add("js.one", k));
    const int tables = d.rt.ifaces().tableCount();
    test_assert(!d.add("js.one", k).ok()); /* taken */
    k.slots += " foldKey foldFrom";
    test_assert(isError(d.add("js.two", k), StatusCode::Unsupported, "`folds`"));
    k.slots = "canRun exec"; /* required slots are missing */
    test_assert(!d.add("js.two", k).ok());
    test_assert(d.rt.ifaces().tableCount() == tables);
    k.slots = kCore;
    must(d.add("js.two", k));
    must(d.invoke("js.two"));
    must(d.rt.ext<CommandRegistry>().validate());
  }
  test_assert(host.allReleasedOnce());
}

/* ---- folds (docs/plans/2026-12-17-script-command-folding.md) ---- */

/* Ten runs of one gesture are one step: undone to the first run's value, redone to the
 * last one's without exec. Both wrapper types fold. */
void testFoldSteps()
{
  for (const bool writes : {false, true}) {
    Scripts host;
    Script k;
    k.folds = true;
    if (writes) {
      k.slots += " writeInteractive"; /* the other wrapper type */
    }
    {
      ScriptDoc d(host);
      int execs = 0;
      k.exec = [&](Context &c) {
        execs++;
        return nudge(c, kAX, 1);
      };
      must(d.add("js.nudge", k));
      const int64_t g = d.newGesture();
      for (int i = 0; i < 10; i++) {
        must(d.runIn("js.nudge", g));
      }
      test_assert(d.at(kAX) == 11 && d.steps() == 1 && execs == 10);
      for (int i = 0; i < 2; i++) {
        must(d.ex->undo(*d.ctx));
        test_assert(d.at(kAX) == 1);
        must(d.ex->redo(*d.ctx));
        test_assert(d.at(kAX) == 11);
      }
      test_assert(execs == 10 && k.redos == 0 && d.findings() == 0);
      must(d.history->validate());
    }
    test_assert(k.discards == k.made && k.made == 10 && host.allReleasedOnce());
  }
}

/* Another gesture, none, another command of the gesture, and the same command without
 * folds: steps of their own. */
void testFoldSeparate()
{
  Scripts host;
  Script k, other, plain;
  k.folds = other.folds = true;
  k.exec = other.exec = plain.exec = nudger(kAX, 1);
  ScriptDoc d(host);
  must(d.add("js.nudge", k));
  must(d.add("js.other", other)); /* folds, and changes the same block */
  must(d.add("js.plain", plain));
  const int64_t g = d.newGesture(), g2 = d.newGesture();
  must(d.runIn("js.nudge", g));
  must(d.runIn("js.nudge", g));
  test_assert(d.steps() == 1);
  must(d.runIn("js.other", g));
  test_assert(d.steps() == 2);
  must(d.runIn("js.nudge", g));
  must(d.runIn("js.nudge", g2));
  test_assert(d.steps() == 4);
  must(d.runIn("js.nudge", 0));
  must(d.runIn("js.nudge", 0));
  test_assert(d.steps() == 6);
  must(d.runIn("js.plain", g));
  must(d.runIn("js.plain", g));
  test_assert(d.steps() == 8 && d.at(kAX) == 10);
  for (const double x : {9, 8, 7, 6, 5, 4, 3, 1}) {
    must(d.ex->undo(*d.ctx));
    test_assert(d.at(kAX) == x);
  }
}

/* A second block in the later run only, and runs that changed nothing, before or after
 * one that did. */
void testFoldBlocks()
{
  Scripts host;
  Script k;
  k.folds = true;
  int mode = 0; /* 0: a; 1: a and b; 2: a, unchanged */
  k.exec = [&](Context &c) {
    if (mode == 2) {
      CDCC_TRY(sc::willChange(c, kAX));
      return ScriptDoc::write(c, kAX, *sc::getValue(c, kAX).value.tryFloat());
    }
    CDCC_TRY(nudge(c, kAX, 1));
    return mode == 1 ? nudge(c, kBX, 1) : Status();
  };
  ScriptDoc d(host);
  must(d.add("js.nudge", k));
  const int64_t g = d.newGesture();
  for (const int m : {0, 1, 2}) {
    mode = m;
    must(d.runIn("js.nudge", g));
  }
  test_assert(d.steps() == 1 && d.at(kAX) == 3 && d.at(kBX) == 3);
  must(d.ex->undo(*d.ctx));
  test_assert(d.at(kAX) == 1 && d.at(kBX) == 2);
  must(d.ex->redo(*d.ctx));
  test_assert(d.at(kAX) == 3 && d.at(kBX) == 3);
  /* Nothing changed, then a change. */
  const int64_t g2 = d.newGesture();
  for (const int m : {2, 0}) {
    mode = m;
    must(d.runIn("js.nudge", g2));
  }
  test_assert(d.steps() == 2 && d.at(kAX) == 4);
  must(d.ex->undo(*d.ctx));
  test_assert(d.at(kAX) == 3);
  must(d.ex->redo(*d.ctx));
  test_assert(d.at(kAX) == 4 && d.findings() == 0);
  must(d.history->validate());
}

/* What refuses the fold leaves two whole steps: a write outside the history, an
 * attachment given between the runs, a sub-command, and a detach that only
 * BlockSnapshot::foldFrom sees. */
void testFoldRefused()
{
  Scripts host;
  Script k;
  k.folds = true;
  int mode = 0; /* 0: nudge a; 1: and a sub-command; 2: and detach a's custom properties */
  void *detached = nullptr;
  ScriptDoc d(host);
  k.exec = [&](Context &c) {
    CDCC_TRY(nudge(c, kAX, 1));
    if (mode == 1) {
      return sc::setValue(c, kBX, sc::makeFloat(7));
    }
    if (mode != 2) {
      return Status();
    }
    Result<void *> gone = d.lib->detach(d.a, TypeId::of(kCustomPropertiesType));
    detached = gone.ok() ? *gone : nullptr;
    return gone.status();
  };
  must(d.add("js.nudge", k));
  /* `undos`: an attachment that changed outside the history stops an undo there. */
  const auto twoSteps = [&](const std::function<void()> &between, int second, int undos) {
    d.history->clear();
    const double x = d.at(kAX);
    const int64_t g = d.newGesture();
    mode = 0;
    must(d.runIn("js.nudge", g));
    between();
    const double outside = d.at(kAX);
    mode = second;
    must(d.runIn("js.nudge", g));
    test_assert(d.steps() == 2 && d.at(kAX) == outside + 1);
    for (int i = 0; i < undos; i++) {
      must(d.ex->undo(*d.ctx));
      test_assert(d.at(kAX) == (i == 0 ? outside : x));
    }
  };
  twoSteps([&] { must(ScriptDoc::write(*d.ctx, kAX, 50)); }, 0, 2);
  twoSteps(
      [&] { must(CustomProperties::add(*d.lib, d.a, PropertyDef::floatProp("p"))); }, 0, 1);
  twoSteps([] {}, 1, 2);
  test_assert(d.at(kBX) == 2);
  test_assert(CustomProperties::propertyCount(*d.lib, d.a) == 1);
  twoSteps([] {}, 2, 0); /* undo can't give the block its attachment back */
  test_assert(detached != nullptr);
  must(d.lib->attach(d.a, TypeId::of(kCustomPropertiesType), detached));
}

/* After an undo and a redo the next run is a new step; a group's level starts one too,
 * but its end doesn't, and a group of one folds into the history's head. cancelGesture
 * takes back a folded step. */
void testFoldHistory()
{
  Scripts host;
  Script k;
  k.folds = true;
  k.exec = nudger(kAX, 1);
  ScriptDoc d(host);
  must(d.add("js.nudge", k));
  const int64_t g = d.newGesture();
  must(d.runIn("js.nudge", g));
  must(d.ex->undo(*d.ctx));
  must(d.ex->redo(*d.ctx));
  must(d.runIn("js.nudge", g));
  test_assert(d.steps() == 2 && d.at(kAX) == 3);

  d.history->clear();
  const int64_t g2 = d.newGesture();
  must(d.runIn("js.nudge", g2));
  must(d.ex->beginGroup(*d.ctx, "one"));
  must(d.runIn("js.nudge", g2));
  must(d.ex->endGroup(*d.ctx));
  test_assert(d.steps() == 1 && d.at(kAX) == 5);
  must(d.ex->beginGroup(*d.ctx, "outer"));
  must(d.runIn("js.nudge", g2));
  must(d.ex->beginGroup(*d.ctx, "inner"));
  must(d.runIn("js.nudge", g2));
  test_assert(d.ex->openGroup()->subCount() == 2);
  must(d.ex->endGroup(*d.ctx));
  must(d.runIn("js.nudge", g2));
  test_assert(d.ex->openGroup()->subCount() == 2);
  must(d.ex->endGroup(*d.ctx));
  test_assert(d.steps() == 2 && d.at(kAX) == 8);
  must(d.ex->undo(*d.ctx));
  test_assert(d.at(kAX) == 5);
  must(d.ex->redo(*d.ctx));
  test_assert(d.at(kAX) == 8);

  const int64_t g3 = d.newGesture();
  for (int i = 0; i < 3; i++) {
    must(d.runIn("js.nudge", g3));
  }
  test_assert(d.steps() == 3 && d.at(kAX) == 11);
  must(sc::cancelGesture(*d.ctx, g3));
  test_assert(d.steps() == 2 && d.at(kAX) == 8 && !d.history->canRedo());
  must(d.history->validate());
}

/* Many folds keep the memory flat; a fold that grows the step evicts an older one. */
void testFoldMemory()
{
  Scripts host;
  Script k, onB;
  {
    ScriptDoc d(host);
    k.folds = true;
    bool both = false;
    k.exec = [&](Context &c) {
      CDCC_TRY(nudge(c, kAX, 1));
      return both ? nudge(c, kBX, 1) : Status();
    };
    onB.exec = nudger(kBX, 1);
    must(d.add("js.nudge", k));
    must(d.add("js.onB", onB));
    const int64_t g = d.newGesture();
    for (int i = 0; i < 10; i++) {
      must(d.runIn("js.nudge", g));
    }
    const uint64_t ten = d.history->memoryUsed();
    for (int i = 0; i < 1000; i++) {
      must(d.runIn("js.nudge", g));
    }
    test_assert(d.steps() == 1 && d.at(kAX) == 1011);
    test_assert(d.history->memoryUsed() <= ten + 256);
    must(d.history->validate());

    d.history->clear();
    must(d.runIn("js.onB", 0));
    const int64_t g2 = d.newGesture();
    must(d.runIn("js.nudge", g2));
    test_assert(d.steps() == 2);
    d.history->setMemoryBudget(d.history->memoryUsed());
    both = true;
    must(d.runIn("js.nudge", g2));
    test_assert(d.steps() == 1 && d.at(kAX) == 1013 && d.at(kBX) == 4);
    must(d.ex->undo(*d.ctx));
    test_assert(d.at(kAX) == 1011 && d.at(kBX) == 3 && !d.history->canUndo());
    must(d.history->validate());
  }
  test_assert(k.discards == k.made && onB.discards == onB.made && host.allReleasedOnce());
}

/* What can't fold is refused when it is registered. */
void testFoldRegistration()
{
  Scripts host;
  ScriptDoc d(host);
  const int tables = d.rt.ifaces().tableCount();
  const auto refused = [&](Script &k, const char *why) {
    k.folds = true;
    k.exec = moveA(10);
    return isError(d.add("js.fold", k), StatusCode::InvalidArgument, why);
  };
  Script plain, noUndo, barrier, drag;
  plain.snapshot = false;
  test_assert(refused(plain, "needs `snapshotUndo`"));
  noUndo.flags = uint32_t(CommandFlags::NoUndo);
  test_assert(refused(noUndo, "NoUndo"));
  barrier.flags = uint32_t(CommandFlags::UndoBarrier);
  test_assert(refused(barrier, "UndoBarrier"));
  drag.flags = uint32_t(CommandFlags::Interactive);
  test_assert(refused(drag, "Interactive"));
  test_assert(d.rt.ifaces().tableCount() == tables);
  Script k;
  k.folds = true;
  k.exec = moveA(10);
  must(d.add("js.fold", k));
  must(d.runIn("js.fold", d.newGesture()));
}

} // namespace

/* changedNothing: such a run adds no step and leaves what could be redone, with a
 * snapshot or without. Only exec and finishInteractive may say it. */
void testChangedNothing()
{
  Scripts host;
  Script put, plain, drag;
  ScriptDoc d(host);
  double to = 1;
  put.exec = [&](Context &c) {
    CDCC_TRY(sc::willChange(c, kAX));
    if (d.at(kAX) == to) {
      return sc::changedNothing(c);
    }
    return ScriptDoc::write(c, kAX, to);
  };
  must(d.add("js.put", put));
  must(d.invoke("js.put"));
  test_assert(d.steps() == 0 && put.discards == 1);
  to = 5;
  must(d.invoke("js.put"));
  test_assert(d.steps() == 1 && d.at(kAX) == 5);
  must(d.ex->undo(*d.ctx));
  to = 1;
  const uint64_t serial = d.history->state().serial;
  must(d.invoke("js.put"));
  test_assert(d.history->canRedo() && d.history->state().serial == serial);
  must(d.ex->redo(*d.ctx));
  test_assert(d.at(kAX) == 5 && put.undos == 1);

  plain.snapshot = false;
  plain.exec = [](Context &c) { return sc::changedNothing(c); };
  must(d.add("js.plain", plain));
  must(d.invoke("js.plain"));
  test_assert(d.steps() == 1);
  /* What it ran as a sub-command is recorded, and so is it. */
  plain.exec = [](Context &c) {
    CDCC_TRY(sc::changedNothing(c));
    return sc::setValue(c, kBX, sc::makeFloat(8));
  };
  must(d.invoke("js.plain"));
  test_assert(d.steps() == 2 && d.at(kBX) == 8);

  drag.slots = std::string(kCore) + " redo finishInteractive";
  drag.flags = uint32_t(CommandFlags::Interactive);
  drag.exec = [](Context &c) { return sc::willChange(c, kBX); };
  drag.finish = [](Context &c) { return sc::changedNothing(c); };
  must(d.add("js.drag", drag));
  const CommandDef *def = d.rt.ext<CommandRegistry>().find("js.drag");
  must(d.ex->beginInteractive(*d.ctx, *def, def->newInputs()));
  must(ScriptDoc::write(*d.ctx, kBX, 9));
  must(ScriptDoc::write(*d.ctx, kBX, 8));
  must(d.ex->commit(*d.ctx));
  test_assert(d.steps() == 2 && d.findings() == 0);

  const char *where = "only from a command's exec or finishInteractive";
  test_assert(isError(sc::changedNothing(*d.ctx), StatusCode::FailedPrecondition, where));
  plain.undo = [](Context &c) { return sc::changedNothing(c); };
  test_assert(isError(d.ex->undo(*d.ctx), StatusCode::Internal, where));
}

int main()
{
  testPlain();
  testOwnUndo();
  testChecks();
  testExecFails();
  testSubCommands();
  testWhere();
  testAudit();
  testInteractive();
  testRegistration();
  testFoldSteps();
  testFoldSeparate();
  testFoldBlocks();
  testFoldRefused();
  testFoldHistory();
  testFoldMemory();
  testFoldRegistration();
  testChangedNothing();
  return test_end();
}
