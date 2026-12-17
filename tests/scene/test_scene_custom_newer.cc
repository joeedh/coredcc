/* Custom properties a newer build wrote (A5 plan, stage U2, §4.7, §4.9 and §5): fields this
 * build can't take as definitions are kept unread beside the ones it can, and written back
 * byte for byte; a definition's data with parts this build doesn't know survives a save; an
 * attachment of a newer version, or one that doesn't read, stays opaque, and the calls and
 * the three commands refuse it; a build from before U2 keeps the attachment opaque; a
 * Transient block's properties survive a save. */
#include "custom_io_doc.h"

#include "coredcc/base/name_table.h"
#include "coredcc/lib/duplicate.h"
#include "coredcc/lib/payload_migrators.h"
#include "coredcc/lib/read_fields.h"
#include "coredcc/props/def_data.h"
#include "coredcc/scene/commands.h"
#include "coredcc/lib/unread_access.h"

#include "litestl/binding/binding.h"

#include <cstring>
#include <vector>

test_init;

using namespace scene_test;

namespace {

/* Values and cells for a payload made by hand. */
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

BlockEntry entry(const char *name, PropValue v)
{
  BlockEntry e;
  e.name = name;
  e.value = std::move(v);
  return e;
}

/* What a newer build might write: `a`, a Float this build reads, beside a struct value, a
 * list of enums and a pointer that names no target struct (which custom properties don't
 * take; one that names it is a property since stage U3), and two fields without meta (a
 * value, and a list whose items have no one type). */
BlockPayload newerPayload(CustomIoDoc &d, BlockHandle target, double a = 2.5)
{
  Vector<PropertyDef> defs;
  Vector<PropertyDef> fields;
  fields.append(PropertyDef::intProp("n"));
  defs.append(PropertyDef::structProp("s", std::move(fields)));
  defs.append(PropertyDef::listProp("e", PropertyDef::enumProp("item").item("A", 0).item("B", 1)));
  defs.append(PropertyDef::pointerProp("p", StructId()).access(PropAccess::Optional));
  defs.append(PropertyDef::floatProp("a").range(0, 10));
  Result<FieldLayout> layout = FieldLayout::make(d.rt, kCustomPropertiesType, std::move(defs));
  must(layout.status());
  Values v;
  Vector<PropValue::Field> s;
  s.append(PropValue::Field{litestl::util::string("n"), PropValue::ofInt(4)});
  v.add(PropValue::ofStruct(std::move(s)));
  v.add(PropValue::ofList({PropValue::ofEnum(1), PropValue::ofEnum(0)}));
  RefCell cell(RefKind::OptStrong);
  cell.target = d.idOf(target);
  v.add(detail::pointerTo(*d.lib, target), {cell});
  v.add(PropValue::ofFloat(a));
  Vector<BlockEntry> unread;
  unread.append(entry("gone", PropValue::ofInt(9)));
  unread.append(entry("mixed", PropValue::ofList({PropValue::ofInt(1), text("s")})));
  BlockWriter out(*d.lib);
  UnreadFields kept;
  detail::UnreadAccess::entries(kept) = unread; /* as a newer build's read would have kept them */
  out.fields(*layout, v, kept);
  Result<BlockPayload> p = PayloadAccess::take(out, 1);
  must(p.status());
  return *p;
}

void attachOpaque(Library &lib, BlockHandle h, const BlockPayload &payload)
{
  OpaqueAttachment o;
  o.typeName = kCustomPropertiesType;
  o.payload = payload;
  must(lib.attachOpaque(h, o));
}

bool samePayload(const BlockPayload &a, const BlockPayload &b)
{
  bool same = a.version == b.version && a.bytes.size() == b.bytes.size() &&
              memcmp(a.bytes.data(), b.bytes.data(), size_t(a.bytes.size())) == 0 &&
              sameSchema(a.schema, b.schema) && a.refs.size() == b.refs.size();
  for (int i = 0; same && i < int(a.refs.size()); i++) {
    same = a.refs[i].target == b.refs[i].target && a.refs[i].kind == b.refs[i].kind;
  }
  return same;
}

std::vector<std::string> unreadNames(custom::Data *d)
{
  std::vector<std::string> out;
  for (const BlockEntry &e : d && d->unread ? *d->unread : UnreadFields()) {
    out.push_back(e.name.c_str());
  }
  return out;
}

} // namespace

