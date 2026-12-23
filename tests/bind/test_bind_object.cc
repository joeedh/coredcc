/* Object types whose objects are a script's, through a fake foreign host: registration,
 * the shim's Transformable and Spatial, bounds kept by the scene evaluator, the Busy rule
 * in a slot, a save that names the type, unique keys, the host hearing of parents and
 * flags, the host's own removal, and one release per key, also from the history (P6b
 * steps 5 and the review). */
#include "../scene/command_doc.h"
#include "fake_host.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/api/ref_text.h"
#include "coredcc/bind/facades.h"
#include "coredcc/bind/foreign_object.h"
#include "coredcc/bind/library_facades.h"
#include "coredcc/bind/scene_facades.h"
#include "coredcc/scene/builtins.h"
#include "coredcc/scene/capabilities.h"

#include <cmath>
#include <map>
#include <new>

using namespace scene_test;
namespace sc = coredcc::script;
using fakehost::Obj;
using litestl::util::string;

test_init;

namespace {

/* The host's objects: core.transform.trs channels by key, and a half size. */
struct Model {
  std::map<double, std::vector<double>> channels;
  double half = 1;
  int reads = 0, writes = 0, bounds = 0;
  std::map<double, int> released;
  std::function<void()> onWrite;
  /* What the host heard: the parent's text and key, the flags and the locks, by key. */
  std::map<double, std::pair<std::string, double>> parents;
  std::map<double, uint32_t> flags;
  std::map<double, double> locks;
  bool refuseParent = false;

  Obj make()
  {
    Obj o;
    o.methods["read"] = [this](void **args, void *, string *) {
      reads++;
      const double key = *static_cast<const double *>(args[0]);
      ChannelBlock &out = *static_cast<ChannelBlock *>(args[1]);
      const std::vector<double> &c = channels[key];
      for (int i = 0; i < out.size() && i < int(c.size()); i++) {
        out.set(i, c[size_t(i)]);
      }
      return true;
    };
    o.methods["writeChannels"] = [this](void **args, void *ret, string *) {
      writes++;
      if (onWrite) {
        onWrite();
      }
      const double key = *static_cast<const double *>(args[0]);
      const ChannelBlock &in = *static_cast<const ChannelBlock *>(args[1]);
      std::vector<double> &c = channels[key];
      c.resize(size_t(in.size()));
      for (int i = 0; i < in.size(); i++) {
        c[size_t(i)] = in.get(i);
      }
      new (ret) Status();
      return true;
    };
    o.methods["localBounds"] = [this](void **, void *ret, string *) {
      bounds++;
      Box3d *b = new (ret) Box3d();
      for (int i = 0; i < 3; i++) {
        b->put(i, -half, half);
      }
      return true;
    };
    o.methods["release"] = [this](void **args, void *, string *) {
      released[*static_cast<const double *>(args[0])]++;
      return true;
    };
    o.methods["setParent"] = [this](void **args, void *ret, string *) {
      const double key = *static_cast<const double *>(args[0]);
      const string &text = *static_cast<const string *>(args[1]);
      if (refuseParent) {
        new (ret) Status(Status::error(StatusCode::FailedPrecondition, "no parents here"));
        return true;
      }
      parents[key] = {text.c_str(), *static_cast<const double *>(args[2])};
      new (ret) Status();
      return true;
    };
    o.methods["setFlags"] = [this](void **args, void *ret, string *) {
      flags[*static_cast<const double *>(args[0])] = *static_cast<const uint32_t *>(args[1]);
      new (ret) Status();
      return true;
    };
    o.methods["setLocks"] = [this](void **args, void *ret, string *) {
      locks[*static_cast<const double *>(args[0])] = *static_cast<const double *>(args[1]);
      new (ret) Status();
      return true;
    };
    return o;
  }
  void fill(const TransformType &trs, double key)
  {
    const ChannelBlock &defaults = trs.defaults();
    channels[key].clear();
    for (int i = 0; i < defaults.size(); i++) {
      channels[key].push_back(defaults.get(i));
    }
  }
};

const char *kSlots = "read writeChannels localBounds release setParent setFlags setLocks";

double xOf(const TransformState &s)
{
  const double *m = s.world;
  return m[12];
}

BlockHandle blockOf(Doc &d, const PropValue &v)
{
  const StableRef *r = v.tryPointer();
  return r ? d.lib->find(r->owner.block) : BlockHandle();
}

std::string textOf(Doc &d, const PropValue &v)
{
  return formatRef(d.rt, *v.tryPointer());
}

/* A document with the type registered and objects of keys 1 and 2 in its scene. */
struct ObjectDoc {
  Model &model;
  CommandDoc d;
  sc::ValueResult a, b;
  BlockHandle ha, hb;

