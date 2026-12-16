/* Attachments on the datapath (the attachments plan, stage A1): `attachments` on an
 * object, a scene, a data block and a host's object type; canonical paths; posts, watchers
 * and pointer members; undo through `core.property.set` with MemberMayBeMissing, in groups
 * that attach or detach, and never through the block type's `setUndo`; what isn't listed
 * and why. A script command's fromContext input through `attachments` (stage A2). */
#include "command_doc.h"

#include "coredcc/api/attachments.h"
#include "coredcc/api/change_bus.h"
#include "coredcc/api/ref_text.h"
#include "coredcc/bind/input_spec.h"
#include "coredcc/command/attachment_commands.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/parse/path.h"

#include <cstring>
#include <string>
#include <vector>

test_init;

using namespace scene_test;

namespace {

/* ---- the test attachment type, test.Note ---- */

struct Note {
  double x = 0;
  std::string text;
  RefCell target{RefKind::OptStrong};
};

const TypeId kNote = TypeId::of("test.Note");

struct NoteProvider {
  void destroy(void *data)
  {
    litestl::alloc::Delete(static_cast<Note *>(data));
  }
  void *create(const Datablock &)
  {
    return litestl::alloc::New<Note>("Note");
  }
  Status serialize(const Datablock &, const void *data, BlockWriter &out) const
  {
    const Note &n = *static_cast<const Note *>(data);
    out.bytes().f64(n.x);
    out.bytes().str(n.text);
    out.ref(n.target);
    return Status();
  }
  static void readInto(Note &n, BlockReader &in)
  {
    n.x = in.bytes().f64();
    n.text = std::string(in.bytes().str());
    in.ref(n.target);
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Note *n = litestl::alloc::New<Note>("Note");
    readInto(*n, in);
    in.setData(n);
    return Status();
  }
  Status assign(const Datablock &, void *data, BlockReader &in)
  {
    Note read;
    readInto(read, in);
    CDCC_TRY(in.finished());
    Note &n = *static_cast<Note *>(data);
    n.x = read.x;
    n.text = read.text;
    n.target.target = read.target.target;
    return Status();
  }
  void forEachRef(const Datablock &, const void *data, RefVisitor &v) const
  {
    v.visit(const_cast<Note *>(static_cast<const Note *>(data))->target);
  }
  static lbt::Struct<NoteProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<NoteProvider>("test::NoteProvider", sizeof(NoteProvider));
    BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
    BIND_STRUCT_METHOD(st, create, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "data", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, assign, MARGS("block", "data", "in"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "data", "visitor"));
    return st;
  }
};

/* A type without a data struct. */
struct BareProvider {
  void destroy(void *data)
  {
    litestl::alloc::Delete(static_cast<Note *>(data));
  }
  void *create(const Datablock &)
  {
    return litestl::alloc::New<Note>("Note");
  }
  static lbt::Struct<BareProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<BareProvider>("test::BareProvider", sizeof(BareProvider));
    BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
    BIND_STRUCT_METHOD(st, create, MARGS("block"));
    return st;
  }
};

Note &noteOf(const PointerRef &p)
{
  return *static_cast<Note *>(p.data);
}

BlockHandle blockOf(const PointerRef &p, Context &ctx)
{
  return ctx.library() && p.owner.kind == OwnerKey::Kind::Block
             ? ctx.library()->find(p.owner.block)
             : BlockHandle();
}

