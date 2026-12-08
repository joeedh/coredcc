/** \file
 * PropertyDef for List, StructValue and Bytes: the makers, validate() and coerce().
 */

#include "coredcc/props/def.h"

#include "coredcc/base/text.h"

#include <cstring>
#include <string>

namespace coredcc {

using litestl::util::string;
using litestl::util::Vector;

int StructMeta::count() const
{
  return fields ? int(fields->size()) : 0;
}

const PropertyDef &StructMeta::at(int i) const
{
  return (*fields)[i];
}

const PropertyDef *StructMeta::find(std::string_view name) const
{
  for (int i = 0; i < count(); i++) {
    if (name == at(i).apiName().c_str()) {
      return &at(i);
    }
  }
  return nullptr;
}

PropertyDef PropertyDef::listProp(std::string_view name, PropertyDef item)
{
  PropertyDef d(PropKind::List, name);
  /* The item's own name is "item", and so is its UI name unless one was given: two
   * lists whose item defs differ only in the name they were made with are the same. */
  if (item.uiName_ == lsString(uiNameFromApiName(item.apiName_.c_str()))) {
    item.uiName_ = lsString("Item");
  }
  item.apiName_ = lsString("item");
  std::get<ListMeta>(d.meta_).item = std::make_shared<const PropertyDef>(std::move(item));
  return d;
}

PropertyDef PropertyDef::structProp(std::string_view name, Vector<PropertyDef> fields)
{
  PropertyDef d(PropKind::StructValue, name);
  Vector<PropValue::Field> defaults;
  bool named = true;
  for (int i = 0; i < int(fields.size()); i++) {
    const PropertyDef &f = fields[i];
    for (int j = 0; j < i; j++) {
      named = named && !(fields[j].apiName() == f.apiName());
    }
    named = named && f.apiName().size() > 0;
    if (!f.isOptional()) {
      defaults.append({f.apiName(), f.defaultValue()}); /* an Optional one is absent */
    }
  }
  /* Fields that can't make a struct value are validate()'s to report. */
  if (Result<PropValue> v = named ? PropValue::makeStruct(std::move(defaults))
                                  : Result<PropValue>(PropValue::ofStruct({}));
      v.ok())
  {
    d.default_ = std::move(*v);
  }
  std::get<StructMeta>(d.meta_).fields =
      std::make_shared<const Vector<PropertyDef>>(std::move(fields));
  return d;
}

PropertyDef &PropertyDef::countRange(int64_t min, int64_t max)
{
  ListMeta *m = std::get_if<ListMeta>(&meta_);
  CDCC_CHECK(m != nullptr, "countRange on a property that isn't a List");
  m->minCount = min;
  m->maxCount = max;
  return *this;
}

PropertyDef &PropertyDef::maxSize(int64_t n)
{
  BytesMeta *m = std::get_if<BytesMeta>(&meta_);
  CDCC_CHECK(m != nullptr, "maxSize on a property that isn't Bytes");
  m->maxSize = n;
  return *this;
}

PropertyDef &PropertyDef::format(std::string_view tag)
{
  BytesMeta *m = std::get_if<BytesMeta>(&meta_);
  CDCC_CHECK(m != nullptr, "format on a property that isn't Bytes");
  m->format = lsString(tag);
  return *this;
}

bool PropertyDef::holdsPointer() const
{
  if (kind_ == PropKind::Pointer) {
    return true;
  }
  if (const ListMeta *m = listMeta()) {
    return m->item && m->item->holdsPointer();
  }
  if (const StructMeta *m = structMeta()) {
    for (int i = 0; i < m->count(); i++) {
      if (m->at(i).holdsPointer()) {
        return true;
      }
    }
  }
  return false;
}

bool PropertyDef::holdsEnum() const
{
  if (kind_ == PropKind::Enum || kind_ == PropKind::Flags) {
    return true;
  }
  if (const ListMeta *m = listMeta()) {
    return m->item && m->item->holdsEnum();
  }
  if (const StructMeta *m = structMeta()) {
    for (int i = 0; i < m->count(); i++) {
      if (m->at(i).holdsEnum()) {
        return true;
      }
    }
  }
  return false;
}

namespace {

/* How deep `def`'s values nest, as PropValue::depth() counts. Stops past the limit. */
int defDepth(const PropertyDef &def, int above)
{
  if (above > kValueMaxDepth) {
    return above;
  }
  if (const ListMeta *m = def.listMeta()) {
    return m->item ? defDepth(*m->item, above + 1) : above + 1;
  }
  if (const StructMeta *m = def.structMeta()) {
    int deepest = above + 1;
    for (int i = 0; i < m->count(); i++) {
      deepest = std::max(deepest, defDepth(m->at(i), above + 1));
    }
    return deepest;
  }
  return above;
}

/* What an item def or a field must be, beyond a valid def. */
Status
checkPart(const PropertyDef &part, const std::string &what, std::string &why, DefUse use)
{
  if (part.kind() == PropKind::Collection) {
    why = what + " can't be a Collection";
  } else if (part.isDynamic()) {
    why = what + " can't be dynamic";
  } else if (Status s =
                 part.validate(use == DefUse::CommandInput ? DefUse::CommandIo : use);
             !s.ok())
  {
    why = what + ": " + s.message();
  } else {
    return Status();
  }
  return Status::error(StatusCode::InvalidArgument, why.c_str());
}

} // namespace

Status
detail::placedError(const Status &inner, const std::string &place, const char *innerName)
{
  std::string_view msg = inner.message();
  const std::string_view own = innerName;
  if (msg.substr(0, own.size()) == own && msg.size() > own.size() &&
      (msg[own.size()] == ':' || msg[own.size()] == '[' || msg[own.size()] == '.'))
  {
    msg.remove_prefix(own.size());
  }
  std::string text = place;
  if (msg.empty() || (msg[0] != ':' && msg[0] != '[' && msg[0] != '.')) {
    text += ": ";
  }
  text += msg;
  Status out = Status::error(inner.code(), text.c_str());
  for (const string &s : inner.suggestions()) {
    out.suggest(s.c_str());
  }
  return out;
}

namespace {

Status placed(const Status &inner, const std::string &place, const char *innerName)
{
  return detail::placedError(inner, place, innerName);
}

Status mismatch(const PropertyDef &def, const PropValue &v)
{
  return Status::error(StatusCode::TypeMismatch,
                       (std::string(def.apiName().c_str()) + ": expected " +
                        propKindName(def.kind()) + ", got " + propValueTypeName(v.type()))
                           .c_str());
}

/* Whether a number alone is something `kind` takes, so that a vector may stand for a
 * list of it. A Vec3 for a list of Vec3 would be three vectors by broadcast. */
bool takesNumber(PropKind kind)
{
  return kind == PropKind::Int || kind == PropKind::Float || kind == PropKind::Bool ||
         kind == PropKind::Enum || kind == PropKind::Flags;
}

/* Whether coerce() would give `item` back as it is, for the items that are dear to copy
 * and cheap to check: an absent one, and a Pointer. False is "ask coerce()". */
bool fitsAsItIs(const PropertyDef &def, const PropValue &item)
{
  if (def.isDynamic()) {
    return false;
  }
  if (item.isUndefined()) {
    return def.isOptional();
  }
  const StableRef *ref = def.kind() == PropKind::Pointer ? item.tryPointer() : nullptr;
  if (!ref) {
    return false;
  }
  const StructId want = def.target()->target;
  return !(want && ref->type && ref->type != want);
}

Result<PropValue> coerceList(const PropertyDef &def, const PropValue &given)
{
  const ListMeta &m = *def.listMeta();
  const std::string name = def.apiName().c_str();
  if (!m.item) {
    return Status::error(StatusCode::FailedPrecondition,
                         (name + ": the list has no item def").c_str());
  }
  PropValue v = given;
  const PropValue::Type t = given.type();
  const bool vector = t == PropValue::Type::Vec2 || t == PropValue::Type::Vec3 ||
                      t == PropValue::Type::Vec4 || t == PropValue::Type::Mat4;
  if (vector && takesNumber(m.item->kind())) {
    double c[16];
    for (int i = 0; i < given.componentCount(); i++) {
      c[i] = given.component(i);
    }
    v = PropValue::ofNumbers({c, size_t(given.componentCount())});
  } else if (t != PropValue::Type::List) {
    return mismatch(def, given);
  }
  const size_t n = v.listSize();
  if (int64_t(n) < m.minCount || int64_t(n) > m.maxCount) {
    return Status::error(StatusCode::OutOfRange,
                         (name + ": " + std::to_string(n) + " items, and it takes " +
                          std::to_string(m.minCount) + " to " +
                          std::to_string(m.maxCount))
                             .c_str());
  }
  /* A list that conforms comes back as it is. `out` is made at the first item that
   * coerce() changes, from the items before it. */
  Vector<PropValue> out;
  bool changed = false;
  Status failed;
  v.listEach([&](size_t i, const PropValue &item) {
    if (fitsAsItIs(*m.item, item)) {
      if (changed) {
        out.append(item);
      }
      return true;
    }
    Result<PropValue> r = coerce(*m.item, item);
    if (!r.ok()) {
      failed = placed(r.status(), name + "[" + std::to_string(i) + "]", "item");
      return false;
    }
    if (!changed && *r != item) {
      changed = true;
      v.listEach([&](size_t j, const PropValue &before) {
        if (j < i) {
          out.append(before);
        }
        return j < i;
      });
    }
    if (changed) {
      out.append(std::move(*r));
    }
    return true;
  });
  if (!failed.ok()) {
    return failed;
  }
  if (!changed) {
    return v;
  }
  return PropValue::makeList(std::move(out));
}

Result<PropValue> coerceStruct(const PropertyDef &def, const PropValue &v)
{
  const StructMeta &m = *def.structMeta();
  const std::string name = def.apiName().c_str();
  if (v.type() != PropValue::Type::Struct) {
    return mismatch(def, v);
  }
  const size_t given = v.structSize();
  for (size_t i = 0; i < given; i++) {
    const char *field = v.structName(i).c_str();
    if (!m.find(field)) {
      std::string msg = name + ": no field ";
      appendQuoted(msg, field);
      Status err = Status::error(StatusCode::InvalidArgument, msg.c_str());
      Suggester sg(field);
      for (int j = 0; j < m.count(); j++) {
        sg.consider(m.at(j).apiName().c_str());
      }
      sg.addTo(err);
      return err;
    }
  }
  /* An absent Optional field stays absent, so only the fields that are there count. */
  Vector<PropValue::Field> out;
  bool changed = false;
  for (int i = 0; i < m.count(); i++) {
    const PropertyDef &f = m.at(i);
    const char *field = f.apiName().c_str();
    const int at = v.fieldIndex(field);
    if (at < 0) {
      if (!f.isOptional()) {
        out.append({f.apiName(), f.defaultValue()});
        changed = true;
      }
      continue;
    }
    const PropValue value = v.structValue(size_t(at));
    Result<PropValue> r = coerce(f, value);
    if (!r.ok()) {
      return placed(r.status(), name + "." + field, field);
    }
    changed = changed || at != int(out.size()) || *r != value;
    out.append({f.apiName(), std::move(*r)});
  }
  if (!changed) {
    return v;
  }
  return PropValue::makeStruct(std::move(out));
}

} // namespace

namespace detail {

Status validateCompound(const PropertyDef &def, std::string &why, DefUse use)
{
  auto fail = [&why](const std::string &text) {
    why = text;
    return Status::error(StatusCode::InvalidArgument, why.c_str());
  };
  if (const ListMeta *m = def.listMeta()) {
    if (!m->item) {
      return fail("a List needs an item def (listProp)");
    }
    CDCC_TRY(checkPart(*m->item, "the item def", why, use));
    /* An absent item is Undefined in its place, which only a pointer whose target can
     * go away needs; a struct value's absent field is left out instead. */
    if (m->item->kind() == PropKind::Pointer && !m->item->isOptional()) {
      return fail("a Pointer item def must be Optional: its target can go away");
    }
    if (m->item->kind() != PropKind::Pointer && m->item->isOptional()) {
      return fail("only a Pointer item def can be Optional");
    }
    if (m->minCount < 0 || m->minCount > m->maxCount ||
        m->maxCount > int64_t(kListMaxItems))
    {
      return fail("the count range must be ordered and within 0 to 2^24");
    }
  } else if (const StructMeta *st = def.structMeta()) {
    if (size_t(st->count()) > kStructMaxFields) {
      return fail("more than 2^16 fields");
    }
    for (int i = 0; i < st->count(); i++) {
      const std::string field = st->at(i).apiName().c_str();
      CDCC_TRY(checkPart(st->at(i), "field '" + field + "'", why, use));
      if (st->at(i).kind() == PropKind::Pointer && !st->at(i).isOptional()) {
        return fail("field '" + field + "' is a Pointer, so it must be Optional");
      }
      for (int j = 0; j < i; j++) {
        if (st->at(j).apiName() == st->at(i).apiName()) {
          return fail("two fields are called '" + field + "'");
        }
      }
    }
  } else if (const BytesMeta *bytes = def.bytesMeta()) {
    if (bytes->maxSize < 0 || bytes->maxSize > int64_t(kBytesMaxSize)) {
      return fail("maxSize must be within 0 to 64 MiB");
    }
    return Status();
  } else {
    return Status();
  }
  if (defDepth(def, 0) > kValueMaxDepth) {
    return fail("nested more than " + std::to_string(kValueMaxDepth) + " levels");
  }
  /* A pointer inside is a value nothing keeps: an input, an output, a computed member.
   * What would store it refuses it (ApiRegistry::add, BagRefs, a file, a node param). */
  return Status();
}

Result<PropValue> coerceCompound(const PropertyDef &def, const PropValue &v)
{
  if (def.kind() == PropKind::List) {
    return coerceList(def, v);
  }
  if (def.kind() == PropKind::StructValue) {
    return coerceStruct(def, v);
  }
  const std::optional<std::span<const uint8_t>> bytes = v.tryBytes();
  if (!bytes) {
    return mismatch(def, v);
  }
  const int64_t max = def.bytesMeta()->maxSize;
  if (int64_t(bytes->size()) > max) {
    return Status::error(StatusCode::OutOfRange,
                         (std::string(def.apiName().c_str()) + ": " +
                          std::to_string(bytes->size()) + " bytes, and it takes " +
                          std::to_string(max))
                             .c_str());
  }
  return v;
}

} // namespace detail

} // namespace coredcc
