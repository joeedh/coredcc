#include "coredcc/bind/napi/scan.h"

#include "litestl/binding/binding.h"
#include "litestl/binding/manager.h"

#include <cstring>

namespace coredcc::script::napi {

namespace lb = litestl::binding;
namespace lbt = litestl::binding::types;
using lb::BindingBase;
using lb::BindingType;
using litestl::util::string;
using litestl::util::Vector;

namespace {

const BindingBase *strip(const BindingBase *b)
{
  while (b && b->type == BindingType::ParentTemplParam) {
    b = static_cast<const lbt::ParentTemplateParam *>(b)->concreteType;
  }
  return b;
}

const lbt::_StructBase *asStruct(const BindingBase *b)
{
  b = strip(b);
  return b && b->type == BindingType::Struct ? static_cast<const lbt::_StructBase *>(b)
                                             : nullptr;
}

bool named(const lbt::_StructBase *st, const char *name)
{
  return st && strcmp(st->name.c_str(), name) == 0;
}

bool isScalar(const BindingBase *b)
{
  b = strip(b);
  return b->type == BindingType::Number || b->type == BindingType::Boolean ||
         b->type == BindingType::Enum;
}

bool isPointerToStruct(const BindingBase *b)
{
  b = strip(b);
  return b->type == BindingType::Pointer &&
         asStruct(static_cast<const lbt::Pointer *>(b)->ptrType) != nullptr;
}

const BindingBase *elementOf(const lbt::_StructBase *st)
{
  return strip(st->templateParams[0].type);
}

bool hasCopyConstructor(const lbt::_StructBase *st)
{
  for (const lbt::Constructor *c : st->constructors) {
    if (c->params.size() == 1 && c->params[0].type->type == BindingType::Reference &&
        static_cast<const lbt::Reference *>(c->params[0].type)
                ->refType->buildFullName() == st->buildFullName())
    {
      return true;
    }
  }
  return false;
}

/** What Runtime::assign takes: the elements of a Span or Vector built from a JS array. */
bool assignable(const BindingBase *b)
{
  return isScalar(b) || isPointerToStruct(b) ||
         named(asStruct(b), "litestl::util::String");
}

/* ---- calls from JS (napi_runtime.cc: marshal, marshalStruct, returnToJS) ---- */

const char *callParam(const BindingBase *t)
{
  t = strip(t);
  switch (t->type) {
  case BindingType::Number:
  case BindingType::Boolean:
  case BindingType::Enum:
    return nullptr;
  case BindingType::Struct: {
    const lbt::_StructBase *st = asStruct(t);
    if (named(st, "litestl::util::Span") || named(st, "litestl::util::Vector")) {
      return assignable(elementOf(st)) ? nullptr
                                       : "a container of elements JS can't assign";
    }
    return nullptr;
  }
  case BindingType::Reference: {
    const lbt::_StructBase *st =
        asStruct(static_cast<const lbt::Reference *>(t)->refType);
    return st ? callParam(st) : "a reference to a non-struct";
  }
  case BindingType::Pointer:
    return isPointerToStruct(t) ? nullptr : "a pointer to a non-struct";
  default:
    return "a kind the runtime doesn't marshal";
  }
}

const char *callReturn(const lbt::Method *m)
{
  const BindingBase *t = strip(m->returnType);
  if (!t) {
    return nullptr;
  }
  if (t->type == BindingType::Array) {
    return "a fixed array by value (its view would outlive the return buffer)";
  }
  if (t->type == BindingType::Union) {
    return "a union";
  }
  const lbt::_StructBase *st = asStruct(t);
  if (named(st, "litestl::util::Vector")) {
    const lbt::_StructBase *elem = asStruct(elementOf(st));
    if (elem && !named(elem, "litestl::util::String") && !hasCopyConstructor(elem)) {
      return "a vector of a struct without a copy constructor";
    }
  }
  if (t->type == BindingType::Pointer && m->returnPolicy == lbt::ReturnPolicy::Owned &&
      !isPointerToStruct(t))
  {
    return "an owned pointer to a non-struct";
  }
  return nullptr;
}

/* ---- interface slots, called from C++ (napi_foreign.cc: readArg, writeReturn) ---- */

const char *slotParam(const BindingBase *t)
{
  t = strip(t);
  switch (t->type) {
  case BindingType::Number:
  case BindingType::Boolean:
  case BindingType::Enum:
  case BindingType::Struct:
  case BindingType::Reference:
    return nullptr;
  case BindingType::Pointer:
    return isPointerToStruct(t) ? nullptr : "a pointer to a non-struct";
  default:
    return "a kind a slot can't take";
  }
}

const char *slotReturn(const lbt::Method *m)
{
  const BindingBase *t = strip(m->returnType);
  if (!t || isScalar(t)) {
    return nullptr;
  }
  if (m->returnPolicy == lbt::ReturnPolicy::Owned) {
    return "an owned return";
  }
  switch (t->type) {
  case BindingType::Pointer:
    return isPointerToStruct(t) ? nullptr : "a pointer to a non-struct";
  case BindingType::Struct: {
    const lbt::_StructBase *st = asStruct(t);
    if (named(st, "litestl::util::String")) {
      return nullptr;
    }
    if (named(st, "litestl::util::Vector")) {
      return isScalar(elementOf(st)) ? nullptr : "a vector of non-scalars";
    }
    return hasCopyConstructor(st) ? nullptr : "a struct without a copy constructor";
  }
  case BindingType::Reference:
    return "a reference";
  default:
    return "a kind a slot can't return";
  }
}

/* ---- fields, read by toJS and written by assign (napi_runtime.cc) ---- */

const char *fieldType(const BindingBase *t)
{
  t = strip(t);
  switch (t->type) {
  case BindingType::Number:
  case BindingType::Boolean:
  case BindingType::Enum:
  case BindingType::Struct:
  case BindingType::Array:
    return nullptr;
  case BindingType::Pointer:
    return isPointerToStruct(t) ? nullptr : "a pointer to a non-struct (assign can't write it)";
  case BindingType::Reference:
    return asStruct(static_cast<const lbt::Reference *>(t)->refType)
               ? nullptr
               : "a reference to a non-struct (assign can't write it)";
  default:
    return "a kind toJS reads as undefined";
  }
}

void report(Vector<string> &out,
            const string &where,
            const char *why,
            const BindingBase *t)
{
  if (why) {
    const string type = t ? strip(t)->buildFullName() : string("void");
    out.append(where + ": " + type + ", " + why);
  }
}

void scanMethod(Vector<string> &out, const string &owner, const lbt::Method *m, bool slot)
{
  const string where =
      owner.size() > 0 ? owner + "." + m->getJsName() : m->qualifiedJsName();
  for (const lbt::MethodParam &p : m->params) {
    report(out,
           where + "(" + p.name + ")",
           slot ? slotParam(p.type) : callParam(p.type),
           p.type);
  }
  report(out, where + " returns", slot ? slotReturn(m) : callReturn(m), m->returnType);
}

} // namespace

Vector<string> unsupportedSignatures(const lb::BindingManager &mgr)
{
  Vector<string> out;
  for (const lbt::Method *m : mgr.getFunctions()) {
    scanMethod(out, string(), m, false);
  }
  for (const BindingBase *b : mgr.getBindings().values()) {
    const lbt::_StructBase *st = asStruct(b);
    /* The runtime turns these into JS arrays and strings, so their own methods and
     * constructors (such as Vector's from a pointer and a count) never cross. */
    if (!st || named(st, "litestl::util::Vector") || named(st, "litestl::util::Span") ||
        named(st, "litestl::util::String") || named(st, "litestl::util::CString"))
    {
      continue;
    }
    const string owner = st->buildFullName();
    for (const lbt::StructMember &f : st->members) {
      report(out, owner + "." + f.name, fieldType(f.type), f.type);
    }
    /* An interface's methods are slots that C++ calls, and also methods JS can call on a
     * wrapper of the interface (its forwarders dispatch to the implementation). */
    for (const lbt::Method *m : st->methods) {
      scanMethod(out, owner, m, false);
      if (st->isInterface) {
        scanMethod(out, owner + " (slot)", m, true);
      }
    }
    for (const lbt::Constructor *c : st->constructors) {
      for (const lbt::ConstructorParam &p : c->params) {
        report(
            out, owner + "#" + c->name + "(" + p.name + ")", callParam(p.type), p.type);
      }
    }
  }
  return out;
}

} // namespace coredcc::script::napi