void registerNote(Runtime &rt)
{
  must(registerImpl<AttachmentProvider, NoteProvider>(rt, "test.Note#provider"));
  Result<Owned<AttachmentProvider>> owned = own<AttachmentProvider>(
      rt, "test.Note#provider", litestl::alloc::New<NoteProvider>("provider"));
  must(owned.status());
  AttachmentTypeInfo info;
  info.name = "test.Note";
  info.dataStruct = StructId::of("test.Note");
  info.storage = BlockStorage::Payload;
  must(rt.ext<AttachmentTypeRegistry>().add(info, std::move(owned).value()).status());

  must(registerImpl<AttachmentProvider, BareProvider>(rt, "test.Bare#provider"));
  Result<Owned<AttachmentProvider>> bare = own<AttachmentProvider>(
      rt, "test.Bare#provider", litestl::alloc::New<BareProvider>("provider"));
  must(bare.status());
  AttachmentTypeInfo bareInfo;
  bareInfo.name = "test.Bare";
  bareInfo.storage = BlockStorage::Transient;
  must(rt.ext<AttachmentTypeRegistry>().add(bareInfo, std::move(bare).value()).status());

  ApiStruct st("test.Note");
  st.addField(PropertyDef::floatProp("x"), &Note::x).posts(kOtherAspect);
  ValueAccessor text;
  text.get = [](const PointerRef &p, Context &) {
    return PropValue::ofString(noteOf(p).text.c_str());
  };
  text.set = [](const PointerRef &p, Context &, const PropValue &v) {
    noteOf(p).text = v.asString().c_str();
    return Status();
  };
  st.add(PropertyDef::stringProp("text"), std::move(text));
  ValueAccessor fixed;
  fixed.get = [](const PointerRef &, Context &) { return PropValue::ofInt(7); };
  st.add(PropertyDef::intProp("fixed").access(PropAccess::ReadOnly), std::move(fixed));
  PointerAccessor target;
  target.target = StructId::of(kSceneObjectStruct);
  target.get = [](const PointerRef &p, Context &ctx) {
    return detail::blockRoot(ctx, ctx.library()->find(noteOf(p).target.target));
  };
  target.set = [](const PointerRef &p, Context &ctx, const PointerRef &to) {
    return ctx.library()->writeRef(
        blockOf(p, ctx), noteOf(p).target, to.isNull() ? BlockId() : to.owner.block);
  };
  target.cell = [](const PointerRef &p, Context &) { return &noteOf(p).target; };
  st.addPointer(PropertyDef::pointerProp("target", StructId::of(kSceneObjectStruct))
                    .access(PropAccess::Optional),
                std::move(target));
  must(rt.ext<ApiRegistry>().add(std::move(st)).status());
}

/* ---- a host root that inherits none of the three, with its own `attachments` ---- */

struct OwnRoot {
  double v = 0;
};

int g_ownTaken = 0;

void registerOwnRoot(Runtime &rt, ApiStruct &root)
{
  must(registerImpl<BlockProvider, SlotProvider>(rt, "test.OwnRoot#provider"));
  SlotProvider *p = litestl::alloc::New<SlotProvider>("provider");
  static QueryFn none;
  p->query = &none;
  Result<Owned<BlockProvider>> owned = own<BlockProvider>(rt, "test.OwnRoot#provider", p);
  must(owned.status());
  BlockTypeInfo info;
  info.name = "test.OwnRoot";
  info.client = ClientId::of(kCoredccClient);
  info.dataStruct = StructId::of("test.OwnRoot");
  info.storage = BlockStorage::Transient;
  info.setUndo =
      [](Context &, const ResolvedPath &, const Path &, const PropValue &, uint64_t) {
        g_ownTaken++;
        return Status::error(StatusCode::Unsupported, "test.OwnRoot's setUndo");
      };
  must(rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).status());

  ApiStruct item("test.OwnItem");
  item.addField(PropertyDef::floatProp("v"), &OwnRoot::v);
  must(rt.ext<ApiRegistry>().add(std::move(item)).status());
  ApiStruct st("test.OwnRoot");
  CollectionAccessor c;
  c.length = [](const PointerRef &, Context &) { return int64_t(1); };
  c.at = [](const PointerRef &self, Context &, int64_t) {
    return PointerRef{self.data, StructId::of("test.OwnItem"), OwnerKey()};
  };
  c.lookup = [](const PointerRef &self, Context &, const KeySegment &key) {
    return key.kind == KeySegment::Kind::StringKey && strcmp(key.text.c_str(), "a") == 0
               ? PointerRef{self.data, StructId::of("test.OwnItem"), OwnerKey()}
               : PointerRef();
  };
  c.keyOf = [](const PointerRef &, Context &, const PointerRef &) {
    return KeySegment::stringKey("a");
  };
  st.addCollection(
      PropertyDef::collectionProp(kAttachmentsMember, StructId::of("test.OwnItem")),
      std::move(c));
  must(rt.ext<ApiRegistry>().add(std::move(st)).status());

  /* The root reaches the one block of the type. */
  PointerAccessor ownMember;
  ownMember.target = StructId::of("test.OwnRoot");
  ownMember.get = [](const PointerRef &, Context &ctx) {
    BlockHandle found;
    ctx.library()->forEachOfType(TypeId::of("test.OwnRoot"),
                                 [&](BlockHandle h) { found = h; });
    return detail::blockRoot(ctx, found);
  };
  root.addPointer(PropertyDef::pointerProp("own", ownMember.target), std::move(ownMember));
}

