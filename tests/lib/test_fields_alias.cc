/* Former names of fields (plan A5 §4.6, level 2, stage F3): a field or named entry stored
 * under a def's former name goes to that def, from both payload shapes and into both
 * targets; a file that holds a name and its former name follows §4.5's rule for a name
 * twice; a field renamed twice; what FieldLayout::formerly refuses; and a pointer set to
 * null after an earlier field of its name leaves the def not set. */
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/payload_access.h"

#include "fields_fixture.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <vector>

test_init;

using namespace fields_test;

namespace {

const Shape kWrites[] = {Shape::Fields, Shape::Entries, Shape::View};
const Shape kReads[] = {Shape::Fields, Shape::View};

/* A world with `writeDefs` and a block of them, set by `fill`. */
struct Pair {
  FldWorld w;
  BlockHandle a, h;
  explicit Pair(Vector<PropertyDef> writeDefs) : w(std::move(writeDefs))
  {
    a = w.doc(1, "a");
    h = w.make("h");
  }
  /* h's payload in `shape`, read into a new block under `layout`. */
  BlockHandle readAs(Shape write, Shape read, const FieldLayout &layout)
  {
    w.fld.write = write;
    Result<BlockPayload> p = writePayload(w.lib, h);
    test_assert(p.ok());
    w.fld.layout = layout;
    w.fld.read = read;
    Result<BlockHandle> t = w.lib.create(kFld, "t", nullptr);
    test_assert(t.ok());
    const Status s = readPayload(w.lib, *t, *p);
    if (!s.ok()) {
      fprintf(stderr, "read: %s\n", s.message());
    }
    test_assert(s.ok());
    return *t;
  }
};

bool hasField(const PayloadSchema &s, const char *name)
{
  for (int i = 0; i < s.type().fieldCount(); i++) {
    if (s.type().field(i).name() == name) {
      return true;
    }
  }
  return false;
}

Vector<PropertyDef> oldDefs()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("rough"));
  d.append(PropertyDef::stringProp("label"));
  d.append(optPointer("tgt"));
  return d;
}

FieldLayout newLayout(const Runtime &rt)
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("roughness"));
  d.append(PropertyDef::stringProp("label"));
  d.append(optPointer("target"));
  FieldLayout l = layoutOf(rt, std::move(d));
  l.formerly("roughness", "rough").formerly("target", "tgt");
  test_assert(l.status().ok() && l.aliases().size() == 2);
  return l;
}

} // namespace

/* Every shape written under the old names reads into the new ones; the pointer keeps its
 * block, and a save writes the current names only. */
static void test_alias_each_shape()
{
  for (const Shape write : kWrites) {
    for (const Shape read : kReads) {
      Pair x(oldDefs());
      x.w.set(x.h, "rough", PropValue::ofFloat(0.25));
      x.w.set(x.h, "label", PropValue::ofString("lamp"));
      x.w.set(x.h, "tgt", pointerTo(x.w.id(x.a)));
      const FieldLayout l = newLayout(x.w.rt);
      const BlockHandle t = x.readAs(write, read, l);
      test_assert(x.w.get(t, "roughness") == PropValue::ofFloat(0.25));
      test_assert(x.w.get(t, "label") == PropValue::ofString("lamp"));
      test_assert(x.w.get(t, "target") == pointerTo(x.w.id(x.a)));
      test_assert(x.w.f(t).unread.size() == 0);
      test_assert(x.w.lib.usersOf(x.a).size() == 2);
      x.w.fld.write = Shape::Fields;
      Result<BlockPayload> q = writePayload(x.w.lib, t);
      test_assert(q.ok() && q->schema && q->schema->type().fieldCount() == 3);
      test_assert(hasField(*q->schema, "roughness") && hasField(*q->schema, "target"));
      test_assert(!hasField(*q->schema, "rough") && !hasField(*q->schema, "tgt"));
      test_assert(q->schema == l.schema());
    }
  }
}

/* A file that holds a name and its former name: each is tried in the file's order, the
 * last the def takes stands, and one it can't take stays unread and is written back. */
