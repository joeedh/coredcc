/* Saving a script's object types (forgedcc's script geometry plan, §3.10): a type whose
 * model has `save` and `load` is saved with the library; a load and a duplicate call
 * `load`, and coredcc keeps the parent, flags, locks and channels. Refusals: the slots
 * one without the other, a version of 0, a throw in `load`, a key that an object has, a
 * file newer than the type, and a save of a type without the slots. A file loaded before
 * its type is registered resolves once it is. */
#include "../scene/io_doc.h"
#include "fake_host.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/bind/foreign_object.h"
#include "coredcc/bind/library_facades.h"
#include "coredcc/lib/duplicate.h"
#include "coredcc/scene/builtins.h"
#include "coredcc/scene/capabilities.h"

#include <map>
#include <new>
#include <string>
#include <vector>

using namespace scene_test;
namespace sc = coredcc::script;
using fakehost::Obj;
using litestl::util::string;

test_init;

namespace {

const char *kType = "js.s";
const char *kSlots = "read writeChannels release save load";

/* The host's objects: their channels and their own state, by key. `load` makes keys from
 * 100 on, so they don't meet those a test makes. */
struct Model {
  std::map<double, std::vector<double>> channels;
  std::map<double, std::string> state;
  std::map<double, int> released;
  std::vector<uint32_t> versions;
  double nextKey = 100;
  enum class Load { Ok, Throw, Key } mode = Load::Ok;
  double given = 0; /* the key Load::Key returns */

  Obj make()
  {
    Obj o;
    o.methods["read"] = [this](void **args, void *, string *) {
      const double key = *static_cast<const double *>(args[0]);
      ChannelBlock &out = *static_cast<ChannelBlock *>(args[1]);
      const std::vector<double> &c = channels[key];
      for (int i = 0; i < out.size() && i < int(c.size()); i++) {
        out.set(i, c[size_t(i)]);
      }
      return true;
    };
    o.methods["writeChannels"] = [this](void **args, void *ret, string *) {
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
    o.methods["release"] = [this](void **args, void *, string *) {
      released[*static_cast<const double *>(args[0])]++;
      return true;
    };
    o.methods["save"] = [this](void **args, void *ret, string *) {
      const std::string &s = state[*static_cast<const double *>(args[0])];
      ObjectBytesSink &out = *static_cast<ObjectBytesSink *>(args[1]);
      const auto *p = reinterpret_cast<const uint8_t *>(s.data());
      new (ret) Status(sc::objectBytesWrite(out, std::span<const uint8_t>(p, s.size())));
      return true;
    };
    o.methods["load"] = [this](void **args, void *ret, string *err) {
      const auto &bytes = *static_cast<const sc::ScriptBytes *>(args[0]);
      versions.push_back(*static_cast<const uint32_t *>(args[1]));
      if (mode == Load::Throw) {
        *err = string("no room");
        return false;
      }
      const double k = mode == Load::Key ? given : nextKey++;
      const std::span<const uint8_t> b = bytes.bytes();
      state[k] = std::string(reinterpret_cast<const char *>(b.data()), b.size());
      *static_cast<double *>(ret) = k;
      return true;
    };
    return o;
  }
  void fill(const TransformType &trs, double key, const std::string &own)
  {
    const ChannelBlock &defaults = trs.defaults();
    channels[key].clear();
    for (int i = 0; i < defaults.size(); i++) {
      channels[key].push_back(defaults.get(i));
    }
    state[key] = own;
  }
};

/* A state with every byte value, longer than a TS adapter's 64 KiB chunk. */
std::string bigState()
{
  std::string s(70000, '\0');
  for (size_t i = 0; i < s.size(); i++) {
    s[i] = char(uint8_t(i * 7));
  }
  return s;
}

Status registerType(IoDoc &d, fakehost::Host &host, Model &m, uint32_t version = 2,
                    const char *slots = kSlots, const char *name = kType)
{
  return sc::registerForeignObjectType(*d.ctx, name, kTrsTransform, host.add(m.make()),
                                       slots, version);
}

StableRef refOf(const Library &lib, BlockHandle h, const char *type = kType)
{
  StableRef r;
  r.owner = OwnerKey::ofBlock(lib.get(h)->id());
  r.type = StructId::of(type);
  return r;
}

double keyOf(Runtime &rt, Context &ctx, const Library &lib, BlockHandle h)
{
  sc::FloatResult k = sc::foreignObjectKey(ctx, formatRef(rt, refOf(lib, h)).c_str());
  must(k.status);
  return k.value;
}

ObjectInfo infoOf(const Library &lib, BlockHandle h)
{
  Result<ObjectRead> r = readObject(lib, h);
  must(r.status());
  return r->info;
}

/* A document with objects "a" (key 1, at x 10, all locks) and "b" (key 2, hidden, a's
 * child), and big states. */
struct SavedDoc {
  Model &model;
  IoDoc d;
  BlockHandle ha, hb;