struct AttDoc : CommandDoc {
  BlockHandle o, s, h, t, u;

  AttDoc() : CommandDoc([](Runtime &rt, ApiStruct &root) { registerOwnRoot(rt, root); })
  {
    registerNote(rt);
    o = object("O");
    s = shapeBlock("S", 1.0);
    setData(o, s);
    h = hostObject("H");
    t = object("T", 2.0);
    u = object("U", 3.0);
  }
  /** The path of `rest` below O's note. */
  static std::string onO(const char *rest)
  {
    return std::string("scene.objects[\"O\"].attachments[\"test.Note\"]") + rest;
  }
  Note *note(BlockHandle b)
  {
    return static_cast<Note *>(lib->attachment(b, kNote));
  }
  void attach(BlockHandle b, const char *type = "test.Note")
  {
    ok(kAttachBlockCommand, {{"block", ptr(b)}, {"type", PropValue::ofString(type)}});
  }
  void detach(BlockHandle b, const char *type = "test.Note")
  {
    ok(kDetachBlockCommand, {{"block", ptr(b)}, {"type", PropValue::ofString(type)}});
  }
  PropValue read(const std::string &path)
  {
    Result<PropValue> v = getValue(*ctx, path);
    if (!v.ok()) {
      fprintf(stderr, "read %s: %s\n", path.c_str(), v.status().message());
    }
    must(v.status());
    return *v;
  }
  Status readStatus(const std::string &path)
  {
    Result<PropValue> v = getValue(*ctx, path);
    return v.ok() ? Status() : v.status();
  }
  void write(const std::string &path, const PropValue &v)
  {
    starting("write");
    const Status st = setValueUndo(*ctx, path, v);
    if (!st.ok()) {
      fprintf(stderr, "write %s: %s\n", path.c_str(), st.message());
    }
    must(st);
    audited("write");
  }
  /** O's note as text, "none" without one, "unread" for one held opaque. */
  std::string noteState(BlockHandle b)
  {
    const Note *n = note(b);
    if (!n) {
      return lib->hasAttachment(b, kNote) ? "unread" : "none";
    }
    return std::to_string(n->x) + " '" + n->text + "' " +
           std::to_string(n->target.target.local.lo);
  }
  void healthy()
  {
    test_assert(!rt.hasStickyError() && history->validate().ok());
    test_assert(history->lastNotice().empty());
    test_assert(lib->validate().ok() && lib->auditRelations().ok());
  }
};

bool says(const Status &s, StatusCode code, const char *text)
{
  if (s.code() == code && strstr(s.message(), text)) {
    return true;
  }
  fprintf(stderr, "status %d '%s', not '%s'\n", int(s.code()), s.message(), text);
  return false;
}

} // namespace

/* A group that attaches and writes: undone and redone twice. Without MemberMayBeMissing
 * the write's redo check runs before the attach is redone, finds nothing, and loses the
 * redo. */
static void test_group_attach_write()
{
  AttDoc d;
  const int steps = d.history->size();
  {
    UndoGroup g(*d.ctx, "attach and write");
    d.attach(d.o);
    d.write(AttDoc::onO(".x"), PropValue::ofFloat(5));
    must(g.end());
  }
  test_assert(d.history->size() == steps + 1);
  for (int i = 0; i < 2; i++) {
    d.undo();
    test_assert(d.noteState(d.o) == "none");
    d.redo();
    test_assert(d.note(d.o) && d.note(d.o)->x == 5);
    test_assert(d.history->size() == steps + 1 && !d.history->canRedo());
    d.healthy();
  }
}

/* A group that writes and detaches: undone and redone twice, and the steps before it can
 * still be undone. */
