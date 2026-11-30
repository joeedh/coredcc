/* Object types whose objects are a script's, through a fake foreign host: registration,
 * the shim's Transformable and Spatial, bounds kept until invalidated, the Busy rule in a
 * slot, a save that names the type, and one release per key (P6b step 5). */
#include "../scene/command_doc.h"
#include "fake_host.h"

#include "coredcc/bind/library_facades.h"
#include "coredcc/scene/builtins.h"
#include "coredcc/api/ref_text.h"
#include "coredcc/bind/facades.h"
#include "coredcc/bind/foreign_object.h"
#include "coredcc/scene/capabilities.h"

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
    return o;
  }
};

const char *kSlots = "read writeChannels localBounds release";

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
      const Status s = sc::registerForeignObjectType(*d.ctx, c.id, c.transform, h, c.slots);
      if (s.code() != c.code) {
        fprintf(stderr, "%s: %s\n", c.id, s.message());
      }
      test_assert(s.code() == c.code && host.releasesOf(h) == 1);
    }
    test_assert(sc::registerForeignObjectType(*d.ctx, "js.o", kTrsTransform, 0, kSlots)
                    .code() == StatusCode::InvalidArgument);
    const fakehost::lf::Handle h = host.add(model.make());
    test_assert(sc::registerForeignObjectType(*d.ctx, "js.o", kTrsTransform, h, kSlots).ok());
    test_assert(sc::newObject(*d.ctx, "js.nope", 1, "o").status.code() ==
                StatusCode::NotFound);
    test_assert(sc::newObject(*d.ctx, "js.o", 0.5, "o").status.code() ==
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
    CommandDoc d;
    const fakehost::lf::Handle h = host.add(model.make());
    test_assert(sc::registerForeignObjectType(*d.ctx, "js.o", kTrsTransform, h, kSlots).ok());
    const int count = d.trs->channelCount();
    for (double key : {1.0, 2.0}) {
      const ChannelBlock &defaults = d.trs->defaults();
      for (int i = 0; i < count; i++) {
        model.channels[key].push_back(defaults.get(i));
      }
    }
    model.channels[1][trs::kLocation] = 10;
    sc::ValueResult a = sc::newObject(*d.ctx, "js.o", 1, "a");
    sc::ValueResult b = sc::newObject(*d.ctx, "js.o", 2, "b");
    test_assert(a.status.ok() && b.status.ok());
    const BlockHandle ha = blockOf(d, a.value), hb = blockOf(d, b.value);
    must(d.sc().add(*d.lib, ha));
    must(d.sc().add(*d.lib, hb));

    /* The world matrix is the trs model's, of the script's channels. */
    test_assert(xOf(d.stateOf(ha)) == 10 && xOf(d.stateOf(hb)) == 0);
    sc::FloatResult key =
        sc::foreignObjectKey(*d.ctx, formatRef(d.rt, *a.value.tryPointer()).c_str());
    test_assert(key.status.ok() && key.value == 1);

    /* Spatial: local bounds, asked once until invalidated. */
    const Spatial sp = d.lib->query<Spatial>(ha);
    test_assert(sp && sp.localBounds().maxAt(0) == 1 && model.bounds == 1);
    test_assert(sp.localBounds().maxAt(0) == 1 && model.bounds == 1);
    model.half = 2;
    must(invalidateData(*d.ctx, ha, InvalidateKinds::Positions));
    test_assert(sp.localBounds().maxAt(0) == 2 && model.bounds == 2);

    /* A write from a command goes to the script; a coredcc call inside it is Busy. */
    Status inside;
    model.onWrite = [&] { inside = sc::setValue(*d.ctx, "scene.name", PropValue::ofString("x")); };
    Transformable t = d.lib->query<Transformable>(ha);
    ChannelBlock c(count);
    c.set(0, 3);
    must(t.writeChannels(c));
    test_assert(model.channels[1][0] == 3 && inside.code() == StatusCode::Busy);
    model.onWrite = nullptr;

    /* A save names the type. */
    sc::SaveResult saved = sc::saveLibrary(*d.ctx);
    test_assert(!saved.status.ok() && strstr(saved.status.message(), "js.o"));

    test_assert(model.released.empty());
  }
  /* The Library went: each key once. */
  test_assert(model.released.size() == 2 && model.released[1] == 1 && model.released[2] == 1);
  test_assert(host.live() == 0);
}

int main()
{
  test_registration();
  test_objects();
  return test_end();
}
