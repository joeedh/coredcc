#include "coredcc/props/bag.h"

#include "coredcc/base/text.h"

#include <optional>
#include <string>

namespace coredcc {

namespace {

/* Whether a value of `def` can hold a struct value, so that a field can be missing. */
bool holdsStruct(const PropertyDef &def)
{
  const ListMeta *m = def.listMeta();
  return def.kind() == PropKind::StructValue || (m && m->item && holdsStruct(*m->item));
}

/* The first required field of `def` that `given` lacks, at any depth, as a place under
 * `place` (`ramp.stops[1].position`); empty when it lacks none. */
std::string firstMissingField(const PropertyDef &def,
                              const PropValue &given,
                              const std::string &place)
{
  if (const StructMeta *m = def.structMeta();
      m && given.type() == PropValue::Type::Struct)
  {
    for (int i = 0; i < m->count(); i++) {
      const PropertyDef &f = m->at(i);
      const std::string at = place + "." + f.apiName().c_str();
      std::optional<PropValue> v = given.field(f.apiName().c_str());
      if (!v) {
        if (f.isRequired()) {
          return at;
        }
        continue;
      }
      if (holdsStruct(f)) {
        if (std::string missing = firstMissingField(f, *v, at); !missing.empty()) {
          return missing;
        }
      }
    }
  }
  const ListMeta *m = def.listMeta();
  if (m && m->item && holdsStruct(*m->item) && given.type() == PropValue::Type::List) {
    for (size_t i = 0; i < given.listSize(); i++) {
      const std::string at = place + "[" + std::to_string(i) + "]";
      if (std::string missing = firstMissingField(*m->item, given.listItem(i), at);
          !missing.empty())
      {
        return missing;
      }
    }
  }
  return "";
}

} // namespace

PropValue PropertyBag::unsetValue(const PropertyDef &def)
{
  return def.hasAccess(PropAccess::Optional) ? PropValue() : def.defaultValue();
}

void PropertyBag::clear(Entry &e)
{
  e.value = unsetValue(e.def);
  e.wasSet = false;
  e.givenUnset = false;
  e.captured = false;
  e.missingField = litestl::util::string();
}

std::string PropertyBag::missingRequired(bool skipUncaptured) const
{
  for (const Entry &e : entries_) {
    if (skipUncaptured && e.def.isFromContext() && !e.wasSet && !e.givenUnset &&
        !e.captured)
    {
      continue;
    }
    if (e.def.isRequired() && !e.wasSet) {
      return e.def.apiName().c_str();
    }
    if (e.missingField.size() > 0) {
      return e.missingField.c_str();
    }
  }
  return "";
}

Status PropertyBag::add(PropertyDef def, DefUse use)
{
  CDCC_TRY(def.validate(use));
  if (indexOf(def.apiName().c_str()) >= 0) {
    return Status::error(
        StatusCode::AlreadyExists,
        (std::string("property '") + def.apiName().c_str() + "' is already in the bag")
            .c_str());
  }
  PropValue v = unsetValue(def);
  entries_.append(Entry{std::move(def), std::move(v), false, false, false, {}});
  return Status();
}

int PropertyBag::indexOf(std::string_view name) const
{
  for (int i = 0; i < int(entries_.size()); i++) {
    if (name == entries_[i].def.apiName().c_str()) {
      return i;
    }
  }
  return -1;
}

const PropValue *PropertyBag::get(std::string_view name) const
{
  const int i = indexOf(name);
  return i >= 0 ? &entries_[i].value : nullptr;
}

PropertyDef PropertyBag::resolvedDef(int i) const
{
  const PropertyDef &d = def(i);
  return d.isDynamic() ? d.resolved(this) : d;
}

litestl::util::Vector<int> PropertyBag::setOrder() const
{
  litestl::util::Vector<int> out;
  for (bool dynamic : {false, true}) {
    for (int i = 0; i < size(); i++) {
      if (def(i).isDynamic() == dynamic) {
        out.append(i);
      }
    }
  }
  return out;
}

bool PropertyBag::isSet(std::string_view name) const
{
  const int i = indexOf(name);
  return i >= 0 && entries_[i].wasSet;
}

Status PropertyBag::notFound(std::string_view name) const
{
  Status err =
      Status::error(StatusCode::NotFound,
                    (std::string("no property '") + std::string(name) + "'").c_str());
  Suggester sg(name);
  for (const Entry &e : entries_) {
    sg.consider(e.def.apiName().c_str());
  }
  sg.addTo(err);
  return err;
}

Status PropertyBag::set(std::string_view name, const PropValue &value)
{
  const int i = indexOf(name);
  if (i < 0) {
    return notFound(name);
  }
  return setAt(i, value);
}

Status PropertyBag::setAt(int i, const PropValue &value)
{
  return store(i, value, nullptr);
}

Status PropertyBag::set(const Runtime &rt, std::string_view name, const PropValue &value)
{
  const int i = indexOf(name);
  if (i < 0) {
    return notFound(name);
  }
  return store(i, value, &rt);
}

Status PropertyBag::setAt(const Runtime &rt, int i, const PropValue &value)
{
  return store(i, value, &rt);
}

Status PropertyBag::store(int i, const PropValue &value, const Runtime *rt)
{
  CDCC_CHECK(i >= 0 && i < size(), "PropertyBag::setAt index out of range");
  Entry &e = entries_[i];
  if (value.isUndefined() && e.def.hasAccess(PropAccess::Optional)) {
    clear(e);
    e.givenUnset = true;
    return Status();
  }
  const PropertyDef def = resolvedDef(i);
  Result<PropValue> v = rt ? coerce(*rt, def, value) : coerce(def, value);
  if (!v.ok()) {
    if (value.isUndefined() && refused_.ok()) {
      refused_ = v.status();
    }
    return v.status();
  }
  /* From the value as given: coerce has filled the missing fields in. */
  const std::string missing =
      holdsStruct(def) ? firstMissingField(def, value, def.apiName().c_str()) : "";
  e.value = std::move(v).value();
  e.wasSet = true;
  e.givenUnset = false;
  e.captured = false;
  e.missingField = lsString(missing);
  return Status();
}

Status PropertyBag::captureAt(const Runtime &rt, int i, const PropValue &value)
{
  CDCC_CHECK(i >= 0 && i < size(), "PropertyBag::captureAt index out of range");
  if (value.isUndefined() && entries_[i].def.hasAccess(PropAccess::Optional)) {
    clear(entries_[i]);
  } else {
    CDCC_TRY(store(i, value, &rt));
  }
  entries_[i].captured = true;
  return Status();
}

Status PropertyBag::copyEntry(const Runtime &rt,
                              int index,
                              const PropertyBag &from,
                              int fromIndex)
{
  CDCC_CHECK(index >= 0 && index < size(), "PropertyBag::copyEntry index out of range");
  if (from.givenUnset(fromIndex)) {
    return store(index, PropValue(), &rt);
  }
  if (!from.wasSet(fromIndex)) {
    clear(entries_[index]);
    entries_[index].captured = from.captured(fromIndex);
    return Status();
  }
  CDCC_TRY(store(index, from.value(fromIndex), &rt));
  if (from.missingField(fromIndex).size() > 0) {
    entries_[index].missingField = from.missingField(fromIndex);
  }
  entries_[index].captured = from.captured(fromIndex);
  return Status();
}

Status PropertyBag::reset(std::string_view name)
{
  const int i = indexOf(name);
  if (i < 0) {
    return notFound(name);
  }
  clear(entries_[i]);
  return Status();
}

void PropertyBag::resetAll()
{
  for (Entry &e : entries_) {
    clear(e);
  }
}

} // namespace coredcc