static void test_group_write_detach()
{
  AttDoc d;
  d.attach(d.o);
  d.write(AttDoc::onO(".x"), PropValue::ofFloat(1));
  const int steps = d.history->size();
  {
    UndoGroup g(*d.ctx, "write and detach");
    d.write(AttDoc::onO(".x"), PropValue::ofFloat(5));
    d.detach(d.o);
    must(g.end());
  }
  test_assert(d.history->size() == steps + 1);
  for (int i = 0; i < 2; i++) {
    d.undo();
    test_assert(d.note(d.o) && d.note(d.o)->x == 1);
    d.redo();
    test_assert(d.noteState(d.o) == "none");
    d.healthy();
  }
  d.undo();
  d.undo(); /* the write of 1 */
  test_assert(d.note(d.o) && d.note(d.o)->x == 0);
  d.undo(); /* the attach */
  test_assert(d.noteState(d.o) == "none" && !d.history->canUndo());
  d.healthy();
}

/* On each kind of block: `.length`, reads and writes of `x` with and without undo. */
static void test_each_block()
{
  AttDoc d;
  struct Case {
    BlockHandle block;
    std::string path;
  };
  const std::vector<Case> cases = {
      {d.o, "scene.objects[\"O\"].attachments"},
      {d.scene, "scene.attachments"},
      {d.s, "scene.objects[\"O\"].data.attachments"},
      {d.h, "scene.objects[\"H\"].attachments"},
  };
  for (const Case &c : cases) {
    test_assert(d.read(c.path + ".length") == PropValue::ofInt(0));
    d.attach(c.block);
    test_assert(d.read(c.path + ".length") == PropValue::ofInt(1));
    const std::string x = c.path + "[\"test.Note\"].x";
    test_assert(d.read(x) == PropValue::ofFloat(0));
    test_assert(d.read(c.path + "[0].x") == PropValue::ofFloat(0));
    must(setValue(*d.ctx, x, PropValue::ofFloat(2)));
    test_assert(d.note(c.block)->x == 2);
    d.write(x, PropValue::ofFloat(3));
    test_assert(d.read(x) == PropValue::ofFloat(3));
    d.write(c.path + "[\"test.Note\"].text", PropValue::ofString("hi"));
    test_assert(d.note(c.block)->text == "hi");
    d.undo();
    test_assert(d.note(c.block)->text.empty());
    d.undo();
    test_assert(d.read(x) == PropValue::ofFloat(2));
    d.redo();
    test_assert(d.read(x) == PropValue::ofFloat(3));
    test_assert(d.read(c.path + "[\"test.Note\"].fixed") == PropValue::ofInt(7));
    test_assert(!setValue(*d.ctx, c.path + "[\"test.Note\"].fixed", PropValue::ofInt(1)).ok());
  }
  d.healthy();
}

/* The canonical form is the block and [attachments, "test.Note", x]; its text round-trips. */
static void test_canonical()
{
  AttDoc d;
  d.attach(d.o);
  Result<Path> path = parsePath(AttDoc::onO(".x"));
  must(path.status());
  Result<StableRef> ref = canonicalize(*d.ctx, *path);
  must(ref.status());
  test_assert(ref->owner == OwnerKey::ofBlock(d.idOf(d.o)) && ref->key.size() == 3);
  test_assert(ref->key[0] == KeySegment::member(kAttachmentsMember));
  test_assert(ref->key[1] == KeySegment::stringKey("test.Note"));
  test_assert(ref->key[2] == KeySegment::member("x"));
  Result<StableRef> byIndex =
      canonicalize(*d.ctx, *parsePath("scene.objects[\"O\"].attachments[0].x"));
  test_assert(byIndex.ok() && sameTarget(*byIndex, *ref));
  const std::string text = formatRef(d.rt, *ref);
  Result<StableRef> back = parseRef(d.rt, text);
  test_assert(back.ok() && sameTarget(*back, *ref));
  Result<ResolvedPath> rp = resolve(*d.ctx, *back);
  test_assert(rp.ok() && rp->ptr.owner == OwnerKey::ofBlock(d.idOf(d.o)));
}

/* A change listener hears one change of (O, x) with kOtherAspect for each write, undo and
 * redo. */
static void test_posts()
{
  AttDoc d;
  d.attach(d.o);
  const OwnerKey owner = OwnerKey::ofBlock(d.idOf(d.o));
  int heard = 0, wrong = 0;
  ScopedConnection l = d.rt.ext<ChangeBus>().addChangeListener([&](const BusChange &c) {
    if (c.owner && *c.owner == owner && c.member == "x") {
      (c.aspects == kOtherAspect ? heard : wrong)++;
    }
  });
  d.write(AttDoc::onO(".x"), PropValue::ofFloat(1));
  test_assert(heard == 1);
  must(setValue(*d.ctx, AttDoc::onO(".x"), PropValue::ofFloat(2)));
  test_assert(heard == 2);
  d.undo();
  test_assert(heard == 3);
  d.redo();
  test_assert(heard == 4 && wrong == 0);
}

