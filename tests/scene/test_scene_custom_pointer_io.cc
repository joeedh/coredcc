/* Custom properties that hold pointers, in files (A5 plan, stage U3, §4.9 and §5): saved and
 * loaded with their rows, the target struct written by name; appended into another library;
 * a snapshot restored; a build before U3 keeps them unread and writes them back, and this
 * build reads what it wrote; hostile payloads: fewer or more rows than the pointers, a row
 * naming no block, a pointer whose type disagrees with the definition, a target of the wrong
 * struct, the payload cut and bit-flipped, and 100,000 items. None crashes, hangs or leaves a
 * reference the Library doesn't know of. */
#include "custom_pointer_doc.h"

#include "coredcc/command/block_snapshot.h"
#include "coredcc/command/executor.h"
#include "coredcc/command/history.h"
#include "coredcc/lib/payload_access.h"

#include "litestl/util/alloc.h"

#include <chrono>
#include <cstring>
#include <vector>

test_init;

using namespace scene_test;

namespace {

const std::string kXs = customAt("O", "xs");

/* Values and rows for a payload made by hand. */
class Values final : public FieldView {
public:
  std::vector<PropValue> values;
  std::vector<std::vector<RefCell>> rows;

  void add(PropValue v, std::vector<RefCell> cells = {})
  {
    values.push_back(std::move(v));
    rows.push_back(std::move(cells));
  }
  int count() const override
  {
    return int(values.size());
  }
  bool isSet(int i) const override
  {
    return !values[size_t(i)].isUndefined();
  }
  PropValue stored(int i) const override
  {
    return values[size_t(i)];
  }
  std::span<const RefCell> cells(int i) const override
  {
    return {rows[size_t(i)].data(), rows[size_t(i)].size()};
  }
  bool set(int, const PropValue &) override
  {
    return false;
  }
  void unset(int) override
  {
  }
};

RefCell cellTo(const BlockId &id)
{
  RefCell c(custom::kCellKind);
  c.target = id;
  return c;
}

void attachOpaque(Library &lib, BlockHandle h, const BlockPayload &payload)
{
  OpaqueAttachment o;
  o.typeName = kCustomPropertiesType;
  o.payload = payload;
  must(lib.attachOpaque(h, o));
}

/* A payload of `xs`, a list of pointers to `target`, holding `value` with `rows`; and `n`, an
 * Int, beside it. */
BlockPayload listPayload(PointerDoc &d, PropValue value, std::vector<RefCell> rows,
                         const char *target = kObjectStruct)
{
  Vector<PropertyDef> defs;
  defs.append(PropertyDef::listProp(
      "xs", PropertyDef::pointerProp("item", StructId::of(target)).access(PropAccess::Optional)));
  defs.append(PropertyDef::intProp("n"));
  Result<FieldLayout> layout = FieldLayout::make(d.rt, kCustomPropertiesType, std::move(defs));
  must(layout.status());
  Values v;
  v.add(std::move(value), std::move(rows));
  v.add(PropValue::ofInt(7));
  BlockWriter out(*d.lib);
  out.fields(*layout, v);
  Result<BlockPayload> p = PayloadAccess::take(out, 1);
  must(p.status());
  return *p;
}

/* A payload of `x`, a pointer to `target`, holding `value` with `rows`; and `n` beside it. */
BlockPayload pointerPayload(PointerDoc &d, PropValue value, std::vector<RefCell> rows,
                            const char *target = kObjectStruct)
{
  Vector<PropertyDef> defs;
  defs.append(PropertyDef::pointerProp("x", StructId::of(target)).access(PropAccess::Optional));
  defs.append(PropertyDef::intProp("n"));
  Result<FieldLayout> layout = FieldLayout::make(d.rt, kCustomPropertiesType, std::move(defs));
  must(layout.status());
  Values v;
  v.add(std::move(value), std::move(rows));
  v.add(PropValue::ofInt(7));
  BlockWriter out(*d.lib);
  out.fields(*layout, v);
  Result<BlockPayload> p = PayloadAccess::take(out, 1);
  must(p.status());
  return *p;
}

/* A pointer typed `type` into block `id`. */
PropValue pointer(const BlockId &id, const char *type)
{
  StableRef r;
  r.owner = OwnerKey::ofBlock(id);
  r.type = StructId::of(type);
  return PropValue::ofPointer(std::move(r));
}

/* Loads, without asking how many issues. */
struct Any {
  Library lib;
  Context ctx;
  LoadReport report;
  Status status;

