#pragma once

/* For the tests of payloads with a schema (plan A5, stage F1): a block type, test.Rec, and
 * an attachment type, test.RecTag, whose providers give their payload the schema their
 * data holds (PayloadAccess::setSchema) and take it back on a read (BlockReader::schema).
 * The bytes are a number and a reference, whatever the schema says: nothing checks them
 * against it before stage F2. Both have assign, so block snapshots restore them. */

#include "coredcc/base/iface/registry.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/lib/payload_schema.h"
#include "coredcc/lib/provider.h"
#include "coredcc/lib/registry.h"

#include "litestl/tests/test_util.h"

#include <string>

namespace schema_test {

using namespace coredcc;
namespace lbt = litestl::binding::types;

struct Rec {
  int64_t value = 0;
  RefCell link{RefKind::OptStrong};
  SchemaPtr schema;
};

/* With Rekey, the provider of acme.Rec: its rekey answers what `answer` points to. */
template<bool Rekey> struct RecProviderT {
  const BlockId *answer = nullptr;

  BlockId rekey(const Datablock &, const RekeyContext &) const
  {
    return answer ? *answer : BlockId();
  }
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    if (Rec *r = static_cast<Rec *>(b.clientData())) {
      v.visit(r->link);
    }
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<Rec *>(b.clientData()));
  }
  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    const Rec &r = *static_cast<const Rec *>(b.clientData());
    detail::PayloadAccess::setSchema(out, r.schema);
    out.bytes().i64(r.value);
    out.ref(r.link);
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Rec *r = litestl::alloc::New<Rec>("Rec");
    in.setData(r);
    r->value = in.bytes().i64();
    in.ref(r->link);
    r->schema = in.schema();
    return Status();
  }
  Status assign(const Datablock &b, BlockReader &in)
  {
    const int64_t value = in.bytes().i64();
    RefCell link(RefKind::OptStrong);
    in.ref(link);
    CDCC_TRY(in.finished());
    Rec &r = *static_cast<Rec *>(b.clientData());
    r.value = value;
    r.link = link;
    r.schema = in.schema();
    return Status();
  }
  static lbt::Struct<RecProviderT> *defineBindings()
  {
    auto *st = new lbt::Struct<RecProviderT>(
        Rekey ? "test::AcmeRecProvider" : "test::RecProvider", sizeof(RecProviderT));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, assign, MARGS("block", "in"));
    if constexpr (Rekey) {
      BIND_STRUCT_METHOD(st, rekey, MARGS("imported", "context"));
    }
    return st;
  }
};
using RecProvider = RecProviderT<false>;
using AcmeRecProvider = RecProviderT<true>;

struct RecTag {
  int64_t n = 0;
  RefCell about{RefKind::OptStrong};
  SchemaPtr schema;
};

struct RecTagProvider {
  void destroy(void *data)
  {
    litestl::alloc::Delete(static_cast<RecTag *>(data));
  }
  void *create(const Datablock &)
  {
    return litestl::alloc::New<RecTag>("RecTag");
  }
  void *copy(const Datablock &, const void *data, const Datablock &)
  {
    return litestl::alloc::New<RecTag>("RecTag", *static_cast<const RecTag *>(data));
  }
  Status serialize(const Datablock &, const void *data, BlockWriter &out) const
  {
    const RecTag &t = *static_cast<const RecTag *>(data);
    detail::PayloadAccess::setSchema(out, t.schema);
    out.bytes().i64(t.n);
    out.ref(t.about);
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    RecTag *t = litestl::alloc::New<RecTag>("RecTag");
    in.setData(t);
    t->n = in.bytes().i64();
    in.ref(t->about);
    t->schema = in.schema();
    return Status();
  }
  Status assign(const Datablock &, void *data, BlockReader &in)
  {
    const int64_t n = in.bytes().i64();
    RefCell about(RefKind::OptStrong);
    in.ref(about);
    CDCC_TRY(in.finished());
    RecTag &t = *static_cast<RecTag *>(data);
    t.n = n;
    t.about = about;
    t.schema = in.schema();
    return Status();
  }
  void forEachRef(const Datablock &, const void *data, RefVisitor &v) const
  {
    v.visit(const_cast<RecTag *>(static_cast<const RecTag *>(data))->about);
  }
  static lbt::Struct<RecTagProvider> *defineBindings()
  {
    auto *st =
        new lbt::Struct<RecTagProvider>("test::RecTagProvider", sizeof(RecTagProvider));
    BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
    BIND_STRUCT_METHOD(st, create, MARGS("block"));
    BIND_STRUCT_METHOD(st, copy, MARGS("from", "data", "to"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "data", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, assign, MARGS("block", "data", "in"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "data", "visitor"));
    return st;
  }
};

inline const TypeId kRec = TypeId::of("test.Rec");
inline const TypeId kRecTag = TypeId::of("test.RecTag");

inline void registerRec(Runtime &rt)
{
  const char *impl = "test.Rec#provider";
  test_assert((registerImpl<BlockProvider, RecProvider>(rt, impl).ok()));
  Result<Owned<BlockProvider>> owned =
      own<BlockProvider>(rt, impl, litestl::alloc::New<RecProvider>("provider"));
  BlockTypeInfo info;
  info.name = "test.Rec";
  info.client = ClientId::of(kCoredccClient);
  info.dataStruct = StructId::of("test.Rec");
  test_assert(owned.ok() &&
              rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).ok());
}

inline const TypeId kAcmeRec = TypeId::of("acme.Rec");

/* acme.Rec, of the client "acme" (registered here): test.Rec's data, and a rekey that
 * answers `*answer` for an append. */
inline void registerAcmeRec(Runtime &rt, const BlockId *answer)
{
  test_assert(rt.ext<ClientRegistry>().add("acme").ok());
  const char *impl = "acme.Rec#provider";
  test_assert((registerImpl<BlockProvider, AcmeRecProvider>(rt, impl).ok()));
  AcmeRecProvider *p = litestl::alloc::New<AcmeRecProvider>("provider");
  p->answer = answer;
  Result<Owned<BlockProvider>> owned = own<BlockProvider>(rt, impl, p);
  BlockTypeInfo info;
  info.name = "acme.Rec";
  info.client = ClientId::of("acme");
  info.dataStruct = StructId::of("test.Rec");
  test_assert(owned.ok() &&
              rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).ok());
}

inline void registerRecTag(Runtime &rt)
{
  const char *impl = "test.RecTag#provider";
  test_assert((registerImpl<AttachmentProvider, RecTagProvider>(rt, impl).ok()));
  Result<Owned<AttachmentProvider>> owned =
      own<AttachmentProvider>(rt, impl, litestl::alloc::New<RecTagProvider>("provider"));
  AttachmentTypeInfo info;
  info.name = "test.RecTag";
  info.onDuplicate = DuplicatePolicy::Copy;
  test_assert(owned.ok() &&
              rt.ext<AttachmentTypeRegistry>().add(info, std::move(owned).value()).ok());
}

/* A schema named `name` with `fields` I64 fields, each made anew: equal arguments give
 * equal bytes in another object. */
inline SchemaPtr schemaOf(const char *name, int fields = 1)
{
  litestl::io::TypeBuilder b(name);
  for (int i = 0; i < fields; i++) {
    b.field("f" + std::to_string(i)).scalar(litestl::io::FieldKind::I64);
  }
  litestl::io::RecordType t;
  const char *err = nullptr;
  test_assert(b.finish(t, &err));
  return PayloadSchema::of(std::move(t));
}

} // namespace schema_test