static void test_both_names()
{
  const auto defsOf = [](bool currentFirst, bool roughIsText) {
    Vector<PropertyDef> d;
    const PropertyDef rough =
        roughIsText ? PropertyDef::stringProp("rough") : PropertyDef::floatProp("rough");
    if (currentFirst) {
      d.append(PropertyDef::floatProp("roughness"));
    }
    d.append(rough);
    if (!currentFirst) {
      d.append(PropertyDef::floatProp("roughness"));
    }
    return d;
  };
  for (const Shape write : {Shape::Fields, Shape::Entries}) {
    for (const Shape read : kReads) {
      for (const bool currentFirst : {false, true}) {
        Pair x(defsOf(currentFirst, false));
        x.w.set(x.h, "rough", PropValue::ofFloat(1));
        x.w.set(x.h, "roughness", PropValue::ofFloat(2));
        const BlockHandle t = x.readAs(write, read, newLayout(x.w.rt));
        test_assert(x.w.get(t, "roughness") == PropValue::ofFloat(currentFirst ? 1 : 2));
        test_assert(x.w.f(t).unread.size() == 0);
      }
      /* The former name holds what the def can't take: unread, and written back. */
      Pair x(defsOf(false, true));
      x.w.set(x.h, "rough", PropValue::ofString("very"));
      x.w.set(x.h, "roughness", PropValue::ofFloat(2));
      const FieldLayout l = newLayout(x.w.rt);
      const BlockHandle t = x.readAs(write, read, l);
      test_assert(x.w.get(t, "roughness") == PropValue::ofFloat(2));
      test_assert(x.w.f(t).unread.size() == 1 &&
                  strcmp(x.w.f(t).unread[0].name.c_str(), "rough") == 0);
      x.w.fld.write = Shape::Fields;
      Result<BlockPayload> q = writePayload(x.w.lib, t);
      test_assert(q.ok() && hasField(*q->schema, "rough") &&
                  hasField(*q->schema, "roughness"));
      Result<BlockHandle> again = x.w.lib.create(kFld, "again", nullptr);
      test_assert(again.ok() && readPayload(x.w.lib, *again, *q).ok());
      test_assert(x.w.get(*again, "roughness") == PropValue::ofFloat(2));
      test_assert(x.w.f(*again).unread.size() == 1);
    }
  }
}

/* A field renamed twice, a to b to c: files of either former name, and of both. */
static void test_renamed_twice()
{
  const auto layoutC = [](const Runtime &rt) {
    Vector<PropertyDef> d;
    d.append(PropertyDef::intProp("c"));
    FieldLayout l = layoutOf(rt, std::move(d));
    l.formerly("c", "b").formerly("c", "a");
    test_assert(l.status().ok());
    return l;
  };
  for (const Shape write : kWrites) {
    for (const char *name : {"a", "b"}) {
      Vector<PropertyDef> d;
      d.append(PropertyDef::intProp(name));
      Pair x(std::move(d));
      x.w.set(x.h, name, PropValue::ofInt(name[0]));
      const BlockHandle t = x.readAs(write, Shape::Fields, layoutC(x.w.rt));
      test_assert(x.w.get(t, "c") == PropValue::ofInt(name[0]));
    }
    Vector<PropertyDef> both;
    both.append(PropertyDef::intProp("b"));
    both.append(PropertyDef::intProp("a"));
    Pair x(std::move(both));
    x.w.set(x.h, "a", PropValue::ofInt(1));
    x.w.set(x.h, "b", PropValue::ofInt(2));
    const BlockHandle t = x.readAs(write, Shape::View, layoutC(x.w.rt));
    test_assert(x.w.get(t, "c") == PropValue::ofInt(1) && x.w.f(t).unread.size() == 0);
  }
}

/* What formerly refuses, and that a layout holding a refusal can't read or write. */
static void test_refused()
{
  FldWorld w;
  const auto refused = [&](const char *field, std::string_view old, const char *why) {
    FieldLayout l = layoutOf(w.rt, everyKind());
    l.formerly("size", "scale");
    l.formerly(field, old);
    l.formerly("count", "number"); /* a later good one is kept; the first refusal stays */
    const bool ok = l.status().code() == StatusCode::InvalidArgument &&
                    hasMsg(l.status(), why) && l.aliases().size() == 2 &&
                    l.takerOf("scale") == l.indexOf("size") &&
                    l.takerOf("number") == l.indexOf("count");
    if (!ok) {
      fprintf(stderr,
              "formerly(%s, %.*s): %s\n",
              field,
              int(old.size()),
              old.data(),
              l.status().message());
    }
    return ok;
  };
  test_assert(refused("nothing", "old", "no def has that name"));
  test_assert(refused("size", "", "empty"));
  test_assert(refused("size", std::string_view("a\0b", 3), "NUL"));
  /* An alias that is another def's current name would take that def's own field. */
  test_assert(refused("size", "count", "a def has that name"));
  test_assert(refused("size", "size", "a def has that name"));
  test_assert(refused("count", "scale", "already a former name"));

  /* fields() with such a layout fails, both ways. */
  FieldLayout bad = layoutOf(w.rt, everyKind());
  bad.formerly("size", "label");
  const BlockHandle h = w.make("h");
  Result<BlockPayload> good = writePayload(w.lib, h);
  test_assert(good.ok());
  w.fld.layout = bad;
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.status().code() == StatusCode::Internal &&
              hasMsg(p.status(), "formerly"));
  Result<BlockHandle> t = w.lib.create(kFld, "t", nullptr);
  test_assert(t.ok());
  const Status s = readPayload(w.lib, *t, *good);
  test_assert(s.code() == StatusCode::Internal && hasMsg(s, "formerly"));
  w.fld.layout = layoutOf(w.rt, everyKind());
}

