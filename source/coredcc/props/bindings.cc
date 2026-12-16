/* Binding descriptors for props' value types. */
#include "coredcc/props/bag.h"
#include "coredcc/props/units.h"
#include "coredcc/props/value.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

const litestl::binding::BindingBase *
litestl::binding::Binder<coredcc::PropValue::Type>::bind()
{
  using T = coredcc::PropValue::Type;
  static types::Enum *e = nullptr;
  if (!e) {
    alloc::PermanentGuard guard;
    e = new types::Enum("coredcc::PropValueType", sizeof(T));
    for (int i = 0; i <= int(T::Bytes); i++) {
      e->addItem(coredcc::propValueTypeName(T(i)), i);
    }
  }
  return e;
}

/* An enum whose items are 0 to `last`, named by `nameOf`. */
template <typename E>
static const litestl::binding::BindingBase *
bindNamedEnum(const char *name, E last, const char *(*nameOf)(E))
{
  litestl::alloc::PermanentGuard guard;
  auto *e = new litestl::binding::types::Enum(name, sizeof(E));
  for (int i = 0; i <= int(last); i++) {
    e->addItem(nameOf(E(i)), i);
  }
  return e;
}

const litestl::binding::BindingBase *litestl::binding::Binder<coredcc::PropKind>::bind()
{
  static const BindingBase *e = bindNamedEnum(
      "coredcc::PropKind", coredcc::PropKind::Bytes, coredcc::propKindName);
  return e;
}

const litestl::binding::BindingBase *litestl::binding::Binder<coredcc::PropSubtype>::bind()
{
  static const BindingBase *e = bindNamedEnum(
      "coredcc::PropSubtype", coredcc::PropSubtype::Password, coredcc::propSubtypeName);
  return e;
}

const litestl::binding::BindingBase *litestl::binding::Binder<coredcc::UnitFamily>::bind()
{
  static const BindingBase *e = bindNamedEnum(
      "coredcc::UnitFamily",
      coredcc::UnitFamily(coredcc::kUnitFamilyCount - 1),
      coredcc::unitFamilyName);
  return e;
}

namespace coredcc {

namespace lbt = litestl::binding::types;

const lbt::Struct<PropValue> *PropValue::defineBindings()
{
  static lbt::Struct<PropValue> *st = nullptr;
  if (!st) {
    litestl::alloc::PermanentGuard guard;
    st = new lbt::Struct<PropValue>("coredcc::PropValue", sizeof(PropValue));
    BIND_STRUCT_DEFAULT_CONSTRUCTOR(st);
    BIND_STRUCT_COPY_CONSTRUCTOR(st);
    BIND_STRUCT_METHOD(st, type, MARGS());
    BIND_STRUCT_METHOD(st, componentCount, MARGS());
  }
  return st;
}

const lbt::Struct<PropertyBag> *PropertyBag::defineBindings()
{
  static lbt::Struct<PropertyBag> *st = nullptr;
  if (!st) {
    litestl::alloc::PermanentGuard guard;
    st = new lbt::Struct<PropertyBag>("coredcc::PropertyBag", sizeof(PropertyBag));
    BIND_STRUCT_COPY_CONSTRUCTOR(st);
  }
  return st;
}

} // namespace coredcc
