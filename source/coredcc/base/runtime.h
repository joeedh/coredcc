#pragma once

#include "coredcc/base/block_id.h"
#include "coredcc/base/id.h"
#include "coredcc/base/status.h"

#include "litestl/util/alloc.h"
#include "litestl/util/function.h"
#include "litestl/util/map.h"
#include "litestl/util/string.h"
#include "litestl/util/type_tags.h"
#include "litestl/util/vector.h"

#include <string_view>

namespace coredcc {

class IfaceRegistry;
class KitRegistry;
class Library;

/**
 * Told about each block record a Library adds: Library::addRecord (create, createWithId,
 * addPlaceholder) and adopt, which makes a MissingBlock placeholder Live. The command
 * executor points the Runtime at the record whose slot runs, which charges the blocks its
 * exec makes to it (retired plan 2026-12-02-rerun-determinism §4.1).
 */
class BlockLatch {
public:
  virtual void blockMade(Library &lib, BlockId id) = 0;

protected:
  ~BlockLatch() = default;
};

/** What a ContextReads entry was (rerun-determinism plan §4.3). */
enum class ReadKind : uint32_t {
  /** A collection's `.active` step: the item's canonical ref, or the miss. */
  Active = 1,
  /** A value read of a runtime owner's member: its canonical ref and the value. */
  RuntimeMember,
  /** A hop out of a runtime owner, through a pointer or an item: the target's ref. */
  RuntimeHop,
  /** A def a dynamic hook gave. */
  DynamicDef,
  /** A fromContext input captured in `start`: its name and the value. */
  Capture,
  /** A sub-command starting: its position, def and the inputs it was given. */
  SubStart,
  /** A sub-command ending: its own hash, or the code it failed with. */
  SubEnd,
};

/** A readable name of a ReadKind, for warnings. */
const char *readKindName(ReadKind kind);

/** Folds `value` into the running hash `h`, in order. */
inline uint64_t foldHash(uint64_t h, uint64_t value)
{
  h ^= value + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  h *= 0xBF58476D1CE4E5B9ull;
  return h ^ (h >> 31);
}

/**
 * Told about each read of the context that a command's exec makes and that undo doesn't
 * put back: an `.active` step, a read of a runtime owner's member, a dynamic def, a
 * fromContext capture, a sub-command run. The command executor points the Runtime at the
 * drift hash of the record whose exec runs, so a re-run can tell that it read something
 * else than its first run did (retired plan 2026-12-02-rerun-determinism §4.3).
 */
class ContextReads {
public:
  /** One read: its kind and a hash of what it gave. */
  virtual void read(ReadKind kind, uint64_t hash) = 0;

protected:
  ~ContextReads() = default;
};

/**
 * The root of one coredcc instance. Every registry belongs to a Runtime; there is no
 * process-global one. Several Runtimes may coexist in a process (e.g. two hosts).
 *
 * It holds the name registry (hashed ids back to names, rejecting collisions), the
 * interface registry and the kit registry. Later modules' registries (block types, the
 * API, commands) are extensions: see ext().
 */
class Runtime {
public:
  Runtime();
  ~Runtime();
  Runtime(const Runtime &) = delete;
  Runtime &operator=(const Runtime &) = delete;

  /** Interfaces and their implementations (coredcc/base/iface/registry.h). */
  IfaceRegistry &ifaces()
  {
    return *ifaces_;
  }
  const IfaceRegistry &ifaces() const
  {
    return *ifaces_;
  }

  /** The kits, and who registered what (coredcc/base/kit.h). */
  KitRegistry &kits()
  {
    return *kits_;
  }
  const KitRegistry &kits() const
  {
    return *kits_;
  }

  /** Re-checks every registry's invariants. Run at startup in debug builds and in
   * every test binary. */
  Status validateAll() const;

