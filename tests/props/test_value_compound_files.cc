/* List, Struct and Bytes values in a bag and in a file's bytes. */

#include "compound_fixture.h"

test_init;

static void test_bag_and_files()
{
  PropertyBag bag;
  test_assert(bag.add(PropertyDef::listProp("faces", PropertyDef::intProp("f"))).ok());
  test_assert(bag.add(stopDef("stop")).ok());
  test_assert(bag.add(PropertyDef::bytesProp("key")).ok());
  test_assert(
      !bag.add(PropertyDef::listProp("refs", PropertyDef::pointerProp("p", StructId{}))).ok());
  const int64_t ids[3] = {3, 7, 12};
  test_assert(bag.set("faces", PropValue::ofInts(ids)).ok());
  test_assert(bag.set("stop", stop(0.5, 1)).ok());
  const uint8_t raw[2] = {9, 8};
  test_assert(bag.set("key", PropValue::ofBytes(raw)).ok());
  test_assert(bag.value(0).listSize() == 3 && bag.value(1) == stop(0.5, 1));
  test_assert(bag.value(2).asBytes()[0] == 9);
  test_assert(hasMsg(bag.set("faces", list({PropValue::ofBool(true)})), "faces[0]"));
  test_assert(bag.value(0).listSize() == 3); /* a refused set leaves the value */
  /* A copy of the bag shares the payloads. */
  PropertyBag copy = bag;
  test_assert(copy.value(0).sharesPayload(bag.value(0)));

  /* In a file, and back. */
  Runtime rt;
  NameTable names;
  ValueCodec codec(rt, &names);
  BytesWriter out;
  writeBag(out, bag, codec);
  test_assert(out.status().ok());
  const litestl::util::Vector<uint8_t> bytes = out.take();
  PropertyBag back;
  test_assert(back.add(PropertyDef::listProp("faces", PropertyDef::intProp("f"))).ok());
  test_assert(back.add(stopDef("stop")).ok());
  test_assert(back.add(PropertyDef::bytesProp("key")).ok());
  BytesReader in({bytes.data(), size_t(bytes.size())});
  litestl::util::Vector<BagIssue> issues;
  readBag(in, back, codec, issues);
  test_assert(in.ok() && issues.size() == 0);
  for (int i = 0; i < 3; i++) {
    test_assert(back.wasSet(i) && back.value(i) == bag.value(i));
  }
}

/* A codec that counts what readers say they will allocate, and refuses past a limit. */
struct CountingCodec : ValueCodec {
  using ValueCodec::ValueCodec;
  uint64_t charged = 0;
  uint64_t limit = UINT64_MAX;
  void charge(BytesReader &in, uint64_t bytes) override
  {
    charged += bytes;
    if (charged > limit) {
      in.fail(StatusCode::OutOfRange, "over the limit");
    }
  }
};

