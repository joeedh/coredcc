/* What a coredcc.Object payload's read and write promise, whatever the builds (the object
 * schema plan's "Second review"):
 * - I1: a field nothing consumes is written back as it came: its bytes, its type, its def
 *   or none. Two fields of a name both stay unless a channel of the name and kind takes one.
 * - I2: once a channel was seen to differ from what the read left, a value the read
 *   refused for it never comes back.
 * - I3: a save that changes nothing changes no byte, the schema included.
 * - I4: a read is linear in its fields, or n log n at worst.
 * I5 (the load limit covers the peak) is testLoadCost in test_scene_formats. */
#include "io_doc.h"

#include <chrono>
#include <initializer_list>
#include <vector>

test_init;

using namespace scene_test;

namespace {

/* Every field of `p` as a field kept whole, but the last of each name in `taken`: what a
 * read through a layout without them keeps. */
UnreadFields keptOf(IoDoc &d, const BlockPayload &p, std::initializer_list<const char *> taken)
{
  Result<FieldLayout> none = FieldLayout::make(d.rt, "test.none", Vector<PropertyDef>());
  must(none.status());
  BlockReader in(*d.lib, p);
  ValuesView nothing;
  UnreadFields all;
  in.fields(*none, nothing, all);
  must(in.finished());
  const auto view = detail::UnreadAccess::view(all);
  std::vector<bool> skip(view.size(), false);
  for (const char *name : taken) {
    for (int i = int(view.size()) - 1; i >= 0; i--) {
      if (strcmp(view[i].name.c_str(), name) == 0) {
        skip[i] = true;
        break;
      }
    }
  }
  UnreadFields out;
  for (int i = 0; i < int(view.size()); i++) {
    if (!skip[i]) {
      detail::UnreadAccess::entries(out).append(view[i]);
    }
  }
  return out;
}

/* A payload for io.type of another build (version 1: `size` an Int, no `extra`), whose
 * kept fields are `kept`: `extra` twice (a Vec3 with a def, a String without), `size` 2.5
 * (a Float, which version 1 refuses), `flags` as a pointer, and a later type's field (tag
 * 201, a reference in it). After them, `size` 4, which version 1 takes. */
BlockPayload mixed(IoDoc &d, BlockHandle target, UnreadFields *kept)
{
  ObjectFields first(d);
  first.value("extra", PropValue::ofVec3(1, 2, 3))
      .value("size", PropValue::ofFloat(2.5))
      .pointer("flags", target);
  ObjectFields f(d, typedRecord("io.type"));
  f.keep(first).plain("extra", PropValue::ofString("text"));
  BlockEntry later = detail::valueField("later", PropValue());
  later.unknownTag = 201;
  later.raw.append(7);
  RefCell cell(RefKind::Strong);
  cell.target = d.idOf(target);
  later.refs.append(cell);
  detail::UnreadAccess::entries(f.kept).append(later);
  *kept = f.kept;
  f.value("transformType", PropValue::ofString("io.type")).value("size", PropValue::ofInt(4));
  return f.payload();
}

size_t countNamed(const UnreadFields &u, const char *name)
{
  size_t n = 0;
  for (int i = 0; i < u.size(); i++) {
    n += strcmp(u[i].name.c_str(), name) == 0;
  }
  return n;
}

void testNothingLost()
{
  IoDoc b;
  b.addEveryKind(1);
  b.lib->setAuditRelations(false);
  const BlockHandle target = b.loose("target");
  UnreadFields made;
  const BlockPayload p = mixed(b, target, &made);
  const UnreadFields kept = keptOf(b, p, {"transformType", "size"});
  test_assert(kept.size() == made.size());
  BlockHandle h;
  must(readInto(b, kObjectType, p, &h));
  /* Everything kept, as it came and in its order; `size` 4 is the channel's. */
  test_assert(b.obj(h).unreadFields() == kept && b.obj(h).unread().empty());
  test_assert(b.obj(h).channels.get(1) == 4.0);
  Result<BlockPayload> again = writePayload(*b.lib, h);
  must(again.status());
  BlockHandle h2;
  must(readInto(b, kObjectType, *again, &h2));
  test_assert(b.obj(h2).unreadFields() == kept && b.obj(h2).channels.get(1) == 4.0);
  /* In a build with `extra`, the Vec3 is the channel's and the String stays. */
  IoDoc a;
  a.addEveryKind(0);
  a.lib->setAuditRelations(false);
  const BlockHandle t = a.loose("target");
  UnreadFields keptA;
  BlockHandle k;
  must(readInto(a, kObjectType, mixed(a, t, &keptA), &k));
  const UnreadFields &u = a.obj(k).unreadFields();
  test_assert(countNamed(u, "extra") == 1 && countNamed(u, "flags") == 1 &&
              countNamed(u, "later") == 1);
  test_assert(a.obj(k).channels.get(4) == 1.0 && a.obj(k).channels.get(6) == 3.0);
}

/* `size` 2.5, which B refuses, and the channel set away from what the read left and back:
 * by writeTransform, or directly with a save between. */
void testNoResurrection()
{
  IoDoc a, b;
  a.addEveryKind(0);
  b.addEveryKind(1);
  {
    const BlockHandle h = a.object("odd");
    Object &o = a.obj(h);
    o.setTransformType("io.type");
    o.channels = a.rt.ext<TransformRegistry>().find("io.type")->defaults();
    o.channels.set(1, 2.5);
  }
  const Bytes fromA = save(*a.lib);
  for (const bool direct : {false, true}) {
    Loaded inB(b, fromA);
    const BlockHandle h = inB.byName("odd");
    Object &o = inB.obj("odd");
    test_assert(countNamed(o.unreadFields(), "size") == 1 && o.channels.get(1) == 0.0);
    /* Untouched, the refused value stays. */
    {
      Loaded back(a, save(inB.lib));
      test_assert(back.obj("odd").channels.get(1) == 2.5);
    }
    ChannelBlock changed = o.channels, read = o.channels;
    changed.set(1, 3.0);
    if (direct) {
      o.channels = changed;
      save(inB.lib);
      o.channels = read;
    } else {
      must(writeTransform(inB.ctx, h, changed));
      must(writeTransform(inB.ctx, h, read));
    }
    test_assert(countNamed(o.unreadFields(), "size") == 0);
    Loaded back(a, save(inB.lib));
    test_assert(back.obj("odd").channels.get(1) == 0.0);
  }
}

/* A save of what a load gave, with nothing changed, is the file: an object that waits for
 * its type, one with values its type refuses, and one with fields kept whole. (A build's
 * first save of another build's file is in its own layout, which is no other change.) */
void testSameBytes()
{
  IoDoc a, b, none;
  a.addEveryKind(0);
  b.addEveryKind(1);
  const BlockHandle h = a.object("odd");
  Object &o = a.obj(h);
  o.setTransformType("io.type");
  o.channels = a.rt.ext<TransformRegistry>().find("io.type")->defaults();
  o.channels.set(1, 2.5);
  o.channels.set(4, 8.0);
  const Bytes fromA = save(*a.lib);
  {
    Loaded waits(none, fromA);
    test_assert(waits.obj("odd").unreadFields().size() > 0);
    test_assert(same(save(waits.lib), fromA));
  }
  Bytes fromB;
  {
    Loaded inB(b, fromA);
    test_assert(inB.obj("odd").unreadFields().size() == 2);
    fromB = save(inB.lib);
  }
  {
    Loaded again(b, fromB);
    test_assert(same(save(again.lib), fromB));
    Loaded waits(none, fromB);
    /* B left its `size` out, for the value it refused (2.5) stands in: a build that keeps
     * every field whole keeps that it was left out. */
    test_assert(same(save(waits.lib), fromB));
  }
  /* Fields kept whole, and two of a name, written by hand. */
  b.lib->setAuditRelations(false);
  UnreadFields kept;
  BlockHandle k;
  must(readInto(b, kObjectType, mixed(b, b.loose("target"), &kept), &k));
  b.lib->setFlag(k, BlockFlags::Root, true);
  const Bytes mine = save(*b.lib);
  Loaded again(b, mine);
  test_assert(same(save(again.lib), mine));
}

/* The best of three reads of an object with `n` fields no channel takes, in seconds. */
double readTime(IoDoc &d, int n)
{
  Vector<BlockEntry> plain;
  for (int i = 0; i < n; i++) {
    BlockEntry e;
    e.name = ("f" + std::to_string(i)).c_str();
    e.value = PropValue::ofFloat(i);
    plain.append(std::move(e));
  }
  ObjectFields f(d);
  Result<UnreadFields> kept =
      UnreadFields().withPlain(std::span<const BlockEntry>(plain.data(), size_t(plain.size())));
  must(kept.status());
  f.kept = std::move(kept).value();
  f.value("transformType", PropValue::ofString(kTrsTransform));
  const BlockPayload p = f.payload();
  double best = 1e30;
  for (int rep = 0; rep < 3; rep++) {
    const auto t0 = std::chrono::steady_clock::now();
    BlockHandle h;
    must(readInto(d, kObjectType, p, &h));
    const std::chrono::duration<double> t = std::chrono::steady_clock::now() - t0;
    best = std::min(best, t.count());
    test_assert(d.obj(h).unreadFields().size() == n);
  }
  return best;
}

/* 32 times the fields: linear is 32 times the time, n log n about 46, quadratic 1,024. The
 * bound is 96, which quadratic code misses by ten times. */
void testLinearRead()
{
  IoDoc d;
  const double small = readTime(d, 2048), large = readTime(d, 65536);
  printf("a read of 2,048 fields: %.2f ms; of 65,536: %.2f ms (%.1f times)\n",
         small * 1e3, large * 1e3, large / small);
  test_assert(large < 96 * small);
}

} // namespace

int main()
{
  testNothingLost();
  testNoResurrection();
  testSameBytes();
  testLinearRead();
  return test_end();
}
