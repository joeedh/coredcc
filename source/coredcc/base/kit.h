#pragma once

/** \file
 * Kits: units of code that register things with a Runtime under one id, and the record
 * of who registered what (docs/kits.md).
 */

#include "coredcc/base/status.h"

#include "litestl/util/function.h"
#include "litestl/util/map.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace litestl::binding::types {
template <typename T> struct Struct;
}

namespace coredcc {

class Runtime;
class KitRegistry;

/** A kit's registration function: registers everything the kit has, in `rt`. */
using KitRegisterFn = litestl::util::function<Status(Runtime &rt)>;

/** A kit that another one needs: its id and the least version that will do. */
struct KitDependency {
  litestl::util::string name;
  uint32_t minVersion = 1;
};

/**
 * A kit's manifest. Build it and hand it to KitRegistry::add, which keeps it.
 *
 *     KitDef def("forgedcc.scene");
 *     def.version(2)
 *         .uiName("Scene")
 *         .dependency("ubertopo", 1)
 *         .needs("forgedcc.gpu")
 *         .registerFn([](Runtime &rt) { return registerSceneKit(rt); });
 */
class KitDef {
public:
  /** `id` is dotted, each part `[a-z][a-z0-9_]*`, e.g. "sculpt.forgedcc". "core" and
   * ids under "core." are coredcc's. */
  explicit KitDef(std::string_view id);

  /** One number that only grows; 1 unless set. */
  KitDef &version(uint32_t v);
  KitDef &uiName(std::string_view s);
  KitDef &description(std::string_view s);
  /** The kit `id` must be loaded first, at `minVersion` or later. */
  KitDef &dependency(std::string_view id, uint32_t minVersion = 1);
  /** A host feature (KitRegistry::addHostFeature) the kit can't load without. */
  KitDef &needs(std::string_view feature);
  KitDef &registerFn(KitRegisterFn fn);

  const litestl::util::string &name() const
  {
    return name_;
  }
  uint32_t versionNumber() const
  {
    return version_;
  }
  const litestl::util::string &uiNameText() const
  {
    return uiName_;
  }
  const litestl::util::string &descriptionText() const
  {
    return description_;
  }
  int dependencyCount() const
  {
    return int(dependencies_.size());
  }
  const KitDependency &dependencyAt(int i) const
  {
    return dependencies_[i];
  }
  int needCount() const
  {
    return int(needs_.size());
  }
  const litestl::util::string &needAt(int i) const
  {
    return needs_[i];
  }
  bool hasRegisterFn() const
  {
    return bool(registerFn_);
  }

  /** Bound opaque, for bind/'s builder facades (newKitDef and the kitDef* calls). */
  static const litestl::binding::types::Struct<KitDef> *defineBindings();

private:
  friend class KitRegistry;
  litestl::util::string name_;
  uint32_t version_ = 1;
  litestl::util::string uiName_;
  litestl::util::string description_;
  litestl::util::Vector<KitDependency, 1> dependencies_;
  litestl::util::Vector<litestl::util::string, 1> needs_;
  KitRegisterFn registerFn_;
};

enum class KitState : uint8_t {
  /** Its registration function is running, or a script is between begin and end. */
  Loading,
  Loaded,
  /** Its registration failed. What it registered before that stays, and so does the
   * kit: most registries can't remove an entry. Final for the Runtime. */
  Failed,
};

/** Stable name of a state, e.g. "Loaded". */
const char *kitStateName(KitState state);

/** A kit a Runtime has, in any state. */
class Kit {
public:
  const KitDef &def() const
  {
    return def_;
  }
  const litestl::util::string &name() const
  {
    return def_.name();
  }
  KitState state() const
  {
    return state_;
  }
  /** Why it is Failed; ok otherwise. */
  const Status &error() const
  {
    return error_;
  }
  /** How many registry entries it owns. */
  int ownedCount() const
  {
    return int(owned_.size());
  }

  /** Kits are made by a KitRegistry (add, begin). */
  explicit Kit(KitDef def) : def_(std::move(def))
  {
  }

private:
  friend class KitRegistry;
  struct OwnedEntry {
    std::string registry, name;
  };