/* Unread fields survive load, an edit of another property, save and load, byte for byte;
 * the property this build reads is edited, removed and added beside them. */
static void test_unread_fields()
{
  CustomIoDoc d;
  const BlockHandle t = d.object("T");
  const BlockPayload first = newerPayload(d, t);
  attachOpaque(*d.lib, d.o, first);
  const Bytes file = save(*d.lib);

  Loaded l(d, file);
  const BlockHandle o = l.byName("O");
  custom::Data *data = customData(l.lib, o);
  test_assert(data && CustomProperties::propertyCount(l.lib, o) == 1);
  test_assert(CustomProperties::stored(l.lib, o, "a") == PropValue::ofFloat(2.5));
  const std::vector<std::string> names = unreadNames(data);
  test_assert((names == std::vector<std::string>{"gone", "mixed", "s", "e", "p"}));
  test_assert(data->unread->size() == 5 && (*data->unread)[4].refs.size() == 1 &&
              (*data->unread)[4].refs[0].target == d.idOf(t));
  /* The save audits that forEachRef names T. */
  bool usesT = false;
  for (BlockHandle u : l.lib.usersOf(l.byName("T"))) {
    usesT = usesT || u == o;
  }
  test_assert(usesT);
  const UnreadFields kept = *data->unread;

  must(setValue(l.ctx, customAt("O", "a"), PropValue::ofFloat(3.5)));
  Loaded again(d, save(l.lib));
  const BlockHandle o2 = again.byName("O");
  test_assert(CustomProperties::stored(again.lib, o2, "a") == PropValue::ofFloat(3.5));
  test_assert(kept == *customData(again.lib, o2)->unread);
  /* With `a` as it was, the payload is the one the newer build wrote. */
  must(setValue(again.ctx, customAt("O", "a"), PropValue::ofFloat(2.5)));
  Result<BlockPayload> back = writeAttachmentPayload(again.lib, o2, kCustomType);
  must(back.status());
  test_assert(samePayload(*back, first));

  /* Another property beside them, then neither: the attachment stays for the unread. */
  must(CustomProperties::add(again.lib, o2, PropertyDef::intProp("b")));
  must(CustomProperties::remove(again.lib, o2, "a"));
  must(CustomProperties::remove(again.lib, o2, "b"));
  test_assert(again.lib.hasAttachment(o2, kCustomType) && CustomProperties::propertyCount(again.lib, o2) == 0);
  Loaded third(d, save(again.lib));
  test_assert(kept == *customData(third.lib, third.byName("O"))->unread);
  test_assert(CustomProperties::propertyCount(third.lib, third.byName("O")) == 0);
  /* A duplicate of a block with only unread fields keeps them. */
  const BlockHandle only = third.byName("O");
  Result<IdMap> dup = duplicateBlocks(third.lib, std::span<const BlockHandle>(&only, 1));
  must(dup.status());
  const custom::Data *onlyCopy = customData(third.lib, third.lib.find(dup->find(d.idOf(d.o))));
  test_assert(onlyCopy && onlyCopy->unread && kept == *onlyCopy->unread);

  /* A duplicate keeps them: alone, its rows stay on T; with T, they move to T's copy. */
  const BlockHandle tt = l.byName("T");
  Result<IdMap> one = duplicateBlocks(l.lib, std::span<const BlockHandle>(&o, 1));
  must(one.status());
  const BlockHandle c1 = l.lib.find(one->find(d.idOf(d.o)));
  const custom::Data *copied = customData(l.lib, c1);
  test_assert(copied && copied->unread && kept == *copied->unread);
  const BlockHandle both[2] = {o, tt};
  Result<IdMap> two = duplicateBlocks(l.lib, std::span<const BlockHandle>(both, 2));
  must(two.status());
  const custom::Data *c2 = customData(l.lib, l.lib.find(two->find(d.idOf(d.o))));
  test_assert(c2 && c2->unread && (*c2->unread)[4].refs[0].target == two->find(d.idOf(t)));
  test_assert(CustomProperties::stored(l.lib, l.lib.find(two->find(d.idOf(d.o))), "a") ==
              PropValue::ofFloat(3.5));
}

