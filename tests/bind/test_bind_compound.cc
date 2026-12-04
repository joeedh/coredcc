/* List, struct and bytes values as the script layer writes them in JSON. */
#include "coredcc/base/runtime.h"
#include "coredcc/bind/meta.h"
#include "coredcc/props/def.h"

#include "litestl/tests/test_util.h"

#include <cstdio>
#include <string>

test_init;

using namespace coredcc;
using litestl::util::Vector;

static bool has(const std::string &json, const char *needle)
{
  if (json.find(needle) != std::string::npos) {
    return true;
  }
  fprintf(stderr, "json was: %s\n", json.c_str());
  return false;
}

static std::string metaOf(const Runtime &rt, const PropertyDef &def)
{
  JsonWriter out;
  out.beginObject();
  writePropertyMeta(out, rt, def);
  out.endObject();
  return out.take();
}

static void test_property_meta()
{
  Runtime rt;
  Vector<PropertyDef> fields;
  fields.append(PropertyDef::floatProp("position").range(0, 1));
  fields.append(PropertyDef::enumProp("mode").item("A", 0).item("B", 1));
  const PropertyDef stop = PropertyDef::structProp("stop", std::move(fields));
  /* A struct value: its fields, and a default that is an object with the enum's key. */
  std::string json = metaOf(rt, stop);
  test_assert(has(json, "\"fields\":[{\"name\":\"position\""));
  test_assert(has(json, "\"default\":{\"position\":0,\"mode\":\"A\"}"));

  /* A list: the item def, the count range, and a default that is an array. */
  Vector<PropValue::Field> f;
  f.append({litestl::util::string("position"), PropValue::ofFloat(0.5)});
  f.append({litestl::util::string("mode"), PropValue::ofEnum(1)});
  Vector<PropValue> items;
  items.append(PropValue::ofStruct(std::move(f)));
  const PropertyDef ramp = PropertyDef::listProp("stops", PropertyDef(stop))
                               .countRange(1, 8)
                               .defaultValue(PropValue::ofList(std::move(items)));
  test_assert(ramp.validate().ok());
  json = metaOf(rt, ramp);
  test_assert(has(json, "\"item\":{\"name\":\"item\""));
  test_assert(has(json, "\"minCount\":1,\"maxCount\":8"));
  test_assert(has(json, "\"default\":[{\"position\":0.5,\"mode\":\"B\"}]"));
  /* The fields of the item are there too. */
  test_assert(has(json, "\"fields\":[{\"name\":\"position\""));

  const uint8_t raw[3] = {0x00, 0xff, 0x10};
  json = metaOf(rt,
                PropertyDef::bytesProp("key").maxSize(16).format("image/png").defaultValue(
                    PropValue::ofBytes(raw)));
  test_assert(has(json, "\"maxSize\":16,\"format\":\"image/png\""));
  test_assert(has(json, "\"default\":\"00ff10\""));
  json = metaOf(rt, PropertyDef::listProp("faces", PropertyDef::intProp("f")));
  test_assert(has(json, "\"default\":[]"));
}

int main()
{
  test_property_meta();
  return test_end();
}
