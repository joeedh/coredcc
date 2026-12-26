#pragma once

/** \file
 * LastUsedStore: each command's last-used input values (architecture §6, "Registry,
 * defaults and invocation").
 */

#include "coredcc/api/struct.h"
#include "coredcc/command/command.h"

#include <string>
#include <string_view>

namespace coredcc {

struct Invocation;

/**
 * The input values a command last ran with, per command. A Runtime extension.
 *
 * - The executor remembers a top-level command's inputs after it succeeds: the ones
 *   that were set, Pointer, Collection and NotRemembered inputs excepted.
 * - `apply` puts them in a fresh input bag (`invoke` does this), skipping any the def
 *   no longer accepts, and any the bag has as given unset (PropertyBag::givenUnset).
 *   An input given as unset isn't remembered: the value from before stays.
 * - The datapath sees them as `commandDefaults["mesh.extrude"].dist` once
 *   `addCollectionTo` has added that collection to the host's root struct. Reading an
 *   input that was never used gives its default. Watchers see it change.
 * - `serialize` writes one invocation per line; `load` reads it back, skipping inputs
 *   that no longer exist, so old files keep loading.
 * - A line whose command isn't registered (an addon that is off) is kept as text, one
 *   per command (a later line replaces an earlier one).
 * - Once its command is registered, directly or through an alias, a kept line is read
 *   into the store the first time anything asks about that command (`apply`, `get`,
 *   `set`, `remember`, a `load` of a newer line, the datapath), and at `serialize`. So
 *   values set after that override the kept ones input by input, and the others stay.
 * - `serialize` writes the lines of commands that still aren't registered after its
 *   own, as they were read.
 * - When a command is replaced or removed (CommandRegistry), its values become such a
 *   line. So the new def reads them by name, and drops those it can't take, and a
 *   removed command finds them again when it returns.
 * - A retired def is ignored: `remember`, `apply` and `forget` do nothing, `get` and
 *   `itemStruct` give nothing, and `set` is refused.
 */
class LastUsedStore {
public:
  static constexpr const char *kExtName = "coredcc.LastUsedStore";
  /** The collection's name, which layouts expect. */
  static constexpr const char *kMember = "commandDefaults";

  explicit LastUsedStore(Runtime *rt) : rt_(*rt)
  {
  }
  ~LastUsedStore();
  LastUsedStore(const LastUsedStore &) = delete;
  LastUsedStore &operator=(const LastUsedStore &) = delete;

  void remember(const CommandDef &def, const PropertyBag &inputs);
  void apply(const CommandDef &def, PropertyBag &bag) const;
  /** The remembered value, or null. */
  const PropValue *get(const CommandDef &def, std::string_view input) const;
  /** Coerces `value` to the input's def and remembers it. */
  Status set(const CommandDef &def, std::string_view input, const PropValue &value);
  void forget(const CommandDef &def);
  void clear();

  std::string serialize() const;
  /** Merges `text` in. A malformed line is skipped and the rest still load; the first
   * one is returned as InvalidArgument naming its line. */
  Status load(std::string_view text);
  /** The commands of the lines `load` kept because they weren't registered, in the
   * order they were first seen. */
  litestl::util::Vector<std::string> unknownCommands() const;

  /** Adds the `commandDefaults` collection (keyed by command id) to `root`. */
  void addCollectionTo(ApiStruct &root, std::string_view memberName = kMember);

  /** The struct of `commandDefaults` items of `def`'s, which is registered on first use:
   * `coredcc.CommandDefaults:<id>`, and `...:<id>@<generation>` for a def that came after
   * another one of its id. Null unless addCollectionTo was called. */
  StructId itemStruct(const CommandDef &def);
  /** The parent of those structs. */
  static StructId baseStruct();

  Status validate() const;

private:
  friend class CommandRegistry;
  /* The command's inputs, of which those that are remembered are set. The bag is what a
   * `commandDefaults` item points to: dynamic inputs are resolved with it. */
  struct Entry : PropertyBag {
    const CommandDef *command = nullptr;
  };
  void changed();
  /* CommandRegistry's, before it retires `def`: its values become a kept line. */
  void putAway(const CommandDef &def);
  /* An entry as an invocation, or an empty string if nothing in it is set. */
  std::string lineOf(const Entry &e) const;
  void destroyEntries();
  Entry &entry(const CommandDef &def);
  const Entry *findEntry(const CommandDef &def) const;
  /* Reads, then drops, the kept lines that name `def`, directly or through an alias. */
  void adoptKept(const CommandDef &def);
  void adoptAllKept();
  void readArgs(const CommandDef &def, const Invocation &inv, bool notify);
  Status
  put(const CommandDef &def, std::string_view input, const PropValue &value, bool notify);

  Runtime &rt_;
  litestl::util::Vector<Entry *> entries_;
  litestl::util::Map<uint64_t, Entry *> byId_;
  /* Of retired defs. Empty, but a path that was resolved before still points to them. */
  litestl::util::Vector<Entry *> retired_;
  /* A line of a command that wasn't registered at load, as written. */
  struct Unknown {
    std::string command;
    std::string line;
  };
  litestl::util::Vector<Unknown> unknown_;
};

} // namespace coredcc
