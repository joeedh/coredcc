/* Pointers that a block keeps inside a List or StructValue (A2 stage P1b): the cells of
 * a bag, its two views, and the file form. */
#include "coredcc/lib/duplicate.h"
#include "coredcc/props/pointer_walk.h"

#include "io_fixture.h"

#include <vector>

test_init;

using namespace coredcc;
using namespace coredcc_test;

namespace {

/* [a, b, ...], an Undefined for a null id. */
PropValue linksOf(std::initializer_list<BlockId> ids)
{
  Vector<PropValue> items;
  for (const BlockId &id : ids) {
    items.append(id.isNull() ? PropValue() : pointerTo(id));
  }
  return PropValue::ofList(std::move(items));
}

/* The ids a value's pointers into blocks name, in order; a null id for an absent item of
 * a list. */
std::vector<BlockId> idsOf(const PropValue &v)
{
  std::vector<BlockId> out;
  const auto each = [&](const StableRef &r) {
    out.push_back(r.owner.block);
    return true;
  };
  if (v.type() == PropValue::Type::List) {
    v.listEach([&](size_t, const PropValue &item) {
      if (item.isUndefined()) {
        out.push_back(BlockId());
      }
      return visitPointers(item, each);
    });
    return out;
  }
  visitPointers(v, each);
  return out;
}

bool isIds(const PropValue &v, std::initializer_list<BlockId> want)
{
  return idsOf(v) == std::vector<BlockId>(want);
}

struct Links {
  IoWorld &w;
  BlockHandle h;
  Doc *d;
  int at;
  Links(IoWorld &world, BlockHandle doc, const char *name = "links")
      : w(world), h(doc), d(world.data(doc)), at(d->bag.indexOf(name))
  {
    test_assert(at >= 0);
  }
  void set(const PropValue &v)
  {
    test_assert(d->bagRefs.setAt(d->bag, at, v).ok());
    w.lib.noteRefsChanged();
  }
  PropValue stored() const
  {
    return d->bagRefs.value(d->bag, at);
  }
  PropValue live() const
  {
    return d->bagRefs.liveValue(w.lib, d->bag, at);
  }
};

PropValue runtimePointer()
{
  StableRef r;
  r.owner = OwnerKey::ofRuntime(0x1234);
  r.type = StructId::of("acme.Mesh");
  return PropValue::ofPointer(r);
}

} // namespace

static void test_walks()
{
  IoWorld w;
  const BlockId a = w.id(w.doc(1, "a")), b = w.id(w.doc(2, "b"));
  Vector<PropValue::Field> row;
  row.append({"to", pointerTo(b)});
  row.append({"w", PropValue::ofFloat(2)});
  Vector<PropValue> items;
  items.append(pointerTo(a));
  items.append(PropValue());
  items.append(PropValue::ofStruct(std::move(row)));
  items.append(runtimePointer());
  const PropValue v = PropValue::ofList(std::move(items));
  test_assert(countBlockPointers(v) == 2 && isIds(PropValue::ofInt(3), {}));
  int seen = 0;
  test_assert(!visitPointers(v, [&](const StableRef &) { return ++seen < 2; }) && seen == 2);

  /* Nothing replaced: the same payload. One replaced: the others as they were. */
  test_assert(mapPointers(v, [](const StableRef &) { return std::nullopt; }).sharesPayload(v));
  const PropValue gone = mapPointers(v, [&](const StableRef &r) -> std::optional<PropValue> {
    return r.owner.block == b ? std::optional<PropValue>(PropValue()) : std::nullopt;
  });
  test_assert(gone.listSize() == 4 && gone.listItem(0) == pointerTo(a));
  /* A struct's field that became absent is left out; a list's item stays in its place. */
  test_assert(gone.listItem(2).structSize() == 1 && !gone.listItem(2).field("to"));
  const PropValue none =
      mapPointers(v, [](const StableRef &) { return std::optional<PropValue>(PropValue()); });
  test_assert(none.listSize() == 4 && none.listItem(0).isUndefined() &&
              none.listItem(3).isUndefined() && countBlockPointers(none) == 0);
}

