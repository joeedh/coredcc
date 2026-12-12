/* Payloads of fields across saves (plan A5 §4.5 and §5, stage F2): unread fields with
 * references survive two saves, a duplicate and an append; a newer build's field of
 * another type comes back to it; a Ref whose row a save nulled; a list of 1,000 pointers;
 * two blocks whose unread fields differ have two schemas. */
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/duplicate.h"

#include "fields_fixture.h"

#include <cstring>
#include <type_traits>

test_init;

using namespace fields_test;

namespace {

/* The newer build's defs: everyKind, with `extra` (a pointer) and `more` (a list of them),
 * which this build doesn't have. */
Vector<PropertyDef> newer()
{
  Vector<PropertyDef> d = everyKind();
  d.append(optPointer("extra"));
  d.append(PropertyDef::listProp("more", optPointer("m")));
  return d;
}

const BlockEntry *unreadOf(FldWorld &w, BlockHandle h, const char *name)
{
  for (const BlockEntry &e : w.f(h).unread) {
    if (strcmp(e.name.c_str(), name) == 0) {
      return &e;
    }
  }
  return nullptr;
}

/* Saves `from` and loads it into a new world with `defs`. */
std::unique_ptr<FldWorld> reload(FldWorld &from, Vector<PropertyDef> defs)
{
  const Bytes file = from.save();
  auto to = std::make_unique<FldWorld>(std::move(defs));
  LoadReport report;
  const Status s = to->load(file, &report);
  if (!s.ok() || report.issues.total != 0) {
    fprintf(stderr, "load: %s\n%s", s.message(), issueText(report.issues).c_str());
  }
  test_assert(s.ok() && report.issues.total == 0);
  return to;
}

} // namespace

static void test_unread_survives()
{
  /* A newer build saves a block whose extra fields point at a and b. */
  FldWorld n(newer());
  const BlockHandle a = n.doc(1, "a"), b = n.doc(2, "b");
  const BlockHandle h = n.make("h");
  n.root(h);
  n.set(h, "count", PropValue::ofInt(5));
  n.set(h, "extra", pointerTo(n.id(a)));
  n.set(h, "more", list({pointerTo(n.id(b)), PropValue(), pointerTo(n.id(a))}));
  const BlockId id = n.id(h), ida = n.id(a), idb = n.id(b);

  /* This build loads it: the two fields are unread, their rows the block's. */
  std::unique_ptr<FldWorld> o = reload(n, everyKind());
  const BlockHandle oh = o->lib.find(id);
  test_assert(oh && o->get(oh, "count") == PropValue::ofInt(5));
  const BlockEntry *extra = unreadOf(*o, oh, "extra");
  const BlockEntry *more = unreadOf(*o, oh, "more");
  test_assert(extra && more && o->f(oh).unread.size() == 2);
  test_assert(extra->refs.size() == 1 && extra->refs[0].target == ida);
  test_assert(more->refs.size() == 2 && more->refs[0].target == idb && more->refs[1].target == ida);
  test_assert(o->lib.usersOf(o->lib.find(ida)).size() == 1 &&
              o->lib.usersOf(o->lib.find(idb)).size() == 1);

  /* Saved twice by this build, and the newer build has its values back. */
  std::unique_ptr<FldWorld> o2 = reload(*o, everyKind());
  std::unique_ptr<FldWorld> back = reload(*o2, newer());
  const BlockHandle bh = back->lib.find(id);
  test_assert(bh && back->f(bh).unread.size() == 0);
  test_assert(back->get(bh, "extra") == n.get(h, "extra"));
  test_assert(back->get(bh, "more") == n.get(h, "more"));

  /* A duplicate of the block and of a: the copy's unread row points at a's copy. */
  const BlockHandle oa = o->lib.find(ida);
  const BlockHandle pair[] = {oh, oa};
  Result<IdMap> map = duplicateBlocks(o->lib, pair);
  test_assert(map.ok());
  const BlockHandle copy = o->lib.find(map->find(id));
  test_assert(copy && unreadOf(*o, copy, "extra"));
  test_assert(unreadOf(*o, copy, "extra")->refs[0].target == map->find(ida));
  test_assert(unreadOf(*o, copy, "more")->refs[0].target == idb);
  test_assert(unreadOf(*o, copy, "more")->refs[1].target == map->find(ida));

  /* An append into a library that has these ids: new ids, and the rows follow them. */
  const Bytes file = o->save();
  Result<AppendResult> appended = o->append(file);
  test_assert(appended.ok());
  const BlockHandle ah = o->lib.find(appended->ids.find(id));
  test_assert(ah && ah != oh && unreadOf(*o, ah, "extra"));
  test_assert(unreadOf(*o, ah, "extra")->refs[0].target == appended->ids.find(ida));
  test_assert(unreadOf(*o, ah, "more")->refs[0].target == appended->ids.find(idb));
  /* And the newer build reads the appended copy's fields. */
  std::unique_ptr<FldWorld> later = reload(*o, newer());
  const BlockHandle lh = later->lib.find(appended->ids.find(id));
  test_assert(lh && later->get(lh, "extra") == pointerTo(appended->ids.find(ida)));
  test_assert(o->valid());
}

