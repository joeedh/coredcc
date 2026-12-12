/* coredcc.Object against master, continued (the object schema plan's fifth review): a kept
 * field that a definition of this build would take by its name. A payload whose layout is
 * this build's is read by position, so its kept fields stay kept; and an own field a kept
 * field is named like is written present, so a build that reads by name takes the object's
 * own value. States read as in test_scene_object_differential.cc (object_state.h). */
#include "object_state.h"

#include "coredcc/command/block_snapshot.h"
#include "coredcc/lib/duplicate.h"

#include <cstring>
#include <string>

test_init;

using namespace scene_test;

namespace {

/* What the object has of its own: its parent and data set or not, its flags and locks. */
std::string ownOf(const Library &lib, BlockHandle h)
{
  if (!h || !lib.get(h) || !lib.get(h)->clientData()) {
    return "no object";
  }
  const Object &o = *static_cast<const Object *>(lib.get(h)->clientData());
  ObjectInfo info;
  ChannelBlock ch;
  o.read(info, ch);
  return "parent=" + std::to_string(int(!o.parent.cell().isNull())) +
         " data=" + std::to_string(int(!o.data.cell().isNull())) +
         " flags=" + std::to_string(int(o.flags)) + " locks=" + std::to_string(info.locks);
}

constexpr const char *kOwnDefault = "parent=0 data=0 flags=0 locks=0";

/* X1 and X1b of the review: a TRS object with a kept Float `size`, changed to io.type
 * (whose `size` is a Float), through a snapshot edit, its undo and redo, a copy, a save and
 * a load, and back to TRS. Master's result (X1b: its object-level field; X1, the same
 * value as a channel entry, master hid under io.type and lost in the snapshot): the field
 * is kept throughout. The branch before the fifth review lost it at the undo. */
void testKeptSizeThroughUndo()
{
  IoDoc d;
  d.addEveryKind(0);
  ObjectFields f(d);
  f.plain("size", PropValue::ofFloat(2.5));
  BlockHandle h;
  must(readInto(d, kObjectType, thisBuild(d, f.kept, kTrsTransform, false), &h));
  d.lib->setFlag(h, BlockFlags::Root, true);
  constexpr const char *kIo0 = "io.type ch=[0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,1] fields=[ size:F2.5 ]";
  constexpr const char *kIo1 = "io.type ch=[1,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,1] fields=[ size:F2.5 ]";
  constexpr const char *kTrs = "core.transform.trs ch=[0,0,0,0,0,0,0,0,0,0,1,1,1,1] fields=[ size:F2.5 ]";
  expect("X1 read", state(*d.lib, h), kTrs);
  changeType(*d.ctx, h, typeIn(d, "io.type"));
  expect("X1 io.type", state(*d.lib, h), kIo0);
  {
    BlockSnapshot snap;
    must(snap.willChange(*d.ctx, h));
    ChannelBlock c = d.objRaw(h).channels;
    c.set(0, 1);
    must(writeTransform(*d.ctx, h, c));
    must(snap.end(*d.ctx));
    snap.undo(*d.ctx);
    expect("X1 edit, snapshot undo", state(*d.lib, h), kIo0);
    must(snap.redo(*d.ctx));
    expect("X1 snapshot redo", state(*d.lib, h), kIo1);
  }
  Result<IdMap> ids = duplicateBlocks(*d.lib, std::span<const BlockHandle>(&h, 1));
  must(ids.status());
  const BlockHandle copy = d.lib->find(ids->find(d.idOf(h)));
  expect("X1 copy", state(*d.lib, copy), kIo1);
  must(d.lib->markDeleted(copy));
  {
    const Bytes first = saved(*d.lib);
    Loaded l(d, first);
    expect("X1 saved and loaded", state(l.lib, l.byName("read")), kIo1);
    test_assert(same(saved(l.lib), first));
    changeType(l.ctx, l.byName("read"), typeIn(d, kTrsTransform));
    expect("X1 loaded, back to TRS", state(l.lib, l.byName("read")), kTrs);
  }
  changeType(*d.ctx, h, typeIn(d, kTrsTransform));
  expect("X1 back to TRS", state(*d.lib, h), kTrs);
}

/* A kept field named like each own field, of a value the own field's def would take: a
 * pointer `parent` and `data`, Int `transformVersion` 3 and `flags` 1, String `locks`
 * naming a channel and `transformType` naming another type. */
ObjectFields &withOwnName(ObjectFields &f, IoDoc &d, BlockHandle target, ObjectFields &ptrs,
                          int which)
{
  switch (which) {
  case detail::kObjTransformType:
    return f.plain("transformType", PropValue::ofString(kMatrixTransform));
  case detail::kObjTransformVersion:
    return f.plain("transformVersion", PropValue::ofInt(3));
  case detail::kObjFlags:
    return f.plain("flags", PropValue::ofInt(1));
  case detail::kObjLocks:
    return f.plain("locks", PropValue::ofString("location"));
  case detail::kObjParent:
    ptrs.pointer("parent", target);
    return f.keep(ptrs);
  default:
    ptrs.pointer("data", target, kObjectDataStruct);
    (void)d;
    return f.keep(ptrs);
  }
}

/* X4, X7 and the rest of the six: typed (TRS) and waiting (io.gone), the kept field stays
 * kept and the object's own values are its defaults, through a read, a save and a load,
 * and a second save of the same bytes. Master kept such a field as an entry; the branch
 * before the fifth review made it the object's own value (X4: a parent; X7: flags 1, and
 * a version that failed the read). */
void testOwnNames()
{
  for (const bool waiting : {false, true}) {
    for (int which = 0; which < detail::kObjOwnFields; which++) {
      const std::string at = std::string(waiting ? "waiting, " : "typed, ") +
                             detail::objectFieldName(which);
      IoDoc d;
      const BlockHandle target = d.loose("target");
      ObjectFields ptrs(d);
      ObjectFields f(d);
      withOwnName(f, d, target, ptrs, which);
      d.lib->setAuditRelations(false);
      BlockHandle h;
      const Status read = readInto(
          d, kObjectType, thisBuild(d, f.kept, waiting ? "io.gone" : kTrsTransform, waiting), &h);
      d.lib->setAuditRelations(true);
      if (!read.ok()) {
        printf("%s: %s\n", at.c_str(), read.message());
      }
      test_assert(read.ok());
      if (!read.ok()) {
        continue;
      }
      d.lib->setFlag(h, BlockFlags::Root, true);
      const UnreadFields kept = d.obj(h).unreadFields();
      expect((at + ", read").c_str(), ownOf(*d.lib, h), kOwnDefault);
      test_assert(kept.size() == 1 &&
                  strcmp(kept[0].name.c_str(), detail::objectFieldName(which)) == 0);
      const Bytes first = saved(*d.lib);
      Loaded l(d, first);
      expect((at + ", loaded").c_str(), ownOf(l.lib, l.byName("read")), kOwnDefault);
      test_assert(l.obj("read").unreadFields() == kept);
      test_assert(same(saved(l.lib), first));
    }
  }
}

/* What `h` keeps of the name `name`: each such field's kind (object_state.h's kindOf). */
std::string keptNamed(const Library &lib, BlockHandle h, const char *name)
{
  if (!h || !lib.get(h) || !lib.get(h)->clientData()) {
    return "no object";
  }
  std::string s;
  for (const BlockEntry &e : static_cast<const Object *>(lib.get(h)->clientData())->unreadFields()) {
    s += strcmp(e.name.c_str(), name) == 0 ? kindOf(e) + " " : "";
  }
  return s;
}

/* The same fields read by builds whose layout differs: A's io.type v0 by B's io.type v1 (an
 * upgrade, by name), and B's file back in A (by name); and an object that waits for io.type
 * in a build without it, then loaded in A and in B. The kept field stays kept, and the own
 * values are the object's: an own role read by name takes only the last field of its name,
 * which a writer of this build writes present when it keeps one of that name. Master kept
 * such a field as an entry, apart from the own fields. The branch before the sixth review
 * gave the kept field to the own role, and lost it. */
void testOwnNamesOtherBuild()
{
  for (int which = 0; which < detail::kObjOwnFields; which++) {
    const char *name = detail::objectFieldName(which);
    const std::string at = std::string("other build, ") + name;
    IoDoc a, b;
    a.addEveryKind(0);
    b.addEveryKind(1);
    const BlockHandle target = a.loose("target");
    a.lib->setFlag(target, BlockFlags::Root, true);
    ObjectFields ptrs(a);
    ObjectFields f(a);
    withOwnName(f, a, target, ptrs, which);
    a.lib->setAuditRelations(false);
    BlockHandle h;
    must(readInto(a, kObjectType, thisBuild(a, f.kept, "io.type", false), &h));
    a.lib->setAuditRelations(true);
    a.lib->setFlag(h, BlockFlags::Root, true);
    const std::string want = keptNamed(*a.lib, h, name);
    test_assert(want != "");
    Loaded inB(b, saved(*a.lib));
    expect((at + ", in B").c_str(), ownOf(inB.lib, inB.byName("read")), kOwnDefault);
    expect((at + ", in B, kept").c_str(), keptNamed(inB.lib, inB.byName("read"), name), want.c_str());
    test_assert(strcmp(inB.obj("read").transformType().c_str(), "io.type") == 0);
    Loaded back(a, saved(inB.lib));
    expect((at + ", back in A").c_str(), ownOf(back.lib, back.byName("read")), kOwnDefault);
    expect((at + ", back in A, kept").c_str(), keptNamed(back.lib, back.byName("read"), name),
           want.c_str());
    /* Waiting in a build without io.type, then loaded where it is, in A and in B. */
    IoDoc none;
    const BlockHandle t2 = none.loose("target");
    none.lib->setFlag(t2, BlockFlags::Root, true);
    ObjectFields ptrs2(none);
    ObjectFields g(none);
    withOwnName(g, none, t2, ptrs2, which);
    none.lib->setAuditRelations(false);
    BlockHandle w;
    must(readInto(none, kObjectType, thisBuild(none, g.kept, "io.type", true), &w));
    none.lib->setAuditRelations(true);
    none.lib->setFlag(w, BlockFlags::Root, true);
    const Bytes waiting = saved(*none.lib);
    Loaded arrived(a, waiting);
    expect((at + ", waiting, then in A").c_str(), ownOf(arrived.lib, arrived.byName("read")),
           kOwnDefault);
    expect((at + ", waiting, then in A, kept").c_str(),
           keptNamed(arrived.lib, arrived.byName("read"), name), want.c_str());
    Loaded arrivedB(b, waiting);
    expect((at + ", waiting, then in B").c_str(), ownOf(arrivedB.lib, arrivedB.byName("read")),
           kOwnDefault);
    expect((at + ", waiting, then in B, kept").c_str(),
           keptNamed(arrivedB.lib, arrivedB.byName("read"), name), want.c_str());
  }
}

/* A payload with a kept `flags` 1 and the own `flags` absent, read by name (B's io.type v1):
 * a writer older than the fifth review left the own field out when it was the default, and
 * a hand-built file may too. The own role takes only the last field of its name; that one
 * is absent, so the object's flags stay 0, and the kept field is kept. */
void testOwnNameAbsent()
{
  IoDoc a, b;
  a.addEveryKind(0);
  b.addEveryKind(1);
  ObjectFields f(a);
  f.plain("flags", PropValue::ofInt(1));
  BlockHandle h;
  must(readInto(b, kObjectType, thisBuild(a, f.kept, "io.type", false), &h));
  expect("own field absent, read by name", ownOf(*b.lib, h), kOwnDefault);
  expect("own field absent, read by name, kept", keptNamed(*b.lib, h, "flags"), "I1 ");
}

} // namespace

int main()
{
  testKeptSizeThroughUndo();
  testOwnNames();
  testOwnNamesOtherBuild();
  testOwnNameAbsent();
  return test_end();
}
