#pragma once

/** \file
 * PointerRef, the transient reference the datapath layer walks with, and Context, what
 * every datapath call runs in (architecture §5).
 */

#include "coredcc/base/runtime.h"
#include "coredcc/lib/block.h"
#include "coredcc/parse/path.h"
#include "coredcc/props/ref.h"
#include "coredcc/props/unit_settings.h"

#include <cstddef>
#include <utility>
#include <variant>

namespace litestl::binding::types {
template <typename T> struct Struct;
}

namespace coredcc {

class Library;
class PropertyBag;
class CommandExecutor;
class ToolManager;
class UndoPreflight;

/**
 * A struct instance during one call: its data, its ApiStruct, and the owner (block or
 * runtime owner) its members belong to. Never stored, never bound. A pointer or
 * collection accessor sets `owner` when it crosses into another block, which is how
 * canonical paths drop hops such as `object.data`.
 */
struct PointerRef {
  void *data = nullptr;
  StructId type;
  OwnerKey owner;

  bool isNull() const
  {
    return data == nullptr;
  }
};

/** How the undo running now must act (Context::undoMode). */
enum class UndoMode : uint8_t {
  /** No undo slot runs. */
  None,
  /** All or nothing: on a failure the slot leaves its state as it was, so that the
   * executor can roll the record forward. */
  Exact,
  /** Best effort (cancelling an interactive command, the executor's destructor, the
   * roll-back of a failed exec or redo): undo as much as can be, and report what
   * failed. */
  BestEffort,
};

/**
 * What a datapath call runs in. The host builds one per document view: the Runtime, the
 * Library, the root struct (`root`, a host-defined struct, usually a runtime owner),
 * and in P1e the command executor.
 *
 * A **path prefix** makes paths resolve from another struct than the root, as a panel
 * does to run against its own data (Blender's context override). It is a path, which is
 * resolved at each use, or a struct's address, which stays where it is. The sticky error
 * belongs to the Runtime, and a Context has no sticky error of its own.
 */
class Context {
public:
  /** A non-null root needs an owner (a runtime owner, usually): changes are posted by
   * owner, and canonical paths start at one. */
  Context(Runtime *rt, Library *lib, PointerRef root) : rt_(*rt), lib_(lib), root_(root)
  {
    CDCC_CHECK(root.isNull() || !root.owner.isNull(), "Context: the root has no owner");
  }

  Runtime &runtime() const
  {
    return rt_;
  }
  Library *library() const
  {
    return lib_;
  }
  const PointerRef &root() const
  {
    return root_;
  }
  CommandExecutor *executor() const
  {
    return executor_;
  }
  void setExecutor(CommandExecutor *executor)
  {
    executor_ = executor;
  }
  /** The viewport's tools (tool/manager.h), set by the host; null for none. */
  ToolManager *tools() const
  {
    return tools_;
  }
  void setTools(ToolManager *tools)
  {
    tools_ = tools;
  }

  /**
   * The active scene: a block of whatever type the host's scenes are, whose struct is
   * then what the paths below `scene` go through; null for none. Evaluation, picking and
   * the commands of `scene/` work with a `coredcc.Scene` only, and find no scene in
   * another type's: see "A host's own scenes" in `docs/embedding.md`. Setting another
   * bumps the ChangeBus's structural epoch. The handle isn't checked: the block may be
   * deleted or detached later.
   */
  BlockHandle scene() const
  {
    return scene_;
  }
  void setScene(BlockHandle scene);
  /** How many times setScene changed the scene: a re-run's scene lock restores the outer
   * scene only if its exec didn't change it (rerun-determinism plan §4.2). */
  uint64_t sceneChanges() const
  {
    return sceneChanges_;
  }

  /** The active scene's unit settings (api/format.h), or the defaults for one without
   * them. */
  UnitSettings units();

  /** Paths resolve from `prefix` (itself resolved from the root) until cleared. It names
   * a struct, or a Pointer member, whose target is meant. */
  void setPrefix(Path prefix)
  {
    prefix_ = std::move(prefix);
  }
  /** As above, from the struct at an address. `canonicalize(ctx, Path())` is the
   * prefix's. */
  void setPrefix(StableRef address)
  {
    prefix_ = std::move(address);
  }
  void clearPrefix()
  {
    prefix_ = std::monostate();
  }
  bool hasPrefix() const
  {
    return !std::holds_alternative<std::monostate>(prefix_);
  }
  /** Null if there is none, or it is an address. */
  const Path *prefix() const
  {
    return std::get_if<Path>(&prefix_);
  }
  /** Null if there is none, or it is a path. */
  const StableRef *prefixAddress() const
  {
    return std::get_if<StableRef>(&prefix_);
  }

