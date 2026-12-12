/* What the review of stage F4 (plan A5) asked of reading a payload's fields without its
 * kit: a def that doesn't fit its field's type isn't used, a read changes neither the
 * Library nor the Runtime (for a placeholder, an opaque attachment and a live block), and a
 * file whose meta is damaged loads and reads without failing. */
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/io/load.h"
#include "coredcc/lib/io/pack.h"
#include "coredcc/lib/io/schemas.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/props/def_data.h"

#include "litestl/io/record_value.h"

#include "kit_fields_fixture.h"

#include <cstring>
#include <string>

test_init;

using namespace fields_test;
namespace io = litestl::io;
using namespace coredcc::detail::libio;

namespace {

bool hasMsg(const Status &s, const char *needle)
{
  if (strstr(s.message(), needle)) {
    return true;
  }
  fprintf(stderr, "message was: %s\n", s.message());
  return false;
}

/* ---- an attachment of fields: acme.Tag, of the kit `tags` ---- */

inline const TypeId kTag = TypeId::of("acme.Tag");
inline const StructId kTagged = StructId::of("acme.Tagged");

struct TagHost {
  FieldLayout layout;
};

struct TagProvider {
  TagHost *host = nullptr;
  void destroy(void *data)
  {
    litestl::alloc::Delete(static_cast<Fld *>(data));
  }
  Status serialize(const Datablock &, const void *data, BlockWriter &out) const
  {
    Fld *f = const_cast<Fld *>(static_cast<const Fld *>(data));
    out.fields(host->layout, f->bag, f->refs, f->unread);
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Fld *f = litestl::alloc::New<Fld>("Tag");
    f->bag = bagOf(host->layout);
    in.setData(f);
    in.fields(host->layout, f->bag, f->refs, f->unread);
    return Status();
  }
  void forEachRef(const Datablock &, const void *data, RefVisitor &v) const
  {
    const_cast<Fld *>(static_cast<const Fld *>(data))->refs.forEachRef(v);
  }
  static lbt::Struct<TagProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<TagProvider>("test::TagProvider", sizeof(TagProvider));
    BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "data", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "data", "visitor"));
    return st;
  }
};

Vector<PropertyDef> tagDefs()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::intProp("n"));
  d.append(PropertyDef::pointerProp("to", kTagged).access(PropAccess::Optional));
  return d;
}

void registerTag(Runtime &rt, TagHost &host)
{
  const char *impl = "acme.Tag#provider";
  test_assert((registerImpl<AttachmentProvider, TagProvider>(rt, impl).ok()));
  TagProvider *p = litestl::alloc::New<TagProvider>("provider");
  p->host = &host;
  AttachmentTypeInfo info;
  info.name = "acme.Tag";
  info.payloadVersion = 1;
  Result<Owned<AttachmentProvider>> owned = own<AttachmentProvider>(rt, impl, p);
  test_assert(owned.ok() &&
              rt.ext<AttachmentTypeRegistry>().add(info, std::move(owned).value()).ok());
}

/* KitWorld, with acme.Tag too when `kits`. */
struct TagWorld : KitWorld {
  TagHost tags;
  explicit TagWorld(bool kits) : KitWorld(false)
  {
    if (!kits) {
      return;
    }
    /* The structs the pointers name, as a kit that has them registers them, before the
     * layouts are made. */
    test_assert(rt.registerId<IdDomain::Struct>("acme.Mesh").ok());
    test_assert(rt.registerId<IdDomain::Struct>("acme.Tagged").ok());
    addKit();
    KitDef def("tags");
    def.version(2).registerFn([this](Runtime &r) {
      registerTag(r, tags);
      return Status();
    });
    test_assert(rt.kits().add(std::move(def)).ok());
    tags.layout = layoutOf(rt, tagDefs());
  }
  void tag(BlockHandle h, int n)
  {
    Fld *f = litestl::alloc::New<Fld>("Tag");
    f->bag = bagOf(tags.layout);
    test_assert(f->bag.set("n", PropValue::ofInt(n)).ok());
    test_assert(lib.attach(h, kTag, f).ok());
  }
};

/* A file with a Fld block of every kind and a Doc with an acme.Tag; the Doc's id. */
struct Saved {
  Bytes file;
  BlockId doc;
};