static void test_views()
{
  IoWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b"), c = w.doc(3, "c");
  Links l(w, w.doc(9, "h"));
  const PropValue given = linksOf({w.id(a), w.id(b), w.id(c)});
  l.set(given);
  test_assert(l.d->bagRefs.cellCount("links") == 3 && l.d->bagRefs.inStep(l.d->bag, l.at));
  /* Nothing differs: both views are the bag's value itself. */
  test_assert(l.stored().sharesPayload(given) && l.live().sharesPayload(given));
  test_assert(w.lib.usersOf(b).size() == 1);

  /* A deleted target is absent in the live view, in its place, and kept in the stored. */
  test_assert(w.lib.markDeleted(b).ok());
  test_assert(isIds(l.live(), {w.id(a), BlockId(), w.id(c)}));
  test_assert(isIds(l.stored(), {w.id(a), w.id(b), w.id(c)}));
  test_assert(w.lib.restoreFromHistory(b).ok());
  test_assert(l.live().sharesPayload(given));

  /* A cell the library nulled: absent in both, and the others keep their cells. */
  int n = 0;
  RefVisitor nullSecond(
      [](void *count, RefCell &cell) {
        if (cell.kind == RefKind::OptStrong && ++*static_cast<int *>(count) == 2) {
          cell.target = BlockId();
        }
      },
      &n);
  l.d->bagRefs.forEachRef(nullSecond);
  w.lib.noteRefsChanged();
  test_assert(isIds(l.stored(), {w.id(a), BlockId(), w.id(c)}));
  test_assert(isIds(l.live(), {w.id(a), BlockId(), w.id(c)}));
  test_assert(l.stored().sharesPayload(l.stored())); /* rebuilt once, then kept */
  test_assert(writePayload(w.lib, l.h).ok());        /* the audit: rows for a and c */

  /* An absent item and a pointer that isn't into a block have no cell. */
  Vector<PropValue> mixed;
  mixed.append(PropValue());
  mixed.append(runtimePointer());
  mixed.append(pointerTo(w.id(c)));
  l.set(PropValue::ofList(std::move(mixed)));
  test_assert(l.d->bagRefs.cellCount("links") == 1 && l.stored().listSize() == 3);
  test_assert(l.stored().listItem(1) == runtimePointer());

  /* reset, isSet, find. */
  test_assert(l.d->bagRefs.isSet(l.d->bag, l.at) && !l.d->bagRefs.find("links"));
  test_assert(l.d->bagRefs.reset(l.d->bag, "links").ok());
  test_assert(l.d->bagRefs.cellCount("links") == 0 && !l.d->bagRefs.isSet(l.d->bag, l.at));
  test_assert(l.stored().listSize() == 0);
  w.lib.noteRefsChanged();

  /* A Pointer property's live view, too. */
  const int target = l.d->bag.indexOf("target");
  test_assert(l.d->bagRefs.setAt(l.d->bag, target, pointerTo(w.id(a))).ok());
  w.lib.noteRefsChanged();
  test_assert(l.d->bagRefs.liveValue(w.lib, l.d->bag, target) == pointerTo(w.id(a)));
  test_assert(w.lib.markDeleted(a).ok());
  test_assert(l.d->bagRefs.liveValue(w.lib, l.d->bag, target).isUndefined());
  test_assert(l.d->bagRefs.value(l.d->bag, target) == pointerTo(w.id(a)));
  test_assert(w.lib.restoreFromHistory(a).ok());
}