  Any(PointerDoc &d, const Bytes &bytes) : lib(&d.rt), ctx(&d.rt, &lib, d.ctx->root())
  {
    lib.setAuditRelations(true);
    Result<LoadReport> r = loadLibrary(ctx, view(bytes));
    status = r.status();
    if (r.ok()) {
      report = *r;
    }
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      if (strcmp(b.name().c_str(), "Scene") == 0) {
        ctx.setScene(h);
      }
    });
  }
  BlockHandle byName(const char *name) const
  {
    BlockHandle found;
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      if (strcmp(b.name().c_str(), name) == 0 && b.state() == BlockState::Live) {
        found = h;
      }
    });
    return found;
  }
  /* Every read the property allows, which must not crash; the relations index agrees. */
  void healthy(const char *object)
  {
    for (const char *path : {"", "[0]", ".length"}) {
      Result<PropValue> v = getValue(ctx, customAt(object, "xs") + path);
      (void)v;
    }
    test_assert(lib.auditRelations().ok());
  }
};

/* How many times `user` is among `target`'s users. */
int usersFrom(const Library &lib, BlockHandle target, BlockHandle user)
{
  int n = 0;
  for (BlockHandle h : lib.usersOf(target)) {
    n += h == user ? 1 : 0;
  }
  return n;
}

/* The block a single pointer's stored view names, in `lib`. */
BlockHandle storedTarget(const Library &lib, BlockHandle h, const char *name)
{
  const PropValue v = CustomProperties::stored(lib, h, name);
  return v.tryPointer() ? lib.find(v.tryPointer()->owner.block) : BlockHandle();
}

int unreadCount(const Library &lib, BlockHandle h)
{
  const custom::Data *d = customData(lib, h);
  return d && d->unread ? int(d->unread->size()) : 0;
}

} // namespace

/* Saved and loaded, in this Runtime and in another: the same values and stored views, the
 * cells users of the loaded blocks; a deleted target's row survives the save; saved again,
 * the same bytes. */
static void test_save_load()
{
  PointerDoc d;
  d.addList(d.o, "xs");
  d.addList(d.o, "empty");
  d.addList(d.t, "xs", "test.Shape");
  d.write(kXs, d.list({d.t, d.u, BlockHandle(), d.o}));
  d.write(customAt("T", "xs"), d.list({d.s}));
  const Bytes file = save(*d.lib);
  Loaded l(d, file);
  const BlockHandle o = l.byName("O"), t = l.byName("T"), u = l.byName("U");
  test_assert(getValue(l.ctx, kXs).value() ==
              PropValue::ofList({detail::pointerTo(l.lib, t), detail::pointerTo(l.lib, u), PropValue(),
                                 detail::pointerTo(l.lib, o)}));
  test_assert(getValue(l.ctx, customAt("O", "empty")).value() == PropValue::ofList({}));
  test_assert(custom::pointerTarget(*CustomProperties::find(l.lib, t, "xs")) == StructId::of("test.Shape"));
  test_assert(usersFrom(l.lib, t, o) == 1 && l.lib.auditRelations().ok());
  test_assert(same(save(l.lib), file));
  /* Another Runtime: the target struct by its name. */
  PointerDoc e;
  Loaded m(e, file);
  test_assert(custom::pointerTarget(*CustomProperties::find(m.lib, m.byName("O"), "xs")) ==
              StructId::of(kObjectStruct));
  test_assert(getValue(m.ctx, kXs + "[0]").value() == detail::pointerTo(m.lib, m.byName("T")));
  /* A target deleted when saved: its row is in the file, and it reads absent. */
  d.deleteBlock(d.t);
  Loaded n(d, save(*d.lib));
  test_assert(getValue(n.ctx, kXs).value() ==
              PropValue::ofList({PropValue(), detail::pointerTo(n.lib, n.byName("U")), PropValue(),
                                 detail::pointerTo(n.lib, n.byName("O"))}));
  test_assert(n.lib.auditRelations().ok());
}

/* Appended into another library: the rows are remapped to the appended blocks, and a
 * definition of the same name there keeps its own target. */
