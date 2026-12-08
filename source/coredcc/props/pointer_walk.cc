#include "coredcc/props/pointer_walk.h"

#include <utility>

namespace coredcc {

using litestl::util::Vector;

bool visitPointers(const PropValue &v, const PointerVisit &f)
{
  if (const StableRef *ref = v.tryPointer()) {
    return f(*ref);
  }
  if (!v.holdsPointer()) {
    return true;
  }
  if (v.type() == PropValue::Type::List) {
    return v.listEach([&](size_t, const PropValue &item) { return visitPointers(item, f); });
  }
  for (size_t i = 0; i < v.structSize(); i++) {
    if (!visitPointers(v.structValue(i), f)) {
      return false;
    }
  }
  return true;
}

namespace {

/* Whether anything in `v` was replaced; `out` is the new value only then. */
bool mapInto(const PropValue &v, const PointerMap &f, PropValue &out)
{
  if (const StableRef *ref = v.tryPointer()) {
    std::optional<PropValue> to = f(*ref);
    if (!to) {
      return false;
    }
    out = std::move(*to);
    return true;
  }
  if (!v.holdsPointer()) {
    return false;
  }
  if (v.type() == PropValue::Type::List) {
    /* `items` is made at the first item that changes, from the items before it. */
    Vector<PropValue> items;
    bool changed = false;
    v.listEach([&](size_t i, const PropValue &item) {
      PropValue mapped;
      const bool one = mapInto(item, f, mapped);
      if (one && !changed) {
        changed = true;
        v.listEach([&](size_t j, const PropValue &before) {
          if (j < i) {
            items.append(before);
          }
          return j < i;
        });
      }
      if (changed) {
        items.append(one ? std::move(mapped) : item);
      }
      return true;
    });
    if (changed) {
      out = PropValue::ofList(std::move(items));
    }
    return changed;
  }
  Vector<PropValue::Field> fields;
  bool changed = false;
  for (size_t i = 0; i < v.structSize(); i++) {
    PropValue value = v.structValue(i);
    PropValue mapped;
    const bool one = mapInto(value, f, mapped);
    changed = changed || one;
    fields.append({v.structName(i), one ? std::move(mapped) : std::move(value)});
  }
  if (changed) {
    out = PropValue::ofStruct(std::move(fields)); /* which leaves out an absent field */
  }
  return changed;
}

} // namespace

PropValue mapPointers(const PropValue &v, const PointerMap &f)
{
  PropValue out;
  return mapInto(v, f, out) ? out : v;
}

size_t countBlockPointers(const PropValue &v)
{
  size_t n = 0;
  visitPointers(v, [&](const StableRef &ref) {
    n += ref.owner.kind == OwnerKey::Kind::Block ? 1 : 0;
    return true;
  });
  return n;
}

} // namespace coredcc