/* The last field of a name stands, also when it is a pointer set to null: a required
 * pointer def is then not set, though an earlier field of its name (here a former name)
 * pointed at a block. And the other way round, the block. Named entries too. */
static void test_null_after_pointer()
{
  const auto readLayout = [](const Runtime &rt) {
    Vector<PropertyDef> d;
    d.append(PropertyDef::pointerProp("need", kMesh)); /* required */
    FieldLayout l = layoutOf(rt, std::move(d));
    l.formerly("need", "old");
    return l;
  };
  for (const Shape write : kWrites) {
    for (const Shape read : kReads) {
      for (const bool nullLast : {true, false}) {
        Vector<PropertyDef> d;
        d.append(optPointer(nullLast ? "old" : "need"));
        d.append(optPointer(nullLast ? "need" : "old"));
        Pair x(std::move(d));
        x.w.set(x.h, "old", pointerTo(x.w.id(x.a)));
        x.w.set(x.h, "need", pointerTo(x.w.id(x.a))); /* set, then its cell nulled */
        x.w.f(x.h).refs.cell("need").target = BlockId();
        x.w.lib.noteRefsChanged();
        test_assert(x.w.isSet(x.h, "need") && x.w.get(x.h, "need").isUndefined());
        const BlockHandle t = x.readAs(write, read, readLayout(x.w.rt));
        if (nullLast) {
          test_assert(!x.w.isSet(t, "need") && x.w.lib.usersOf(x.a).size() == 1);
        } else {
          test_assert(x.w.get(t, "need") == pointerTo(x.w.id(x.a)));
        }
        test_assert(x.w.f(t).unread.size() == 0);
      }
    }
  }
  /* A name twice among named entries, without a former name. */
  for (const Shape read : kReads) {
    FldWorld w;
    const BlockHandle a = w.doc(1, "a");
    BlockWriter out(w.lib);
    const BlockEntry twice[] = {entryOf("need", pointerTo(w.id(a))),
                                entryOf("need", PropValue())};
    out.entries(twice);
    Result<BlockPayload> p = detail::PayloadAccess::take(out, 2);
    w.fld.read = read;
    Result<BlockHandle> t = w.lib.create(kFld, "t", nullptr);
    test_assert(p.ok() && t.ok() && readPayload(w.lib, *t, *p).ok());
    test_assert(!w.isSet(*t, "need") && w.f(*t).unread.size() == 0);
  }
}

/* A load keeps the plans it matched a file's schema with, by the two schemas and the
 * layout's former names. A layout replaced mid-load by a copy of the same schema with
 * other former names (here at the same address, where the old key, the aliases' address,
 * could hit the first plan) reads by its own; so does a layout copied with the same ones.
 */
