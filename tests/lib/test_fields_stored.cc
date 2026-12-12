/* What a provider takes as it is stored: FieldView::takesStored, and the plain values it
 * keeps beside a read's unread fields, UnreadFields::withPlain. */
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/lib/read_fields.h"

#include "fields_fixture.h"

#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

test_init;

using namespace fields_test;

namespace {

/* One value per def, given back as it was set. It keeps FieldView's takesStored. */
class ValuesView : public FieldView {
public:
  explicit ValuesView(int n)
  {
    values.resize(size_t(n));
  }
  Vector<PropValue> values;
  int sets = 0;
  int count() const override
  {
    return int(values.size());
  }
  bool isSet(int i) const override
  {
    return !values[i].isUndefined();
  }
  PropValue stored(int i) const override
  {
    return values[i];
  }
  std::span<const RefCell> cells(int) const override
  {
    return {};
  }
  bool set(int i, const PropValue &v) override
  {
    sets++;
    values[i] = v;
    return true;
  }
  void unset(int i) override
  {
    values[i] = PropValue();
  }
};

/* The same, taking every field as stored. */
class StoredView final : public ValuesView {
public:
  using ValuesView::ValuesView;
  bool takesStored(int) const override
  {
    return true;
  }
};

Vector<PropertyDef> rangedDefs()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("x").range(0.0, 1.0));
  d.append(PropertyDef::vecProp("v", 3).range(0.0, 1.0));
  d.append(PropertyDef::enumProp("mode").item("A", 1).item("B", 2));
  return d;
}

uint64_t bitsOf(double d)
{
  uint64_t u = 0;
  memcpy(&u, &d, sizeof(u));
  return u;
}

BlockPayload written(FldWorld &w, const FieldLayout &layout, const ValuesView &view)
{
  BlockWriter writer(w.lib);
  writer.fields(layout, view);
  Result<BlockPayload> p = detail::PayloadAccess::take(writer, 2);
  test_assert(p.ok());
  return p.ok() ? *p : BlockPayload();
}

} // namespace

/* NaN with a payload, a value below the range, a vector past it: written as they are, and
 * read back bit for bit by a view that takes them as stored. A view that doesn't gets the
 * def's answer: refused, so unread. */
static void test_takes_stored()
{
  FldWorld w;
  const FieldLayout layout = layoutOf(w.rt, rangedDefs());
  const double nan = std::bit_cast<double>(uint64_t(0x7ff8000000001234ull));
  ValuesView out(3);
  out.values[0] = PropValue::ofFloat(nan);
  out.values[1] = PropValue::ofVec3(-1.0, std::numeric_limits<double>::infinity(), -0.0);
  out.values[2] = PropValue::ofEnum(2);
  const BlockPayload p = written(w, layout, out);
  {
    BlockReader reader(w.lib, p);
    StoredView in(3);
    UnreadFields unread;
    reader.fields(layout, in, unread);
    test_assert(reader.finished().ok() && unread.empty() && in.sets == 3);
    test_assert(in.values[0].type() == PropValue::Type::Float &&
                bitsOf(in.values[0].asFloat()) == bitsOf(nan));
    test_assert(in.values[1].type() == PropValue::Type::Vec3 && in.values[1].component(0) == -1.0 &&
                std::isinf(in.values[1].component(1)) &&
                bitsOf(in.values[1].component(2)) == bitsOf(-0.0));
    test_assert(in.values[2] == PropValue::ofEnum(2)); /* matched by key */
  }
  {
    BlockReader reader(w.lib, p);
    ValuesView in(3);
    UnreadFields unread;
    reader.fields(layout, in, unread);
    test_assert(reader.finished().ok() && unread.size() == 2 && in.sets == 1);
    test_assert(in.values[0].isUndefined() && in.values[1].isUndefined());
  }
  /* An Enum key this def has no item for comes as its key. */
  Vector<PropertyDef> other = rangedDefs();
  other[2] = PropertyDef::enumProp("mode").item("A", 1).item("C", 3);
  const FieldLayout renamed = layoutOf(w.rt, std::move(other));
  BlockReader reader(w.lib, p);
  StoredView in(3);
  UnreadFields unread;
  reader.fields(renamed, in, unread);
  test_assert(reader.finished().ok() && in.values[2] == PropValue::ofString("B"));
}

/* Plain values beside a read's unread fields: written as fields typed from their values,
 * read back as fields without a def, and kept in order after the copy's own. */
static void test_with_plain()
{
  FldWorld w;
  const BlockHandle h = w.make("h");
  w.root(h);
  Vector<BlockEntry> plain;
  BlockEntry a;
  a.name = "loose";
  a.value = PropValue::ofFloat(2.5);
  plain.append(a);
  BlockEntry b;
  b.name = "vec";
  b.value = PropValue::ofVec3(1, 2, 3);
  plain.append(b);
  Result<UnreadFields> made = w.f(h).unread.withPlain({plain.data(), size_t(plain.size())});
  test_assert(made.ok() && made->size() == 2 && w.f(h).unread.empty());
  w.f(h).unread = *made;
  Result<UnreadFields> again = w.f(h).unread.withPlain({plain.data(), 1});
  test_assert(again.ok() && again->size() == 3 &&
              strcmp((*again)[2].name.c_str(), "loose") == 0 &&
              strcmp((*again)[1].name.c_str(), "vec") == 0);

  BlockPayload saved;
  Result<BlockHandle> back = w.through(h, "back", &saved);
  test_assert(back.ok());
  const UnreadFields &kept = w.f(*back).unread;
  test_assert(kept.size() == 2 && kept[0].unknownTag == kKeptFieldTag &&
              strcmp(kept[0].name.c_str(), "loose") == 0);
  Result<FieldValues> values = readPayloadFields(w.lib, saved);
  test_assert(values.ok());
  test_assert(values->fields.field("loose") == PropValue::ofFloat(2.5));
  test_assert(values->fields.field("vec") == PropValue::ofVec3(1, 2, 3));
  Result<Vector<FieldDefInfo>> defs = payloadFieldDefs(w.lib, saved);
  test_assert(defs.ok() && !(*defs)[0].def && (*defs)[0].why.code() == StatusCode::NotFound);

  /* What only lib/ makes is refused, and so is an entry without a name. */
  BlockEntry tagged = a;
  tagged.unknownTag = kKeptFieldTag;
  test_assert(w.f(h).unread.withPlain({&tagged, 1}).status().code() ==
              StatusCode::InvalidArgument);
  tagged.unknownTag = 200;
  test_assert(w.f(h).unread.withPlain({&tagged, 1}).status().code() ==
              StatusCode::InvalidArgument);
  BlockEntry nameless;
  nameless.value = PropValue::ofInt(1);
  test_assert(w.f(h).unread.withPlain({&nameless, 1}).status().code() ==
              StatusCode::InvalidArgument);
}

int main()
{
  test_takes_stored();
  test_with_plain();
  return test_end();
}
