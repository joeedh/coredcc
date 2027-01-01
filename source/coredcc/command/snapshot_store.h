#pragma once

/** \file
 * Content-addressed chunks for block snapshot undo, shared between undo steps
 * (retired plan 2026-12-02-block-snapshot-undo §4.4).
 */

#include "coredcc/base/runtime.h"
#include "coredcc/base/sip_hash.h"
#include "coredcc/base/status.h"

#include "litestl/util/map.h"
#include "litestl/util/vector.h"

#include <cstdint>
#include <memory>
#include <span>

namespace coredcc {

/** A chunk's address: the keyed hash of its raw bytes. */
using ChunkKey = Hash128;
/** The chunks that a run of bytes was split into, in order. */
using ChunkKeys = litestl::util::Vector<ChunkKey, 1>;

/**
 * Chunks of bytes, each stored once however many hold it, and freed when the last holder
 * lets go. Each is compressed with lz4 when that is smaller.
 *
 * A chunk is addressed by SipHash-2-4-128 of its raw bytes, keyed with the Runtime's
 * secretKey(): bytes that collide can't be made without the key. Equal keys are taken to
 * be equal bytes.
 *
 * Shared through std::shared_ptr: a history owns one (UndoHistory::snapshotStore), and
 * each BlockSnapshot that took chunks keeps it, so a snapshot that outlives the history
 * still has its chunks.
 */
class SnapshotStore {
public:
  /** What total() counts for a chunk on top of its stored bytes. */
  static constexpr uint64_t kChunkOverhead = 64;

  explicit SnapshotStore(const LocalId &key) : key_(key)
  {
  }
  ~SnapshotStore();
  SnapshotStore(const SnapshotStore &) = delete;
  SnapshotStore &operator=(const SnapshotStore &) = delete;

  /** Stores `raw` with one holder, or adds a holder to the chunk that has those bytes.
   * OutOfRange past detail::libio::kMaxRaw. */
  Result<ChunkKey> put(std::span<const uint8_t> raw);
  /**
   * Stores `raw` as chunks split where its content says so (a rolling hash), each with
   * one holder more, and gives their keys. An edit changes the chunks around it and
   * leaves the others the same, also when it moves the bytes after it. Equal bytes split
   * the same way. Chunks take kMinChunk to kMaxChunk bytes, about 10 KB on average; less
   * than kMinChunk is one chunk. OutOfRange, with nothing stored, past
   * detail::libio::kMaxRaw.
   */
  Status putChunks(std::span<const uint8_t> raw, ChunkKeys &keys);
  /** The bytes that putChunks split, into `out`. NotFound when a chunk isn't stored. */
  Status readChunks(const ChunkKeys &keys, litestl::util::Vector<uint8_t> &out) const;
  /** Lets go of each, and clears the list. */
  void releaseChunks(ChunkKeys &keys);
  static constexpr int kMinChunk = 2048;
  static constexpr int kMaxChunk = 32768;

  /** Another holder of a stored chunk. */
  void acquire(const ChunkKey &key);
  /** A holder lets go; the last one frees the chunk. */
  void release(const ChunkKey &key);
  /** The chunk's raw bytes into `out`. NotFound for one that isn't stored. */
  Status read(const ChunkKey &key, litestl::util::Vector<uint8_t> &out) const;

  /** What the chunks take: their stored bytes, plus kChunkOverhead each. Kept as chunks
   * come and go, so reading it is O(1). */
  uint64_t total() const
  {
    return total_;
  }
  /** The bytes that one chunk adds to total(). A chunk that isn't stored adds 0. */
  uint64_t sizeOf(const ChunkKey &key) const;
  int chunkCount() const
  {
    return int(chunks_.size());
  }
  /** How many hold the chunk; 0 for one that isn't stored. */
  int holders(const ChunkKey &key) const;
  /** Internal if total() isn't what the chunks add up to. */
  Status validate() const;

private:
  struct Chunk {
    bool lz4 = false;
    uint64_t raw = 0;
    litestl::util::Vector<uint8_t> bytes;
    int holders = 0;
  };

  LocalId key_;
  litestl::util::Map<ChunkKey, Chunk *> chunks_;
  uint64_t total_ = 0;
};

namespace detail {
/** The store of histories that have none of their own (UndoHistory::snapshotStore). A
 * Runtime extension. */
class SharedSnapshotStore {
public:
  static constexpr const char *kExtName = "coredcc.SharedSnapshotStore";
  explicit SharedSnapshotStore(Runtime *rt)
      : store_(std::make_shared<SnapshotStore>(rt->secretKey()))
  {
  }
  const std::shared_ptr<SnapshotStore> &store() const
  {
    return store_;
  }

private:
  std::shared_ptr<SnapshotStore> store_;
};
} // namespace detail

} // namespace coredcc