Saved saved()
{
  TagWorld w(true);
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  w.root(a);
  w.root(b);
  fillEveryKind(w, a, b);
  w.tag(a, 5);
  return Saved{w.save(), w.id(a)};
}

const char *nameIn(const std::shared_ptr<const NameTable> &t, StructId id)
{
  return t ? t->nameOf(IdDomain::Struct, id.value) : nullptr;
}

/* What a read could change: the Library's names, and the Runtime's. */
struct Names {
  size_t fileBytes = 0;
  const char *fileMesh = nullptr, *fileTagged = nullptr, *rtMesh = nullptr, *rtTagged = nullptr;

  explicit Names(const IoWorld &w)
      : fileBytes(w.lib.fileNames().bytes()),
        fileMesh(w.lib.fileNames().nameOf(IdDomain::Struct, kMesh.value)),
        fileTagged(w.lib.fileNames().nameOf(IdDomain::Struct, kTagged.value)),
        rtMesh(w.rt.nameOf(kMesh)), rtTagged(w.rt.nameOf(kTagged))
  {
  }
  bool operator==(const Names &o) const
  {
    return fileBytes == o.fileBytes && fileMesh == o.fileMesh && fileTagged == o.fileTagged &&
           rtMesh == o.rtMesh && rtTagged == o.rtTagged;
  }
};

void test_reads_change_nothing()
{
  const Saved s = saved();
  TagWorld w(false);
  LoadReport report;
  test_assert(w.load(s.file, &report).ok());
  const BlockHandle h = w.fldBlock(), a = w.lib.find(s.doc);
  test_assert(h && w.lib.get(h)->state() == BlockState::Placeholder);
  test_assert(a && w.lib.get(a)->state() == BlockState::Live);
  const Names before(w);
  test_assert(!before.rtMesh && !before.rtTagged && !before.fileMesh && !before.fileTagged);

  /* A placeholder: its defs and values, and the names they need, in what they give. */
  Result<Vector<FieldDefInfo>> defs = fieldDefs(w.lib, h);
  test_assert(defs.ok() && defs->size() == 19);
  for (const FieldDefInfo &d : *defs) {
    if (std::string_view(d.name.c_str()) == "target") {
      test_assert(d.def && d.def->target()->target == kMesh);
      test_assert(nameIn(d.names, kMesh) && strcmp(nameIn(d.names, kMesh), "acme.Mesh") == 0);
    }
  }
  Result<FieldValues> values = readFields(w.lib, h);
  test_assert(values.ok() && nameIn(values->names, kMesh));
  BlockReader in(w.lib, w.lib.get(h)->placeholderData());
  Vector<FieldDefInfo> fromReader = in.fieldDefs();
  test_assert(fromReader.size() == 19 && nameIn(fromReader[0].names, kMesh));

  /* An opaque attachment. */
  Result<Vector<FieldDefInfo>> tagDefs = attachmentFieldDefs(w.lib, a, "acme.Tag");
  test_assert(tagDefs.ok() && tagDefs->size() == 2 && (*tagDefs)[1].def &&
              nameIn((*tagDefs)[1].names, kTagged));
  Result<FieldValues> tag = readAttachmentFields(w.lib, a, "acme.Tag");
  test_assert(tag.ok() && tag->fields.field("n") == PropValue::ofInt(5) && tag->typed[0]);
  /* byField for an attachment: by position, as for a block. */
  test_assert(tag->byField.size() == tagDefs->size() && tag->byField[0].value == PropValue::ofInt(5) &&
              tag->byField[0].typed);
  test_assert(Names(w) == before);

  /* Live: a block and an attachment read through their providers, whose Runtime knows the
   * names, so what they give has none. */
  TagWorld live(true);
  const BlockHandle la = live.doc(1, "a"), lb = live.doc(2, "b");
  const BlockHandle lh = fillEveryKind(live, la, lb);
  live.tag(la, 6);
  const Names liveBefore(live);
  Result<FieldValues> lv = readFields(live.lib, lh);
  test_assert(lv.ok() && !lv->names);
  Result<Vector<FieldDefInfo>> ld = attachmentFieldDefs(live.lib, la, "acme.Tag");
  test_assert(ld.ok() && (*ld)[1].def && !(*ld)[1].names);
  test_assert(readAttachmentFields(live.lib, la, "acme.Tag").ok());
  test_assert(Names(live) == liveBefore);

  /* A Runtime that knows the names: none in what the read gives. */
  test_assert(w.rt.registerId<IdDomain::Struct>("acme.Mesh").ok());
  Result<Vector<FieldDefInfo>> known = fieldDefs(w.lib, h);
  test_assert(known.ok() && !(*known)[0].names);
}