/* A watcher fires once per write, reports the error after a detach, and reads the value
 * again after the detach's undo. */
static void test_watcher()
{
  AttDoc d;
  d.attach(d.o);
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  bus.flush();
  std::vector<std::string> heard;
  Result<ScopedConnection> w =
      bus.watch(*d.ctx, AttDoc::onO(".x"), [&](const PropValue &v, const Status &st) {
        heard.push_back(st.ok() ? v.toString() : std::string("error ") + st.message());
      });
  must(w.status());
  const auto step = [&](const char *what, size_t n) {
    bus.flush();
    if (heard.size() != n) {
      fprintf(stderr, "%s: heard %d\n", what, int(heard.size()));
    }
    test_assert(heard.size() == n);
  };
  d.write(AttDoc::onO(".x"), PropValue::ofFloat(1));
  step("write 1", 1);
  d.write(AttDoc::onO(".x"), PropValue::ofFloat(2));
  step("write 2", 2);
  d.detach(d.o);
  step("detach", 3);
  test_assert(heard[2].rfind("error", 0) == 0);
  d.undo();
  step("undo", 4);
  test_assert(heard[3] == PropValue::ofFloat(2).toString());
  d.healthy();
}

/* `target`: a target of another struct is TypeMismatch; a right one writes and is a ref of
 * O; undo puts back a link to a block deleted in between. */
static void test_pointer()
{
  AttDoc d;
  d.attach(d.o);
  const std::string target = AttDoc::onO(".target");
  test_assert(setValueUndo(*d.ctx, target, d.ptr(d.s)).code() == StatusCode::TypeMismatch);
  test_assert(setValueUndo(*d.ctx, target, d.ptr(d.scene)).code() ==
              StatusCode::TypeMismatch);
  test_assert(d.note(d.o)->target.target.isNull());
  d.write(target, d.ptr(d.t));
  test_assert(d.read(target).tryPointer()->owner == OwnerKey::ofBlock(d.idOf(d.t)));
  bool used = false;
  for (BlockHandle b : d.lib->usersOf(d.t)) {
    used = used || b == d.o;
  }
  test_assert(used);
  d.healthy();
  d.ok(kDeleteBlockCommand, {{"block", d.ptr(d.t)}});
  test_assert(d.read(target).isUndefined());
  d.write(target, d.ptr(d.u));
  d.undo();
  /* T isn't Live: the cell holds it, and the path reads as none. */
  test_assert(d.note(d.o)->target.target == d.idOf(d.t) && d.read(target).isUndefined());
  d.undo(); /* the delete */
  test_assert(d.read(target).tryPointer()->owner == OwnerKey::ofBlock(d.idOf(d.t)));
  d.healthy();
}

/* A block type with `setUndo` isn't asked for a write through `attachments`, and is asked
 * for its own member. */
static void test_block_set_undo()
{
  int taken = 0;
  AttDoc d;
  {
    const char *name = "test.Taken";
    SlotProvider *p = litestl::alloc::New<SlotProvider>("provider");
    p->query = &d.query;
    must(registerImpl<BlockProvider, SlotProvider>(d.rt, "test.Taken#provider"));
    Result<Owned<BlockProvider>> owned =
        own<BlockProvider>(d.rt, "test.Taken#provider", p);
    must(owned.status());
    BlockTypeInfo info;
    info.name = name;
    info.client = ClientId::of(kCoredccClient);
    info.dataStruct = StructId::of(name);
    info.storage = BlockStorage::Transient;
    info.setUndo =
        [&taken](Context &, const ResolvedPath &, const Path &, const PropValue &, uint64_t) {
          taken++;
          return Status::error(StatusCode::Unsupported, "test.Taken's setUndo");
        };
    must(d.rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).status());
    ApiStruct st(name);
    st.parent(StructId::of(kObjectDataStruct));
    ValueAccessor size;
    size.get = [](const PointerRef &, Context &) { return PropValue::ofFloat(1); };
    size.set = [](const PointerRef &, Context &, const PropValue &) { return Status(); };
    st.add(PropertyDef::floatProp("size"), std::move(size));
    must(d.rt.ext<ApiRegistry>().add(std::move(st)).status());
  }
  const BlockHandle taker = d.addSlot<Shape>("test.Taken", "K");
  d.setData(d.o, taker);
  d.attach(taker);
  const std::string x = "scene.objects[\"O\"].data.attachments[\"test.Note\"].x";
  d.write(x, PropValue::ofFloat(4));
  test_assert(taken == 0 && d.note(taker)->x == 4);
  d.undo();
  test_assert(d.note(taker)->x == 0);
  d.redo();
  test_assert(d.note(taker)->x == 4);
  test_assert(
      !setValueUndo(*d.ctx, "scene.objects[\"O\"].data.size", PropValue::ofFloat(2)).ok());
  test_assert(taken == 1);
  d.healthy();
}

