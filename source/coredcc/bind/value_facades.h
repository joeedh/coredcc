#pragma once

/** \file
 * Script facades for list, struct and bytes values (docs/values.md). A script can't pass
 * a vector of values, so it fills a ValueParts and makes a list or a struct from it; a
 * list of numbers, and bytes, go across in one call as a typed array.
 */

#include "coredcc/bind/facades.h"

#include <cstdint>
#include <memory>
#include <span>

namespace litestl::binding {
struct BindingManager;
}

namespace coredcc::script {

/** The items of a list, or the fields of a struct, being put together. Copies share what
 * they hold, as a bound struct is copied on its way to a facade. */
class ValueParts {
public:
  struct Core;
  ValueParts();
  Core &core() const
  {
    return *core_;
  }
  static const litestl::binding::types::Struct<ValueParts> *defineBindings();

private:
  std::shared_ptr<Core> core_;
};

ValueParts newValueParts();
/** One more: a list's item, with `name` "", or a struct's field. */
Status valuePartsAdd(const ValueParts &parts, const string &name, const PropValue &value);
/** The list of what was added, in order. The parts are empty afterwards. Names are
 * ignored. */
ValueResult valueListMake(const ValueParts &parts);
/** The struct value of what was added. InvalidArgument for a name that is empty or given
 * twice. The parts are empty afterwards. */
ValueResult valueStructMake(const ValueParts &parts);
/** A list of Floats. */
ValueResult valueListOfNumbers(std::span<const double> numbers);
/** A list of Ints from whole numbers: InvalidArgument for one that isn't whole, or is
 * past 2^53, where a double no longer holds every integer. Add those one by one. */
ValueResult valueListOfInts(std::span<const double> numbers);
ValueResult valueBytesMake(std::span<const uint8_t> bytes);

/** The count, or InvalidArgument when `v` isn't a List. */
IntResult valueListSize(const PropValue &v);
/** OutOfRange past the end. */
ValueResult valueListItem(const PropValue &v, int32_t i);
/** What valueListNumbers can give without loss: 1 when every item is a Float, 2 when
 * every item is an Int within 2^53 either way, 0 otherwise. An empty list is 1. */
IntResult valueListNumberKind(const PropValue &v);
/** Every item into `out`, which has one place for each. InvalidArgument unless
 * valueListNumberKind isn't 0. */
Status valueListNumbers(const PropValue &v, std::span<double> out);

IntResult valueStructSize(const PropValue &v);
StringResult valueStructName(const PropValue &v, int32_t i);
ValueResult valueStructValue(const PropValue &v, int32_t i);

IntResult valueBytesSize(const PropValue &v);
/** The bytes into `out`, which has valueBytesSize places. */
Status valueBytesRead(const PropValue &v, std::span<uint8_t> out);

/** Adds ValueParts and the facades above to the bindings (manager.cc). */
void addValueBindings(litestl::binding::BindingManager *mgr);

} // namespace coredcc::script
