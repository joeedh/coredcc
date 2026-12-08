#pragma once

/* Shared by the tests of List, Struct and Bytes values: a list and a stop made
 * shortly, and a stop's def. */

#include "coredcc/base/bytes.h"
#include "coredcc/base/text.h"
#include "coredcc/props/bag.h"
#include "coredcc/props/def.h"
#include "coredcc/props/value.h"
#include "coredcc/props/value_io.h"

#include "litestl/tests/test_util.h"
#include "litestl/util/alloc.h"

#include <cstdio>
#include <cstring>
#include <string>

using namespace coredcc;
using litestl::util::Vector;
using Field = PropValue::Field;

inline bool hasMsg(const Status &s, const char *needle)
{
  if (strstr(s.message(), needle)) {
    return true;
  }
  fprintf(stderr, "message was: %s\n", s.message());
  return false;
}

inline litestl::util::string ls(const char *s)
{
  return litestl::util::string(s);
}

inline PropValue list(std::initializer_list<PropValue> items)
{
  Vector<PropValue> v;
  for (const PropValue &p : items) {
    v.append(p);
  }
  return PropValue::ofList(std::move(v));
}

inline PropValue stop(double position, double r)
{
  Vector<Field> f;
  f.append({ls("position"), PropValue::ofFloat(position)});
  f.append({ls("color"), PropValue::ofVec4(r, 0, 0, 1)});
  return PropValue::ofStruct(std::move(f));
}

inline PropertyDef stopDef(const char *name)
{
  Vector<PropertyDef> fields;
  fields.append(PropertyDef::floatProp("position").range(0, 1));
  fields.append(PropertyDef::vecProp("color", 4).defaultValue(PropValue::ofVec4(0, 0, 0, 1)));
  return PropertyDef::structProp(name, std::move(fields));
}
