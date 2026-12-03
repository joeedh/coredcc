#include "coredcc/command/snapshot_store.h"

#include "coredcc/lib/io/pack.h"

#include "litestl/util/alloc.h"

namespace coredcc {

using litestl::util::Vector;

SnapshotStore::~SnapshotStore()
{
  for (auto &pair : chunks_) {
    litestl::alloc::Delete(pair.value);
  }
}

Result<ChunkKey> SnapshotStore::put(std::span<const uint8_t> raw)
{
  if (uint64_t(raw.size()) > detail::libio::kMaxRaw) {
    return Status::error(StatusCode::OutOfRange, "a snapshot chunk is too large");
  }
  const ChunkKey key = sipHash128(key_, raw);
  if (Chunk *const *have = chunks_.lookup_ptr(key)) {
    (*have)->holders++;
    return key;
  }
  detail::libio::Stored s = detail::libio::pack(raw, true);
  Chunk *c = litestl::alloc::New<Chunk>("coredcc::SnapshotStore::Chunk");
  c->lz4 = s.lz4;
  c->raw = s.raw;
  c->bytes = std::move(s.bytes);
  c->holders = 1;
  chunks_.add(key, c);
  total_ += uint64_t(c->bytes.size()) + kChunkOverhead;
  return key;
}

void SnapshotStore::acquire(const ChunkKey &key)
{
  Chunk *const *c = chunks_.lookup_ptr(key);
  CDCC_CHECK(c, "SnapshotStore::acquire: no such chunk");
  (*c)->holders++;
}

void SnapshotStore::release(const ChunkKey &key)
{
  Chunk *const *found = chunks_.lookup_ptr(key);
  CDCC_CHECK(found, "SnapshotStore::release: no such chunk");
  Chunk *c = *found;
  if (--c->holders > 0) {
    return;
  }
  total_ -= uint64_t(c->bytes.size()) + kChunkOverhead;
  chunks_.remove(key);
  litestl::alloc::Delete(c);
}

Status SnapshotStore::read(const ChunkKey &key, Vector<uint8_t> &out) const
{
  Chunk *const *c = chunks_.lookup_ptr(key);
  if (!c) {
    return Status::error(StatusCode::NotFound, "a snapshot chunk isn't stored");
  }
  detail::libio::Budget unbounded{UINT64_MAX};
  out.clear();
  return detail::libio::unpack(
      std::span<const uint8_t>((*c)->bytes.data(), size_t((*c)->bytes.size())),
      (*c)->lz4,
      (*c)->raw,
      unbounded,
      out);
}

uint64_t SnapshotStore::sizeOf(const ChunkKey &key) const
{
  Chunk *const *c = chunks_.lookup_ptr(key);
  return c ? uint64_t((*c)->bytes.size()) + kChunkOverhead : 0;
}

int SnapshotStore::holders(const ChunkKey &key) const
{
  Chunk *const *c = chunks_.lookup_ptr(key);
  return c ? (*c)->holders : 0;
}

Status SnapshotStore::validate() const
{
  uint64_t sum = 0;
  for (const auto &pair : chunks_) {
    if (pair.value->holders <= 0) {
      return Status::error(StatusCode::Internal, "SnapshotStore: a chunk with no holder");
    }
    sum += uint64_t(pair.value->bytes.size()) + kChunkOverhead;
  }
  return sum == total_ ? Status()
                       : Status::error(StatusCode::Internal,
                                       "SnapshotStore: the total isn't the chunks' sum");
}

} // namespace coredcc