/* The commands on a block whose attachment holds only fields of a newer build: add
 * beside them, remove, and undo, which leave the attachment for them. */
static void test_commands_beside_unread()
{
  CustomIoDoc src;
  const BlockHandle t = src.object("T");
  BlockPayload p = newerPayload(src, t);
  attachOpaque(*src.lib, src.o, p);
  CustomIoDoc d;
  Result<AppendResult> r = appendLibrary(*d.ctx, view(save(*src.lib)));
  must(r.status());
  const BlockHandle o = d.lib->find(r->ids.find(src.idOf(src.o)));
  /* Paths go through the appended scene, which holds it. */
  d.ctx->setScene(d.lib->find(r->ids.find(src.idOf(src.scene))));
  const std::string name = d.lib->get(o)->name().c_str();
  d.ok(kRemoveCustomPropertyCommand, {{"block", d.ptr(o)}, {"name", text("a")}});
  test_assert(d.lib->hasAttachment(o, kCustomType) && CustomProperties::propertyCount(*d.lib, o) == 0);
  d.ok(kAddCustomPropertyCommand, {{"block", d.ptr(o)}, {"name", text("x")}, {"kind", text("INT")}});
  must(setValueUndo(*d.ctx, customAt(name.c_str(), "x"), PropValue::ofInt(4)));
  test_assert(CustomProperties::stored(*d.lib, o, "x") == PropValue::ofInt(4));
  test_assert(unreadNames(d.data(o)).size() == 5);
  d.undo();
  d.undo();
  test_assert(d.lib->hasAttachment(o, kCustomType) && CustomProperties::propertyCount(*d.lib, o) == 0);
  d.undo();
  test_assert(CustomProperties::stored(*d.lib, o, "a") == PropValue::ofFloat(2.5));
  test_assert(unreadNames(d.data(o)).size() == 5);
}

/* A definition whose data has parts this build doesn't know: written back as read, the
 * names it needs included, until the definition is edited here. */
