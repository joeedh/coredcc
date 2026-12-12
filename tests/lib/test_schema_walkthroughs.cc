/* The walkthroughs of docs/schemas.md, "Walkthroughs", one test each: a provider moving
 * from bag() to fields(), adding a field, renaming one without and with migrators,
 * changing a field's type, splitting a field with a migrator, and a host listing a
 * placeholder's fields with readFields and fieldDefs joined by position. Each saves a file
 * with one build of test.Fld and loads it into the next. */
#include "coredcc/lib/read_fields.h"

#include "migrate_fixture.h"

#include <string>

test_init;

using namespace migrate_test;

namespace {

Vector<PropertyDef> defsOf(std::initializer_list<PropertyDef> defs)
{
  Vector<PropertyDef> out;
  for (const PropertyDef &d : defs) {
    out.append(d);
  }
  return out;
}

/* A version-`version` world of `defs` with one root block `lamp`, `set` applied. */
struct Saved {
  Bytes file;
  BlockId id;
};
Saved saveOne(Vector<PropertyDef> defs,
              uint32_t version,
              std::initializer_list<std::pair<const char *, PropValue>> set,
              Shape write = Shape::Fields)
{
  FldWorld w(std::move(defs), version);
  w.fld.write = write;
  const BlockHandle h = w.make("lamp");
  w.root(h);
  for (const auto &[name, value] : set) {
    w.set(h, name, value);
  }
  return Saved{w.save(), w.id(h)};
}

/* 1. A provider moves from bag() to fields(): version 1 wrote named entries, version 2
 * reads them with in.fields and writes fields of a schema. */
void test_bag_to_fields()
{
  const Saved v1 = saveOne(defsOf({PropertyDef::floatProp("size")}), 1,
                           {{"size", PropValue::ofFloat(0.5)}}, Shape::Entries);
  std::unique_ptr<FldWorld> w = loadInto(v1.file, defsOf({PropertyDef::floatProp("size")}), 2, nullptr);
  const BlockHandle h = w->lib.find(v1.id);
  test_assert(h && w->get(h, "size") == PropValue::ofFloat(0.5) && w->f(h).unread.empty());
  Result<BlockPayload> p = writePayload(w->lib, h);
  test_assert(p.ok() && p->schema && p->version == 2); /* fields now */
}

/* 2. Adding a field: a file without it reads it at its default, and nothing else moves. */
void test_adding_a_field()
{
  const Saved v1 = saveOne(defsOf({PropertyDef::floatProp("size")}), 1, {{"size", PropValue::ofFloat(0.5)}});
  std::unique_ptr<FldWorld> w = loadInto(
      v1.file, defsOf({PropertyDef::floatProp("size"), PropertyDef::intProp("count")}), 2, nullptr);
  const BlockHandle h = w->lib.find(v1.id);
  test_assert(h && w->get(h, "size") == PropValue::ofFloat(0.5) && !w->isSet(h, "count"));
  test_assert(w->f(h).unread.empty());
}

/* 3. Renaming a field in a type without migrators: formerly(). */
void test_rename_without_migrators()
{
  const Saved v1 = saveOne(defsOf({PropertyDef::floatProp("rough")}), 1, {{"rough", PropValue::ofFloat(0.25)}});
  std::unique_ptr<FldWorld> w =
      loadInto(v1.file, defsOf({PropertyDef::floatProp("roughness")}), 2, [](FldWorld &x) {
        x.fld.layout.formerly("roughness", "rough");
        test_assert(x.fld.layout.status().ok());
      });
  const BlockHandle h = w->lib.find(v1.id);
  test_assert(h && w->get(h, "roughness") == PropValue::ofFloat(0.25) && w->f(h).unread.empty());
}

/* 4. The same rename in a type that has migrators: a migrator at the version that renamed
 * it. formerly() as well would fail the read (FailedPrecondition). */
void test_rename_with_migrators()
{
  const Saved v1 = saveOne(defsOf({PropertyDef::floatProp("rough")}), 1, {{"rough", PropValue::ofFloat(0.25)}});
  std::unique_ptr<FldWorld> w =
      loadInto(v1.file, defsOf({PropertyDef::floatProp("roughness")}), 2, [](FldWorld &x) {
        test_assert(x.rt.ext<PayloadMigrators>()
                        .add(PayloadKind::Block, "test.Fld", 1,
                             [](PropValue &fields, const Library &) {
                               return fieldedit::renameField(fields, "rough", "roughness");
                             })
                        .ok());
      });
  const BlockHandle h = w->lib.find(v1.id);
  test_assert(h && w->get(h, "roughness") == PropValue::ofFloat(0.25) && w->f(h).unread.empty());
}

/* 5. Changing a field's type, Int to String. Without a migrator the old value isn't the
 * def's, so it stays unread and is written back; with one, it is converted. */
void test_changing_a_type()
{
  const Saved v1 = saveOne(defsOf({PropertyDef::intProp("count")}), 1, {{"count", PropValue::ofInt(3)}});
  {
    std::unique_ptr<FldWorld> w = loadInto(v1.file, defsOf({PropertyDef::stringProp("count")}), 2, nullptr);
    const BlockHandle h = w->lib.find(v1.id);
    test_assert(h && !w->isSet(h, "count") && w->f(h).unread.size() == 1);
    /* A build of version 1 gets its value back. */
    std::unique_ptr<FldWorld> back = loadInto(w->save(), defsOf({PropertyDef::intProp("count")}), 2, nullptr);
    test_assert(back->get(back->lib.find(v1.id), "count") == PropValue::ofInt(3));
  }
  std::unique_ptr<FldWorld> w =
      loadInto(v1.file, defsOf({PropertyDef::stringProp("count")}), 2, [](FldWorld &x) {
        test_assert(x.rt.ext<PayloadMigrators>()
                        .add(PayloadKind::Block, "test.Fld", 1,
                             [](PropValue &fields, const Library &) {
                               const std::optional<PropValue> c = fields.field("count");
                               const std::optional<int64_t> n = c ? c->tryInt() : std::nullopt;
                               if (!c) {
                                 return Status();
                               }
                               if (!n) { /* untrusted: check the shape */
                                 return Status::error(StatusCode::InvalidArgument, "count isn't an Int");
                               }
                               return fieldedit::setField(
                                   fields, "count", PropValue::ofString(std::to_string(*n).c_str()));
                             })
                        .ok());
      });
  const BlockHandle h = w->lib.find(v1.id);
  test_assert(h && w->get(h, "count") == PropValue::ofString("3") && w->f(h).unread.empty());
}

/* 6. Splitting a field: version 1's Vec2 `size` becomes `width` and `height`. */
void test_splitting_a_field()
{
  const Saved v1 =
      saveOne(defsOf({PropertyDef::vecProp("size", 2)}), 1, {{"size", PropValue::ofVec2(2.0, 3.0)}});
  std::unique_ptr<FldWorld> w = loadInto(
      v1.file, defsOf({PropertyDef::floatProp("width"), PropertyDef::floatProp("height")}), 2, [](FldWorld &x) {
        test_assert(x.rt.ext<PayloadMigrators>()
                        .add(PayloadKind::Block, "test.Fld", 1,
                             [](PropValue &fields, const Library &) {
                               const std::optional<PropValue> s = fields.field("size");
                               if (!s) {
                                 return Status();
                               }
                               if (s->type() != PropValue::Type::Vec2) {
                                 return Status::error(StatusCode::InvalidArgument, "size isn't a Vec2");
                               }
                               CDCC_TRY(fieldedit::setField(fields, "width", PropValue::ofFloat(s->component(0))));
                               CDCC_TRY(fieldedit::setField(fields, "height", PropValue::ofFloat(s->component(1))));
                               return fieldedit::removeField(fields, "size");
                             })
                        .ok());
      });
  const BlockHandle h = w->lib.find(v1.id);
  test_assert(h && w->get(h, "width") == PropValue::ofFloat(2.0) &&
              w->get(h, "height") == PropValue::ofFloat(3.0) && w->f(h).unread.empty());
}

/* 7. A host without the type lists its placeholders' fields: fieldDefs and readFields'
 * byField, joined by position. */
void test_listing_a_placeholder()
{
  const Saved v1 = saveOne(defsOf({PropertyDef::floatProp("size"), PropertyDef::stringProp("label")}), 1,
                           {{"label", PropValue::ofString("lamp")}});
  IoWorld w;
  LoadReport report;
  test_assert(w.load(v1.file, &report).ok());
  std::string listed;
  w.lib.forEach([&](BlockHandle h, const Datablock &b) {
    if (b.state() != BlockState::Placeholder || b.placeholderReason() != PlaceholderReason::MissingType) {
      return;
    }
    Result<Vector<FieldDefInfo>> defs = fieldDefs(w.lib, h);
    Result<FieldValues> values = readFields(w.lib, h);
    if (!defs.ok() || !values.ok()) {
      return; /* named entries, or no payload: nothing to list */
    }
    for (int i = 0; i < int(defs->size()); i++) {
      const FieldDefInfo &d = (*defs)[i];
      const FieldValues::Field &v = values->byField[i];
      listed += std::string(d.name.c_str()) + ":" + (d.def ? propKindName(d.def->kind()) : "?") + "=" +
                (v.value.isUndefined() ? "unset" : v.value.toString()) + ";";
    }
  });
  if (listed != "size:Float=unset;label:String=\"lamp\";") {
    fprintf(stderr, "listed: %s\n", listed.c_str());
  }
  test_assert(listed == "size:Float=unset;label:String=\"lamp\";");
}

/* Going back from fields() to bag(): a field kept unread (here a newer build's `extra`)
 * that a provider copies into bag()'s entries is written as an entry of tag 0xFF. fields()
 * reads it as the kept field again, so it is written as a field once more, and a def of its
 * name, the newer build's own, takes it. */
void test_back_to_bag()
{
  const Saved newer = saveOne(defsOf({PropertyDef::floatProp("size"), PropertyDef::intProp("extra")}), 2,
                              {{"extra", PropValue::ofInt(5)}});
  std::unique_ptr<FldWorld> w = loadInto(newer.file, defsOf({PropertyDef::floatProp("size")}), 2, nullptr);
  BlockHandle h = w->lib.find(newer.id);
  test_assert(h && w->f(h).unread.size() == 1 && w->f(h).unread[0].unknownTag == kKeptFieldTag);
  const Bytes asFields = w->save();
  w->fld.write = Shape::Entries;
  const Bytes asEntries = w->save();
  test_assert(!sameBytes(asEntries, asFields));

  std::unique_ptr<FldWorld> again = loadInto(asEntries, defsOf({PropertyDef::floatProp("size")}), 2, nullptr);
  h = again->lib.find(newer.id);
  test_assert(h && again->f(h).unread.size() == 1);
  const BlockEntry &kept = again->f(h).unread[0];
  test_assert(kept.unknownTag == kKeptFieldTag && kept.value == PropValue::ofBool(true)); /* a kept field */
  test_assert(sameBytes(again->save(), asFields)); /* written as the field it was */
  again->fld.write = Shape::Entries;
  test_assert(sameBytes(again->save(), asEntries));

  std::unique_ptr<FldWorld> newest = loadInto(
      asEntries, defsOf({PropertyDef::floatProp("size"), PropertyDef::intProp("extra")}), 2, nullptr);
  h = newest->lib.find(newer.id);
  test_assert(h && newest->isSet(h, "extra") && newest->f(h).unread.size() == 0);
  test_assert(newest->get(h, "extra") == PropValue::ofInt(5));
}

} // namespace

int main()
{
  test_bag_to_fields();
  test_adding_a_field();
  test_rename_without_migrators();
  test_rename_with_migrators();
  test_changing_a_type();
  test_splitting_a_field();
  test_listing_a_placeholder();
  test_back_to_bag();
  return test_end();
}