  KitDef def_;
  KitState state_ = KitState::Loading;
  Status error_;
  std::vector<OwnedEntry> owned_;
};

/** A kit that could not be loaded here, and why. Nothing of it was registered. */
struct RefusedKit {
  litestl::util::string name;
  uint32_t version = 0;
  Status reason;
};

/**
 * The kits of one Runtime, and the owner of each registry entry.
 *
 * - **Loading:** `add` checks the manifest, opens a scope, runs the kit's function and
 *   closes the scope. `begin` and `end` are the same in two calls, for a script whose
 *   kit body runs in between.
 * - **Scopes:** while a scope is open, what is added to a registry belongs to the
 *   scope's kit. Scopes nest, and the innermost one decides. A scope may have no kit,
 *   which makes what is registered in it unowned.
 * - **Owners:** a registry calls `checkOwner` before it adds an entry and `recordOwner`
 *   after. Entries are keyed by the registry's `kExtName` and the entry's name.
 * - **Strict mode** refuses a registration with no kit in scope.
 * - **Derived entries:** what coredcc makes later because of someone's entry (a
 *   command's last-used struct) is registered in a derived scope with that entry's
 *   owner, which may be nobody. Strict mode lets those through.
 *
 * coredcc's own registrations belong to the kit `core`, which every Runtime has.
 */
class KitRegistry {
public:
  explicit KitRegistry(Runtime *rt);
  ~KitRegistry();
  KitRegistry(const KitRegistry &) = delete;
  KitRegistry &operator=(const KitRegistry &) = delete;

  /**
   * Loads a kit. In order:
   * 1. `checkDef`;
   * 2. each dependency is Loaded, at its least version or later (FailedPrecondition);
   * 3. each need is a host feature (Unsupported);
   * 4. the kit's function runs in the kit's scope.
   *
   * Nothing is registered when 1 to 3 fail, and a kit refused at 2 or 3 is listed in
   * `refusedAt`. When the function fails the kit stays, as Failed, with what it had
   * registered, and `add` returns the function's error.
   */
  Result<const Kit *> add(KitDef def);
  /** The checks on the def alone: the id's form, not coredcc's, not taken, valid
   * dependencies and needs; and that no kit is loading. */
  Status checkDef(const KitDef &def) const;
  /** `add` up to the kit's function: the kit is Loading and its scope is open. The def
   * has no function; the caller registers, then calls `end`. */
  Result<const Kit *> begin(KitDef def);
  /** Closes the scope `begin` opened and makes the kit Loaded, or Failed when `status`
   * is an error, which it then returns. FailedPrecondition, with nothing changed, when
   * `kit` is not the loading kit or a scope opened after `begin` is still open. */
  Status end(const Kit *kit, Status status);

  const Kit *find(std::string_view id) const;
  int size() const
  {
    return int(kits_.size());
  }
  const Kit &at(int i) const
  {
    return *kits_[i];
  }
  /** The kit `core`: everything coredcc registers. */
  const Kit *core() const
  {
    return kits_[0];
  }
  int refusedCount() const
  {
    return int(refused_.size());
  }
  const RefusedKit &refusedAt(int i) const
  {
    return refused_[size_t(i)];
  }

  /** Declares something this host provides, which kits may `needs`. Same form as a kit
   * id. Declaring one twice is fine. */
  Status addHostFeature(std::string_view name);
  bool hasHostFeature(std::string_view name) const;
  int hostFeatureCount() const
  {
    return int(features_.size());
  }
  const std::string &hostFeatureAt(int i) const
  {
    return features_[size_t(i)];
  }

  /** Turns strict mode on, for good: from now on a registration with no kit in scope
   * is refused by `checkOwner`. */
  void setStrict()
  {
    strict_ = true;
  }
  bool strict() const
  {
    return strict_;
  }

  /** Opens a scope for `kit`, or one with no kit when null. Returns what `closeScope`
   * takes. Prefer KitScope. `derived` is for DerivedKitScope. */
  int openScope(const Kit *kit, bool derived = false);
  /** Closes the innermost scope, which must be `scope`: FailedPrecondition, with
   * nothing changed, when it is not, or when it is a loading kit's own scope (`end`
   * closes that one). */
  Status closeScope(int scope);
  int scopeDepth() const
  {
    return int(scopes_.size());
  }
  /** The kit that owns what is registered now: the innermost scope's, or null. */
  const Kit *current() const
  {
    const Scope *top = innermost();
    return top ? top->kit : nullptr;
  }