static void test_structs()
{
  IoWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  const BlockHandle h = w.doc(9, "h");
  Links pair(w, h, "pair");
  Vector<PropValue::Field> fields;
  fields.append({"a", pointerTo(w.id(a))});
  fields.append({"n", PropValue::ofInt(3)});
  pair.set(PropValue::ofStruct(std::move(fields)));
  test_assert(pair.d->bagRefs.cellCount("pair") == 1);
  test_assert(w.lib.markDeleted(a).ok());
  /* The field is left out of the live view, and the stored view has it. */
  test_assert(!pair.live().field("a") && *pair.live().field("n") == PropValue::ofInt(3));
  test_assert(*pair.stored().field("a") == pointerTo(w.id(a)));
  test_assert(w.lib.restoreFromHistory(a).ok());

  Links rows(w, h, "rows");
  Vector<PropValue> items;
  for (const BlockHandle to : {a, b, a}) {
    Vector<PropValue::Field> row;
    row.append({"to", pointerTo(w.id(to))});
    row.append({"w", PropValue::ofFloat(1)});
    items.append(PropValue::ofStruct(std::move(row)));
  }
  rows.set(PropValue::ofList(std::move(items)));
  test_assert(rows.d->bagRefs.cellCount("rows") == 3);
  test_assert(w.lib.markDeleted(b).ok());
  const PropValue live = rows.live();
  test_assert(live.listSize() == 3 && live.listItem(0).field("to") &&
              !live.listItem(1).field("to") && live.listItem(1).field("w"));
  test_assert(isIds(rows.stored(), {w.id(a), w.id(b), w.id(a)}));

  /* Through a payload, with b deleted: the rows are a, b, a, and all come back. */
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok() && p->refs.size() == 2 /* parent, mesh */ + 1 + 3);
  const BlockHandle back = w.lib.create(kDoc, "back", nullptr).value();
  test_assert(readPayload(w.lib, back, *p).ok());
  Links again(w, back, "rows");
  test_assert(isIds(again.stored(), {w.id(a), w.id(b), w.id(a)}) && again.d->unread.size() == 0);
  test_assert(*Links(w, back, "pair").stored().field("a") == pointerTo(w.id(a)));
  test_assert(w.lib.restoreFromHistory(b).ok());
}

static void test_duplicate_and_collect()
{
  Knows k;
  k.copyNotes = DuplicatePolicy::Copy;
  IoWorld w(k);
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  const BlockHandle h = w.doc(9, "h");
  w.root(h);
  Links l(w, h);
  l.set(linksOf({w.id(a), w.id(b), w.id(a)}));

  /* Only the list names a and b, and the collector keeps them. */
  test_assert(*w.lib.collect() == 0 && w.lib.get(a) && w.lib.get(b));

  const BlockHandle both[] = {h, a};
  Result<IdMap> ids = duplicateBlocks(w.lib, both);
  test_assert(ids.ok());
  const BlockId ca = ids->find(w.id(a));
  const BlockHandle ch = w.lib.find(ids->find(w.id(h)));
  test_assert(ch && !ca.isNull() && ca != w.id(a));
  Links copy(w, ch);
  /* The copy names a's copy, and b itself; the original is as it was. */
  test_assert(isIds(copy.stored(), {ca, w.id(b), ca}));
  test_assert(isIds(l.stored(), {w.id(a), w.id(b), w.id(a)}));
  /* Built once: a second read is the same payload. */
  test_assert(copy.stored().sharesPayload(copy.stored()));
  test_assert(copy.live().sharesPayload(copy.stored()));
  w.root(ch);
  test_assert(*w.lib.collect() == 0 && w.lib.get(w.lib.find(ca)));

  /* A file is written from the cells, not from the ids the bag's value still has. */
  Result<BlockPayload> p = writePayload(w.lib, ch);
  const BlockHandle back = w.lib.create(kDoc, "back", nullptr).value();
  test_assert(p.ok() && readPayload(w.lib, back, *p).ok());
  test_assert(isIds(Links(w, back).stored(), {ca, w.id(b), ca}));
}

