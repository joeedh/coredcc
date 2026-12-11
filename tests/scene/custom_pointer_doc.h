#pragma once

/* Custom properties that hold pointers (A5 plan, stage U3): a document with objects O, T
 * and U in the scene and a test.Shape block S, saved and loaded, and the helpers to add
 * the pointer kinds by their command and to read and write them by path. */

#include "custom_io_doc.h"

#include "coredcc/api/resolve.h"
#include "coredcc/command/set_property.h"

#include <string>

namespace scene_test {

inline constexpr const char *kObjectStruct = "coredcc.Object";

struct PointerDoc : CustomIoDoc {
  BlockHandle t, u, s;

  PointerDoc()
  {
    t = object("T", 2.0);
    u = object("U", 3.0);
    s = shapeBlock("S", 1.0);
    setData(u, s); /* so that S is saved */
  }
  /** core.customProperty.add of a list of pointers to `target` on `block`. */
  Result<PropertyBag> tryAddList(BlockHandle block, const char *name,
                                 const char *target = kObjectStruct)
  {
    return run(kAddCustomPropertyCommand, {{"block", ptr(block)},
                                           {"name", text(name)},
                                           {"kind", text("LIST")},
                                           {"itemKind", text("POINTER")},
                                           {"target", text(target)}});
  }
  void addList(BlockHandle block, const char *name, const char *target = kObjectStruct)
  {
    Result<PropertyBag> r = tryAddList(block, name, target);
    if (!r.ok()) {
      fprintf(stderr, "add %s: %s\n", name, r.status().message());
    }
    must(r.status());
    audited(kAddCustomPropertyCommand);
  }
  /** core.customProperty.add of a pointer to `target` on `block`. */
  Result<PropertyBag> tryAddPointer(BlockHandle block, const char *name,
                                    const char *target = kObjectStruct)
  {
    return run(kAddCustomPropertyCommand, {{"block", ptr(block)},
                                           {"name", text(name)},
                                           {"kind", text("POINTER")},
                                           {"target", text(target)}});
  }
  void addPointer(BlockHandle block, const char *name, const char *target = kObjectStruct)
  {
    Result<PropertyBag> r = tryAddPointer(block, name, target);
    if (!r.ok()) {
      fprintf(stderr, "add %s: %s\n", name, r.status().message());
    }
    must(r.status());
    audited(kAddCustomPropertyCommand);
  }
  PropValue read(const std::string &path)
  {
    Result<PropValue> v = getValue(*ctx, path);
    if (!v.ok()) {
      fprintf(stderr, "read %s: %s\n", path.c_str(), v.status().message());
    }
    must(v.status());
    return v.ok() ? *v : PropValue();
  }
  StatusCode readError(const std::string &path)
  {
    Result<PropValue> v = getValue(*ctx, path);
    return v.ok() ? StatusCode::Ok : v.status().code();
  }
  /** An undoable write, which must work. */
  void write(const std::string &path, const PropValue &v)
  {
    starting("write");
    const Status st = setValueUndo(*ctx, path, v);
    if (!st.ok()) {
      fprintf(stderr, "write %s: %s\n", path.c_str(), st.message());
    }
    must(st);
    audited("write");
  }
  /** An undoable write that must be refused, with nothing changed. */
  StatusCode refused(const std::string &path, const PropValue &v)
  {
    const int steps = history->size();
    const std::string was = describe();
    const Status st = setValueUndo(*ctx, path, v);
    test_assert(!st.ok() && history->size() == steps && describe() == was);
    return st.code();
  }
  PropValue list(std::initializer_list<BlockHandle> hs)
  {
    Vector<PropValue> items;
    for (BlockHandle h : hs) {
      items.append(h ? ptr(h) : PropValue());
    }
    return PropValue::ofList(std::move(items));
  }
  void remove(BlockHandle block, const char *name)
  {
    ok(kRemoveCustomPropertyCommand, {{"block", ptr(block)}, {"name", text(name)}});
  }
  void deleteBlock(BlockHandle h)
  {
    ok(kDeleteBlockCommand, {{"block", ptr(h)}});
  }
};

} // namespace scene_test
