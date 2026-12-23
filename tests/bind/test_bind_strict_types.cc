/* Strict kits and a script's registrations (G30): an object type, a transform type and a
 * stroke brush registered outside a kit are refused before anything of theirs is
 * registered, so the same registrations then work inside a kit, which owns them. */
#include "../scene/command_doc.h"
#include "fake_host.h"

#include "coredcc/base/kit.h"
#include "coredcc/bind/foreign_object.h"
#include "coredcc/bind/foreign_transform.h"
#include "coredcc/bind/tool_facades.h"
#include "coredcc/tool/stroke.h"

#include <cstring>
#include <functional>

using namespace scene_test;
namespace sc = coredcc::script;
using fakehost::Obj;

test_init;

static void test_strict()
{
  fakehost::Host host;
  {
    CommandDoc d;
    KitRegistry &kits = d.rt.kits();
    KitDef def("guard");
    def.registerFn([](Runtime &) { return Status(); });
    Result<const Kit *> guard = kits.add(std::move(def));
    must(guard.status());
    kits.setStrict();

    std::vector<fakehost::lf::Handle> handles;
    auto handle = [&] {
      handles.push_back(host.add(Obj()));
      return handles.back();
    };
    auto object = [&] {
      return sc::registerForeignObjectType(
          *d.ctx, "guard.o", kTrsTransform, handle(), "read writeChannels", 1);
    };
    auto transform = [&] {
      TransformTypeInfo *type = sc::newTransformTypeDef("guard.t");
      must(sc::transformTypeDefChannel(*type, "radius", sc::makeFloat(2), true));
      const Status s =
          sc::registerForeignTransformType(*d.ctx, *type, handle(), "evaluate setWorld");
      litestl::alloc::Delete(type);
      return s;
    };
    auto brush = [&] {
      return sc::registerForeignStrokeBrush(
          *d.ctx, "guard.brush", handle(), "begin apply undo byteSize");
    };
    const std::function<Status()> all[] = {object, transform, brush};
    const char *names[] = {"'guard.o'", "'guard.t'", "'guard.brush'"};

    const int tables = d.rt.ifaces().tableCount();
    for (int i = 0; i < 3; i++) {
      const Status s = all[i]();
      if (s.code() != StatusCode::FailedPrecondition) {
        fprintf(stderr, "%s: %s\n", names[i], s.message());
      }
      test_assert(s.code() == StatusCode::FailedPrecondition);
      test_assert(strstr(s.message(), names[i]) && strstr(s.message(), "strict kits"));
      test_assert(host.releasesOf(handles.back()) == 1);
    }
    test_assert(d.rt.ifaces().tableCount() == tables);
    {
      KitScope inGuard(d.rt, *guard);
      for (const std::function<Status()> &fn : all) {
        must(fn());
      }
    }
    test_assert(kits.ownerOf<BlockTypeRegistry>("guard.o") == *guard);
    test_assert(kits.ownerOf<ApiRegistry>("guard.o") == *guard);
    test_assert(kits.ownerOf<TransformRegistry>("guard.t") == *guard);
    test_assert(kits.ownerOf<StrokeBrushRegistry>("guard.brush") == *guard);
    must(d.rt.validateAll());
  }
  test_assert(host.live() == 0 && host.allReleasedOnce());
}

int main()
{
  test_strict();
  return test_end();
}