  /**
   * The extension of type T, created on first use. base can't name the registries of
   * the modules above it, so they live here, type-erased. T provides:
   * - `static constexpr const char *kExtName`, a stable unique name;
   * - `explicit T(Runtime *rt)`;
   * - optionally `Status validate() const`, which validateAll() calls.
   *
   * Extensions are destroyed in reverse order of creation, before the interface
   * registry, so an extension may use any extension it created in its constructor.
   *
   * What the constructor of one of coredcc's extensions registers belongs to the kit
   * `core`. Another extension is constructed in whatever kit scope asked for it.
   */
  template <class T> T &ext()
  {
    if (T *found = findExt<T>()) {
      return *found;
    }
    for (const char *pending : constructing_) {
      CDCC_CHECK(std::string_view(pending) != T::kExtName,
                   "an extension's constructor asked for itself");
    }
    constructing_.append(T::kExtName);
    const int scope = openExtScope(T::kExtName);
    T *obj = litestl::alloc::New<T>(T::kExtName, this);
    closeExtScope(scope);
    constructing_.pop_back();
    ExtSlot slot;
    slot.key = hashId(IdDomain::Type, T::kExtName);
    slot.tag = extTag<T>();
    slot.obj = obj;
    slot.destroy = &destroyExt<T>;
    if constexpr (requires(const T &t) { t.validate(); }) {
      slot.validate = [](const void *p) { return static_cast<const T *>(p)->validate(); };
    }
    exts_.append(slot);
    return *obj;
  }

  /** The extension of type T if it has been created, else null. */
  template <class T> T *findExt() const
  {
    const uint64_t key = hashId(IdDomain::Type, T::kExtName);
    for (const ExtSlot &slot : exts_) {
      if (slot.key == key) {
        /* Two extension types with one name would alias each other's memory. */
        CDCC_CHECK(slot.tag == extTag<T>(), "two extension types share a kExtName");
        return static_cast<T *>(slot.obj);
      }
    }
    return nullptr;
  }

  /**
   * The source of new LocalIds for the built-in coredcc client: a host GUID function,
   * or by default the OS's randomness (getentropy, or RtlGenRandom on Windows). Never a
   * seeded PRNG: ids must not repeat across sessions. An empty function restores the
   * default.
   */
  using GuidSource = litestl::util::function<LocalId()>;
  void setGuidSource(GuidSource source);
  /** A new random LocalId; never null. */
  LocalId newLocalId();
  /** A secret key for keyed hashes (content-addressed undo chunks, maps over ids from
   * files): from the OS's randomness on first use, never from the GuidSource, and the
   * same for the Runtime's life. Never stored or shown. */
  const LocalId &secretKey();

  /**
   * The next version stamp: monotonic, never 0, and never stored in a file or a
   * snapshot. Undo, redo and restore stamp fresh versions instead of putting old ones
   * back, so equal versions mean the same state.
   */
  uint64_t nextVersion()
  {
    return ++version_;
  }
  /** nextVersion(), recorded as an edit: something a graph evaluation may depend on
   * changed. */
  uint64_t touch()
  {
    lastEdit_ = nextVersion();
    return lastEdit_;
  }
  /** The version of the latest touch, or 0 if nothing has been touched. */
  uint64_t lastEdit() const
  {
    return lastEdit_;
  }

  /** Whether a graph is evaluating (an EvaluationScope is open). Until it ends, nothing
   * may change the document: setValue and every CommandExecutor call are Busy. */
  bool evaluating() const
  {
    return evaluating_ > 0;
  }
  /** Returns Busy (with `what` in the message) while a graph evaluates, and ok
   * otherwise. */
  Status busyIfEvaluating(const char *what) const;

  /**
   * The sticky error: set by calls that can't return a Status (a failed foreign
   * interface call), checked by the caller afterwards (the command executor checks it
   * after each command). The first error wins until it is taken.
   */
  void setStickyError(Status status);
  bool hasStickyError() const
  {
    return !stickyError_.ok();
  }
  /** Returns the sticky error and clears it. */
  Status takeStickyError();

  /** The latch Libraries tell about the block records they add; null when no command
   * slot runs. Set by the command executor. */
  BlockLatch *blockLatch() const
  {
    return blockLatch_;
  }
  void setBlockLatch(BlockLatch *latch)
  {
    blockLatch_ = latch;
  }