/* A root that inherits none of the three, with its own collection `attachments`: its
 * block type's `setUndo` is still asked for a write below it. */
static void test_own_root()
{
  AttDoc d;
  g_ownTaken = 0;
  const BlockHandle r = d.addSlot<OwnRoot>("test.OwnRoot", "R");
  test_assert(r && d.read("own.attachments[\"a\"].v") == PropValue::ofFloat(0));
  const Status s = setValueUndo(*d.ctx, "own.attachments[\"a\"].v", PropValue::ofFloat(1));
  test_assert(says(s, StatusCode::Unsupported, "test.OwnRoot's setUndo") && g_ownTaken == 1);
}

/* coredcc's own two attachments aren't listed, on a block that has both, and keep their
 * one address. */
static void test_own_types_not_listed()
{
  AttDoc d;
  must(setActiveAttribute(*d.lib, d.s, GeometryRole::Uv, "lightmap"));
  must(CustomProperties::add(*d.lib, d.s, PropertyDef::intProp("k")));
  test_assert(d.lib->hasAttachment(d.s, TypeId::of(kActiveAttributesType)) &&
              d.lib->hasAttachment(d.s, TypeId::of(kCustomPropertiesType)));
  const std::string list = "scene.objects[\"O\"].data.attachments";
  test_assert(d.read(list + ".length") == PropValue::ofInt(0));
  d.attach(d.s);
  test_assert(d.read(list + ".length") == PropValue::ofInt(1));
  test_assert(d.read(list + "[0].x") == PropValue::ofFloat(0));
  test_assert(says(d.readStatus(list + "[\"coredcc.ActiveAttributes\"].uvSet"),
                   StatusCode::NotFound,
                   "'coredcc.ActiveAttributes' isn't listed in 'attachments': its type has "
                   "no data struct"));
  test_assert(says(d.readStatus(list + "[\"coredcc.CustomProperties\"]"),
                   StatusCode::NotFound,
                   "its type has no data struct"));
  test_assert(d.read("scene.objects[\"O\"].data.activeAttributes.uvSet") ==
              PropValue::ofString("lightmap"));
  test_assert(d.read("scene.objects[\"O\"].data.custom[\"k\"].value") == PropValue::ofInt(0));
}

/* A type without a data struct and an attachment held unread aren't listed; their keys
 * say why, as NotFound. */
static void test_misses()
{
  AttDoc d;
  const std::string list = "scene.objects[\"O\"].attachments";
  d.attach(d.o, "test.Bare");
  test_assert(d.read(list + ".length") == PropValue::ofInt(0));
  test_assert(says(d.readStatus(list + "[\"test.Bare\"]"),
                   StatusCode::NotFound,
                   "'test.Bare' isn't listed in 'attachments': its type has no data struct"));
  OpaqueAttachment o;
  o.typeName = "test.Note";
  o.payload.version = 9;
  o.payload.bytes.append(uint8_t(1));
  must(d.lib->attachOpaque(d.o, o));
  OpaqueAttachment gone;
  gone.typeName = "x.Gone";
  must(d.lib->attachOpaque(d.o, gone));
  test_assert(d.read(list + ".length") == PropValue::ofInt(0));
  test_assert(says(d.readStatus(list + "[\"test.Note\"].x"),
                   StatusCode::NotFound,
                   "the block's 'test.Note' isn't loaded"));
  test_assert(says(d.readStatus(list + "[\"x.Gone\"]"),
                   StatusCode::NotFound,
                   "the block's 'x.Gone' isn't loaded"));
  test_assert(says(d.readStatus(list + "[\"nope\"]"),
                   StatusCode::NotFound,
                   "no such item in 'attachments'"));
  test_assert(says(d.readStatus(list + "[#3]"), StatusCode::NotFound, "no such item"));
  test_assert(d.readStatus(list + "[0]").code() == StatusCode::OutOfRange);
}