  SavedDoc(fakehost::Host &host, Model &m) : model(m)
  {
    must(registerType(d, host, model));
    model.fill(*d.trs, 1, "first" + bigState());
    model.fill(*d.trs, 2, std::string("second\0", 7));
    model.channels[1][trs::kLocation] = 10;
    ha = made(1, "a");
    hb = made(2, "b");
    d.select({hb});
    d.ok(kSetObjectParentCommand, {{"parent", d.ptr(ha)}});
    d.ok(kSetObjectFlagsCommand, {{"flags", PropValue::ofFlags(uint32_t(ObjectFlags::Hidden))}});
    d.select({ha});
    d.ok(kSetObjectLocksCommand);
  }
  BlockHandle made(double key, const char *name)
  {
    sc::ValueResult v = sc::newForeignObject(*d.ctx, kType, key, name);
    must(v.status);
    const BlockHandle h = d.lib->find(v.value.tryPointer()->owner.block);
    must(d.sc().add(*d.lib, d.scene, h));
    return h;
  }
};

/* What a loaded "a" and "b" must be, from `m`, the model of the Runtime they're in. */
void checkLoaded(SavedDoc &s, Model &m, Runtime &rt, Loaded &l)
{
  const BlockHandle a = l.byName("a"), b = l.byName("b");
  test_assert(a && b);
  const double ka = keyOf(rt, l.ctx, l.lib, a), kb = keyOf(rt, l.ctx, l.lib, b);
  test_assert(ka >= 100 && kb >= 100 && ka != kb);
  test_assert(m.state[ka] == s.model.state[1] && m.state[kb] == s.model.state[2]);
  /* The channels came back through writeChannels. */
  test_assert(m.channels[ka] == s.model.channels[1] && m.channels[kb] == s.model.channels[2]);
  test_assert(m.channels[ka][trs::kLocation] == 10);
  const ObjectInfo ia = infoOf(l.lib, a), ib = infoOf(l.lib, b);
  test_assert(ib.parent == l.lib.get(a)->id() && ia.parent == BlockId());
  test_assert(ib.flags == uint32_t(ObjectFlags::Hidden) && ia.flags == 0);
  test_assert(ia.locks == (uint64_t(1) << trs::kCount) - 1 && ib.locks == 0);
}

} // namespace

/* Saved and loaded, in another Runtime and in the same one; saved again, the same bytes. */
static void test_round_trip()
{
  fakehost::Host host;
  Model model, other;
  std::vector<double> keys;
  {
    SavedDoc s(host, model);
    const Bytes bytes = save(*s.d.lib);
    /* save ran, and nothing was released. */
    test_assert(model.released.empty());

    IoDoc fresh; /* another Runtime */
    must(registerType(fresh, host, other));
    {
      Loaded l(fresh, bytes);
      checkLoaded(s, other, fresh.rt, l);
      test_assert(other.versions == std::vector<uint32_t>({2, 2}));
      test_assert(same(save(l.lib), bytes));
      keys = {keyOf(fresh.rt, l.ctx, l.lib, l.byName("a")),
              keyOf(fresh.rt, l.ctx, l.lib, l.byName("b"))};
    }
    /* The loaded library went: each of its keys once. */
    test_assert(other.released.size() == 2 && other.released[keys[0]] == 1 &&
                other.released[keys[1]] == 1);
    {
      Loaded l(s.d, bytes);
      checkLoaded(s, model, s.d.rt, l);
    }
    test_assert(model.released.size() == 2 && !model.released.count(1));

    /* Through the facades too. */
    sc::SaveResult saved = sc::saveLibrary(*s.d.ctx);
    must(saved.status);
    test_assert(saved.value.bytes().size() == size_t(bytes.size()));
  }
  test_assert(host.live() == 0);
}

/* A duplicate is load(save(key)): a new key, the same state, the parent kept. */
static void test_duplicate()
{
  fakehost::Host host;
  Model model;
  {
    SavedDoc s(host, model);
    IoDoc &d = s.d;
    const BlockHandle hs[] = {s.hb};
    Result<IdMap> map = duplicateBlocks(*d.lib, hs);
    must(map.status());
    const BlockHandle copy = d.lib->find(map->find(d.idOf(s.hb)));
    test_assert(copy && copy != s.hb);
    const double k = keyOf(d.rt, *d.ctx, *d.lib, copy);
    test_assert(k == 100 && model.versions == std::vector<uint32_t>({2}));
    test_assert(model.state[100] == model.state[2] && model.channels[100] == model.channels[2]);
    const ObjectInfo info = infoOf(*d.lib, copy);
    test_assert(info.parent == d.idOf(s.ha) && info.flags == uint32_t(ObjectFlags::Hidden));
    /* Its key is taken now. */
    test_assert(sc::newForeignObject(*d.ctx, kType, 100, "c").status.code() ==
                StatusCode::AlreadyExists);

    /* A refused load refuses the duplicate, and makes nothing. */
    model.mode = Model::Load::Throw;
    Result<IdMap> refused = duplicateBlocks(*d.lib, hs);
    test_assert(!refused.ok() && strstr(refused.status().message(), "load: no room"));
    model.mode = Model::Load::Key;
    model.given = 1;
    refused = duplicateBlocks(*d.lib, hs);
    test_assert(!refused.ok() &&
                strstr(refused.status().message(), "the key 1, which an object has"));
    model.given = 0.5;
    refused = duplicateBlocks(*d.lib, hs);
    test_assert(!refused.ok() && strstr(refused.status().message(), "isn't a whole number"));
    test_assert(model.released.empty());
  }
  test_assert(host.live() == 0);
}

static void test_registration()
{
  fakehost::Host host;
  Model model;
  {
    IoDoc d;
    struct Case {
      const char *slots;
      uint32_t version;
      const char *says;
    };
    const Case cases[] = {
        {"read writeChannels save", 1, "save and load come together"},
        {"read writeChannels load", 1, "save and load come together"},
        {kSlots, 0, "a version is 1 or more"},
    };
    for (const Case &c : cases) {
      const fakehost::lf::Handle h = host.add(model.make());
      const Status s =
          sc::registerForeignObjectType(*d.ctx, kType, kTrsTransform, h, c.slots, c.version);
      test_assert(s.code() == StatusCode::InvalidArgument && strstr(s.message(), c.says));
      test_assert(host.releasesOf(h) == 1);
    }
    /* Without the slots, a save names the type and what it lacks. */
    must(registerType(d, host, model, 1, "read writeChannels release", "js.plain"));
    model.fill(*d.trs, 1, "");
    must(sc::newForeignObject(*d.ctx, "js.plain", 1, "p").status);
    sc::SaveResult saved = sc::saveLibrary(*d.ctx);
    test_assert(saved.status.code() == StatusCode::FailedPrecondition);
    test_assert(strstr(saved.status.message(), "js.plain (its spec has no save and load)"));
    /* The refusals left nothing of js.s's. */
    must(registerType(d, host, model));
    must(d.rt.validateAll());
  }
  test_assert(host.live() == 0);
}

/* A load that can't make an object leaves a placeholder that a save writes back as it
 * was; once the host can, resolvePlaceholders makes it. */
static void test_load_refused()
{
  fakehost::Host host;
  Model model, other;
  {
    SavedDoc s(host, model);
    const Bytes bytes = save(*s.d.lib);
    IoDoc fresh;
    must(registerType(fresh, host, other));
    other.mode = Model::Load::Throw;
    Loaded l(fresh, bytes, 2);
    test_assert(l.report.missingType == 2);
    test_assert(strstr(l.report.issues.first[0].why.toString().c_str(), "load: no room"));
    test_assert(same(save(l.lib), bytes));
    other.mode = Model::Load::Ok;
    Result<LoadReport> resolved = resolvePlaceholders(l.ctx);
    must(resolved.status());
    test_assert(resolved->missingType == 0 && resolved->issues.total == 0);
    checkLoaded(s, other, fresh.rt, l);
  }
  test_assert(host.live() == 0);
}

/* A file saved before the kit was loaded: placeholders, and objects once the type is
 * registered. A file of a newer version than the type's stays placeholders. */
static void test_before_the_type()
{
  fakehost::Host host;
  Model model, other, older;
  {
    SavedDoc s(host, model);
    const Bytes bytes = save(*s.d.lib);
    IoDoc fresh;
    {
      Loaded l(fresh, bytes, 2);
      test_assert(l.report.missingType == 2);
      must(registerType(fresh, host, other));
      Result<LoadReport> resolved = resolvePlaceholders(l.ctx);
      must(resolved.status());
      test_assert(resolved->missingType == 0);
      checkLoaded(s, other, fresh.rt, l);
    }
    IoDoc old;
    must(registerType(old, host, older, 1));
    Loaded l(old, bytes, 2);
    test_assert(l.report.missingType == 2 && older.versions.empty());
  }
  test_assert(host.live() == 0);
}

int main()
{
  test_round_trip();
  test_duplicate();
  test_registration();
  test_load_refused();
  test_before_the_type();
  return test_end();
}
