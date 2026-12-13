#pragma once

/* What the tests of the structure key, values() and current() share (test_graph_flat_key,
 * test_graph_flat_current): a type with every sort of param, and the values as text. */

#include "flat_fixture.h"

#include <string>

namespace flat_fixture {

using Bytes = litestl::util::Vector<uint8_t>;

inline bool sameBytes(const Bytes &a, const Bytes &b)
{
  return a.size() == b.size() &&
         (a.size() == 0 || memcmp(a.data(), b.data(), size_t(a.size())) == 0);
}

inline std::string hex(const Hash128 &h)
{
  char s[40];
  snprintf(
      s, sizeof(s), "%016llx%016llx", (unsigned long long)h.hi, (unsigned long long)h.lo);
  return s;
}

/* `shader.ramp`: an input, a structural enum and string, a value float and list, and a
 * pointer. `base` numbers the enum's items, which files and keys write by name. */
inline void addRamp(World &w, int64_t base = 0)
{
  NodeTypeDef r("shader.ramp");
  r.kind(kShader)
      .input(PropertyDef::floatProp("a"))
      .param(PropertyDef::enumProp("mode")
                 .item("LINEAR", base)
                 .item("EASE", base + 1)
                 .defaultValue(PropValue::ofEnum(base)))
      .valueParam(PropertyDef::floatProp("factor").defaultValue(PropValue::ofFloat(0.5)))
      .valueParam(PropertyDef::listProp("stops", PropertyDef::floatProp("stop")))
      .param(PropertyDef::stringProp("attr"))
      .param(PropertyDef::pointerProp("image", kThingStruct))
      .output("value", "float")
      .output("other", "float");
  must(w.rt.ext<NodeTypeRegistry>().add(std::move(r)).status());
}

inline PropValue floats(std::vector<double> v)
{
  litestl::util::Vector<PropValue> items;
  for (double d : v) {
    items.append(PropValue::ofFloat(d));
  }
  return PropValue::ofList(std::move(items));
}

inline std::string text(const GraphValue &v)
{
  std::string s = graphValueTypeName(v.type());
  for (int i = 0; i < v.componentCount(); i++) {
    s += " " + std::to_string(v.components()[i]);
  }
  if (v.type() == GraphValue::Type::Bool) {
    s += v.asBool() ? " true" : " false";
  }
  if (v.type() == GraphValue::Type::Int) {
    s += " " + std::to_string(v.asInt());
  }
  if (v.type() == GraphValue::Type::String) {
    s += std::string(" '") + v.asString().c_str() + "'";
  }
  return s;
}

/* The entries of values(), each on a line: where, and what. */
inline std::string describeValues(const FlatGraph &f)
{
  std::string s;
  for (const FlatValue &v : f.values()) {
    s += std::to_string(int(v.kind)) + " n" + std::to_string(v.node) + " i" +
         std::to_string(v.index) + " f" + std::to_string(v.interfaceIndex) +
         (v.luminance ? " lum" : "") + ": ";
    switch (v.kind) {
    case FlatValue::Kind::ValueParam:
      s += v.param.toString().c_str();
      break;
    case FlatValue::Kind::Pointer:
      s += std::to_string(v.target.local.hi) + "/" + std::to_string(v.target.local.lo);
      break;
    default:
      s += text(v.value);
    }
    s += "\n";
  }
  return s;
}

/* Whether the values of two views with one key match as flat.h promises: kind, place
 * and type. */
inline bool sameShape(const FlatGraph &a, const FlatGraph &b)
{
  const litestl::util::Vector<FlatValue> x = a.values(), y = b.values();
  bool same = x.size() == y.size();
  for (int i = 0; same && i < int(x.size()); i++) {
    const FlatValue &p = x[i], &q = y[i];
    same = p.kind == q.kind && p.node == q.node && p.index == q.index &&
           p.interfaceIndex == q.interfaceIndex && p.value.type() == q.value.type() &&
           p.param.type() == q.param.type() &&
           (p.kind != FlatValue::Kind::RootInterface || p.luminance == q.luminance);
  }
  return same;
}

} // namespace flat_fixture