static void test_files()
{
  IoWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b"), c = w.doc(3, "c");
  const BlockHandle h = w.doc(9, "h");
  for (BlockHandle x : {a, b, c, h}) {
    w.root(x);
  }
  Links l(w, h);
  l.set(linksOf({w.id(a), BlockId(), w.id(b), w.id(c)}));
  const Bytes whole = w.save();
  {
    IoWorld back;
    test_assert(back.load(whole).ok());
    Links m(back, back.lib.find(w.id(h)));
    test_assert(isIds(m.stored(), {w.id(a), BlockId(), w.id(b), w.id(c)}));
    test_assert(m.d->bagRefs.cellCount("links") == 3 && m.d->unread.size() == 0);
    test_assert(back.lib.usersOf(back.lib.find(w.id(b))).size() == 1);
  }

  /* Saved while b is deleted: its row is null, and the item comes back absent. */
  test_assert(w.lib.markDeleted(b).ok());
  const Bytes holed = w.save();
  test_assert(w.lib.restoreFromHistory(b).ok());
  {
    IoWorld back;
    test_assert(back.load(holed).ok());
    Links m(back, back.lib.find(w.id(h)));
    test_assert(isIds(m.stored(), {w.id(a), BlockId(), BlockId(), w.id(c)}));
    test_assert(m.d->bagRefs.cellCount("links") == 2 && m.d->unread.size() == 0);
  }

  /* A build without the def keeps the entry whole, rows and all, and writes it back;
   * a build with the def then reads every link where it was. */
  Bytes viaOld;
  {
    IoWorld old;
    old.docs.bagHasExtra = false;
    test_assert(old.load(holed).ok());
    const Doc *d = old.data(old.lib.find(w.id(h)));
    test_assert(d->unread.size() == 1 && d->unread[0].value.isUndefined());
    test_assert(d->unread[0].unknownTag == uint8_t(ValueTag::List) &&
                d->unread[0].refs.size() == 3 && d->unread[0].refs[1].isNull());
    test_assert(old.lib.usersOf(old.lib.find(w.id(c))).size() == 1);
    viaOld = old.save();
  }
  {
    IoWorld back;
    test_assert(back.load(viaOld).ok());
    Links m(back, back.lib.find(w.id(h)));
    test_assert(isIds(m.stored(), {w.id(a), BlockId(), BlockId(), w.id(c)}));
    test_assert(m.d->unread.size() == 0);
  }
}

static void test_entries()
{
  IoWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  const BlockHandle h = w.doc(9, "h");
  Doc *d = w.data(h);

  /* An entry without a def: a list of pointers needs a ref for each, in order. */
  BlockEntry e;
  e.name = "loose";
  e.value = linksOf({w.id(a), BlockId(), w.id(b)});
  for (BlockHandle to : {a, b}) {
    RefCell cell(RefKind::OptStrong);
    cell.target = w.id(to);
    e.refs.append(cell);
  }
  d->entries.append(e);
  w.lib.noteRefsChanged();
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());

  /* entries() hands it out whole, as it does an unknown one, and it writes back the same. */
  const BlockHandle back = w.lib.create(kDoc, "back", nullptr).value();
  test_assert(readPayload(w.lib, back, *p).ok());
  const Doc *r = w.data(back);
  test_assert(r->entries.size() == 1 && r->entries[0].value.isUndefined());
  test_assert(r->entries[0].unknownTag == uint8_t(ValueTag::List) &&
              r->entries[0].refs.size() == 2 && r->entries[0].raw.size() > 0);
  Result<BlockPayload> again = writePayload(w.lib, back);
  test_assert(again.ok() && samePayload(*p, *again));

  /* One ref too few is the writer's to refuse. */
  d->entries[0].refs.remove_at(1);
  Result<BlockPayload> few = writePayload(w.lib, h);
  test_assert(!few.ok() && few.status().code() == StatusCode::Internal &&
              hasMsg(few.status(), "has no ref for it"));
  d->entries.clear();
  w.lib.noteRefsChanged();

  /* A list with an absent item and no pointer is written as it always was: tag 0. */
  Vector<PropValue> plain;
  plain.append(PropValue());
  plain.append(PropValue::ofFloat(1));
  BlockWriter out(w.lib);
  out.entry(entryOf("x", PropValue::ofList(std::move(plain))));
  Result<BlockPayload> bytes = PayloadAccess::take(out, 1);
  const uint8_t body[] = {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0xf0, 0x3f};
  test_assert(bytes.ok() && size_t(bytes->bytes.size()) > sizeof(body));
  test_assert(bytes.ok() && memcmp(bytes->bytes.data() + bytes->bytes.size() - sizeof(body),
                                   body,
                                   sizeof(body)) == 0);
}

/* The body of a kept-whole `links` entry of [a, b]: what a newer build's entry is made
 * from here. */
static BlockEntry wholeLinks(IoWorld &w, BlockId a, BlockId b)
{
  BlockEntry e;
  e.name = "links";
  e.value = linksOf({a, b});
  for (const BlockId &id : {a, b}) {
    RefCell cell(RefKind::OptStrong);
    cell.target = id;
    e.refs.append(cell);
  }
  BlockWriter out(w.lib);
  out.entry(e);
  Result<BlockPayload> p = PayloadAccess::take(out, 1);
  test_assert(p.ok());
  BlockReader in(w.lib, *p);
  Vector<BlockEntry> read;
  in.entries(read);
  test_assert(in.finished().ok() && read.size() == 1 && read[0].raw.size() > 0);
  return read[0];
}