static void test_newer_def_data()
{
  CustomIoDoc d;
  Result<PropValue> plain = defToValue(PropertyDef::floatProp("size").range(0, 10), d.rt);
  must(plain.status());
  PropValue newer = *plain;
  must(fieldedit::setField(newer, "laterPart", PropValue::ofInt(3)));
  StableRef thing;
  thing.owner = OwnerKey::ofRuntime(0x1234);
  thing.type = StructId::of("acme.Thing"); /* a struct this Runtime doesn't know */
  must(fieldedit::setField(newer, "laterRef", PropValue::ofPointer(thing)));
  bool ignored = false;
  Result<PropertyDef> size = defFromValue(newer, d.rt, nullptr, &ignored);
  must(size.status());
  test_assert(ignored);
  NameTable names;
  test_assert(names.add(IdDomain::Struct, "acme.Thing"));
  Vector<PropertyDef> defs;
  defs.append(*size);
  defs.append(PropertyDef::intProp("count"));
  const PropValue data[] = {newer, PropValue()};
  Result<FieldLayout> layout = FieldLayout::make(d.rt, kCustomPropertiesType, std::move(defs), data, &names);
  must(layout.status());
  Values v;
  v.add(PropValue::ofFloat(4));
  v.add(PropValue::ofInt(2));
  BlockWriter out(*d.lib);
  out.fields(*layout, v);
  Result<BlockPayload> first = PayloadAccess::take(out, 1);
  must(first.status());
  attachOpaque(*d.lib, d.o, *first);

  Loaded l(d, save(*d.lib));
  const BlockHandle o = l.byName("O");
  const custom::DefSetPtr set = custom::setOf(l.lib, o);
  test_assert(set && set->data.size() == 2 && set->data[0] == newer && set->names);
  test_assert(CustomProperties::stored(l.lib, o, "size") == PropValue::ofFloat(4));
  must(setValue(l.ctx, customAt("O", "count"), PropValue::ofInt(5)));
  Loaded again(d, save(l.lib));
  const BlockHandle o2 = again.byName("O");
  must(setValue(again.ctx, customAt("O", "count"), PropValue::ofInt(2)));
  Result<BlockPayload> back = writeAttachmentPayload(again.lib, o2, kCustomType);
  must(back.status());
  test_assert(samePayload(*back, *first));

  /* Renamed here: the newer parts stay, with the name rewritten, through a save and load;
   * the other definition's data is still none. */
  must(CustomProperties::rename(again.lib, o2, "size", "sz"));
  PropValue renamedData = newer;
  must(fieldedit::setField(renamedData, "name", text("sz")));
  must(fieldedit::setField(renamedData, "uiName", text("Sz"))); /* was derived: "Size" */
  test_assert(custom::setOf(again.lib, o2)->data[0] == renamedData);
  Loaded afterRename(d, save(again.lib));
  const custom::DefSetPtr kept = custom::setOf(afterRename.lib, afterRename.byName("O"));
  test_assert(kept && kept->data.size() == 2 && kept->data[0] == renamedData && kept->data[1].isUndefined());
  test_assert(kept->def(0).apiName() == litestl::util::string("sz"));
  /* Back to its name: the very bytes the newer build wrote. */
  must(CustomProperties::rename(afterRename.lib, afterRename.byName("O"), "sz", "size"));
  Result<BlockPayload> back2 = writeAttachmentPayload(afterRename.lib, afterRename.byName("O"), kCustomType);
  must(back2.status());
  test_assert(sameSchema(back2->schema, first->schema));
  /* Removing the other keeps the newer data of the first. */
  Loaded fresh(d, save(l.lib));
  must(CustomProperties::remove(fresh.lib, fresh.byName("O"), "count"));
  test_assert(custom::setOf(fresh.lib, fresh.byName("O"))->data[0] == newer);
}

/* A name that the block's unread fields hold is refused by add and rename, in the calls
 * and the commands: a property of it would take the newer build's field at the next load. */
static void test_unread_names_refused()
{
  CustomIoDoc src;
  const BlockHandle t = src.object("T");
  attachOpaque(*src.lib, src.o, newerPayload(src, t));
  /* Into a document with a history, by append (a load needs a clear one). */
  CustomIoDoc d;
  Result<AppendResult> r = appendLibrary(*d.ctx, view(save(*src.lib)));
  must(r.status());
  const BlockHandle o = d.lib->find(r->ids.find(src.idOf(src.o)));
  const auto refused = [](const Status &s) {
    return s.code() == StatusCode::AlreadyExists && strstr(s.message(), "newer build");
  };
  for (const char *name : {"gone", "mixed", "s", "e", "p"}) {
    test_assert(refused(CustomProperties::add(*d.lib, o, PropertyDef::intProp(name))));
    test_assert(refused(CustomProperties::rename(*d.lib, o, "a", name)));
    test_assert(refused(d.fails(kAddCustomPropertyCommand,
                                {{"block", d.ptr(o)}, {"name", text(name)}, {"kind", text("INT")}})));
    test_assert(refused(d.fails(kRenameCustomPropertyCommand,
                                {{"block", d.ptr(o)}, {"name", text("a")}, {"to", text(name)}})));
  }
  /* The refusals left nothing to undo: the undo is of the append. */
  test_assert(CustomProperties::propertyCount(*d.lib, o) == 1 && unreadNames(d.data(o)).size() == 5);
  const int steps = d.history->size();
  d.ok(kAddCustomPropertyCommand, {{"block", d.ptr(o)}, {"name", text("fresh")}, {"kind", text("INT")}});
  test_assert(d.history->size() == steps + 1);
  d.undo();
  d.redo();
  test_assert(CustomProperties::propertyCount(*d.lib, o) == 2 && unreadNames(d.data(o)).size() == 5);
  /* Saved and loaded, each unread field is as the newer build wrote it. */
  Loaded l(d, save(*d.lib));
  const custom::Data *data = customData(l.lib, l.lib.find(d.idOf(o)));
  test_assert((unreadNames(const_cast<custom::Data *>(data)) ==
               std::vector<std::string>{"gone", "mixed", "s", "e", "p"}));
}

