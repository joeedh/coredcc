/* Script commands defined with snapshotUndo: coredcc undoes the blocks that their exec
 * names with willChange, and their own undo and redo run after it
 * (docs/plans/2026-12-02-block-snapshot-undo.md §11, stage S4). */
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
  explicit ScriptDoc(Scripts &h) : host(h)
  {
    ok("core.object.new", {{"name", PropValue::ofString("a")}});
    ok("core.object.new", {{"name", PropValue::ofString("b")}});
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
    test_assert(d.add("js.two", k).code() == StatusCode::Unsupported);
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

} // namespace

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
  return test_end();
}