static void test_append()
{
  PointerDoc a;
  a.addList(a.o, "xs");
  a.write(kXs, a.list({a.t, a.o}));
  const BlockId oId = a.idOf(a.o), tId = a.idOf(a.t);
  PointerDoc b;
  b.addList(b.o, "xs", "test.Shape");
  b.write(kXs, b.list({b.s}));
  Result<AppendResult> r = appendLibrary(*b.ctx, view(save(*a.lib)));
  must(r.status());
  const BlockHandle o = b.lib->find(r->ids.find(oId)), t = b.lib->find(r->ids.find(tId));
  test_assert(o && t && o != b.o && t != b.t);
  test_assert(CustomProperties::stored(*b.lib, o, "xs") == b.list({t, o}));
  test_assert(CustomProperties::stored(*b.lib, b.o, "xs") == b.list({b.s}));
  test_assert(custom::pointerTarget(*CustomProperties::find(*b.lib, o, "xs")) == StructId::of(kObjectStruct));
  test_assert(usersFrom(*b.lib, t, o) == 1 && b.lib->auditRelations().ok());
}

/* A snapshot of O restored: the list and its cells come back, under other definitions too. */
static void test_snapshot()
{
  PointerDoc d;
  d.addList(d.o, "xs");
  must(setValue(*d.ctx, kXs, d.list({d.t, d.u})));
  Context ctx(&d.rt, d.lib.get(), d.ctx->root());
  ctx.setScene(d.scene);
  BlockSnapshot snap;
  must(snap.willChange(ctx, d.o));
  must(setValue(*d.ctx, kXs, d.list({d.o})));
  must(CustomProperties::rename(*d.lib, d.o, "xs", "ys"));
  must(snap.end(ctx));
  test_assert(usersFrom(*d.lib, d.t, d.o) == 0);
  snap.undo(ctx);
  test_assert(CustomProperties::stored(*d.lib, d.o, "xs") == d.list({d.t, d.u}));
  test_assert(usersFrom(*d.lib, d.t, d.o) == 1 && d.lib->auditRelations().ok());
  must(snap.redo(ctx));
  test_assert(CustomProperties::stored(*d.lib, d.o, "ys") == d.list({d.o}));
  test_assert(usersFrom(*d.lib, d.t, d.o) == 0 && d.lib->auditRelations().ok());
  snap.discard();
}

/* A build before U3, emulated: it reads a list of pointers as an unread field, keeps its
 * rows as references, and writes it back byte for byte; this build reads that file as the
 * property again. */
static void test_older_reader()
{
  PointerDoc d;
  d.addList(d.o, "xs");
  d.write(kXs, d.list({d.t, d.u}));
  d.add(d.o, PropertyDef::intProp("n"));
  d.put("O", "n", PropValue::ofInt(3));
  const Bytes file = save(*d.lib);

  PointerDoc older;
  older.rt.ext<custom::DefSets>().readPointers(false);
  Loaded l(older, file);
  const BlockHandle o = l.byName("O"), t = l.byName("T");
  test_assert(CustomProperties::propertyCount(l.lib, o) == 1 && unreadCount(l.lib, o) == 1);
  test_assert(CustomProperties::find(l.lib, o, "xs") == nullptr);
  test_assert(usersFrom(l.lib, t, o) == 1); /* the unread rows are references */
  must(setValue(l.ctx, customAt("O", "n"), PropValue::ofInt(4)));
  /* Its save, with the field as it was read. */
  const Bytes back = save(l.lib);
  PointerDoc newer;
  Loaded m(newer, back);
  const BlockHandle o2 = m.byName("O");
  test_assert(CustomProperties::propertyCount(m.lib, o2) == 2 && unreadCount(m.lib, o2) == 0);
  test_assert(getValue(m.ctx, kXs).value() ==
              PropValue::ofList({detail::pointerTo(m.lib, m.byName("T")), detail::pointerTo(m.lib, m.byName("U"))}));
  test_assert(CustomProperties::stored(m.lib, o2, "n") == PropValue::ofInt(4));
  test_assert(m.lib.auditRelations().ok());
  /* T deleted in the older build: the row stays, and reads absent here. */
  older.rt.ext<custom::DefSets>().readPointers(false);
  Loaded again(older, file);
  must(again.lib.markDeleted(again.byName("T")));
  Loaded last(newer, save(again.lib));
  test_assert(getValue(last.ctx, kXs).value() ==
              PropValue::ofList({PropValue(), detail::pointerTo(last.lib, last.byName("U"))}));
}

/* A file whose definition names a target struct this Runtime doesn't register: the
 * property is kept, reads as absent items, and a write is refused until the struct is there. */
