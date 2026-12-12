#pragma once

/* Shared by the tests of payload migrators (plan A5 §4.6, stage F3): test.Fld at versions
 * 1 to 3, the chain between them, and loading a file into a world of another version. */
#include "coredcc/base/kit.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/io/load.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/lib/payload_migrators.h"

#include "fields_fixture.h"

#include <cstring>
#include <memory>
#include <string>

namespace migrate_test {

using namespace fields_test;

/* Version 1 of test.Fld; version 2 renamed `rough` and doubled it; version 3 moved `tgt`
 * to `owner` and added `chars`, the length of `label`. */
inline Vector<PropertyDef> defsV1()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("rough"));
  d.append(PropertyDef::stringProp("label"));
  d.append(optPointer("tgt"));
  d.append(PropertyDef::listProp("links", optPointer("l")));
  return d;
}
inline Vector<PropertyDef> defsV2()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("roughness"));
  d.append(PropertyDef::stringProp("label"));
  d.append(optPointer("tgt"));
  d.append(PropertyDef::listProp("links", optPointer("l")));
  return d;
}
inline Vector<PropertyDef> defsV3()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("roughness"));
  d.append(PropertyDef::stringProp("label"));
  d.append(optPointer("owner"));
  d.append(PropertyDef::listProp("links", optPointer("l")));
  d.append(PropertyDef::intProp("chars"));
  return d;
}

/* Which migrators ran, in order, by their from-version. */
struct Log {
  Vector<uint32_t> ran;
  bool is(std::initializer_list<uint32_t> want) const
  {
    bool same = size_t(ran.size()) == want.size();
    int i = 0;
    for (uint32_t v : want) {
      same = same && ran[i++] == v;
    }
    if (!same) {
      std::string got;
      for (uint32_t v : ran) {
        got += std::to_string(v) + " ";
      }
      fprintf(stderr, "migrators ran: %s\n", got.c_str());
    }
    return same;
  }
};

inline PayloadMigrators::Fn m12(Log &log)
{
  return [&log](PropValue &f, const Library &) {
    log.ran.append(1);
    if (const std::optional<PropValue> r = f.field("rough")) {
      const std::optional<double> x = r->tryFloat();
      if (!x) {
        return Status::error(StatusCode::InvalidArgument, "rough isn't a number");
      }
      CDCC_TRY(fieldedit::removeField(f, "rough"));
      return fieldedit::setField(f, "roughness", PropValue::ofFloat(*x * 2));
    }
    return Status();
  };
}

inline PayloadMigrators::Fn m23(Log &log)
{
  return [&log](PropValue &f, const Library &) {
    log.ran.append(2);
    CDCC_TRY(fieldedit::renameField(f, "tgt", "owner"));
    if (const std::optional<PropValue> l = f.field("label")) {
      if (l->type() != PropValue::Type::String) {
        return Status::error(StatusCode::InvalidArgument, "label isn't a string");
      }
      return fieldedit::setField(f, "chars", PropValue::ofInt(int64_t(l->asString().size())));
    }
    return Status();
  };
}

inline void addChain(Runtime &rt,
                     Log &log,
                     PayloadKind kind = PayloadKind::Block,
                     const char *type = "test.Fld")
{
  PayloadMigrators &m = rt.ext<PayloadMigrators>();
  test_assert(m.add(kind, type, 1, m12(log)).ok());
  test_assert(m.add(kind, type, 2, m23(log)).ok());
}

/* A version 1 world with a root block h of every v1 field, pointing at a and b. */
struct V1 {
  FldWorld w{defsV1(), 1};
  BlockHandle a, b, h;
  BlockId ida, idb, id;
  explicit V1(Shape write = Shape::Fields)
  {
    a = w.doc(1, "a");
    b = w.doc(2, "b");
    h = w.make("h");
    w.root(h);
    w.set(h, "rough", PropValue::ofFloat(0.25));
    w.set(h, "label", PropValue::ofString("lamp"));
    w.set(h, "tgt", pointerTo(w.id(a)));
    w.set(h, "links", list({pointerTo(w.id(a)), PropValue(), pointerTo(w.id(b))}));
    w.fld.write = write;
    ida = w.id(a);
    idb = w.id(b);
    id = w.id(h);
  }
};

/* Loads `file` into a new world of `defs` at `version`; `setup` registers its migrators.
 */
inline std::unique_ptr<FldWorld>
loadInto(const Bytes &file,
         Vector<PropertyDef> defs,
         uint32_t version,
         const litestl::util::function<void(FldWorld &)> &setup,
         LoadReport *report = nullptr,
         Shape read = Shape::Fields)
{
  auto w = std::make_unique<FldWorld>(std::move(defs), version);
  w->fld.read = read;
  if (setup) {
    setup(*w);
  }
  LoadReport local;
  const Status s = w->load(file, report ? report : &local);
  test_assert(s.ok());
  if (!report && local.issues.total != 0) {
    fprintf(stderr, "%s", issueText(local.issues).c_str());
  }
  test_assert(report || local.issues.total == 0);
  return w;
}

inline std::string issuesOf(const LoadReport &r)
{
  return issueText(r.issues);
}

} // namespace migrate_test
