/* coredcc.Object against master: the fourth review's sequences, each pinned to the result
 * master's libraries gave for it (the object schema plan's "Fourth review"). Master can't
 * be linked here, so each expectation is a literal, commented "master's result" or
 * "differs from master: ..." where this build does better.
 *
 * A state reads `type ch=[channels] fields=[...]`, the fields being unreadFields() then
 * unread(), each `name:kind`. Master had two lists (its object-level fields, then the
 * channel section's entries); in each case here their order is the file's, as this build's
 * one list is. A field kept whole without a plain value reads `whole` (`+ref` with
 * references): master printed a pointer as Ptr and a list as List. A kept Quat reads as the
 * Vec4 its bytes are (T7), which master, holding its value, printed as T9. */
#include "io_doc.h"

#include "coredcc/command/block_snapshot.h"
#include "coredcc/lib/duplicate.h"
#include "coredcc/lib/read_fields.h"
#include "coredcc/scene/commands.h"

#include <functional>
#include <string>

test_init;

using namespace scene_test;

namespace {

std::string valText(const PropValue &v)
{
  char buf[96];
  switch (v.type()) {
  case PropValue::Type::Float:
    snprintf(buf, sizeof buf, "F%g", v.asFloat());
    return buf;
  case PropValue::Type::Int:
    snprintf(buf, sizeof buf, "I%lld", (long long)v.asInt());
    return buf;
  case PropValue::Type::String:
    return std::string("S'") + v.asString().c_str() + "'";
  default:
    snprintf(buf, sizeof buf, "T%d", int(v.type()));
    return buf;
  }
}

std::string kindOf(const BlockEntry &e)
{
  const std::string refs = e.refs.size() ? "+ref" : "";
  if (e.unknownTag == kKeptFieldTag) {
    if (!e.value.asBool()) {
      return "absent";
    }
    if (std::optional<PropValue> v = plainKeptValue(e)) {
      return valText(*v) + refs;
    }
    return "whole" + refs;
  }
  return e.unknownTag ? "whole" + refs : valText(e.value) + refs;
}

std::string chText(const ChannelBlock &c)
{
  std::string s;
  for (int i = 0; i < c.size(); i++) {
    char b[32];
    snprintf(b, sizeof b, "%s%g", i ? "," : "", c.get(i));
    s += b;
  }
  return s;
}

/* The state of `h`, as the header says; with `target`, its users and whether it lives. */
std::string state(const Library &lib, BlockHandle h, BlockHandle target = BlockHandle())
{
  if (!h || !lib.get(h) || !lib.get(h)->clientData()) {
    return "no object";
  }
  const Object &o = *static_cast<const Object *>(lib.get(h)->clientData());
  std::string s = std::string(o.transformType().c_str()) + " ch=[" + chText(o.channels) +
                  "] fields=[";
  for (const BlockEntry &e : o.unreadFields()) {
    s += " " + std::string(e.name.c_str()) + ":" + kindOf(e);
  }
  for (const BlockEntry &e : o.unread()) {
    s += " " + std::string(e.name.c_str()) + ":" + kindOf(e);
  }
  s += " ]";
  if (target) {
    s += " users=" + std::to_string(lib.get(target) ? int(lib.usersOf(target).size()) : -1);
  }
  const Status audit = lib.auditRelations();
  return audit.ok() ? s : s + " audit: " + audit.message();
}

void expect(const char *where, const std::string &got, const char *want)
{
  if (got != want) {
    printf("%s:\n  got  %s\n  want %s\n", where, got.c_str(), want);
  }
  test_assert(got == want);
}

Bytes saved(const Library &lib)
{
  Result<Bytes> b = saveLibrary(lib);
  must(b.status());
  return b.ok() ? *b : Bytes();
}

const TransformType &typeIn(IoDoc &d, const char *name)
{
  return *d.rt.ext<TransformRegistry>().find(name);
}

/* Build A's file: io.type of version 0 with `size` 2.5 and its `extra` 8, 9, 10. */
Bytes fileOfA(IoDoc &a, double size)
{
  const BlockHandle h = a.object("odd");
  Object &o = a.obj(h);
  o.setTransformType("io.type");
  o.channels = typeIn(a, "io.type").defaults();
  o.channels.set(1, size);
  o.channels.set(4, 8.0);
  o.channels.set(5, 9.0);
  o.channels.set(6, 10.0);
  return saved(*a.lib);
}

/* ObjectChanges: to another type with its defaults. */
void changeType(Context &ctx, BlockHandle h, const TransformType &t)
{
  ObjectChanges ch;
  ObjectChanges::Values v;
  const ChannelBlock c = t.defaults();
  const TypeId id = t.id();
  v.channels = &c;
  v.type = &id;
  must(ch.write(ctx, h, v));
}

constexpr const char *kA0 = "io.type ch=[0,0,0,1,8,9,10,0,0,0,0,0,0,0,0,0,1] fields=[ ]";
constexpr const char *kB0 = "io.type ch=[0,0,0,21,0,0,0,0,0,0,0,0,0,1] fields=[ size:F2.5 extra:T6 ]";

/* A to B (B has no `extra`, and an Int `size` that refuses 2.5) and back, ten rounds, B
 * editing `on` each time. The file stays the same size (master's: 993 bytes; this build
 * writes a schema, and its file is larger). */
void testRounds()
{
  IoDoc a, b;
  a.addEveryKind(0);
  b.addEveryKind(1);
  Bytes f = fileOfA(a, 2.5);
  size_t size = 0;
  for (int r = 0; r < 10; r++) {
    Loaded inB(b, f);
    ChannelBlock c = inB.obj("odd").channels;
    c.set(0, r % 2);
    must(writeTransform(inB.ctx, inB.byName("odd"), c));
    if (r == 0) { /* master's result */
      expect("S1 B, round 0", state(inB.lib, inB.byName("odd")), kB0);
    }
    if (r == 9) { /* master's result */
      expect("S1 B, round 9", state(inB.lib, inB.byName("odd")),
             "io.type ch=[1,0,0,21,0,0,0,0,0,0,0,0,0,1] fields=[ extra:T6 ]");
    }
    f = saved(inB.lib);
    Loaded inA(a, f);
    if (r == 0 || r == 9) { /* master's result */
      expect("S1 A", state(inA.lib, inA.byName("odd")),
             r == 0 ? "io.type ch=[0,0,0,1,8,9,10,0,0,0,0,0,0,0,0,0,1] fields=[ ]"
                    : "io.type ch=[1,0,0,1,8,9,10,0,0,0,0,0,0,0,0,0,1] fields=[ ]");
    }
    f = saved(inA.lib);
    test_assert(r < 2 || f.size() == size); /* master's: stable from round 0 */
    size = f.size();
  }
}

/* B's `size` untouched, set to 7, set to 7 and back, and through ObjectChanges with an
 * undo and a redo; each saved and read by A. */
void testSizeEdits()
{
  IoDoc a, b;
  a.addEveryKind(0);
  b.addEveryKind(1);
  const Bytes fromA = fileOfA(a, 2.5);
  const auto inA = [&](const Library &lib) {
    Loaded l(a, saved(lib));
    return state(l.lib, l.byName("odd"));
  };
  constexpr const char *kB7 =
      "io.type ch=[0,7,0,21,0,0,0,0,0,0,0,0,0,1] fields=[ size:F2.5 extra:T6 ]";
  constexpr const char *kA7 = "io.type ch=[0,7,0,1,8,9,10,0,0,0,0,0,0,0,0,0,1] fields=[ ]";
  {
    Loaded inB(b, fromA);
    expect("S2 B loaded", state(inB.lib, inB.byName("odd")), kB0); /* master's result */
    expect("S2 A, untouched", inA(inB.lib), kA0);                   /* master's result */
  }
  {
    Loaded inB(b, fromA);
    ChannelBlock c = inB.obj("odd").channels;
    c.set(1, 7);
    must(writeTransform(inB.ctx, inB.byName("odd"), c));
    expect("S2 B set 7", state(inB.lib, inB.byName("odd")), kB7); /* master's result */
    expect("S2 A after 7", inA(inB.lib), kA7);                     /* master's result */
  }
  {
    Loaded inB(b, fromA);
    ChannelBlock c0 = inB.obj("odd").channels, c = c0;
    c.set(1, 7);
    must(writeTransform(inB.ctx, inB.byName("odd"), c));
    must(writeTransform(inB.ctx, inB.byName("odd"), c0));
    expect("S2 B 7 and back", state(inB.lib, inB.byName("odd")), kB0); /* master's result */
    expect("S2 A after 7 and back", inA(inB.lib), kA0);                 /* master's result */
  }
  {
    Loaded inB(b, fromA);
    ChannelBlock c = inB.obj("odd").channels;
    c.set(1, 7);
    ObjectChanges ch;
    ObjectChanges::Values v;
    v.channels = &c;
    must(ch.write(inB.ctx, inB.byName("odd"), v));
    ch.undo(inB.ctx);
    expect("S2 B undone", state(inB.lib, inB.byName("odd")), kB0); /* master's result */
    expect("S2 A after the undo", inA(inB.lib), kA0);              /* master's result */
    must(ch.redo(inB.ctx));
    expect("S2 B redone", state(inB.lib, inB.byName("odd")), kB7); /* master's result */
    expect("S2 A after the redo", inA(inB.lib), kA7);              /* master's result */
  }
}

/* A TRS object of a newer build: `tag` and a pointer `material`, with `pointers`; a
 * pointer `scale` and a list `location` named like TRS channels, with `channelNamed`. */
BlockHandle newerObject(IoDoc &d, BlockHandle target, bool channelNamed, bool pointers)
{
  ObjectFields ptrs(d);
  if (pointers) {
    ptrs.pointer("material", target);
  }
  if (channelNamed) {
    ptrs.pointer("scale", target);
  }
  ObjectFields f(d);
  f.plain("tag", PropValue::ofString("t"));
  if (pointers) {
    f.keep(ptrs);
  }
  if (channelNamed) {
    Vector<PropValue> items;
    items.append(PropValue::ofFloat(1));
    f.plain("location", PropValue::ofList(std::move(items)));
  }
  f.value("transformType", PropValue::ofString(kTrsTransform));
  d.lib->setAuditRelations(false);
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  d.lib->setAuditRelations(true);
  d.lib->setFlag(h, BlockFlags::Root, true);
  return h;
}

constexpr const char *kTrs0 = "core.transform.trs ch=[0,0,0,0,0,0,0,0,0,0,1,1,1,1]";
constexpr const char *kMatrix0 = "core.transform.matrix ch=[1,0,0,0,1,0,0,0,1,0,0,0]";

std::string with(const char *channels, const char *rest)
{
  return std::string(channels) + rest;
}

/* To matrix and back, saved under each, with all four fields. */
void testTypeChangeAll()
{
  IoDoc d;
  const BlockHandle target = d.loose("target");
  const BlockHandle h = newerObject(d, target, true, true);
  const char *all = " fields=[ tag:S't' material:whole+ref scale:whole+ref location:whole ] users=1";
  expect("S3 read", state(*d.lib, h, target), with(kTrs0, all).c_str()); /* master's result */
  ChannelBlock c = d.objRaw(h).channels;
  for (int i = 0; i < c.size(); i++) {
    c.set(i, c.get(i) + 0.5);
  }
  must(writeTransform(*d.ctx, h, c));
  expect("S3 every channel edited", state(*d.lib, h, target), /* master's result */
         "core.transform.trs ch=[0.5,0.5,0.5,0.5,0.5,0.5,0.5,0.5,0.5,0.5,1.5,1.5,1.5,1.5] "
         "fields=[ tag:S't' material:whole+ref scale:whole+ref location:whole ] users=1");
  changeType(*d.ctx, h, typeIn(d, kMatrixTransform));
  /* Differs from master: master hid `scale` and `location` under matrix (still counting
   * the user, so users=1 both ways), and lost them in a save. */
  expect("S3 matrix", state(*d.lib, h, target), with(kMatrix0, all).c_str());
  must(d.lib->collect().status());
  expect("S3 matrix, collected", state(*d.lib, h, target), with(kMatrix0, all).c_str());
  {
    /* Differs from master: the save failed on this branch before the fix ("forEachRef
     * reports a reference that serialize didn't write"); master saved, without `scale`
     * and `location`, and so had them no more after the load and back to TRS. */
    Loaded l(d, saved(*d.lib));
    const BlockHandle lh = l.byName("read"), lt = l.byName("target");
    expect("S3 matrix saved and loaded", state(l.lib, lh, lt), with(kMatrix0, all).c_str());
    changeType(l.ctx, lh, typeIn(d, kTrsTransform));
    expect("S3 loaded, back to TRS", state(l.lib, lh, lt), with(kTrs0, all).c_str());
  }
  changeType(*d.ctx, h, typeIn(d, kTrsTransform));
  expect("S3 back to TRS", state(*d.lib, h, target), with(kTrs0, all).c_str()); /* master's */
  Loaded l(d, saved(*d.lib));
  expect("S3 TRS saved and loaded", state(l.lib, l.byName("read"), l.byName("target")),
         with(kTrs0, all).c_str()); /* master's result */
}

/* The object-level fields alone: `tag` and `material`, then `tag` alone. */
void testTypeChangeOwnFields()
{
  for (const bool pointer : {true, false}) {
    IoDoc d;
    const BlockHandle target = d.loose("target");
    const BlockHandle h = newerObject(d, target, false, pointer);
    const BlockHandle t = pointer ? target : BlockHandle(); /* users, when it has one */
    const char *f = pointer ? " fields=[ tag:S't' material:whole+ref ] users=1" : " fields=[ tag:S't' ]";
    expect("S3b read", state(*d.lib, h, t), with(kTrs0, f).c_str()); /* master's result */
    changeType(*d.ctx, h, typeIn(d, kMatrixTransform));
    expect("S3b matrix", state(*d.lib, h, t), with(kMatrix0, f).c_str()); /* master's */
    const Result<BlockPayload> p = writePayload(*d.lib, h);
    must(p.status()); /* master's result: ok; this branch before the fix failed the save */
    must(checkPayloadRefs(*d.lib, h, *p));
    Loaded l(d, saved(*d.lib));
    const BlockHandle lh = l.byName("read"), lt = pointer ? l.byName("target") : BlockHandle();
    expect("S3b loaded", state(l.lib, lh, lt), with(kMatrix0, f).c_str()); /* master's */
    changeType(l.ctx, lh, typeIn(d, kTrsTransform));
    /* Master's result; without the pointer this branch lost `tag` before the fix. */
    expect("S3b loaded, TRS", state(l.lib, lh, lt), with(kTrs0, f).c_str());
    Loaded again(d, saved(l.lib));
    expect("S3b again",
           state(again.lib, again.byName("read"), pointer ? again.byName("target") : BlockHandle()),
           with(kTrs0, f).c_str()); /* master's result */
  }
}

/* An object that waits for its type: the type arrives after the load, an edit, a save read
 * by a build without the type, then by A. Then one written while it waits. */
void testArrival()
{
  IoDoc a, n, n2;
  a.addEveryKind(0);
  const Bytes fromA = fileOfA(a, 2.5);
  constexpr const char *kWaiting = "io.type ch=[] fields=[ on:T1 size:F2.5 count:I0 "
                                   "mode:S'ONE' extra:T6 at:T5 four:T7 turn:T7 ]";
  constexpr const char *kEdited = "io.type ch=[1,2.5,0,1,8,9,10,0,0,0,0,0,0,0,0,0,1] fields=[ ]";
  Loaded w(n, fromA);
  expect("S4 waiting", state(w.lib, w.byName("odd")), kWaiting); /* master's result */
  n.addEveryKind(0);
  ObjectInfo info;
  ChannelBlock ch;
  w.obj("odd").read(info, ch);
  expect("S4 after the type", state(w.lib, w.byName("odd")), /* master's result */
         "io.type ch=[0,2.5,0,1,8,9,10,0,0,0,0,0,0,0,0,0,1] fields=[ ]");
  ChannelBlock c = w.obj("odd").channels;
  c.set(0, 1);
  must(writeTransform(w.ctx, w.byName("odd"), c));
  expect("S4 edited", state(w.lib, w.byName("odd")), kEdited); /* master's result */
  Loaded none(n2, saved(w.lib));
  expect("S4 no-type build", state(none.lib, none.byName("odd")), /* master's result */
         "io.type ch=[] fields=[ on:T1 size:F2.5 count:I0 mode:S'ONE' extra:T6 at:T5 four:T7 "
         "turn:T7 ]");
  Loaded back(a, saved(none.lib));
  expect("S4 A", state(back.lib, back.byName("odd")), kEdited); /* master's result */
  /* Differs from master: written two numbers while waiting, it keeps the fields it had,
   * where master dropped them (`fields=[ ]` both times). */
  IoDoc n3;
  Loaded w3(n3, fromA);
  ChannelBlock two(2);
  two.set(0, 4);
  must(writeTransform(w3.ctx, w3.byName("odd"), two));
  const std::string kept = std::string("io.type ch=[4,0]") + (kWaiting + strlen("io.type ch=[]"));
  expect("S4 written 2 numbers", state(w3.lib, w3.byName("odd")), kept.c_str());
  Loaded back3(a, saved(w3.lib));
  expect("S4 A after it", state(back3.lib, back3.byName("odd")), kept.c_str());
}

/* B changes A's object to matrix, saves, loads, changes it back, and A reads it; then the
 * same without the save under matrix. */
void testTypeChangeBetweenBuilds()
{
  IoDoc a, b;
  a.addEveryKind(0);
  b.addEveryKind(1);
  const Bytes fromA = fileOfA(a, 2.5);
  constexpr const char *kBack =
      "io.type ch=[0,0,0,22,0,0,0,0,0,0,0,0,0,1] fields=[ size:F2.5 extra:T6 ]";
  constexpr const char *kAExtra = "io.type ch=[0,0,0,2,8,9,10,0,0,0,0,0,0,0,0,0,1] fields=[ ]";
  {
    /* Differs from master: master hid and then lost `size` and `extra` in the save under
     * matrix (B: `fields=[ ]` each time; A: extra 0,0,0). They stay, and A has its 8, 9,
     * 10 back. */
    Loaded inB(b, fromA);
    changeType(inB.ctx, inB.byName("odd"), typeIn(b, kMatrixTransform));
    expect("S5 B matrix", state(inB.lib, inB.byName("odd")),
           with(kMatrix0, " fields=[ size:F2.5 extra:T6 ]").c_str());
    Loaded inB2(b, saved(inB.lib));
    expect("S5 B matrix loaded", state(inB2.lib, inB2.byName("odd")),
           with(kMatrix0, " fields=[ size:F2.5 extra:T6 ]").c_str());
    changeType(inB2.ctx, inB2.byName("odd"), typeIn(b, "io.type"));
    expect("S5 B io.type", state(inB2.lib, inB2.byName("odd")), kBack);
    Loaded inA(a, saved(inB2.lib));
    expect("S5 A", state(inA.lib, inA.byName("odd")), kAExtra);
  }
  {
    Loaded inB(b, fromA);
    changeType(inB.ctx, inB.byName("odd"), typeIn(b, kMatrixTransform));
    changeType(inB.ctx, inB.byName("odd"), typeIn(b, "io.type"));
    expect("S5 B matrix and back", state(inB.lib, inB.byName("odd")), kBack); /* master's */
    Loaded inA(a, saved(inB.lib));
    expect("S5 A, no save", state(inA.lib, inA.byName("odd")), kAExtra); /* master's result */
  }
}

/* ---- upgrades ---- */

struct Up {
  std::function<Status(uint32_t, ChannelEntries &)> fn;
  mutable int calls = 0;
  TransformState evaluate(const EvalContext &, const TransformState &p) const
  {
    return p;
  }
  Status setWorld(const EvalContext &,
                  const mat4d &,
                  const TransformState &,
                  SetWorldMode,
                  ChannelBlock &) const
  {
    return Status::error(StatusCode::Unsupported, "Up");
  }
  Status upgrade(uint32_t version, ChannelEntries &channels) const
  {
    calls++;
    return fn(version, channels);
  }
  static lbt::Struct<Up> *defineBindings()
  {
    auto *st = new lbt::Struct<Up>("differential::Up", sizeof(Up));
    BIND_STRUCT_METHOD(st, evaluate, MARGS("ctx", "parent"));
    BIND_STRUCT_METHOD(st, setWorld, MARGS("current", "target", "parent", "mode", "out"));
    BIND_STRUCT_METHOD(st, upgrade, MARGS("version", "channels"));
    return st;
  }
};

Up *addVersioned(IoDoc &d, uint32_t version, std::function<Status(uint32_t, ChannelEntries &)> fn)
{
  TransformTypeInfo info;
  info.name = "io.versioned";
  info.version = version;
  info.channels.append(PropertyDef::floatProp(version >= 2 ? "scale" : "size"));
  info.channels.append(PropertyDef::floatProp("extra"));
  must(registerImpl<TransformModel, Up>(d.rt, "io.versioned#up"));
  Up *u = litestl::alloc::New<Up>("Up");
  u->fn = std::move(fn);
  must(d.rt.ext<TransformRegistry>()
           .add(std::move(info), own<TransformModel>(d.rt, "io.versioned#up", u).value())
           .status());
  return u;
}

/* io.versioned at `version`, saved by a build without the type: size 3, extra 5, a pointer
 * `linked`, lists `p` and `q` alike, and a list `r` of other bytes. */
BlockHandle versionedObject(IoDoc &d, BlockHandle target, uint32_t version)
{
  const auto list = [](double x) {
    Vector<PropValue> items;
    items.append(PropValue::ofFloat(x));
    return PropValue::ofList(std::move(items));
  };
  ObjectFields f(d, typedRecord("io.versioned", version));
  f.value("transformType", PropValue::ofString("io.versioned"));
  if (version) {
    f.value("transformVersion", PropValue::ofInt(version));
  }
  f.value("size", PropValue::ofFloat(3)).value("extra", PropValue::ofFloat(5));
  f.pointer("linked", target);
  f.value("p", list(1)).value("q", list(1)).value("r", list(2));
  d.lib->setAuditRelations(false);
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  d.lib->setAuditRelations(true);
  d.lib->setFlag(h, BlockFlags::Root, true);
  return h;
}

struct UpgradeWant {
  const char *constRead;    /* the channels a const read gives */
  const char *afterConst;   /* the state after it */
  const char *afterRead;    /* after readObject */
  const char *loaded;       /* saved and loaded */
};

constexpr const char *kVersionedWaiting =
    "io.versioned ch=[] fields=[ size:F3 extra:F5 linked:whole+ref p:whole q:whole r:whole ] "
    "users=1";

void upgradeCase(const char *what,
                 uint32_t typeVersion,
                 uint32_t fileVersion,
                 std::function<Status(uint32_t, ChannelEntries &)> fn,
                 const UpgradeWant &want)
{
  IoDoc d;
  const BlockHandle target = d.loose("target");
  const BlockHandle h = versionedObject(d, target, fileVersion);
  const std::string at = std::string("S6 ") + what;
  expect((at + ", waiting").c_str(), state(*d.lib, h, target), kVersionedWaiting);
  addVersioned(d, typeVersion, std::move(fn));
  ObjectInfo info;
  ChannelBlock ch;
  d.objRaw(h).read(info, ch);
  expect((at + ", const read").c_str(), "[" + chText(ch) + "]", want.constRead);
  if (d.rt.hasStickyError()) {
    d.rt.takeStickyError().ignore();
  }
  expect((at + ", after the const read").c_str(), state(*d.lib, h, target), want.afterConst);
  Result<ObjectRead> r = readObject(*d.lib, h);
  if (d.rt.hasStickyError()) {
    d.rt.takeStickyError().ignore();
  }
  expect((at + ", after readObject").c_str(), state(*d.lib, h, target), want.afterRead);
  Loaded l(d, saved(*d.lib));
  expect((at + ", saved and loaded").c_str(),
         state(l.lib, l.byName("read"), l.byName("target")), want.loaded);
}

/* The seven upgrade cases. Every result is master's. */
void testUpgrades()
{
  const auto renameScale = [](uint32_t from, ChannelEntries &c) {
    if (from < 2) {
      c.rename("size", "scale");
      c.set("scale", PropValue::ofFloat(c.get("scale").asFloat() * 2.0));
    }
    return Status();
  };
  constexpr const char *kUpgraded =
      "io.versioned ch=[6,5] fields=[ linked:whole+ref p:whole q:whole r:whole ] users=1";
  const UpgradeWant renamed{"[6,5]", kUpgraded, kUpgraded, kUpgraded};
  upgradeCase("0->2 rename size->scale x2", 2, 0, renameScale, renamed);
  upgradeCase("1->2 (file v1)", 2, 1, renameScale, renamed);
  /* A removed pointer changes the references: only readObject applies it. */
  constexpr const char *kNoLinked = "io.versioned ch=[6,5] fields=[ p:whole q:whole r:whole ]";
  upgradeCase("0->2, removes `linked`", 2, 0,
              [=](uint32_t from, ChannelEntries &c) {
                must(renameScale(from, c));
                c.remove("linked");
                return Status();
              },
              {"[]", kVersionedWaiting, (std::string(kNoLinked) + " users=0").c_str(),
               kNoLinked});
  constexpr const char *kNoP =
      "io.versioned ch=[6,5] fields=[ linked:whole+ref q:whole r:whole ] users=1";
  upgradeCase("0->2, removes `p` (q has the same bytes)", 2, 0,
              [=](uint32_t from, ChannelEntries &c) {
                must(renameScale(from, c));
                c.remove("p");
                return Status();
              },
              {"[6,5]", kNoP, kNoP, kNoP});
  /* Master's result, which this branch before the fix didn't give: it left both fields
   * under their old names. */
  constexpr const char *kRenamed =
      "io.versioned ch=[6,5] fields=[ link2:whole+ref p:whole q:whole rr:whole ] users=1";
  upgradeCase("0->2, renames `r` -> `rr` and `linked` -> `link2`", 2, 0,
              [=](uint32_t from, ChannelEntries &c) {
                must(renameScale(from, c));
                c.rename("r", "rr");
                c.rename("linked", "link2");
                return Status();
              },
              {"[6,5]", kRenamed, kRenamed, kRenamed});
  upgradeCase("0->2, fails", 2, 0,
              [](uint32_t, ChannelEntries &) {
                return Status::error(StatusCode::InvalidArgument, "no");
              },
              {"[]", kVersionedWaiting, kVersionedWaiting, kVersionedWaiting});
  upgradeCase("file v3, type v2 (newer file)", 2, 3, renameScale,
              {"[]", kVersionedWaiting, kVersionedWaiting, kVersionedWaiting});
}

/* A field kept whole that an upgrade renames keeps its type, bytes and references, and its
 * def takes the new name: a reader without the type (here, payloadFieldDefs, and a build
 * without io.versioned) sees fields and defs of the new names. */
void testRenamedDefs()
{
  IoDoc d;
  const BlockHandle target = d.loose("target");
  const BlockHandle h = versionedObject(d, target, 0);
  addVersioned(d, 2, [](uint32_t, ChannelEntries &c) {
    c.rename("size", "scale");
    c.rename("r", "rr");
    c.rename("linked", "link2");
    return Status();
  });
  must(readObject(*d.lib, h).status());
  const Result<BlockPayload> p = writePayload(*d.lib, h);
  must(p.status());
  must(checkPayloadRefs(*d.lib, h, *p));
  const Result<Vector<FieldDefInfo>> defs = payloadFieldDefs(*d.lib, *p);
  must(defs.status());
  int found = 0;
  for (const FieldDefInfo &f : defs.ok() ? *defs : Vector<FieldDefInfo>()) {
    for (const char *name : {"rr", "link2", "r", "linked"}) {
      if (strcmp(f.name.c_str(), name) == 0) {
        test_assert(name[0] != 'l' || strcmp(name, "link2") == 0);
        test_assert(strcmp(name, "r") != 0);
        test_assert(f.why.ok() && f.def && strcmp(f.def->apiName().c_str(), name) == 0);
        found++;
      }
    }
  }
  test_assert(found == 2);
  /* A build without the type keeps them under the new names, before the type's channels. */
  IoDoc other;
  BlockHandle o;
  other.lib->setAuditRelations(false);
  must(readInto(other, kObjectType, *p, &o));
  std::string names;
  for (const BlockEntry &e : other.obj(o).unreadFields()) {
    names += std::string(e.name.c_str()) + " ";
  }
  expect("renamed, read without the type", names, "link2 p q rr scale extra ");
}

/* ---- copies, append, snapshot, delete and undo ---- */

void copiesOf(IoDoc &d, BlockHandle h, BlockHandle target, const char *what, const char *want,
              const char *edited)
{
  const std::string at = std::string("S7 ") + what;
  d.lib->setFlag(h, BlockFlags::Root, true);
  expect((at + ", start").c_str(), state(*d.lib, h, target), want);
  const Bytes before = saved(*d.lib);
  Result<IdMap> ids = duplicateBlocks(*d.lib, std::span<const BlockHandle>(&h, 1));
  must(ids.status());
  const BlockHandle copy = d.lib->find(ids->find(d.idOf(h)));
  /* With a target, the copy is a second user (users=2 from here on). */
  std::string two = want;
  if (target) {
    two.replace(two.find("users=1"), 7, "users=2");
  }
  expect((at + ", copy").c_str(), state(*d.lib, copy, target), two.c_str());
  must(d.lib->markDeleted(copy));
  {
    IoDoc other;
    Result<AppendResult> r = appendLibrary(*other.ctx, view(before));
    must(r.status());
    BlockHandle ap;
    other.lib->forEach([&](BlockHandle x, const Datablock &b) {
      if (strcmp(b.name().c_str(), "read") == 0) {
        ap = x;
      }
    });
    std::string appended = want;
    if (target) {
      appended.erase(appended.find(" users=1"));
    }
    expect((at + ", appended").c_str(), state(*other.lib, ap), appended.c_str());
  }
  {
    BlockSnapshot snap;
    must(snap.willChange(*d.ctx, h));
    ChannelBlock c = d.objRaw(h).channels;
    if (c.size() > 0) {
      c.set(0, 42);
      must(writeTransform(*d.ctx, h, c));
    }
    expect((at + ", snapshot taken, edited").c_str(), state(*d.lib, h, target), edited);
    must(snap.end(*d.ctx));
    snap.undo(*d.ctx);
    expect((at + ", snapshot undone").c_str(), state(*d.lib, h, target), two.c_str());
    must(snap.redo(*d.ctx));
    expect((at + ", snapshot redone").c_str(), state(*d.lib, h, target), edited);
    snap.undo(*d.ctx);
  }
  must(d.sc().add(*d.lib, d.scene, h));
  d.ok(kDeleteObjectCommand, {{"objects", d.refsTo({h})}});
  expect((at + ", deleted").c_str(), state(*d.lib, h, target), two.c_str());
  d.undo();
  expect((at + ", delete and undo").c_str(), state(*d.lib, h, target), two.c_str());
}

/* Every result is master's. */
void testCopies()
{
  {
    IoDoc d;
    const BlockHandle target = d.loose("target");
    const BlockHandle h = newerObject(d, target, true, true);
    const char *all = " fields=[ tag:S't' material:whole+ref scale:whole+ref location:whole ]";
    copiesOf(d, h, target, "typed", (with(kTrs0, all) + " users=1").c_str(),
             (std::string("core.transform.trs ch=[42,0,0,0,0,0,0,0,0,0,1,1,1,1]") + all +
              " users=2")
                 .c_str());
  }
  {
    IoDoc a, d;
    a.addEveryKind(0);
    const BlockHandle ah = a.object("odd");
    a.obj(ah).setTransformType("io.type");
    a.obj(ah).channels = typeIn(a, "io.type").defaults();
    a.obj(ah).channels.set(1, 2.5);
    Result<BlockPayload> p = writePayload(*a.lib, ah);
    must(p.status());
    BlockHandle h;
    must(readInto(d, kObjectType, *p, &h));
    constexpr const char *kWaiting = "io.type ch=[] fields=[ on:T1 size:F2.5 count:I0 "
                                     "mode:S'ONE' extra:T6 at:T5 four:T7 turn:T7 ]";
    copiesOf(d, h, BlockHandle(), "waiting", kWaiting, kWaiting);
  }
}

} // namespace

int main()
{
  testRounds();
  testSizeEdits();
  testTypeChangeAll();
  testTypeChangeOwnFields();
  testArrival();
  testTypeChangeBetweenBuilds();
  testUpgrades();
  testRenamedDefs();
  testCopies();
  return test_end();
}