static void test_odd_rows()
{
  IoWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  const auto load = [&](const BlockEntry &e, const char *name) {
    const BlockHandle h = w.doc(uint64_t(20 + w.lib.size()), name);
    Doc *d = w.data(h);
    d->unread.append(e);
    w.lib.noteRefsChanged();
    Result<BlockPayload> p = writePayload(w.lib, h);
    test_assert(p.ok());
    const BlockHandle back = w.lib.create(kDoc, name, nullptr).value();
    test_assert(readPayload(w.lib, back, *p).ok());
    return w.data(back);
  };
  const BlockEntry good = wholeLinks(w, w.id(a), w.id(b));
  /* As written, a bag with the def takes it. */
  const Doc *taken = load(good, "good");
  test_assert(taken->unread.size() == 0 && taken->bagRefs.cellCount("links") == 2);

  /* The second pointer's index is 1: the 4 bytes after the second (16, Block). */
  BlockEntry swapped = good;
  int at = -1, found = 0;
  for (int i = 0; i + 1 < int(swapped.raw.size()); i++) {
    if (swapped.raw[i] == uint8_t(ValueTag::PointerPart) && swapped.raw[i + 1] == 1) {
      at = ++found == 2 ? i + 2 : at;
    }
  }
  test_assert(found == 2 && at > 0 && swapped.raw[at] == 1);
  swapped.raw[at] = 0; /* both read ref 0 */
  const Doc *odd = load(swapped, "swapped");
  test_assert(odd->unread.size() == 1 && odd->unread[0].unknownTag == uint8_t(ValueTag::List) &&
              odd->bagRefs.cellCount("links") == 0 && odd->unread[0].refs.size() == 2);

  /* One ref more than the body reads. */
  BlockEntry extra = good;
  extra.refs.append(extra.refs[0]);
  const Doc *more = load(extra, "extra");
  test_assert(more->unread.size() == 1 && more->unread[0].refs.size() == 3 &&
              more->bagRefs.cellCount("links") == 0);
}

static void test_behind_and_defaults()
{
  IoWorld w;
  const BlockHandle a = w.doc(1, "a");
  Links l(w, w.doc(9, "h"));
  /* Set without the BagRefs: no cells, and the writer says so. */
  test_assert(l.d->bag.setAt(l.at, linksOf({w.id(a)})).ok());
  test_assert(!l.d->bagRefs.inStep(l.d->bag, l.at) && isIds(l.stored(), {w.id(a)}));
  Result<BlockPayload> p = writePayload(w.lib, l.h);
  test_assert(!p.ok() && p.status().code() == StatusCode::Internal &&
              hasMsg(p.status(), "set without it"));
  l.set(linksOf({w.id(a)}));
  test_assert(writePayload(w.lib, l.h).ok());
  /* The same with cells, but too few: both views are the bag's own value. */
  test_assert(l.d->bag.setAt(l.at, linksOf({w.id(a), w.id(a)})).ok());
  test_assert(!l.d->bagRefs.inStep(l.d->bag, l.at) && l.d->bagRefs.cellCount("links") == 1);
  test_assert(isIds(l.stored(), {w.id(a), w.id(a)}) && isIds(l.live(), {w.id(a), w.id(a)}));
  test_assert(writePayload(w.lib, l.h).status().code() == StatusCode::Internal);
  l.set(linksOf({w.id(a), w.id(a)}));
  test_assert(l.d->bagRefs.inStep(l.d->bag, l.at) && writePayload(w.lib, l.h).ok());

  const PropertyDef item =
      PropertyDef::pointerProp("link", StructId::of("acme.Mesh")).access(PropAccess::Optional);
  test_assert(PropertyDef::listProp("links", item).validate().ok());
  const Status bad =
      PropertyDef::listProp("links", item).defaultValue(linksOf({w.id(a)})).validate();
  test_assert(!bad.ok() && hasMsg(bad, "holds a pointer"));
}

int main()
{
  test_walks();
  test_views();
  test_structs();
  test_duplicate_and_collect();
  test_files();
  test_entries();
  test_odd_rows();
  test_behind_and_defaults();
  return test_end();
}