  /** For registries, before adding `name`: FailedPrecondition in strict mode when no
   * kit is in scope, unless the scope is a derived one. `registry` is the registry's
   * kExtName. */
  Status checkOwner(std::string_view registry, std::string_view name) const;
  /** For registries, after adding `name`: the kit in scope owns it, or nobody does
   * when no kit is in scope. The first record of an entry decides, until the registry
   * removes the entry (releaseOwner). */
  void recordOwner(std::string_view registry, std::string_view name);
  /** For registries, before replacing or removing `name`: only its owner may, with the
   * owner's scope open; with no scope open, only an entry that nobody owns can be
   * changed. FailedPrecondition otherwise, starting with `call`, the call as the message
   * names it; also when checkOwner refuses. */
  Status checkChange(std::string_view registry,
                     std::string_view name,
                     std::string_view call) const;
  /** For registries, after removing `name`: nobody owns it, and the next recordOwner
   * decides again. */
  void releaseOwner(std::string_view registry, std::string_view name);
  /** The owner of an entry, or null when it has none. */
  const Kit *ownerOf(std::string_view registry, std::string_view name) const;
  template <class Registry> const Kit *ownerOf(std::string_view name) const
  {
    return ownerOf(std::string_view(Registry::kExtName), name);
  }
  using EntryFn =
      litestl::util::function<void(std::string_view registry, std::string_view name)>;
  /** Each entry `kit` owns, in the order registered. */
  void forEachOwned(const Kit &kit, const EntryFn &fn) const;
  /** The entries registered with no kit in scope: what a host has to move into kits
   * before it can turn strict mode on. */
  int unownedCount() const
  {
    return int(unowned_.size());
  }
  void forEachUnowned(const EntryFn &fn) const;

  /** No scope is open, and no kit is Loading or Failed. */
  Status validate() const;

private:
  struct Scope {
    Kit *kit = nullptr;
    /** The scope `begin` opened for a kit that is loading. */
    bool loading = false;
    /** For an entry that follows another's owner; strict mode allows it without a kit. */
    bool derived = false;
  };
  /** The innermost open scope, or null. */
  const Scope *innermost() const
  {
    const int count = int(scopes_.size());
    return count > 0 ? &scopes_[count - 1] : nullptr;
  }
  Status checkAvailable(const KitDef &def) const;
  void refuse(const KitDef &def, const Status &reason);
  const Kit *loadingKit() const;
  Result<Kit *> load(KitDef def);

  Runtime &rt_;
  litestl::util::Vector<Kit *> kits_;
  litestl::util::Map<litestl::util::string, Kit *> byName_;
  litestl::util::Map<litestl::util::string, Kit *> owners_;
  litestl::util::Vector<Scope> scopes_;
  std::vector<Kit::OwnedEntry> unowned_;
  std::vector<RefusedKit> refused_;
  std::vector<std::string> features_;
  bool strict_ = false;
};

/**
 * A kit scope for a block of C++: what is registered while it lives belongs to `kit`,
 * or to nobody when `kit` is null. For a loaded kit that registers something later, and
 * for coredcc's own late registrations (`CoreKitScope`).
 */
class KitScope {
public:
  KitScope(Runtime &rt, const Kit *kit, bool derived = false);
  ~KitScope();
  KitScope(const KitScope &) = delete;
  KitScope &operator=(const KitScope &) = delete;

private:
  KitRegistry &kits_;
  int scope_;
};

/** A scope for the kit `core`: around everything coredcc itself registers. */
class CoreKitScope : public KitScope {
public:
  explicit CoreKitScope(Runtime &rt);
};

/**
 * A scope for an entry that exists because of another one, and is made later: it takes
 * `parentOwner`, the other's owner, whatever scope is open around it. With a null
 * owner the entry is unowned, which strict mode allows here: the registration it
 * guards against was the parent's.
 */
class DerivedKitScope : public KitScope {
public:
  DerivedKitScope(Runtime &rt, const Kit *parentOwner);
};

} // namespace coredcc
