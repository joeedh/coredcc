#pragma once

/* A scene document for the custom property tests (A5 plan, stage U1): an object O in the
 * scene, whose data is a test.Shape block S, and the helpers to add, read and write
 * custom properties. */

#include "command_doc.h"

#include "coredcc/api/resolve.h"
#include "coredcc/command/set_property.h"
#include "coredcc/scene/custom_properties.h"

#include <string>

namespace scene_test {

struct CustomDoc : CommandDoc {
  BlockHandle object_, shape;

  CustomDoc()
  {
    object_ = object("O");
    shape = shapeBlock("S", 1.0);
    setData(object_, shape);
  }
  /** The path of `name`'s value on O. */
  static std::string at(const std::string &name)
  {
    return "scene.objects[\"O\"].custom[\"" + name + "\"].value";
  }
  /** core.customProperty.add on `block`, which must work. */
  void add(BlockHandle block, const char *name, const char *kind, Inputs more = {})
  {
    must(tryAdd(block, name, kind, more).status());
  }
  Result<PropertyBag> tryAdd(BlockHandle block, const char *name, const char *kind, Inputs more = {})
  {
    const CommandDef *def = rt.ext<CommandRegistry>().find(kAddCustomPropertyCommand);
    PropertyBag in = def->newInputs();
    must(in.set("block", ptr(block)));
    must(in.set("name", PropValue::ofString(name)));
    must(in.set("kind", PropValue::ofString(kind)));
    for (const auto &[input, value] : more) {
      must(in.set(input, value));
    }
    starting(kAddCustomPropertyCommand);
    Result<PropertyBag> r = ex->run(*ctx, *def, std::move(in));
    if (r.ok()) {
      audited(kAddCustomPropertyCommand);
    }
    return r;
  }
  PropValue read(const std::string &path)
  {
    Result<PropValue> v = getValue(*ctx, path);
    if (!v.ok()) {
      fprintf(stderr, "read %s: %s\n", path.c_str(), v.status().message());
    }
    must(v.status());
    return *v;
  }
  /** An undoable write. */
  void write(const std::string &path, const PropValue &v)
  {
    starting("write");
    const Status s = setValueUndo(*ctx, path, v);
    if (!s.ok()) {
      fprintf(stderr, "write %s: %s\n", path.c_str(), s.message());
    }
    must(s);
    audited("write");
  }
};

inline PropValue str(const char *s)
{
  return PropValue::ofString(s);
}

} // namespace scene_test