/* A group that detaches an unread attachment, attaches a new one of its type and writes
 * it: undone, it can be redone. */
static void test_group_replace_opaque()
{
  AttDoc d;
  OpaqueAttachment o;
  o.typeName = "test.Note";
  o.payload.version = 9;
  o.payload.bytes.append(uint8_t(1));
  must(d.lib->attachOpaque(d.o, o));
  const int steps = d.history->size();
  {
    UndoGroup g(*d.ctx, "replace");
    d.detach(d.o);
    d.attach(d.o);
    d.write(AttDoc::onO(".x"), PropValue::ofFloat(3));
    must(g.end());
  }
  test_assert(d.history->size() == steps + 1);
  for (int i = 0; i < 2; i++) {
    d.undo();
    test_assert(d.noteState(d.o) == "unread");
    d.redo();
    test_assert(d.note(d.o) && d.note(d.o)->x == 3);
    d.healthy();
  }
}

/* A detach outside the history: the write's undo passes its check and fails when it acts,
 * naming the path. */
static void test_detach_outside()
{
  AttDoc d;
  d.attach(d.o);
  d.write(AttDoc::onO(".x"), PropValue::ofFloat(2));
  const int steps = d.history->size();
  Result<void *> taken = d.lib->detach(d.o, kNote);
  must(taken.status());
  const Status s = d.ex->undo(*d.ctx);
  test_assert(says(s, StatusCode::NotFound, "no item \"test.Note\" in 'attachments'"));
  test_assert(says(s, StatusCode::NotFound, "undo can try again"));
  /* The step stays, undone by nothing; nothing is lost. */
  test_assert(!d.rt.hasStickyError() && d.history->size() == steps);
  test_assert(d.history->canUndo() && !d.history->canRedo());
  /* Put back by hand, the same undo works. */
  must(d.lib->attach(d.o, kNote, *taken));
  d.undo();
  test_assert(d.note(d.o)->x == 0);
  d.healthy();
}

/* A script command's fromContext input through `attachments` (the plan's §7, stage A2):
 * refused for a name no kit has registered, accepted once a kit registers it, with the
 * member's def. */
static void test_from_context()
{
  AttDoc d;
  const auto spec = [&](const char *type) {
    const std::string path =
        std::string("scene.objects[\"O\"].attachments[\"") + type + "\"].x";
    return script::inputSpecContext(*d.ctx, "x", path.c_str(), false, false);
  };
  test_assert(says(spec("test.Late").status, StatusCode::InvalidArgument, "can't be checked"));
  test_assert(says(spec("test.Bare").status, StatusCode::NotFound, "no data struct"));
  script::SpecResult made = spec("test.Note");
  must(made.status);
  CommandDef def("test.fromAttachment");
  must(script::commandDefSpecInput(def, made.value));
  test_assert(def.inputDef(0).kind() == PropKind::Float);

  /* A kit registers test.Late later, with the same struct: then it is accepted. */
  must(registerImpl<AttachmentProvider, NoteProvider>(d.rt, "test.Late#provider"));
  Result<Owned<AttachmentProvider>> owned = own<AttachmentProvider>(
      d.rt, "test.Late#provider", litestl::alloc::New<NoteProvider>("provider"));
  must(owned.status());
  AttachmentTypeInfo info;
  info.name = "test.Late";
  info.dataStruct = StructId::of("test.Note");
  must(d.rt.ext<AttachmentTypeRegistry>().add(info, std::move(owned).value()).status());
  must(spec("test.Late").status);
}

int main()
{
  test_group_attach_write();
  test_group_write_detach();
  test_each_block();
  test_canonical();
  test_posts();
  test_watcher();
  test_pointer();
  test_block_set_undo();
  test_own_root();
  test_own_types_not_listed();
  test_misses();
  test_group_replace_opaque();
  test_detach_outside();
  test_from_context();
  return test_end();
}