/* A def whose field type isn't the field's: no def, and `why` says so. */
void test_def_of_another_type()
{
  KitWorld w;
  const BlockHandle a = w.doc(1, "a");
  const BlockHandle h = w.make("h");
  w.set(h, "count", PropValue::ofInt(42));
  w.set(h, "size", PropValue::ofFloat(2.5));
  w.set(h, "target", pointerTo(w.id(a)));
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());
  const io::RecordType &type = p->schema->type();
  Vector<uint8_t> asFloat, otherTarget, sameTarget, narrow;
  test_assert(defToBytes(PropertyDef::floatProp("size").range(0, 1), w.rt, nullptr, narrow).ok());
  test_assert(defToBytes(PropertyDef::floatProp("count"), w.rt, nullptr, asFloat).ok());
  test_assert(defToBytes(PropertyDef::pointerProp("target", StructId::of("acme.Other")),
                         w.rt, nullptr, otherTarget)
                  .ok());
  test_assert(defToBytes(optPointer("target"), w.rt, nullptr, sameTarget).ok());
  const auto withMeta = [&](const char *field, const Vector<uint8_t> &meta) {
    io::TypeBuilder b("test.Fld");
    for (int i = 0; i < type.fieldCount(); i++) {
      const io::Field f = type.field(i);
      b.field(f.name(), f.name() == field ? std::span<const uint8_t>(meta.data(), size_t(meta.size()))
                                          : f.meta())
          .type(f.type());
    }
    io::RecordType out;
    test_assert(b.finish(out));
    BlockPayload mine = *p;
    mine.schema = PayloadSchema::of(std::move(out));
    return mine;
  };
  const auto defOf = [&](const BlockPayload &payload, const char *name) {
    Result<Vector<FieldDefInfo>> defs = payloadFieldDefs(w.lib, payload);
    test_assert(defs.ok());
    for (const FieldDefInfo &d : *defs) {
      if (std::string_view(d.name.c_str()) == name) {
        return d;
      }
    }
    test_assert(false);
    return FieldDefInfo();
  };
  /* A Float def on an Int field. */
  const BlockPayload floatCount = withMeta("count", asFloat);
  const FieldDefInfo c = defOf(floatCount, "count");
  test_assert(!c.def && c.why.code() == StatusCode::InvalidArgument &&
              hasMsg(c.why, "'count': its definition, a Float, isn't of the field's type"));
  /* The value is still read, as stored. */
  Result<FieldValues> v = readPayloadFields(w.lib, floatCount);
  test_assert(v.ok() && v->fields.field("count") == PropValue::ofInt(42) &&
              !v->typed[v->fields.fieldIndex("count")]);
  /* A pointer def of another target than the field's `type` meta names. */
  const FieldDefInfo t = defOf(withMeta("target", otherTarget), "target");
  test_assert(!t.def && hasMsg(t.why, "isn't of the field's type"));
  /* A def of the field's type whose range the value passes: the value as stored, untyped. */
  const BlockPayload narrowSize = withMeta("size", narrow);
  test_assert(defOf(narrowSize, "size").def);
  Result<FieldValues> n = readPayloadFields(w.lib, narrowSize);
  test_assert(n.ok() && n->fields.field("size") == PropValue::ofFloat(2.5) &&
              !n->typed[n->fields.fieldIndex("size")] && n->typed[n->fields.fieldIndex("count")]);
  /* The same target: a def. */
  const FieldDefInfo same = defOf(withMeta("target", sameTarget), "target");
  test_assert(same.def && same.why.ok());
}

/* ---- damaged meta, through a load ---- */