static void test_value_bytes()
{
  Runtime rt;
  NameTable names;
  CountingCodec codec(rt, &names);
  const auto bytesOf = [&](const PropValue &v) {
    BytesWriter w;
    writeValue(w, v, codec);
    test_assert(w.status().ok());
    return w.take();
  };
  const auto golden = [&](const PropValue &v, std::initializer_list<int> want) {
    const litestl::util::Vector<uint8_t> got = bytesOf(v);
    bool same = size_t(got.size()) == want.size();
    int i = 0;
    for (const int b : want) {
      same = same && got[i++] == uint8_t(b);
    }
    if (!same) {
      fprintf(stderr, "bytes were:");
      for (const uint8_t b : got) {
        fprintf(stderr, " %d", int(b));
      }
      fprintf(stderr, "\n");
    }
    BytesReader in({got.data(), size_t(got.size())});
    const PropValue back = readValue(in, codec);
    return same && in.ok() && in.atEnd() && back == v;
  };
  /* A list: 13, a count, then each item as its tag and body. */
  test_assert(golden(list({PropValue::ofInt(5), PropValue::ofBool(true)}),
                     {13, 2, 0, 0, 0, 2, 5, 0, 0, 0, 0, 0, 0, 0, 1, 1}));
  test_assert(golden(list({}), {13, 0, 0, 0, 0}));
  /* A struct: 14, a count, then each field as a name, a tag and a body. */
  Vector<Field> f;
  f.append({ls("on"), PropValue::ofBool(true)});
  f.append({ls("l"), list({PropValue()})});
  test_assert(golden(PropValue::ofStruct(std::move(f)),
                     {14, 2, 0, 0, 0, 2, 0, 0, 0, 'o', 'n', 1, 1,
                      1,  0, 0, 0, 'l', 13, 1, 0, 0, 0, 0}));
  /* Bytes: 15, a length, the bytes. */
  const uint8_t raw[3] = {0x00, 0xff, 0x10};
  test_assert(golden(PropValue::ofBytes(raw), {15, 3, 0, 0, 0, 0, 255, 16}));
  test_assert(golden(PropValue::ofBytes({}), {15, 0, 0, 0, 0}));
  test_assert(isKnownValueTag(15) && !isKnownValueTag(16));

  /* Every shape, there and back. */
  double m[16] = {};
  m[3] = 7;
  const PropValue all = list({
      PropValue(),
      PropValue::ofFloat(0.5),
      PropValue::ofString("text"),
      PropValue::ofVec3(1, 2, 3),
      PropValue::ofComponents(PropValue::Type::Mat4, m),
      PropValue::ofQuat(0, 0, 0, 1),
      PropValue::ofEnum(3),
      PropValue::ofFlags(5),
      stop(0.5, 1),
      list({list({}), PropValue::ofBytes(raw)}),
  });
  const litestl::util::Vector<uint8_t> packed = bytesOf(all);
  BytesReader in({packed.data(), size_t(packed.size())});
  codec.charged = 0;
  test_assert(readValue(in, codec) == all && in.ok() && in.atEnd());
  /* What it said it would allocate covers the values it made. */
  test_assert(codec.charged >= 13 * sizeof(PropValue));

  /* A big list is charged before it is made, and refused past the limit. */
  litestl::util::Vector<PropValue> many;
  for (int i = 0; i < 1000; i++) {
    many.append(PropValue::ofInt(i));
  }
  const litestl::util::Vector<uint8_t> big = bytesOf(PropValue::ofList(std::move(many)));
  BytesReader bigIn({big.data(), size_t(big.size())});
  codec.charged = 0;
  codec.limit = 1000 * sizeof(PropValue) - 1;
  test_assert(readValue(bigIn, codec).isUndefined() &&
              bigIn.status().code() == StatusCode::OutOfRange);
  codec.limit = UINT64_MAX;
  /* Bytes are charged too. */
  litestl::util::Vector<uint8_t> thousand;
  thousand.resize(1000);
  const litestl::util::Vector<uint8_t> blob =
      bytesOf(PropValue::ofBytes({thousand.data(), size_t(1000)}));
  BytesReader blobIn({blob.data(), size_t(blob.size())});
  codec.charged = 0;
  codec.limit = 999;
  test_assert(readValue(blobIn, codec).isUndefined() &&
              blobIn.status().code() == StatusCode::OutOfRange);
  codec.limit = UINT64_MAX;
  /* A field's name with a NUL in it is an error, not a failed check. */
  const uint8_t nul[] = {14, 1, 0, 0, 0, 2, 0, 0, 0, 'a', 0, 0};
  BytesReader nulIn(nul);
  test_assert(readValue(nulIn, codec).isUndefined() &&
              nulIn.status().code() == StatusCode::InvalidArgument);
  /* A count the bytes can't hold is refused by the reader, whatever the budget. */
  const uint8_t lie[] = {13, 255, 255, 255, 127, 2};
  BytesReader lieIn(lie);
  test_assert(readValue(lieIn, codec).isUndefined() && !lieIn.ok());

  /* An item of an unknown tag, the top-level Pointer's among them, is Unsupported. */
  for (const uint8_t tag : {uint8_t(17), uint8_t(12), uint8_t(200)}) {
    const uint8_t unknown[] = {13, 1, 0, 0, 0, tag, 0, 0, 0, 0};
    BytesReader u(unknown);
    test_assert(readValue(u, codec).isUndefined() &&
                u.status().code() == StatusCode::Unsupported);
  }
  /* A pointer inside is written under tag 16, with a Pointer's body, and an absent item
   * beside it under tag 0 as ever. */
  StableRef r;
  r.owner = OwnerKey::ofRuntime(0x10);
  r.key.append(KeySegment::member("x"));
  Vector<Field> pf;
  pf.append({ls("p"), PropValue::ofPointer(r)});
  const PropValue held =
      list({PropValue(), PropValue::ofPointer(r), PropValue::ofStruct(std::move(pf))});
  const litestl::util::Vector<uint8_t> heldBytes = bytesOf(held);
  test_assert(heldBytes.size() > 7 && heldBytes[5] == 0 && heldBytes[6] == 16);
  BytesReader heldIn({heldBytes.data(), size_t(heldBytes.size())});
  test_assert(readValue(heldIn, codec) == held && heldIn.ok() && heldIn.atEnd());

  /* Enums and flags inside are stored as keys, where they have them. */
  Vector<PropertyDef> fields;
  fields.append(PropertyDef::enumProp("mode").item("A", 0).item("B", 1));
  fields.append(PropertyDef::listProp("flags",
                                      PropertyDef::flagsProp("f").item("X", 1).item("Y", 2)));
  fields.append(PropertyDef::intProp("n"));
  const PropertyDef def =
      PropertyDef::listProp("items", PropertyDef::structProp("s", std::move(fields)));
  Vector<Field> v;
  v.append({ls("mode"), PropValue::ofEnum(1)});
  v.append({ls("flags"), list({PropValue::ofFlags(3), PropValue::ofFlags(0)})});
  v.append({ls("n"), PropValue::ofInt(4)});
  const PropValue value = list({PropValue::ofStruct(std::move(v))});
  const PropValue stored = storedValue(def, value);
  const PropValue item = stored.listItem(0);
  test_assert(*item.field("mode") == PropValue::ofString("B"));
  test_assert(*item.field("flags") ==
              list({PropValue::ofString("X|Y"), PropValue::ofString("")}));
  test_assert(*item.field("n") == PropValue::ofInt(4));
  /* And coerce turns them back. */
  Result<PropValue> again = coerce(def, stored);
  test_assert(again.ok() && *again == value);
  /* A def without one is stored as it is, without a copy. */
  const PropertyDef plain = PropertyDef::listProp("faces", PropertyDef::intProp("f"));
  const PropValue ints = list({PropValue::ofInt(1)});
  test_assert(storedValue(plain, ints).sharesPayload(ints));
}