/* A newer build changed `size` from a Float to a struct. This build keeps that unread; the
 * user sets `size` here as a Float; both are written; the newer build gets its struct
 * and keeps the Float unread, and this build its Float. */
static void test_newer_type()
{
  Vector<PropertyDef> nd;
  for (const PropertyDef &d : everyKind()) {
    if (strcmp(d.apiName().c_str(), "size") != 0) {
      nd.append(d);
    }
  }
  Vector<PropertyDef> sz;
  sz.append(PropertyDef::floatProp("w"));
  sz.append(PropertyDef::floatProp("h"));
  nd.append(PropertyDef::structProp("size", std::move(sz)));
  FldWorld n(std::move(nd));
  const BlockHandle h = n.make("h");
  n.root(h);
  const PropValue big = structOf({{"w", PropValue::ofFloat(3)}, {"h", PropValue::ofFloat(4)}});
  n.set(h, "size", big);
  const BlockId id = n.id(h);
  Vector<PropertyDef> newDefs;
  for (int i = 0; i < n.fld.layout.size(); i++) {
    newDefs.append(n.fld.layout.def(i));
  }

  std::unique_ptr<FldWorld> o = reload(n, everyKind());
  const BlockHandle oh = o->lib.find(id);
  test_assert(oh && !o->isSet(oh, "size") && unreadOf(*o, oh, "size"));
  o->set(oh, "size", PropValue::ofFloat(2.5));
  Result<BlockPayload> p = writePayload(o->lib, oh);
  test_assert(p.ok() && p->schema->type().fieldCount() == int(everyKind().size()) + 1);

  std::unique_ptr<FldWorld> back = reload(*o, std::move(newDefs));
  const BlockHandle bh = back->lib.find(id);
  test_assert(bh && back->get(bh, "size") == big);
  test_assert(back->f(bh).unread.size() == 1 && unreadOf(*back, bh, "size"));
  /* This build, again: its Float, and the struct kept. */
  std::unique_ptr<FldWorld> again = reload(*o, everyKind());
  const BlockHandle ah = again->lib.find(id);
  test_assert(ah && again->get(ah, "size") == PropValue::ofFloat(2.5));
  test_assert(again->f(ah).unread.size() == 1);
}

/* A pointer into a block the save doesn't write: its row is null, and the read gives an
 * absent value, at top level and as a list's item. */
/* Nulled rows, in each shape written and read: an Optional pointer, the required `need`, a
 * list's item and a struct value's field all read as not set, and nothing goes unread. */