/* `file` with the SCHM schema that holds `meta` as a field's meta holding `to` instead. */
Bytes withMetaInFile(const Bytes &file, const Vector<uint8_t> &meta, const Vector<uint8_t> &to)
{
  FileBuilder f = split(file);
  FileBuilder::Chunk *c = chunkOf(f, kTagSchemas);
  test_assert(c != nullptr);
  Vector<uint8_t> raw;
  Budget budget{uint64_t(1) << 30};
  test_assert(unpack(view(c->bytes), (c->flags & kChunkLz4) != 0, c->raw, budget, raw).ok());
  BytesReader in(view(raw));
  BytesWriter out;
  const uint32_t n = in.u32();
  out.u32(n);
  int found = 0;
  for (uint32_t i = 0; i < n; i++) {
    const std::span<const uint8_t> type = in.blob();
    /* A field's meta is a varint length and the bytes: find that, of fewer than 128. */
    Vector<uint8_t> was;
    was.append(uint8_t(meta.size()));
    for (uint8_t x : meta) {
      was.append(x);
    }
    Vector<uint8_t> now;
    now.append(uint8_t(to.size()));
    for (uint8_t x : to) {
      now.append(x);
    }
    Vector<uint8_t> edited;
    size_t at = 0;
    while (at < type.size()) {
      if (at + was.size() <= type.size() && memcmp(type.data() + at, was.data(), size_t(was.size())) == 0) {
        for (uint8_t x : now) {
          edited.append(x);
        }
        at += size_t(was.size());
        found++;
        continue;
      }
      edited.append(type[at++]);
    }
    out.blob(view(edited));
  }
  test_assert(in.ok() && in.atEnd() && found == 1);
  c->bytes = out.take();
  c->raw = uint64_t(c->bytes.size());
  c->flags &= ~kChunkLz4;
  return f.build();
}

/* Truncated and bit-flipped meta of `field`: the file loads, and fieldDefs and readFields
 * give a def or a reason, and values, without failing or changing the Library's names. */
void test_damaged_meta()
{
  const Saved s = saved();
  Runtime rt;
  test_assert(rt.registerId<IdDomain::Struct>("acme.Mesh").ok());
  for (const char *field : {"size", "count", "target"}) {
    const Vector<PropertyDef> every = everyKind();
    Vector<uint8_t> meta;
    for (const PropertyDef &d : every) {
      if (std::string_view(d.apiName().c_str()) == field) {
        test_assert(defToBytes(d, rt, nullptr, meta).ok());
      }
    }
    test_assert(meta.size() > 0 && meta.size() < 128);
    int defs = 0, reasons = 0;
    const auto loadAndRead = [&](const Vector<uint8_t> &to) {
      TagWorld w(false);
      LoadReport report;
      test_assert(w.load(withMetaInFile(s.file, meta, to), &report).ok());
      const BlockHandle h = w.fldBlock();
      test_assert(h && w.lib.get(h)->state() == BlockState::Placeholder);
      const Names before(w);
      Result<Vector<FieldDefInfo>> got = fieldDefs(w.lib, h);
      test_assert(got.ok());
      for (const FieldDefInfo &d : *got) {
        if (std::string_view(d.name.c_str()) == field) {
          (d.def ? defs : reasons)++;
          test_assert(d.def ? d.why.ok() : !d.why.ok());
        }
      }
      Result<FieldValues> v = readFields(w.lib, h);
      test_assert(v.ok());
      test_assert(Names(w) == before);
    };
    for (size_t cut = 0; cut < size_t(meta.size()); cut++) {
      Vector<uint8_t> t;
      for (size_t i = 0; i < cut; i++) {
        t.append(meta[int(i)]);
      }
      loadAndRead(t);
    }
    for (int i = 0; i < int(meta.size()); i++) {
      for (int bit = 0; bit < 8; bit++) {
        Vector<uint8_t> t = meta;
        t[i] ^= uint8_t(1 << bit);
        loadAndRead(t);
      }
    }
    /* Every truncation is a reason; most flips are too. */
    test_assert(reasons >= int(meta.size()));
    test_assert(defs + reasons == int(meta.size()) * 9);
  }
}

} // namespace

int main()
{
  test_reads_change_nothing();
  test_def_of_another_type();
  test_damaged_meta();
  return test_end();
}