/* A bag outside a block: an entry with a newer build's item inside is an issue, and the
 * entries after it still load. */
static void test_bag_newer_item()
{
  Runtime rt;
  NameTable names;
  ValueCodec codec(rt, &names);
  BytesWriter out;
  out.u32(2);
  out.str("faces");
  out.u8(13);
  size_t body = out.beginSection();
  out.u32(1);
  out.u8(17);
  out.u32(0);
  out.endSection(body);
  out.str("n");
  out.u8(2);
  body = out.beginSection();
  out.i64(9);
  out.endSection(body);
  const litestl::util::Vector<uint8_t> bytes = out.take();
  PropertyBag bag;
  test_assert(bag.add(PropertyDef::listProp("faces", PropertyDef::intProp("f"))).ok());
  test_assert(bag.add(PropertyDef::intProp("n")).ok());
  BytesReader in({bytes.data(), size_t(bytes.size())});
  litestl::util::Vector<BagIssue> issues;
  readBag(in, bag, codec, issues);
  test_assert(in.ok() && issues.size() == 1);
  test_assert(strcmp(issues[0].name.c_str(), "faces") == 0 &&
              issues[0].why.code() == StatusCode::Unsupported);
  test_assert(!bag.wasSet(0) && bag.value(1) == PropValue::ofInt(9));
}

int main()
{
  test_bag_and_files();
  test_value_bytes();
  test_bag_newer_item();
  return test_end();
}