static void test_plans_by_former_names()
{
  FldWorld v(oldDefs());
  const BlockHandle h1 = v.make("h1");
  const BlockHandle h2 = v.make("h2");
  const BlockHandle h3 = v.make("h3");
  for (const BlockHandle h : {h1, h2, h3}) {
    v.root(h);
    v.set(h, "rough", PropValue::ofFloat(0.25));
    v.set(h, "label", PropValue::ofString("lamp"));
  }
  const Bytes file = v.save();

  FldWorld w(oldDefs());
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("roughness"));
  d.append(PropertyDef::stringProp("title"));
  d.append(optPointer("target"));
  const FieldLayout base = layoutOf(w.rt, std::move(d));
  FieldLayout byTitle = base; /* the same schema, other former names */
  byTitle.formerly("target", "tgt").formerly("title", "label");
  FieldLayout byRough = base;
  byRough.formerly("target", "tgt").formerly("roughness", "rough");
  w.fld.layout = byTitle;
  int reads = 0;
  w.fld.afterRead = [&](BlockReader &, Fld &) {
    reads++;
    if (reads == 1) {
      w.fld.layout = byRough; /* assigned over the first: its storage may stay */
    } else if (reads == 2) {
      const FieldLayout copy = w.fld.layout;
      w.fld.layout = copy;
    }
  };
  LoadReport report;
  test_assert(w.load(file, &report).ok() && report.issues.total == 0 && reads == 3);
  int byTitleRead = 0, byRoughRead = 0;
  for (const BlockHandle h : {h1, h2, h3}) {
    const BlockHandle t = w.lib.find(v.id(h));
    const Fld &f = w.f(t);
    const bool title = f.bag.value(f.bag.indexOf("title")) == PropValue::ofString("lamp");
    const bool rough =
        f.bag.value(f.bag.indexOf("roughness")) == PropValue::ofFloat(0.25);
    test_assert(title != rough && f.unread.size() == 1);
    byTitleRead += title;
    byRoughRead += rough;
  }
  test_assert(byTitleRead == 1 && byRoughRead == 2);
}

/* A layout of kIndexFrom defs or more finds names by its index: the same answers as a scan,
 * former names included, in a copy made before formerly() (which keeps its own) and after;
 * and two defs of one name are refused as in a small layout. */
static void test_large_layout_index()
{
  FldWorld w;
  for (const int n : {FieldLayout::kIndexFrom - 1, FieldLayout::kIndexFrom, 3000}) {
    Vector<PropertyDef> defs;
    for (int i = 0; i < n; i++) {
      defs.append(PropertyDef::intProp("f" + std::to_string(i)));
    }
    Result<FieldLayout> made = FieldLayout::make(w.rt, "test.Large", defs);
    test_assert(made.ok());
    FieldLayout l = *made;
    const FieldLayout before = l;
    l.formerly("f3", "old3");
    l.formerly("f" + std::to_string(n - 1), "oldLast");
    const FieldLayout after = l;
    bool same = true;
    for (int i = 0; i < n; i++) {
      const std::string name = "f" + std::to_string(i);
      same = same && l.indexOf(name) == i && l.takerOf(name) == i && before.takerOf(name) == i;
    }
    same = same && l.takerOf("old3") == 3 && after.takerOf("oldLast") == n - 1 &&
           l.indexOf("old3") == -1 && before.takerOf("old3") == -1 && l.takerOf("nothing") == -1 &&
           l.takerOf("") == -1;
    test_assert(same);
    defs.append(PropertyDef::floatProp("f" + std::to_string(n / 2)));
    Result<FieldLayout> twice = FieldLayout::make(w.rt, "test.Large", std::move(defs));
    test_assert(twice.status().code() == StatusCode::InvalidArgument && hasMsg(twice.status(), "two defs"));
  }
  /* A lookup doesn't grow with the layout: every name of 4,000 and of 32,000 defs looked up,
   * best of three. A scan made it about 64 times; an index about 8. */
  const auto lookups = [&](int n) {
    Vector<PropertyDef> defs;
    std::vector<std::string> names;
    for (int i = 0; i < n; i++) {
      names.push_back("f" + std::to_string(i));
      defs.append(PropertyDef::intProp(names.back()));
    }
    Result<FieldLayout> l = FieldLayout::make(w.rt, "test.Large", std::move(defs));
    test_assert(l.ok());
    double best = 1e30;
    for (int round = 0; round < 3; round++) {
      const auto from = std::chrono::steady_clock::now();
      int64_t sum = 0;
      for (const std::string &name : names) {
        sum += l->takerOf(name);
      }
      best = std::min(best, std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - from).count());
      test_assert(sum == int64_t(n) * (n - 1) / 2);
    }
    return best;
  };
  const double small = lookups(4000), large = lookups(32000);
  fprintf(stderr, "takerOf of every name: 4,000 defs %.2f ms, 32,000 %.2f ms\n", small, large);
  test_assert(large < 24 * small + 5);
}

int main()
{
  test_large_layout_index();
  test_alias_each_shape();
  test_both_names();
  test_renamed_twice();
  test_refused();
  test_null_after_pointer();
  test_plans_by_former_names();
  return test_end();
}