static void test_unknown_target()
{
  PointerDoc d;
  const BlockId tId = d.idOf(d.t);
  attachOpaque(*d.lib, d.o, listPayload(d, PropValue::ofList({pointer(tId, "acme.Thing")}), {cellTo(tId)},
                                        "acme.Thing"));
  Any l(d, save(*d.lib));
  must(l.status);
  const BlockHandle o = l.byName("O");
  l.healthy("O");
  const std::shared_ptr<const PropertyDef> def = CustomProperties::find(l.lib, o, "xs");
  test_assert(def && custom::pointerTarget(*def) == StructId::of("acme.Thing"));
  test_assert(getValue(l.ctx, kXs).value() == PropValue::ofList({PropValue()}));
  test_assert(!setValue(l.ctx, kXs, PropValue::ofList({detail::pointerTo(l.lib, l.byName("T"))})).ok());
  test_assert(CustomProperties::stored(l.lib, o, "n") == PropValue::ofInt(7));
  /* Saved again: the target's name, which the Runtime doesn't know, is written back. */
  Any again(d, save(l.lib));
  must(again.status);
  const std::shared_ptr<const PropertyDef> back = CustomProperties::find(again.lib, again.byName("O"), "xs");
  test_assert(back && custom::pointerTarget(*back) == StructId::of("acme.Thing"));
  test_assert(same(save(again.lib), save(l.lib)));
  /* The definition commands work beside it, and its cell stays a reference. */
  PointerDoc e;
  Loaded m(e, save(l.lib));
  const BlockHandle o2 = m.byName("O"), t2 = m.byName("T");
  const auto run = [&](const char *command, Inputs in) {
    const CommandDef *def = e.rt.ext<CommandRegistry>().find(command);
    PropertyBag bag = def->newInputs();
    for (auto &[k, v] : in) {
      must(bag.set(k, v));
    }
    LinearHistory history;
    CommandExecutor ex(&e.rt, &history);
    m.ctx.setExecutor(&ex);
    must(ex.run(m.ctx, *def, std::move(bag)).status());
    m.ctx.setExecutor(nullptr);
  };
  const PropValue at = detail::pointerTo(m.lib, o2);
  run(kRenameCustomPropertyCommand, {{"block", at}, {"name", text("xs")}, {"to", text("ys")}});
  run(kAddCustomPropertyCommand, {{"block", at}, {"name", text("k")}, {"kind", text("INT")}});
  run(kRemoveCustomPropertyCommand, {{"block", at}, {"name", text("n")}});
  test_assert(CustomProperties::find(m.lib, o2, "ys") && CustomProperties::find(m.lib, o2, "k") &&
              !CustomProperties::find(m.lib, o2, "n"));
  test_assert(usersFrom(m.lib, t2, o2) == 1 && m.lib.auditRelations().ok());
}

/* A definition from a file whose target is registered but no block's struct (`add` refuses
 * it): kept, its pointers read absent, and every write refused, a list's and a single
 * pointer's alike. */
static void test_non_block_target()
{
  PointerDoc d;
  const BlockId tId = d.idOf(d.t);
  attachOpaque(*d.lib, d.o, listPayload(d, PropValue::ofList({pointer(tId, "coredcc.CustomProperty")}),
                                        {cellTo(tId)}, "coredcc.CustomProperty"));
  attachOpaque(*d.lib, d.u, pointerPayload(d, pointer(tId, "coredcc.CustomProperty"), {cellTo(tId)},
                                           "coredcc.CustomProperty"));
  Any l(d, save(*d.lib));
  must(l.status);
  const BlockHandle o = l.byName("O"), u = l.byName("U");
  test_assert(CustomProperties::find(l.lib, o, "xs") && CustomProperties::find(l.lib, u, "x"));
  test_assert(getValue(l.ctx, kXs).value() == PropValue::ofList({PropValue()}));
  test_assert(getValue(l.ctx, customAt("U", "x")).value().isUndefined());
  /* A custom property item is of that struct, but no block's root. */
  const PropValue item = getValue(l.ctx, "scene.objects[\"O\"].custom[\"n\"]").value();
  test_assert(item.tryPointer() != nullptr);
  test_assert(setValue(l.ctx, kXs, PropValue::ofList({item})).code() == StatusCode::TypeMismatch);
  test_assert(setValue(l.ctx, customAt("U", "x"), item).code() == StatusCode::TypeMismatch);
  test_assert(!setValue(l.ctx, kXs, PropValue::ofList({detail::pointerTo(l.lib, l.byName("T"))})).ok());
  test_assert(CustomProperties::stored(l.lib, o, "xs") ==
              PropValue::ofList({pointer(l.lib.get(l.byName("T"))->id(), "coredcc.CustomProperty")}));
  test_assert(l.lib.auditRelations().ok());
}