  ObjectDoc(fakehost::Host &host, Model &m) : model(m)
  {
    const fakehost::lf::Handle h = host.add(model.make());
    must(sc::registerForeignObjectType(*d.ctx, "js.o", kTrsTransform, h, kSlots, 1));
    model.fill(*d.trs, 1);
    model.fill(*d.trs, 2);
    model.channels[1][trs::kLocation] = 10;
    a = sc::newForeignObject(*d.ctx, "js.o", 1, "a");
    b = sc::newForeignObject(*d.ctx, "js.o", 2, "b");
    test_assert(a.status.ok() && b.status.ok());
    ha = blockOf(d, a.value);
    hb = blockOf(d, b.value);
    must(d.sc().add(*d.lib, d.scene, ha));
    must(d.sc().add(*d.lib, d.scene, hb));
  }
  PropValue ids(BlockHandle h)
  {
    return PropValue::ofString(formatBlockId(d.rt, d.idOf(h)).c_str());
  }
};

} // namespace

static void test_registration()
{
  fakehost::Host host;
  Model model;
  {
    CommandDoc d;
    struct Case {
      const char *id, *transform, *slots;
      StatusCode code;
    };
    const Case cases[] = {
        {"core.x", kTrsTransform, kSlots, StatusCode::InvalidArgument},
        {"plain", kTrsTransform, kSlots, StatusCode::InvalidArgument},
        {"js.o", "js.nope", kSlots, StatusCode::NotFound},
        {"js.o", kTrsTransform, "read", StatusCode::TypeMismatch},
        {"test.Shape", kTrsTransform, kSlots, StatusCode::AlreadyExists},
    };
    for (const Case &c : cases) {
      const fakehost::lf::Handle h = host.add(model.make());
      const Status s = sc::registerForeignObjectType(*d.ctx, c.id, c.transform, h, c.slots, 1);
      if (s.code() != c.code) {
        fprintf(stderr, "%s: %s\n", c.id, s.message());
      }
      test_assert(s.code() == c.code && host.releasesOf(h) == 1);
      test_assert(strncmp(s.message(), "registerForeignObjectType: ", 27) == 0);
    }
    test_assert(sc::registerForeignObjectType(*d.ctx, "js.o", kTrsTransform, 0, kSlots, 1)
                    .code() == StatusCode::InvalidArgument);
    /* The refusals left nothing of js.o's: it registers now. */
    const fakehost::lf::Handle h = host.add(model.make());
    test_assert(sc::registerForeignObjectType(*d.ctx, "js.o", kTrsTransform, h, kSlots, 1).ok());
    test_assert(sc::newForeignObject(*d.ctx, "js.nope", 1, "o").status.code() ==
                StatusCode::NotFound);
    test_assert(sc::newForeignObject(*d.ctx, "js.o", 0.5, "o").status.code() ==
                StatusCode::InvalidArgument);
    test_assert(d.rt.validateAll().ok());
  }
  test_assert(host.live() == 0);
}

static void test_objects()
{
  fakehost::Host host;
  Model model;
  {
    ObjectDoc o(host, model);
    CommandDoc &d = o.d;
    const BlockHandle ha = o.ha, hb = o.hb;

    /* The world matrix is the trs model's, of the script's channels. */
    test_assert(xOf(d.stateOf(ha)) == 10 && xOf(d.stateOf(hb)) == 0);
    sc::FloatResult key = sc::foreignObjectKey(*d.ctx, textOf(d, o.a.value).c_str());
    test_assert(key.status.ok() && key.value == 1);

    /* A key names one object of its type. */
    sc::ValueResult again = sc::newForeignObject(*d.ctx, "js.o", 1, "again");
    test_assert(again.status.code() == StatusCode::AlreadyExists &&
                strstr(again.status.message(), "key 1"));

    /* A write from a command goes to the script; a coredcc call inside it is Busy. */
    Status inside;
    o.model.onWrite = [&] {
      inside = sc::setValue(*d.ctx, "scene.name", PropValue::ofString("x"));
    };
    Transformable t = d.lib->query<Transformable>(ha);
    ChannelBlock c(d.trs->channelCount());
    c.set(0, 3);
    must(t.writeChannels(c));
    test_assert(o.model.channels[1][0] == 3 && inside.code() == StatusCode::Busy);
    o.model.onWrite = nullptr;

    /* A save names the type. */
    sc::SaveResult saved = sc::saveLibrary(*d.ctx);
    test_assert(!saved.status.ok() && strstr(saved.status.message(), "js.o"));
    test_assert(o.model.released.empty());
  }
  /* The Library went: each key once. */
  test_assert(model.released.size() == 2 && model.released[1] == 1 && model.released[2] == 1);
  test_assert(host.live() == 0);
}

/* The shim keeps no bounds: the scene evaluator does, until a notice of the block, a
 * notice of everything, or a new epoch, none of which the shim would see. Foreign types
 * are askOnEpoch, so any move of the epoch asks again, not only one naming the block. */