  /** The running command's input and output bags, set by the executor around each
   * Command slot call; null outside one. */
  const PropertyBag *inputs() const
  {
    return inputs_;
  }
  PropertyBag *outputs() const
  {
    return outputs_;
  }
  void setCommandBags(const PropertyBag *inputs, PropertyBag *outputs)
  {
    inputs_ = inputs;
    outputs_ = outputs;
  }

  /** The undo preflight pass running now (Command::checkUndo, checkRedo), set by
   * CommandRecord::preflightUndo and preflightRedo around it; null outside one. */
  UndoPreflight *preflight() const
  {
    return preflight_;
  }
  void setPreflight(UndoPreflight *p)
  {
    preflight_ = p;
  }

  /** How the running `undo` slot must act, set by CommandRecord::undo around the call;
   * None outside one. */
  UndoMode undoMode() const
  {
    return undoMode_;
  }
  void setUndoMode(UndoMode mode)
  {
    undoMode_ = mode;
  }
  /** Set by an `undo` or `redo` slot that failed and couldn't put its state back: the
   * executor then reports the record as Partial instead of rolling it forward or back.
   * The executor clears it before each such slot. */
  bool leftPartial() const
  {
    return leftPartial_;
  }
  void setLeftPartial(bool partial)
  {
    leftPartial_ = partial;
  }

  /**
   * Set by a command's `exec` or `finishInteractive` that changed nothing, so that the run
   * adds no undo step: "A run that changed nothing" in command/command.h says what must
   * hold and when the executor goes by it. The executor clears it before each slot of a
   * command and puts the outer command's back after, so a claim counts for the command
   * that makes it only. In any other slot it does nothing.
   */
  bool changedNothing() const
  {
    return changedNothing_;
  }
  void setChangedNothing(bool nothing)
  {
    changedNothing_ = nothing;
  }

  /** Bound without members, so interface slots can take a Context&. */
  static const litestl::binding::types::Struct<Context> *defineBindings();

  /** None, a path or an address. */
  using Prefix = std::variant<std::monostate, Path, StableRef>;
  /** Whichever it is, for a PrefixScope later. */
  const Prefix &anyPrefix() const
  {
    return prefix_;
  }

private:
  friend class PrefixScope;

  Runtime &rt_;
  Library *lib_;
  PointerRef root_;
  CommandExecutor *executor_ = nullptr;
  ToolManager *tools_ = nullptr;
  BlockHandle scene_;
  uint64_t sceneChanges_ = 0;
  Prefix prefix_;
  const PropertyBag *inputs_ = nullptr;
  PropertyBag *outputs_ = nullptr;
  UndoPreflight *preflight_ = nullptr;
  UndoMode undoMode_ = UndoMode::None;
  bool leftPartial_ = false;
  bool changedNothing_ = false;
};

/**
 * Sets a Context's path prefix, or clears it (null), for the length of a scope. With
 * `invoke`, it runs a layout's tool: its pointer arguments and the command see the
 * prefix, and so do the command's undo and redo later, at the address it had.
 */
class PrefixScope {
public:
  PrefixScope(Context &ctx, std::nullptr_t) : ctx_(ctx), before_(ctx.prefix_)
  {
    ctx.clearPrefix();
  }
  PrefixScope(Context &ctx, const Path *prefix) : ctx_(ctx), before_(ctx.prefix_)
  {
    prefix ? ctx.setPrefix(*prefix) : ctx.clearPrefix();
  }
  PrefixScope(Context &ctx, const StableRef *address) : ctx_(ctx), before_(ctx.prefix_)
  {
    address ? ctx.setPrefix(*address) : ctx.clearPrefix();
  }
  PrefixScope(Context &ctx, const Context::Prefix &prefix)
      : ctx_(ctx), before_(ctx.prefix_)
  {
    ctx.prefix_ = prefix;
  }
  ~PrefixScope()
  {
    ctx_.prefix_ = std::move(before_);
  }
  PrefixScope(const PrefixScope &) = delete;
  PrefixScope &operator=(const PrefixScope &) = delete;

private:
  Context &ctx_;
  Context::Prefix before_;
};

} // namespace coredcc