/* Hostile rows and pointers: each loads, the property read or kept unread, and nothing
 * names a block the Library doesn't know of. */
static void test_hostile_rows()
{
  struct Case {
    const char *what;
    /* The blocks the pointers name: 0 O, 1 T, 2 S (a test.Shape, which this build loads as a
     * Placeholder), 3 none, 4 the Scene (Live, and not an Object). */
    std::vector<int> items;
    std::vector<int> rows;
    const char *type;
    /* After the load: "opaque" (the attachment kept unread, with an issue), or what xs reads
     * (O, T, - for absent) and how many fields are unread. */
    const char *says;
  };
  const std::vector<Case> cases = {
      {"in step", {1, 0}, {1, 0}, kObjectStruct, "TO unread 0"},
      {"fewer rows", {1, 0}, {1}, kObjectStruct, "opaque"},
      {"more rows", {1}, {1, 0, 1}, kObjectStruct, "opaque"},
      {"no rows", {1, 0}, {}, kObjectStruct, "opaque"},
      {"a row naming no block", {1, 3}, {1, 3}, kObjectStruct, "T- unread 0"},
      {"type disagrees", {2}, {2}, "test.Shape", " unread 1"},
      {"a placeholder", {2, 1}, {2, 1}, kObjectStruct, "-T unread 0"},
      {"wrong struct", {4, 1}, {4, 1}, kObjectStruct, "-T unread 0"},
  };
  for (const Case &c : cases) {
    PointerDoc d;
    const BlockId none{ClientId::of(kCoredccClient), d.rt.newLocalId()};
    const BlockId ids[] = {d.idOf(d.o), d.idOf(d.t), d.idOf(d.s), none, d.idOf(d.scene)};
    Vector<PropValue> items;
    for (int i : c.items) {
      items.append(pointer(ids[i], c.type));
    }
    std::vector<RefCell> rows;
    for (int i : c.items) {
      rows.push_back(cellTo(ids[i]));
    }
    /* The writer keeps the rows in step: the payload's are changed after. */
    BlockPayload p = listPayload(d, PropValue::ofList(std::move(items)), rows);
    p.refs.clear();
    for (int i : c.rows) {
      p.refs.append(cellTo(ids[i]));
    }
    attachOpaque(*d.lib, d.o, p);
    Any l(d, save(*d.lib));
    must(l.status);
    const BlockHandle o = l.byName("O");
    l.healthy("O");
    std::string says;
    if (!customData(l.lib, o)) {
      says = "opaque";
      test_assert(l.lib.hasAttachment(o, kCustomType) && l.report.issues.total == 1);
    } else {
      test_assert(CustomProperties::stored(l.lib, o, "n") == PropValue::ofInt(7));
      Result<PropValue> v = getValue(l.ctx, kXs);
      if (v.ok() && v->type() == PropValue::Type::List) {
        v->listEach([&](size_t, const PropValue &x) {
          const StableRef *r = x.tryPointer();
          const BlockHandle h = r ? l.lib.find(r->owner.block) : BlockHandle();
          says += !h ? "-" : h == o ? "O" : h == l.byName("T") ? "T" : "?";
          return true;
        });
      }
      says += " unread " + std::to_string(unreadCount(l.lib, o));
    }
    if (says != c.says) {
      fprintf(stderr, "%s: '%s'\n", c.what, says.c_str());
    }
    test_assert(says == c.says);
    /* Written back and loaded again: as it was. */
    Any again(d, save(l.lib));
    must(again.status);
    again.healthy("O");
  }
}

/* The payload of a list of pointers cut at every byte and each of its bits flipped: a read
 * fails cleanly or reads, and a read never leaves a cell the relations don't have. */
