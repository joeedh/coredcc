/* Migrators and hostile payloads (plan A5 §4.6, stage F3): versions a payload can't have,
 * a payload that states an older version than its fields are, damage through a chain, a
 * migrator that meets fields of the wrong shape, and negative handles in pointers' keys.
 */
#include "migrate_fixture.h"

test_init;

using namespace migrate_test;

/* Versions in a placeholder that a type registered later fills. 0 is older than the
 * lowest migrator, so it enters the chain there and runs both; the type's next and the
 * largest (newer) each fail that block's fill and run no migrator; a type without
 * migrators still reads version 0. And 1 on a payload whose
 * fields are version 3's: nothing can tell (a file's checksum is no secret), so the chain
 * runs on fields it wasn't written for. Here m12 finds no `rough` and m23 sets `chars`
 * from `label`, and the block reads; test_wrong_shape has migrators that refuse. */
static void test_hostile_versions()
{
  for (const uint32_t version : {0u, 4u, UINT32_MAX, 1u}) {
    FldWorld w(defsV3(), 3);
    Log log;
    addChain(w.rt, log);
    const BlockHandle h = w.make("h");
    w.set(h, "label", PropValue::ofString("abc"));
    Result<BlockPayload> p = writePayload(w.lib, h);
    test_assert(p.ok());
    p->version = version;
    PlaceholderInfo info;
    info.typeName = "test.Fld";
    info.name = "ph";
    info.payload = *p;
    const BlockId id{ClientId::of(kCoredccClient), LocalId{7, 50}};
    test_assert(w.lib.addPlaceholder(id, std::move(info)).ok());
    Result<LoadReport> r = detail::resolvePlaceholders(w.lib);
    test_assert(r.ok());
    const Datablock &b = *w.lib.get(w.lib.find(id));
    if (version <= 1) {
      test_assert(r->issues.total == 0 && b.state() == BlockState::Live &&
                  log.is({1, 2}));
      continue;
    }
    test_assert(r->issues.total == 1 && b.state() == BlockState::Placeholder &&
                log.is({}));
    test_assert(has(issueText(r->issues), "newer"));
    test_assert(b.placeholderData().version == version);
  }
  /* No migrators: version 0 reads by name, as before migrators existed. */
  FldWorld w(defsV3(), 3);
  const BlockHandle h = w.make("h");
  w.set(h, "label", PropValue::ofString("abc"));
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());
  p->version = 0;
  Result<BlockHandle> t = w.lib.create(kFld, "t", nullptr);
  test_assert(t.ok() && readPayload(w.lib, *t, *p).ok());
  test_assert(w.get(*t, "label") == PropValue::ofString("abc"));
}

/* Damaged payloads through a migrator, in each shape: cut at every byte and each bit
 * flipped, a read fails cleanly or reads, never passes its budget, and a migrator only
 * ever sees a struct value. The block has a kept field and an entry kept in a field. The
 * same damage without migration once tripped an assertion: a negative handle in a key. */
static void test_damage_migrated()
{
  for (const Shape write : {Shape::Fields, Shape::Entries}) {
    FldWorld w(everyKind(), 2);
    int runs = 0;
    test_assert(w.rt.ext<PayloadMigrators>()
                    .add(PayloadKind::Block,
                         "test.Fld",
                         1,
                         [&](PropValue &f, const Library &) {
                           runs++;
                           test_assert(f.type() == PropValue::Type::Struct);
                           return fieldedit::renameField(f, "size", "count");
                         })
                    .ok());
    const BlockHandle a = w.doc(1, "a");
    const BlockHandle h = w.make("h");
    w.set(h, "count", PropValue::ofInt(7));
    w.set(h, "label", PropValue::ofString("label"));
    w.set(h, "mode", PropValue::ofEnum(1));
    w.set(h, "kind", PropValue::ofEnum(7));
    w.set(h, "target", pointerTo(w.id(a)));
    w.set(h, "links", list({pointerTo(w.id(a)), PropValue()}));
    w.set(h, "pair", structOf({{"n", PropValue::ofInt(4)}}));
    unreadOf(w.f(h)).append(
        entryOf("mixed", list({PropValue::ofInt(1), PropValue::ofString("s")})));
    unreadOf(w.f(h)).append(entryOf("gone", pointerTo(w.id(a))));
    w.lib.noteRefsChanged();
    w.fld.write = write;
    Result<BlockPayload> good = writePayload(w.lib, h);
    test_assert(good.ok());
    good->version = 1;
    Result<BlockHandle> whole = w.lib.create(kFld, "whole", nullptr);
    test_assert(readPayload(w.lib, *whole, *good).ok() && runs == 1);
    /* The migrator renamed size, which wasn't set, so count kept its value. */
    test_assert(w.get(*whole, "count") == PropValue::ofInt(7) &&
                w.get(*whole, "kind") == PropValue::ofEnum(7) &&
                w.f(*whole).unread.size() == 2);

    const uint64_t kBudget = 1u << 20;
    uint64_t left = kBudget;
    w.fld.onDeserialize = [&left](BlockReader &in) {
      detail::PayloadAccess::setBudget(in, &left);
    };
    int n = 0;
    const auto tryRead = [&](const BlockPayload &p) {
      left = kBudget;
      Result<BlockHandle> x =
          w.lib.create(kFld, ("x" + std::to_string(n++)).c_str(), nullptr);
      test_assert(x.ok());
      const Status s = readPayload(w.lib, *x, p);
      test_assert(left <= kBudget);
      return s;
    };
    const size_t size = size_t(good->bytes.size());
    /* Version 1 is migrated; version 2 is read as it is, by the same damage. */
    for (const uint32_t version : {1u, 2u}) {
      good->version = version;
      for (size_t cut = 0; cut < size; cut++) {
        BlockPayload p = *good;
        p.bytes.resize(cut);
        test_assert(!tryRead(p).ok());
      }
      for (size_t at = 0; at < size; at++) {
        for (int bit = 0; bit < 8; bit++) {
          BlockPayload p = *good;
          p.bytes[int(at)] ^= uint8_t(1 << bit);
          tryRead(p).ignore();
        }
      }
    }
    w.fld.onDeserialize = nullptr;
    test_assert(w.valid());
  }
}

