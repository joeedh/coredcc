/* What the object differential tests print of an object, and their checks (the object
 * schema plan's fourth and fifth reviews). */
#pragma once

#include "io_doc.h"

#include "coredcc/lib/read_fields.h"
#include "coredcc/scene/commands.h"
#include "coredcc/scene/object_layouts.h"

#include <string>

namespace scene_test {

inline std::string valText(const PropValue &v)
{
  char buf[96];
  switch (v.type()) {
  case PropValue::Type::Float:
    snprintf(buf, sizeof buf, "F%g", v.asFloat());
    return buf;
  case PropValue::Type::Int:
    snprintf(buf, sizeof buf, "I%lld", (long long)v.asInt());
    return buf;
  case PropValue::Type::String:
    return std::string("S'") + v.asString().c_str() + "'";
  default:
    snprintf(buf, sizeof buf, "T%d", int(v.type()));
    return buf;
  }
}

inline std::string kindOf(const BlockEntry &e)
{
  const std::string refs = e.refs.size() ? "+ref" : "";
  if (e.unknownTag == kKeptFieldTag) {
    if (!e.value.asBool()) {
      return "absent";
    }
    if (std::optional<PropValue> v = plainKeptValue(e)) {
      return valText(*v) + refs;
    }
    return "whole" + refs;
  }
  return e.unknownTag ? "whole" + refs : valText(e.value) + refs;
}

inline std::string chText(const ChannelBlock &c)
{
  std::string s;
  for (int i = 0; i < c.size(); i++) {
    char b[32];
    snprintf(b, sizeof b, "%s%g", i ? "," : "", c.get(i));
    s += b;
  }
  return s;
}

/* The state of `h`, as the header says; with `target`, its users and whether it lives. */
inline std::string state(const Library &lib, BlockHandle h, BlockHandle target = BlockHandle())
{
  if (!h || !lib.get(h) || !lib.get(h)->clientData()) {
    return "no object";
  }
  const Object &o = *static_cast<const Object *>(lib.get(h)->clientData());
  std::string s = std::string(o.transformType().c_str()) + " ch=[" + chText(o.channels) +
                  "] fields=[";
  for (const BlockEntry &e : o.unreadFields()) {
    s += " " + std::string(e.name.c_str()) + ":" + kindOf(e);
  }
  for (const BlockEntry &e : o.unread()) {
    s += " " + std::string(e.name.c_str()) + ":" + kindOf(e);
  }
  s += " ]";
  if (target) {
    s += " users=" + std::to_string(lib.get(target) ? int(lib.usersOf(target).size()) : -1);
  }
  const Status audit = lib.auditRelations();
  return audit.ok() ? s : s + " audit: " + audit.message();
}

inline void expect(const char *where, const std::string &got, const char *want)
{
  if (got != want) {
    printf("%s:\n  got  %s\n  want %s\n", where, got.c_str(), want);
  }
  test_assert(got == want);
}

inline Bytes saved(const Library &lib)
{
  Result<Bytes> b = saveLibrary(lib);
  must(b.status());
  return b.ok() ? *b : Bytes();
}

inline const TransformType &typeIn(IoDoc &d, const char *name)
{
  return *d.rt.ext<TransformRegistry>().find(name);
}

/* Build A's file: io.type of version 0 with `size` 2.5 and its `extra` 8, 9, 10. */
inline Bytes fileOfA(IoDoc &a, double size)
{
  const BlockHandle h = a.object("odd");
  Object &o = a.obj(h);
  o.setTransformType("io.type");
  o.channels = typeIn(a, "io.type").defaults();
  o.channels.set(1, size);
  o.channels.set(4, 8.0);
  o.channels.set(5, 9.0);
  o.channels.set(6, 10.0);
  return saved(*a.lib);
}

/* ObjectChanges: to another type with its defaults. */
inline void changeType(Context &ctx, BlockHandle h, const TransformType &t)
{
  ObjectChanges ch;
  ObjectChanges::Values v;
  const ChannelBlock c = t.defaults();
  const TypeId id = t.id();
  v.channels = &c;
  v.type = &id;
  must(ch.write(ctx, h, v));
}


/* A payload as this build writes it, by hand: `kept` before the layout of `type` (typed),
 * or the layout of an object that waits for `type` (its own fields alone). */
inline BlockPayload thisBuild(IoDoc &d, const UnreadFields &kept, const char *type, bool waiting)
{
  const TransformType &trs = typeIn(d, kTrsTransform);
  const FieldLayout *layout = d.rt.ext<ObjectLayouts>().typed(waiting ? trs : typeIn(d, type))->layout.get();
  Result<FieldLayout> own = FieldLayout::make(d.rt, typedRecord(type), [&] {
    Vector<PropertyDef> defs;
    for (int i = 0; i < layout->size(); i++) { /* the type's channels come first */
      if (detail::objectFieldOf(layout->def(i).apiName().c_str()) >= 0) {
        defs.append(layout->def(i));
      }
    }
    return defs;
  }());
  must(own.status());
  const FieldLayout &l = waiting ? *own : *layout;
  ValuesView v;
  for (int i = 0; i < l.size(); i++) {
    const bool typeField =
        detail::objectFieldOf(l.def(i).apiName().c_str()) == detail::kObjTransformType;
    v.values.append(typeField ? PropValue::ofString(type) : PropValue());
    v.cellOf.append(RefCell());
  }
  BlockWriter out(*d.lib);
  out.fields(l, v, kept);
  Result<BlockPayload> p = PayloadAccess::take(out, 2);
  must(p.status());
  return p.ok() ? std::move(p).value() : BlockPayload();
}

} // namespace scene_test