static void test_payload_damage()
{
  PointerDoc d;
  d.addList(d.o, "xs");
  d.write(kXs, d.list({d.t, d.u, d.o}));
  Result<BlockPayload> good = writeAttachmentPayload(*d.lib, d.o, kCustomType);
  must(good.status());
  int n = 0, failed = 0;
  const auto tryRead = [&](const BlockPayload &p) {
    n++;
    const Status s = assignAttachmentPayload(*d.lib, d.o, kCustomType, p);
    failed += s.ok() ? 0 : 1;
    /* What a snapshot's restore does after an assign: the cells may have changed. */
    d.lib->noteRefsChanged(d.o);
    (void)getValue(*d.ctx, kXs);
    test_assert(d.lib->auditRelations().ok());
    d.rt.takeStickyError().ignore();
  };
  const size_t size = size_t(good->bytes.size());
  for (size_t cut = 0; cut < size; cut++) {
    BlockPayload p = *good;
    p.bytes.resize(cut);
    tryRead(p);
  }
  for (size_t at = 0; at < size; at++) {
    for (int bit = 0; bit < 8; bit++) {
      BlockPayload p = *good;
      p.bytes[int(at)] ^= uint8_t(1 << bit);
      tryRead(p);
    }
  }
  /* A damaged payload that reads, and names another block: its row says U, not T. */
  BlockPayload other = *good;
  for (RefCell &c : other.refs) {
    c.target = c.target == d.idOf(d.t) ? d.idOf(d.u) : c.target;
  }
  must(assignAttachmentPayload(*d.lib, d.o, kCustomType, other));
  d.lib->noteRefsChanged(d.o);
  test_assert(CustomProperties::stored(*d.lib, d.o, "xs") == d.list({d.u, d.u, d.o}));
  test_assert(usersFrom(*d.lib, d.t, d.o) == 0 && d.lib->auditRelations().ok());
  must(assignAttachmentPayload(*d.lib, d.o, kCustomType, *good));
  d.lib->noteRefsChanged(d.o);
  test_assert(CustomProperties::stored(*d.lib, d.o, "xs") == d.list({d.t, d.u, d.o}));
  test_assert(d.lib->auditRelations().ok());
  fprintf(stderr, "%d payloads: %d failed\n", n, failed);
}

/* The same for two single pointers. */
static void test_pointer_damage()
{
  PointerDoc d;
  d.addPointer(d.o, "x");
  d.addPointer(d.o, "me");
  d.write(customAt("O", "x"), d.ptr(d.t));
  d.write(customAt("O", "me"), d.ptr(d.o));
  Result<BlockPayload> good = writeAttachmentPayload(*d.lib, d.o, kCustomType);
  must(good.status());
  int n = 0, failed = 0;
  const auto tryRead = [&](const BlockPayload &p) {
    n++;
    failed += assignAttachmentPayload(*d.lib, d.o, kCustomType, p).ok() ? 0 : 1;
    d.lib->noteRefsChanged(d.o);
    (void)getValue(*d.ctx, customAt("O", "x"));
    (void)getValue(*d.ctx, customAt("O", "x") + ".transform.location");
    test_assert(d.lib->auditRelations().ok());
    d.rt.takeStickyError().ignore();
  };
  const size_t size = size_t(good->bytes.size());
  for (size_t cut = 0; cut < size; cut++) {
    BlockPayload p = *good;
    p.bytes.resize(cut);
    tryRead(p);
  }
  for (size_t at = 0; at < size; at++) {
    for (int bit = 0; bit < 8; bit++) {
      BlockPayload p = *good;
      p.bytes[int(at)] ^= uint8_t(1 << bit);
      tryRead(p);
    }
  }
  BlockPayload other = *good;
  for (RefCell &c : other.refs) {
    c.target = c.target == d.idOf(d.t) ? d.idOf(d.u) : c.target;
  }
  must(assignAttachmentPayload(*d.lib, d.o, kCustomType, other));
  d.lib->noteRefsChanged(d.o);
  test_assert(storedTarget(*d.lib, d.o, "x") == d.u && usersFrom(*d.lib, d.t, d.o) == 0);
  test_assert(d.lib->auditRelations().ok());
  must(assignAttachmentPayload(*d.lib, d.o, kCustomType, *good));
  d.lib->noteRefsChanged(d.o);
  test_assert(storedTarget(*d.lib, d.o, "x") == d.t && d.lib->auditRelations().ok());
  fprintf(stderr, "%d single-pointer payloads: %d failed\n", n, failed);
}

/* 100,000 items in one list: written, undone, saved and loaded, removed and put back, in
 * bounded time. */
static void test_many_items()
{
  constexpr int kItems = 100000;
  PointerDoc d;
  d.addList(d.o, "xs");
  Vector<PropValue> items;
  const PropValue t = d.ptr(d.t), u = d.ptr(d.u);
  for (int i = 0; i < kItems; i++) {
    items.append(i % 2 ? t : u);
  }
  const PropValue big = PropValue::ofList(std::move(items));
  const auto start = std::chrono::steady_clock::now();
  d.write(kXs, big);
  test_assert(d.read(kXs + ".length") == PropValue::ofInt(kItems));
  test_assert(usersFrom(*d.lib, d.t, d.o) == 1);
  const Bytes file = save(*d.lib);
  Loaded l(d, file);
  test_assert(getValue(l.ctx, kXs + ".length").value() == PropValue::ofInt(kItems));
  d.remove(d.o, "xs");
  d.deleteBlock(d.t);
  d.undo();
  d.undo();
  test_assert(CustomProperties::stored(*d.lib, d.o, "xs") == big);
  d.undo();
  test_assert(CustomProperties::stored(*d.lib, d.o, "xs").isUndefined()); /* unset again */
  const double secs =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  fprintf(stderr, "100,000 items: %.2f s\n", secs);
  test_assert(secs < 60);
}