/* A migrator meets fields of the wrong shape, as an old version stated on a newer
 * payload or a forged file gives it: it returns an error, and the read fails cleanly,
 * leaving a placeholder with its payload. Through the helpers too: an empty name read
 * from the file is refused, not asserted. */
static void test_wrong_shape()
{
  for (const Shape write : {Shape::Fields, Shape::Entries}) {
    /* `rough` a String: m12 checks it. */
    Vector<PropertyDef> d;
    d.append(PropertyDef::stringProp("rough"));
    d.append(PropertyDef::stringProp("label"));
    FldWorld w(std::move(d), 2);
    w.fld.write = write;
    Log log;
    test_assert(w.rt.ext<PayloadMigrators>()
                    .add(PayloadKind::Block, "test.Fld", 1, m12(log))
                    .ok());
    const BlockHandle h = w.make("h");
    w.set(h, "rough", PropValue::ofString("very"));
    w.set(h, "label", PropValue::ofString(""));
    Result<BlockPayload> p = writePayload(w.lib, h);
    test_assert(p.ok());
    p->version = 1;
    PlaceholderInfo info;
    info.typeName = "test.Fld";
    info.name = "ph";
    info.payload = *p;
    const BlockId id{ClientId::of(kCoredccClient), LocalId{7, 50}};
    test_assert(w.lib.addPlaceholder(id, std::move(info)).ok());
    Result<LoadReport> r = detail::resolvePlaceholders(w.lib);
    test_assert(r.ok() && r->issues.total == 1 && log.is({1}));
    test_assert(has(issueText(r->issues), "rough isn't a number"));
    const Datablock &b = *w.lib.get(w.lib.find(id));
    test_assert(b.state() == BlockState::Placeholder &&
                samePayload(b.placeholderData(), *p));

    /* A migrator that renames a field to a name the file gives: the empty label. */
    FldWorld x(defsV1(), 2);
    x.fld.write = write;
    test_assert(x.rt.ext<PayloadMigrators>()
                    .add(PayloadKind::Block,
                         "test.Fld",
                         1,
                         [](PropValue &f, const Library &) {
                           const std::optional<PropValue> l = f.field("label");
                           const std::string to =
                               l && l->type() == PropValue::Type::String
                                   ? std::string(l->asString().c_str())
                                   : std::string("x");
                           return fieldedit::renameField(f, "rough", to);
                         })
                    .ok());
    const BlockHandle xh = x.make("h");
    x.set(xh, "rough", PropValue::ofFloat(1));
    x.set(xh, "label", PropValue::ofString(""));
    Result<BlockPayload> q = writePayload(x.lib, xh);
    test_assert(q.ok());
    q->version = 1;
    Result<BlockHandle> t = x.lib.create(kFld, "t", nullptr);
    test_assert(t.ok());
    const Status s = readPayload(x.lib, *t, *q);
    test_assert(s.code() == StatusCode::InvalidArgument && hasMsg(s, "empty"));
  }
}

/* A pointer's key with a negative handle, which no writer makes, in each shape, read with
 * and without a chain: the read fails as damaged, and nothing asserts. */
static void test_negative_handle()
{
  const int64_t kHandle = 0x0011223344556677;
  for (const Shape write : {Shape::Fields, Shape::Entries}) {
    for (const bool chain : {false, true}) {
      FldWorld w(everyKind(), 2);
      if (chain) {
        test_assert(w.rt.ext<PayloadMigrators>()
                        .add(PayloadKind::Block,
                             "test.Fld",
                             1,
                             [](PropValue &, const Library &) { return Status(); })
                        .ok());
      }
      w.fld.write = write;
      const BlockHandle a = w.doc(1, "a");
      const BlockHandle h = w.make("h");
      StableRef ref;
      ref.owner = OwnerKey::ofBlock(w.id(a));
      ref.key.append(KeySegment::ofHandle(kHandle));
      ref.type = kMesh;
      w.set(h, "target", PropValue::ofPointer(ref));
      Result<BlockPayload> p = writePayload(w.lib, h);
      test_assert(p.ok());
      p->version = 1;
      /* The handle's eight bytes, little-endian, made -1. */
      int found = 0;
      for (int at = 0; at + 8 <= int(p->bytes.size()); at++) {
        bool match = true;
        for (int k = 0; k < 8 && match; k++) {
          match = p->bytes[at + k] == uint8_t(uint64_t(kHandle) >> (8 * k));
        }
        if (match) {
          for (int k = 0; k < 8; k++) {
            p->bytes[at + k] = 0xFF;
          }
          found++;
        }
      }
      test_assert(found == 1);
      Result<BlockHandle> t = w.lib.create(kFld, "t", nullptr);
      test_assert(t.ok());
      const Status s = readPayload(w.lib, *t, *p);
      test_assert(!s.ok() && hasMsg(s, "negative handle"));
    }
  }
}

int main()
{
  test_hostile_versions();
  test_damage_migrated();
  test_wrong_shape();
  test_negative_handle();
  return test_end();
}