/* One field of the newer build's: `def` holding `value`, as a read that can't take it keeps
 * it (its type and meta with it). */
BlockEntry fieldOf(CustomIoDoc &d, PropertyDef def, PropValue value)
{
  Vector<PropertyDef> one;
  one.append(std::move(def));
  Result<FieldLayout> a = FieldLayout::make(d.rt, kCustomPropertiesType, std::move(one));
  must(a.status());
  Values v;
  v.add(std::move(value));
  BlockWriter out(*d.lib);
  out.fields(*a, v);
  Result<BlockPayload> p = PayloadAccess::take(out, 1);
  must(p.status());
  Vector<PropertyDef> other;
  other.append(PropertyDef::intProp("someOtherName"));
  Result<FieldLayout> b = FieldLayout::make(d.rt, kCustomPropertiesType, std::move(other));
  must(b.status());
  Values none;
  none.add(PropValue());
  BlockReader in(*d.lib, *p);
  UnreadFields unread;
  in.fields(*b, none, unread);
  must(in.finished());
  test_assert(unread.size() == 1);
  return unread[0];
}

/* Two fields of one name, each with a definition (§5), in each combination of one custom
 * properties take and one they don't (ReadOnly). The earlier is the first field, the later
 * the second. Every field of the name is offered to the property, in order: one whose value
 * it takes sets it (the last stands) and is gone; one whose value it can't take stays
 * unread. */
static void test_two_fields_one_name()
{
  struct Case {
    const char *what;
    PropertyDef first, second;
    PropValue a, b;
    int count;          /* properties after the load */
    const char *defUi;  /* the property's UI name: which field's def it has */
    PropValue value;    /* x after the load */
    int unread;
  };
  const PropertyDef firstInt = PropertyDef::intProp("x").uiName("First");
  const PropertyDef secondInt = PropertyDef::intProp("x").uiName("Second");
  const PropertyDef roString = PropertyDef::stringProp("x").access(PropAccess::ReadOnly);
  const PropertyDef roInt = PropertyDef::intProp("x").uiName("Second").access(PropAccess::ReadOnly);
  const Case cases[] = {
      {"takes, takes", firstInt, secondInt, PropValue::ofInt(1), PropValue::ofInt(2), 1, "Second",
       PropValue::ofInt(2), 0},
      {"takes, doesn't", firstInt, roInt, PropValue::ofInt(1), PropValue::ofInt(2), 1, "First",
       PropValue::ofInt(2), 0},
      {"doesn't, takes", roString, secondInt, text("s"), PropValue::ofInt(2), 1, "Second",
       PropValue::ofInt(2), 1},
      {"doesn't, doesn't", roString, roInt, text("s"), PropValue::ofInt(2), 0, "", PropValue(), 2},
  };
  for (const Case &c : cases) {
    CustomIoDoc d;
    const BlockEntry earlier = fieldOf(d, c.first, c.a);
    Vector<PropertyDef> one;
    one.append(c.second);
    Result<FieldLayout> layout = FieldLayout::make(d.rt, kCustomPropertiesType, std::move(one));
    must(layout.status());
    Values v;
    v.add(c.b);
    BlockWriter out(*d.lib);
    UnreadFields kept;
    detail::UnreadAccess::entries(kept).append(earlier);
    out.fields(*layout, v, kept); /* unread ones go first */
    Result<BlockPayload> p = PayloadAccess::take(out, 1);
    must(p.status());
    test_assert(p->schema->type().fieldCount() == 2);
    attachOpaque(*d.lib, d.o, *p);
    Loaded l(d, save(*d.lib));
    const BlockHandle o = l.byName("O");
    const custom::Data *data = customData(l.lib, o);
    const int unread = data && data->unread ? int(data->unread->size()) : 0;
    const int count = CustomProperties::propertyCount(l.lib, o);
    const std::shared_ptr<const PropertyDef> def = CustomProperties::find(l.lib, o, "x");
    const bool ok = data && count == c.count && unread == c.unread &&
                    (count == 0 || (def && strcmp(def->uiName().c_str(), c.defUi) == 0 &&
                                    CustomProperties::stored(l.lib, o, "x") == c.value));
    if (!ok) {
      fprintf(stderr, "%s: %d properties (ui '%s', x %s), %d unread\n", c.what, count,
              def ? def->uiName().c_str() : "-", CustomProperties::stored(l.lib, o, "x").toString().c_str(),
              unread);
    }
    test_assert(ok);
    /* Saved again, it reads the same. */
    Loaded again(d, save(l.lib));
    test_assert(CustomProperties::propertyCount(again.lib, again.byName("O")) == c.count);
  }
}