  /** Where reads of the context are hashed; null when no exec runs. Set by the command
   * executor. */
  ContextReads *contextReads() const
  {
    return contextReads_;
  }
  void setContextReads(ContextReads *reads)
  {
    contextReads_ = reads;
  }
  /** Tells contextReads() about one read, unless there is none or reads are suspended. */
  void noteRead(ReadKind kind, uint64_t hash)
  {
    if (contextReads_ && readsSuspended_ == 0) {
      contextReads_->read(kind, hash);
    }
  }
  /** Whether noteRead would tell anyone: a caller can skip computing the hash. */
  bool readsNoted() const
  {
    return contextReads_ && readsSuspended_ == 0;
  }
  /** Reads made between these aren't noted (the ChangeBus's listeners and flush, whose
   * reads depend on which panels are open). They nest. */
  void suspendReads()
  {
    readsSuspended_++;
  }
  void resumeReads()
  {
    readsSuspended_--;
  }

  /** Handles warnings: what went wrong without failing the call, such as a redo that ran
   * in a changed context. */
  using WarnFn = litestl::util::function<void(std::string_view message)>;
  /** Reports a warning to the handler, or to stderr when none is set. */
  void warn(std::string_view message);
  /** Replaces the warning handler; an empty one restores stderr. */
  void setWarningHandler(WarnFn fn);

  /**
   * Register `name` in `domain`, returning its id. Registering the same name twice is
   * fine and returns the same id; a different name that hashes to the same id is an
   * AlreadyExists error naming both.
   */
  Result<uint64_t> registerName(IdDomain domain, std::string_view name);

  template <IdDomain D> Result<Id<D>> registerId(std::string_view name)
  {
    Result<uint64_t> r = registerName(D, name);
    if (!r.ok()) {
      return r.status();
    }
    return Id<D>{*r};
  }

  /** Test hook: register `name` under a forced id, to exercise collision handling. */
  Result<uint64_t>
  debugRegisterNameAs(IdDomain domain, uint64_t id, std::string_view name);

  /** The registered name for an id, or nullptr. */
  const char *nameOf(IdDomain domain, uint64_t id) const;
  template <IdDomain D> const char *nameOf(Id<D> id) const
  {
    return nameOf(D, id.value);
  }

private:
  friend class EvaluationScope;
  template <class T> static void destroyExt(void *p)
  {
    litestl::alloc::Delete(static_cast<T *>(p));
  }
  /* One address per extension type, the same in every DLL and executable of the process. */
  template <class T> static const void *extTag()
  {
    return litestl::util::typeKey<T>();
  }
  struct ExtSlot {
    uint64_t key = 0;
    const void *tag = nullptr;
    void *obj = nullptr;
    void (*destroy)(void *) = nullptr;
    Status (*validate)(const void *) = nullptr;
  };
  /* A `core` kit scope around the constructor of an extension named "coredcc.*"; 0,
   * and no scope, for any other. */
  int openExtScope(const char *extName);
  void closeExtScope(int scope);

  litestl::util::Map<uint64_t, litestl::util::string> names_[kIdDomainCount];
  litestl::util::Vector<ExtSlot> exts_;
  litestl::util::Vector<const char *> constructing_;
  IfaceRegistry *ifaces_;
  KitRegistry *kits_;
  Status stickyError_;
  BlockLatch *blockLatch_ = nullptr;
  ContextReads *contextReads_ = nullptr;
  int readsSuspended_ = 0;
  WarnFn warn_;
  GuidSource guidSource_;
  LocalId secretKey_;
  uint64_t version_ = 0;
  uint64_t lastEdit_ = 0;
  int evaluating_ = 0;
};

/** Makes `rt` evaluating() while it lives. Opened by the graph evaluator, around a whole
 * evaluation; scopes nest. The Runtime must outlive it. */
class EvaluationScope {
public:
  explicit EvaluationScope(Runtime &rt) : rt_(rt)
  {
    rt_.evaluating_++;
  }
  ~EvaluationScope()
  {
    rt_.evaluating_--;
  }
  EvaluationScope(const EvaluationScope &) = delete;
  EvaluationScope &operator=(const EvaluationScope &) = delete;

private:
  Runtime &rt_;
};

} // namespace coredcc