static void test_nulled_row()
{
  for (const Shape write : {Shape::Fields, Shape::Entries, Shape::View}) {
    for (const Shape read : {Shape::Fields, Shape::Entries, Shape::View}) {
      if (write != Shape::Entries && read == Shape::Entries) {
        continue; /* bag() doesn't read a payload of fields */
      }
      FldWorld w;
      w.fld.write = write;
      const BlockHandle a = w.doc(1, "a");
      const Result<BlockHandle> gone = w.doc(2, "gone");
      const BlockHandle h = w.make("h");
      w.root(h);
      w.set(h, "target", pointerTo(w.id(*gone)));
      w.set(h, "need", pointerTo(w.id(*gone)));
      w.set(h, "links", list({pointerTo(w.id(a)), pointerTo(w.id(*gone)), pointerTo(w.id(a))}));
      w.set(h, "pair", structOf({{"a", pointerTo(w.id(*gone))}, {"n", PropValue::ofInt(3)}}));
      const BlockId id = w.id(h);
      /* Deleted by the user, so a save nulls the rows that point at it. */
      test_assert(w.lib.markDeleted(*gone).ok());
      Result<BlockPayload> p = writePayload(w.lib, h);
      test_assert(p.ok() && p->refs.size() == 6);
      const Bytes file = w.save();
      auto r = std::make_unique<FldWorld>();
      r->fld.read = read;
      LoadReport report;
      test_assert(r->load(file, &report).ok() && report.issues.total == 0);
      const BlockHandle rh = r->lib.find(id);
      test_assert(rh && r->get(rh, "target").isUndefined() && !r->isSet(rh, "need"));
      const PropValue links = r->get(rh, "links");
      test_assert(links.listSize() == 3 && links.listItem(1).isUndefined());
      test_assert(links.listItem(0) == pointerTo(w.id(a)) &&
                  links.listItem(2) == pointerTo(w.id(a)));
      /* The struct value has its `n`, and no `a`. */
      const PropValue pair = r->get(rh, "pair");
      bool hasA = false, hasN = false;
      for (size_t i = 0; pair.type() == PropValue::Type::Struct && i < pair.structSize(); i++) {
        hasA = hasA || (pair.structName(i) == ls("a") && !pair.structValue(i).isUndefined());
        hasN = hasN || (pair.structName(i) == ls("n") && pair.structValue(i) == PropValue::ofInt(3));
      }
      test_assert(!hasA && hasN);
      if (r->f(rh).unread.size() != 0) {
        fprintf(stderr, "write %d read %d: '%s' unread\n", int(write), int(read),
                r->f(rh).unread[0].name.c_str());
      }
      test_assert(r->f(rh).unread.size() == 0);
    }
  }
}

/* A list of 1,000 pointers keeps its targets, in order. */
static void test_thousand_pointers()
{
  FldWorld w;
  Vector<BlockId> ids;
  for (int i = 0; i < 50; i++) {
    ids.append(w.id(w.doc(uint64_t(100 + i), ("d" + std::to_string(i)).c_str())));
  }
  Vector<PropValue> items;
  for (int i = 0; i < 1000; i++) {
    items.append(pointerTo(ids[(i * 7) % 50], i % 3 ? "verts" : "faces"));
  }
  const BlockHandle h = w.make("h");
  w.root(h);
  w.set(h, "links", PropValue::ofList(items));
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok() && p->refs.size() == 1000);
  const BlockId id = w.id(h);
  for (const Shape read : {Shape::Fields, Shape::View}) {
    std::unique_ptr<FldWorld> r = std::make_unique<FldWorld>();
    r->fld.read = read;
    LoadReport report;
    test_assert(r->load(w.save(), &report).ok() && report.issues.total == 0);
    const BlockHandle rh = r->lib.find(id);
    test_assert(rh && r->get(rh, "links") == PropValue::ofList(items));
  }
}

/* §5: two blocks of one type whose unread fields differ have two schemas in the file, and
 * both load. */
static void test_two_schemas()
{
  FldWorld w;
  const BlockHandle a = w.doc(1, "a");
  const BlockHandle x = w.make("x"), y = w.make("y");
  w.root(x);
  w.root(y);
  unreadOf(w.f(x)).append(entryOf("old", pointerTo(w.id(a))));
  unreadOf(w.f(y)).append(entryOf("older", PropValue::ofInt(3)));
  unreadOf(w.f(y)).append(entryOf("oldest", PropValue::ofString("s")));
  w.lib.noteRefsChanged();
  /* Their fields sit at other indices in the two schemas: each needs its own mapping. */
  w.set(x, "count", PropValue::ofInt(10));
  w.set(x, "label", PropValue::ofString("x"));
  w.set(y, "count", PropValue::ofInt(20));
  w.set(y, "label", PropValue::ofString("y"));
  Result<BlockPayload> px = writePayload(w.lib, x), py = writePayload(w.lib, y);
  test_assert(px.ok() && py.ok() && !sameSchema(px->schema, py->schema));
  test_assert(!sameSchema(px->schema, w.fld.layout.schema()));
  std::unique_ptr<FldWorld> r = reload(w, everyKind());
  test_assert(unreadOf(*r, r->lib.find(w.id(x)), "old")->refs[0].target == w.id(a));
  /* Read from a schema, an unread field is kept as its bytes, not as a value. */
  test_assert(unreadOf(*r, r->lib.find(w.id(y)), "older")->unknownTag == kKeptFieldTag);
  for (const BlockHandle h : {x, y}) {
    const BlockHandle rh = r->lib.find(w.id(h));
    test_assert(r->get(rh, "count") == w.get(h, "count") &&
                r->get(rh, "label") == w.get(h, "label"));
  }
  /* Saved again, the same bytes. */
  test_assert(sameBytes(w.save(), r->save()));
}