/* A single pointer: saved and loaded, in this Runtime and another; unset, and its target
 * deleted; appended; a snapshot restored; read by the emulated build before U3. */
static void test_pointer_files()
{
  const std::string kX = customAt("O", "x");
  PointerDoc d;
  d.addPointer(d.o, "x");
  d.addPointer(d.o, "unset");
  d.addPointer(d.o, "me");
  d.addPointer(d.t, "shape", "test.Shape");
  d.write(kX, d.ptr(d.t));
  d.write(customAt("O", "me"), d.ptr(d.o));
  d.write(customAt("T", "shape"), d.ptr(d.s));
  const Bytes file = save(*d.lib);
  Loaded l(d, file);
  const BlockHandle o = l.byName("O"), t = l.byName("T");
  test_assert(getValue(l.ctx, kX).value() == detail::pointerTo(l.lib, t));
  test_assert(getValue(l.ctx, customAt("O", "me")).value() == detail::pointerTo(l.lib, o));
  test_assert(getValue(l.ctx, customAt("O", "unset")).value().isUndefined());
  test_assert(getValue(l.ctx, kX + ".transform.location").ok());
  test_assert(custom::pointerTarget(*CustomProperties::find(l.lib, t, "shape")) == StructId::of("test.Shape"));
  test_assert(usersFrom(l.lib, t, o) == 1 && l.lib.auditRelations().ok());
  test_assert(same(save(l.lib), file));
  PointerDoc e;
  Loaded m(e, file);
  test_assert(getValue(m.ctx, kX).value() == detail::pointerTo(m.lib, m.byName("T")));
  /* Deleted when saved: the row is in the file, and it reads null. */
  d.deleteBlock(d.t);
  Loaded n(d, save(*d.lib));
  test_assert(getValue(n.ctx, kX).value().isUndefined() && n.lib.auditRelations().ok());
  d.undo();
  /* Appended: remapped to the appended blocks. */
  PointerDoc b;
  Result<AppendResult> r = appendLibrary(*b.ctx, view(save(*d.lib)));
  must(r.status());
  const BlockHandle o2 = b.lib->find(r->ids.find(d.idOf(d.o))), t2 = b.lib->find(r->ids.find(d.idOf(d.t)));
  test_assert(storedTarget(*b.lib, o2, "x") == t2 && storedTarget(*b.lib, o2, "me") == o2);
  test_assert(usersFrom(*b.lib, t2, o2) == 1 && b.lib->auditRelations().ok());
  /* A snapshot restored. */
  Context ctx(&d.rt, d.lib.get(), d.ctx->root());
  ctx.setScene(d.scene);
  BlockSnapshot snap;
  must(snap.willChange(ctx, d.o));
  must(setValue(*d.ctx, kX, d.ptr(d.u)));
  must(snap.end(ctx));
  test_assert(usersFrom(*d.lib, d.t, d.o) == 0);
  snap.undo(ctx);
  test_assert(storedTarget(*d.lib, d.o, "x") == d.t && usersFrom(*d.lib, d.t, d.o) == 1);
  must(snap.redo(ctx));
  test_assert(storedTarget(*d.lib, d.o, "x") == d.u && d.lib->auditRelations().ok());
  snap.discard();
  /* The build before U3 keeps it unread, with its row, and writes it back. */
  PointerDoc older;
  older.rt.ext<custom::DefSets>().readPointers(false);
  Loaded old(older, file);
  test_assert(CustomProperties::find(old.lib, old.byName("O"), "x") == nullptr);
  test_assert(usersFrom(old.lib, old.byName("T"), old.byName("O")) == 1);
  PointerDoc newer;
  Loaded back(newer, save(old.lib));
  test_assert(getValue(back.ctx, kX).value() == detail::pointerTo(back.lib, back.byName("T")));
}

/* A single pointer's hostile rows: as a list's, each loads, read or kept, and the relations
 * agree. */
