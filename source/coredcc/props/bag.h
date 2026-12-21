#pragma once

#include "coredcc/props/def.h"

#include "litestl/util/vector.h"

#include <string>
#include <string_view>

namespace coredcc {

/**
 * An ordered set of properties with values: a command's inputs or outputs, a tool's
 * settings. Each entry remembers whether it was set explicitly.
 *
 * An entry is in one of three states: not given (it holds its default, implicit ones
 * included, or Undefined when it is Optional), given (wasSet), or given as unset
 * (givenUnset: Undefined was set on an Optional entry, which a remembered value then
 * doesn't fill). An entry is missing when it isRequired and wasn't given; a struct value
 * given without a required field is recorded too (missingField). Every bag keeps these,
 * and the executor's `start` is what refuses a run on them.
 *
 * A dynamic def is resolved with the bag as its owner, so one input's range can depend
 * on another's value. Pointers from get() and value() are invalidated by add().
 */
class PropertyBag {
public:
  /** Adds a property after validating its def for `use`. Names are unique. */
  Status add(PropertyDef def, DefUse use = DefUse::Any);

  int size() const
  {
    return int(entries_.size());
  }
  const PropertyDef &def(int i) const
  {
    return entries_[i].def;
  }
  const PropValue &value(int i) const
  {
    return entries_[i].value;
  }
  bool wasSet(int i) const
  {
    return entries_[i].wasSet;
  }
  /** Undefined was set on Optional entry `i`: "given as unset". Its value is Undefined,
   * and wasSet is false. reset and a later set clear it. */
  bool givenUnset(int i) const
  {
    return entries_[i].givenUnset;
  }
  /** Entry `i` was filled from the context (a fromContext input, script-inputs §4.2):
   * by captureAt, with a value, or unset when an Optional one found nothing. setAt and
   * reset clear it, and copyEntry copies it. A run doesn't capture such an entry again.
   */
  bool captured(int i) const
  {
    return entries_[i].captured;
  }
  /** Entry `i` must be given: its def isRequired (not Optional, no explicit default). */
  bool isRequired(int i) const
  {
    return entries_[i].def.isRequired();
  }
  /** The first required field that the value last set on entry `i` lacked, at any depth
   * and through list items (`ramp.stops[1].position`), before coerce filled in its
   * default; empty when it lacked none. */
  const litestl::util::string &missingField(int i) const
  {
    return entries_[i].missingField;
  }
  /** What the bag lacks, first in entry order: the name of a required entry that wasn't
   * given, or an entry's missingField. Empty when nothing is missing. With
   * `skipUncaptured`, a fromContext entry that was neither given nor captured isn't
   * missing: a run will capture it. */
  std::string missingRequired(bool skipUncaptured = false) const;

  /** The index of `name`, or -1. */
  int indexOf(std::string_view name) const;
  /** The def of entry `i` as it is now: a dynamic one is resolved with the bag. */
  PropertyDef resolvedDef(int i) const;
  /** The indices, with those of dynamic defs last: the order to set them in. */
  litestl::util::Vector<int> setOrder() const;
  /** The value of `name`, or null if there is no such property. */
  const PropValue *get(std::string_view name) const;
  bool isSet(std::string_view name) const;

  /** Coerces `value` to the property's kind and stores it. An unknown name is NotFound,
   * with suggestions. Undefined on an Optional entry makes it "given as unset". */
  Status set(std::string_view name, const PropValue &value);
  Status setAt(int index, const PropValue &value);
  /** The same, with coerce with a Runtime: a pointer to a subtype of its target's struct
   * is taken. */
  Status set(const Runtime &rt, std::string_view name, const PropValue &value);
  Status setAt(const Runtime &rt, int index, const PropValue &value);
  /** Entry `index` as entry `fromIndex` of `from` is: its value, coerced to this entry's
   * def, whether it was given or given as unset or captured, and its missingField. An
   * entry `from` wasn't given and didn't capture resets this one. For a bag made again
   * from a command's def, whose values were coerced already and so can't show which
   * fields were given. */
  Status copyEntry(const Runtime &rt, int index, const PropertyBag &from, int fromIndex);
  /** Stores what a capture found for entry `index`, coerced as setAt does, and marks it
   * captured: a value is set (wasSet), and Undefined, on an Optional entry, leaves it
   * unset. */
  Status captureAt(const Runtime &rt, int index, const PropValue &value);
  /** Back to the unset value. */
  Status reset(std::string_view name);
  void resetAll();

  /** The first write of Undefined to an entry that isn't Optional that the bag refused
   * since clearRefused(), or ok. Kept because C++ commands often ignore an output write's
   * error: the executor fails a run whose outputs bag has one (plan 13 §4.3). */
  const Status &refused() const
  {
    return refused_;
  }
  void clearRefused()
  {
    refused_ = Status();
  }

  /** Bound opaque, with a copy constructor: scripts read bags through bind/'s
   * facades, and never write them (a recorded command's inputs are read again later). */
  static const litestl::binding::types::Struct<PropertyBag> *defineBindings();

private:
  struct Entry {
    PropertyDef def;
    PropValue value;
    bool wasSet = false;
    bool givenUnset = false;
    bool captured = false;
    litestl::util::string missingField;
  };
  static PropValue unsetValue(const PropertyDef &def);
  Status store(int i, const PropValue &value, const Runtime *rt);
  void clear(Entry &e);
  Status notFound(std::string_view name) const;

  litestl::util::Vector<Entry, 1> entries_;
  Status refused_;
};

} // namespace coredcc