/* UnreadFields as a value: made empty, copied, moved and compared; what a read kept, read
 * back by position, its size in memory, and its cells for forEachRef. */
static void test_unread_fields_type()
{
  static_assert(std::is_default_constructible_v<UnreadFields> && std::is_copy_constructible_v<UnreadFields> &&
                std::is_move_constructible_v<UnreadFields> && std::is_copy_assignable_v<UnreadFields>);
  const UnreadFields none;
  test_assert(none.empty() && none.size() == 0 && none.begin() == none.end() && none == UnreadFields());
  test_assert(none.byteSize() == sizeof(UnreadFields));

  FldWorld w(everyKind(), 2);
  const BlockHandle a = w.doc(1, "a");
  const BlockHandle h = w.make("h");
  unreadOf(w.f(h)).append(entryOf("gone", pointerTo(w.id(a))));
  unreadOf(w.f(h)).append(entryOf("old", PropValue::ofInt(5)));
  w.lib.noteRefsChanged();
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok() && p->schema);
  BlockReader in(w.lib, *p);
  Fld f;
  f.bag = bagOf(w.fld.layout);
  in.fields(w.fld.layout, f.bag, f.refs, f.unread);
  test_assert(in.finished().ok() && f.unread.size() == 2 && !f.unread.empty());
  /* Kept whole, as their types and bytes: not the entries they were made from. */
  test_assert(strcmp(f.unread[0].name.c_str(), "gone") == 0 && strcmp(f.unread[1].name.c_str(), "old") == 0);
  test_assert(f.unread[1].unknownTag == kKeptFieldTag && !(f.unread == w.f(h).unread));
  BlockReader again(w.lib, *p);
  Fld g;
  g.bag = bagOf(w.fld.layout);
  again.fields(w.fld.layout, g.bag, g.refs, g.unread);
  test_assert(again.finished().ok() && g.unread == f.unread);
  test_assert(f.unread.byteSize() > none.byteSize());
  int cells = 0;
  f.unread.forEachCell([&](RefCell &c) {
    cells++;
    test_assert(c.target == w.id(a));
  });
  test_assert(cells == 1);

  UnreadFields copy = f.unread;
  test_assert(copy == f.unread);
  Vector<uint8_t> &raw = unreadOf(g)[1].raw;
  raw[int(raw.size()) - 1] ^= 1;
  test_assert(!(g.unread == f.unread)); /* a kept byte differs */
  raw.append(0);
  test_assert(!(g.unread == f.unread)); /* and their count */
  UnreadFields moved = std::move(copy);
  test_assert(moved == f.unread && moved.size() == 2);
  int named = 0;
  for (const BlockEntry &e : moved) {
    named += e.name.size() > 0 ? 1 : 0;
  }
  test_assert(named == 2);

  /* Copies, moves and assignments over a non-empty one, in a live block: the Library sees
   * the references the block reports after noteRefsChanged, and its relations audit agrees. */
  const BlockHandle b = w.make("b");
  const auto usersOfA = [&] { return w.lib.usersOf(a).size(); };
  test_assert(usersOfA() == 1 && w.lib.auditRelations().ok());
  UnreadFields saved = w.f(h).unread; /* copy: h still reports its own */
  w.f(h).unread = UnreadFields(); /* move-assigned over a non-empty one */
  w.lib.noteRefsChanged();
  test_assert(usersOfA() == 0 && w.lib.auditRelations().ok());
  w.f(h).unread = saved; /* copy-assigned over an empty one */
  w.lib.noteRefsChanged();
  test_assert(usersOfA() == 1 && w.lib.auditRelations().ok());
  w.f(b).unread = std::move(saved); /* a second block reports the same target */
  w.lib.noteRefsChanged();
  test_assert(usersOfA() == 2 && w.lib.auditRelations().ok());
  w.f(h).unread = w.f(b).unread; /* copy-assigned over a non-empty one */
  w.lib.noteRefsChanged();
  test_assert(usersOfA() == 2 && w.lib.auditRelations().ok());
  test_assert(writePayload(w.lib, h).ok() && writePayload(w.lib, b).ok());
}

int main()
{
  test_unread_survives();
  test_newer_type();
  test_nulled_row();
  test_thousand_pointers();
  test_two_schemas();
  test_unread_fields_type();
  return test_end();
}