static void test_pointer_hostile()
{
  struct Case {
    const char *what;
    int item; /* 0 O, 1 T, 2 S (a Placeholder), 3 none, 4 the Scene */
    std::vector<int> rows;
    const char *type;
    const char *says;
  };
  const std::vector<Case> cases = {
      {"in step", 1, {1}, kObjectStruct, "T unread 0"},
      {"no rows", 1, {}, kObjectStruct, "opaque"},
      {"more rows", 1, {1, 0}, kObjectStruct, "opaque"},
      {"a row naming no block", 3, {3}, kObjectStruct, "- unread 0"},
      {"type disagrees", 2, {2}, "test.Shape", " unread 1"},
      {"wrong struct", 4, {4}, kObjectStruct, "- unread 0"},
  };
  for (const Case &c : cases) {
    PointerDoc d;
    const BlockId none{ClientId::of(kCoredccClient), d.rt.newLocalId()};
    const BlockId ids[] = {d.idOf(d.o), d.idOf(d.t), d.idOf(d.s), none, d.idOf(d.scene)};
    BlockPayload p = pointerPayload(d, pointer(ids[c.item], c.type), {cellTo(ids[c.item])});
    p.refs.clear();
    for (int i : c.rows) {
      p.refs.append(cellTo(ids[i]));
    }
    attachOpaque(*d.lib, d.o, p);
    Any l(d, save(*d.lib));
    must(l.status);
    const BlockHandle o = l.byName("O");
    std::string says;
    if (!customData(l.lib, o)) {
      says = "opaque";
    } else {
      test_assert(CustomProperties::stored(l.lib, o, "n") == PropValue::ofInt(7));
      Result<PropValue> v = getValue(l.ctx, customAt("O", "x"));
      if (v.ok() && unreadCount(l.lib, o) == 0) {
        const StableRef *r = v->tryPointer();
        const BlockHandle h = r ? l.lib.find(r->owner.block) : BlockHandle();
        says = !h ? "-" : h == l.byName("T") ? "T" : "?";
      }
      says += " unread " + std::to_string(unreadCount(l.lib, o));
      /* A write of the wrong struct is refused; of the right one works. */
      if (unreadCount(l.lib, o) == 0) {
        test_assert(!setValue(l.ctx, customAt("O", "x"), detail::pointerTo(l.lib, l.ctx.scene())).ok());
        must(setValue(l.ctx, customAt("O", "x"), detail::pointerTo(l.lib, l.byName("U"))));
      }
    }
    if (says != c.says) {
      fprintf(stderr, "%s: '%s'\n", c.what, says.c_str());
    }
    test_assert(says == c.says && l.lib.auditRelations().ok());
    Any again(d, save(l.lib));
    must(again.status);
    test_assert(again.lib.auditRelations().ok());
  }
}

/* 100,000 writes of one pointer outside the history, then 10,000 undoable ones undone: bounded
 * time, and the cell's users right after each. */
static void test_pointer_many()
{
  constexpr int kWrites = 100000, kUndone = 10000;
  PointerDoc d;
  d.addPointer(d.o, "x");
  const PropValue t = d.ptr(d.t), u = d.ptr(d.u);
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < kWrites; i++) {
    must(setValue(*d.ctx, customAt("O", "x"), i % 2 ? t : u));
  }
  test_assert(usersFrom(*d.lib, d.t, d.o) == 1 && usersFrom(*d.lib, d.u, d.o) == 0);
  const double secs =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  fprintf(stderr, "100,000 pointer writes: %.2f s\n", secs);
  test_assert(secs < 60 && d.lib->auditRelations().ok());
  for (int i = 0; i < kUndone; i++) {
    must(setValueUndo(*d.ctx, customAt("O", "x"), i % 2 ? u : t));
  }
  test_assert(usersFrom(*d.lib, d.u, d.o) == 1);
  for (int i = 0; i < kUndone; i++) {
    must(d.ex->undo(*d.ctx));
  }
  test_assert(usersFrom(*d.lib, d.t, d.o) == 1 && usersFrom(*d.lib, d.u, d.o) == 0);
  test_assert(d.lib->auditRelations().ok() && d.history->validate().ok());
}

int main()
{
  test_save_load();
  test_append();
  test_snapshot();
  test_older_reader();
  test_unknown_target();
  test_hostile_rows();
  test_payload_damage();
  test_pointer_damage();
  test_non_block_target();
  test_many_items();
  test_pointer_files();
  test_pointer_hostile();
  test_pointer_many();
  return test_end();
}