static void test_bounds()
{
  fakehost::Host host;
  Model model;
  ObjectDoc o(host, model);
  CommandDoc &d = o.d;
  const auto localMax = [&] { return d.result(o.ha).localBounds.maxAt(0); };
  d.evaluate();
  const int first = o.model.bounds;
  test_assert(first >= 2 && localMax() == 1);
  d.evaluate();
  d.evaluate();
  test_assert(o.model.bounds == first);

  o.model.half = 2;
  d.rt.ext<ChangeBus>().notifyAll();
  d.evaluate();
  test_assert(o.model.bounds > first && localMax() == 2);

  int asked = o.model.bounds;
  o.model.half = 3;
  o.model.fill(*d.trs, 3);
  test_assert(sc::newForeignObject(*d.ctx, "js.o", 3, "c").status.ok()); /* the epoch */
  d.evaluate();
  test_assert(o.model.bounds > asked && localMax() == 3);

  asked = o.model.bounds;
  o.model.half = 4;
  must(invalidateData(*d.ctx, o.ha, InvalidateKinds::Positions));
  d.evaluate();
  test_assert(o.model.bounds == asked + 1 && localMax() == 4);
  o.model.half = 5;
  must(sc::notifyChanged(*d.ctx, textOf(d, o.a.value).c_str()));
  d.evaluate();
  test_assert(o.model.bounds == asked + 2 && localMax() == 5);
}

/* The host hears of every change of parent, flags and locks, through commands, undo and
 * redo, and can refuse one. */
static void test_host_hears()
{
  fakehost::Host host;
  Model model;
  ObjectDoc o(host, model);
  CommandDoc &d = o.d;
  const std::string parentText = textOf(d, o.b.value);
  d.select({o.ha});
  d.ok(kSetObjectParentCommand, {{"parent", d.ptr(o.hb)}});
  test_assert(o.model.parents[1].first == parentText && o.model.parents[1].second == 2);
  must(d.ex->undo(*d.ctx));
  test_assert(o.model.parents[1].first.empty() && std::isnan(o.model.parents[1].second));
  must(d.ex->redo(*d.ctx));
  test_assert(o.model.parents[1].first == parentText);
  /* A parent that isn't a script's object has no key. */
  const BlockHandle plain = d.object("plain");
  d.ok(kSetObjectParentCommand, {{"parent", d.ptr(plain)}});
  test_assert(!o.model.parents[1].first.empty() && std::isnan(o.model.parents[1].second));

  /* A refusal fails the command, and coredcc keeps the parent it had. */
  o.model.refuseParent = true;
  test_assert(strstr(d.fails(kSetObjectParentCommand, {{"parent", d.ptr(o.hb)}}).message(),
                     "no parents here"));
  o.model.refuseParent = false;
  test_assert(readObject(*d.lib, o.ha)->info.parent == d.idOf(plain));

  d.ok(kSetObjectFlagsCommand, {{"flags", PropValue::ofFlags(uint32_t(ObjectFlags::Hidden))}});
  test_assert(o.model.flags[1] == uint32_t(ObjectFlags::Hidden));
  must(d.ex->undo(*d.ctx));
  test_assert(o.model.flags[1] == 0);
  d.ok(kSetObjectLocksCommand);
  test_assert(o.model.locks[1] == double((uint64_t(1) << trs::kCount) - 1));
  must(d.ex->undo(*d.ctx));
  test_assert(o.model.locks[1] == 0);
}

/* The host removes its object and puts it back, with its own undo: nothing is pushed. */
static void test_host_removal()
{
  fakehost::Host host;
  Model model;
  ObjectDoc o(host, model);
  CommandDoc &d = o.d;
  const std::string text = textOf(d, o.a.value);
  const int records = d.history->size();
  must(sc::blockHostDestroyed(*d.ctx, text.c_str()));
  test_assert(d.lib->get(o.ha)->state() == BlockState::Detached);
  test_assert(sc::blockHostDestroyed(*d.ctx, text.c_str()).code() ==
              StatusCode::FailedPrecondition);
  d.evaluate();
  must(sc::blockHostRestored(*d.ctx, text.c_str()));
  test_assert(d.lib->get(o.ha)->state() == BlockState::Live);
  test_assert(d.history->size() == records && o.model.released.empty());
  test_assert(strstr(sc::blockHostRestored(*d.ctx, "nonsense").message(),
                     "blockHostRestored: "));
}

/* release runs when the block is destroyed for good, which the history decides. */
static void test_release_from_history()
{
  fakehost::Host host;
  Model model;
  ObjectDoc o(host, model);
  CommandDoc &d = o.d;
  d.select({o.ha});
  d.ok(kDeleteObjectCommand);
  test_assert(o.model.released.empty()); /* the history keeps it */
  must(sc::clearHistory(*d.ctx));
  test_assert(o.model.released.size() == 1 && o.model.released[1] == 1);
  /* Its key is free again. */
  o.model.fill(*d.trs, 1);
  test_assert(sc::newForeignObject(*d.ctx, "js.o", 1, "a2").status.ok());

  /* Eviction: a smaller budget pushes the delete's record out. */
  d.select({o.hb});
  d.ok(kDeleteObjectCommand);
  const BlockHandle other = d.object("other");
  d.select({other});
  d.ok(kSetObjectLocksCommand);
  test_assert(o.model.released.count(2) == 0);
  d.history->setMemoryBudget(1);
  test_assert(o.model.released[2] == 1 && d.history->size() == 1);
}

int main()
{
  test_registration();
  test_objects();
  test_bounds();
  test_host_hears();
  test_host_removal();
  test_release_from_history();
  return test_end();
}