/* An attachment of a newer version, or one whose payload doesn't read, stays opaque: the
 * calls and the three commands refuse the block, and a save writes it back as it was. */
static void test_opaque_refused()
{
  CustomIoDoc d;
  d.add(d.o, PropertyDef::floatProp("x"));
  Result<BlockPayload> good = writeAttachmentPayload(*d.lib, d.o, kCustomType);
  must(good.status());
  const BlockHandle n = d.object("N"), bad = d.object("D");
  BlockPayload later = *good;
  later.version = 2;
  attachOpaque(*d.lib, n, later);
  BlockPayload cut = *good;
  cut.bytes.resize(0);
  cut.bytes.append(0xff);
  attachOpaque(*d.lib, bad, cut);
  const Bytes file = save(*d.lib);

  Loaded l(d, file, 2);
  CustomIoDoc e;
  Result<AppendResult> r = appendLibrary(*e.ctx, view(file));
  must(r.status());
  for (const char *name : {"N", "D"}) {
    const BlockHandle h = l.byName(name);
    test_assert(l.lib.hasAttachment(h, kCustomType) && !customData(l.lib, h));
    test_assert(CustomProperties::propertyCount(l.lib, h) == 0);
    for (const Status &s : {CustomProperties::add(l.lib, h, PropertyDef::intProp("y")),
                            CustomProperties::remove(l.lib, h, "x"),
                            CustomProperties::rename(l.lib, h, "x", "z")})
    {
      test_assert(s.code() == StatusCode::FailedPrecondition && strstr(s.message(), "can't be read"));
    }
    const Result<PropValue> length =
        getValue(l.ctx, std::string("scene.objects[\"") + name + "\"].custom.length");
    test_assert(length.ok() && *length == PropValue::ofInt(0));
    const BlockHandle in = e.lib->find(r->ids.find(d.idOf(name[0] == 'N' ? n : bad)));
    const PropValue block = e.ptr(in);
    for (const Status &s :
         {e.fails(kAddCustomPropertyCommand, {{"block", block}, {"name", text("y")}, {"kind", text("INT")}}),
          e.fails(kRemoveCustomPropertyCommand, {{"block", block}, {"name", text("x")}}),
          e.fails(kRenameCustomPropertyCommand, {{"block", block}, {"name", text("x")}, {"to", text("z")}})})
    {
      test_assert(s.code() == StatusCode::FailedPrecondition && strstr(s.message(), "can't be read"));
    }
  }
  /* The newer one still reads without its provider. */
  Result<FieldValues> fields = readAttachmentFields(l.lib, l.byName("N"), kCustomPropertiesType);
  test_assert(fields.ok() && fields->fields.structSize() == 0);
  test_assert(same(save(l.lib), file));
}

