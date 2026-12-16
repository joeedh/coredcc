#include "coredcc/command/snapshot_store.h"

#include "coredcc/lib/io/pack.h"

#include "litestl/util/alloc.h"

#include <array>
#include <cstring>

namespace coredcc {

using litestl::util::Vector;

namespace {

/* The gear hash's random words, one per byte value (splitmix64). */
constexpr std::array<uint64_t, 256> makeGear()
{
  std::array<uint64_t, 256> out{};
  uint64_t x = 0x636f726564636321ull;
  for (uint64_t &w : out) {
    x += 0x9E3779B97F4A7C15ull;
    uint64_t z = x;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    w = z ^ (z >> 31);
  }
  return out;
}
constexpr std::array<uint64_t, 256> kGear = makeGear();
/* A boundary is where the hash's top bits are all 0: one byte in 8192. The top bits
 * depend on the last 64 bytes, so boundaries settle again soon after an edit. */
constexpr int kBoundaryShift = 64 - 13;

/* The length of the chunk that `raw` starts with. */
size_t chunkLength(std::span<const uint8_t> raw)
{
  const size_t least = size_t(SnapshotStore::kMinChunk);
  const size_t most = raw.size() < size_t(SnapshotStore::kMaxChunk)
                          ? raw.size()
                          : size_t(SnapshotStore::kMaxChunk);
  if (raw.size() <= least) {
    return raw.size();
  }
  uint64_t h = 0;
  for (size_t i = least - 64; i < most; i++) {
    h = (h << 1) + kGear[raw[i]];
    if (i + 1 >= least && (h >> kBoundaryShift) == 0) {
      return i + 1;
    }
  }
  return most;
}

} // namespace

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

Status SnapshotStore::putChunks(std::span<const uint8_t> raw, ChunkKeys &keys)
{
  keys.clear();
  if (uint64_t(raw.size()) > detail::libio::kMaxRaw) {
    return Status::error(StatusCode::OutOfRange, "a snapshot is too large");
  }
  do { /* no bytes are one empty chunk */
    const size_t n = chunkLength(raw);
    Result<ChunkKey> key = put(raw.first(n));
    if (!key.ok()) {
      releaseChunks(keys);
      return key.status();
    }
    keys.append(*key);
    raw = raw.subspan(n);
  } while (!raw.empty());
  return Status();
}

Status SnapshotStore::readChunks(const ChunkKeys &keys, Vector<uint8_t> &out) const
{
  if (keys.size() == 1) {
    return read(keys[0], out);
  }
  out.clear();
  Vector<uint8_t> one;
  for (const ChunkKey &key : keys) {
    CDCC_TRY(read(key, one));
    const size_t at = size_t(out.size());
    out.resize(at + size_t(one.size()));
    if (one.size() > 0) {
      memcpy(out.data() + at, one.data(), size_t(one.size()));
    }
  }
  return Status();
}

void SnapshotStore::releaseChunks(ChunkKeys &keys)
{
  for (const ChunkKey &key : keys) {
    release(key);
  }
  keys.clear();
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