namespace {

/* coredcc.CustomProperties as a build before U2 registered it: Transient. */
struct OldProvider {
  void destroy(void *data)
  {
    litestl::alloc::Delete(static_cast<int *>(data));
  }
  void *copy(const Datablock &, const void *, const Datablock &)
  {
    return litestl::alloc::New<int>("old");
  }
  static litestl::binding::types::Struct<OldProvider> *defineBindings()
  {
    static litestl::binding::types::Struct<OldProvider> *st = nullptr;
    if (!st) {
      litestl::alloc::PermanentGuard guard;
      st = new litestl::binding::types::Struct<OldProvider>("test::OldCustomProvider",
                                                            sizeof(OldProvider));
      BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
      BIND_STRUCT_METHOD(st, copy, MARGS("from", "data", "to"));
    }
    return st;
  }
};

} // namespace

/* A build before U2 (stage U1, a version 2 reader): the file opens, the attachment stays
 * opaque with an issue, custom properties can't be edited, and a save keeps them. */
static void test_before_u2()
{
  CustomIoDoc d;
  d.add(d.o, PropertyDef::floatProp("x"));
  d.put("O", "x", PropValue::ofFloat(7));
  const Bytes file = save(*d.lib);

  Runtime rt;
  const char *impl = "coredcc.CustomProperties#provider";
  must(registerImpl<AttachmentProvider, OldProvider>(rt, impl));
  Result<Owned<AttachmentProvider>> p =
      own<AttachmentProvider>(rt, impl, litestl::alloc::New<OldProvider>("provider"));
  must(p.status());
  AttachmentTypeInfo info;
  info.name = kCustomPropertiesType;
  info.payloadVersion = 1;
  info.onDuplicate = DuplicatePolicy::Copy;
  info.storage = BlockStorage::Transient;
  must(rt.ext<AttachmentTypeRegistry>().add(std::move(info), std::move(p).value()).status());
  must(registerSceneTypes(rt));
  {
    Library lib(&rt);
    Context ctx(&rt, &lib, PointerRef());
    Result<LoadReport> r = loadLibrary(ctx, view(file));
    must(r.status());
    test_assert(r->issues.total == 1 && strstr(r->issues.first[0].why.message(), "isn't read from files"));
    BlockHandle o;
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      o = strcmp(b.name().c_str(), "O") == 0 ? h : o;
    });
    test_assert(lib.hasAttachment(o, kCustomType) && !lib.attachment(o, kCustomType));
    test_assert(CustomProperties::add(lib, o, PropertyDef::intProp("y")).code() ==
                StatusCode::FailedPrecondition);
    test_assert(same(save(lib), file));
  }
}

/* A block of a host's Transient type: saved as a record without data, with its attachments,
 * so its custom properties survive; the host fills it, and they read. */
static void test_transient_block()
{
  CustomIoDoc d;
  const BlockHandle s = d.shapeBlock("S", 1.0);
  d.setData(d.o, s);
  d.add(s, PropertyDef::intProp("n"));
  must(setValue(*d.ctx, "scene.objects[\"O\"].data.custom[\"n\"].value", PropValue::ofInt(6)));
  SaveReport report;
  Result<Bytes> file = saveLibrary(*d.lib, &report);
  must(file.status());
  test_assert(report.transient.size() == 1);
  Loaded l(d, *file);
  const BlockHandle filled = l.lib.find(d.idOf(s));
  test_assert(bool(filled));
  test_assert(l.lib.hasAttachment(filled, kCustomType));
  /* The host makes the block again in place; the attachment is read with it. */
  Slot *slot = litestl::alloc::New<Slot>("Slot");
  slot->data = new Shape();
  slot->free = [](void *q) { delete static_cast<Shape *>(q); };
  Result<BlockHandle> made = l.lib.createWithId(TypeId::of("test.Shape"), d.idOf(s), "S", slot);
  must(made.status());
  test_assert(CustomProperties::stored(l.lib, *made, "n") == PropValue::ofInt(6));
}

int main()
{
  test_unread_fields();
  test_commands_beside_unread();
  test_newer_def_data();
  test_unread_names_refused();
  test_two_fields_one_name();
  test_opaque_refused();
  test_before_u2();
  test_transient_block();
  return test_end();
}
