/* core.customProperty.edit and CustomProperties::edit: a definition changed in its place
 * (docs/plans/2026-12-17-edit-custom-property.md): each part, what happens to the stored
 * value and the default, undo beside writes made outside the history, shared sets, files,
 * listeners, and parts a newer build wrote. */
#include "custom_doc.h"
#include "io_doc.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/lib/payload_migrators.h"
#include "coredcc/lib/unread_access.h"
#include "coredcc/props/def_data.h"
#include "coredcc/scene/custom/internal.h"

#include <cstring>
#include <limits>
#include <string>
#include <vector>

test_init;

using namespace scene_test;

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

PropValue flt(double v)
{
  return PropValue::ofFloat(v);
}

PropValue keys(std::initializer_list<const char *> names)
{
  Vector<PropValue> out;
  for (const char *n : names) {
    out.append(str(n));
  }
  return PropValue::ofList(std::move(out));
}

using Edit = std::vector<std::pair<const char *, PropValue>>;

struct EditDoc : CustomDoc {
  Status tryEdit(BlockHandle block, const char *name, const Edit &parts)
  {
    const CommandDef *def = rt.ext<CommandRegistry>().find(kEditCustomPropertyCommand);
    PropertyBag in = def->newInputs();
    must(in.set("block", ptr(block)));
    must(in.set("name", str(name)));
    for (const auto &[input, value] : parts) {
      must(in.set(input, value));
    }
    starting(kEditCustomPropertyCommand);
    const Status s = ex->run(*ctx, *def, std::move(in)).status();
    audited(kEditCustomPropertyCommand);
    return s;
  }
  void edit(const char *name, const Edit &parts)
  {
    const Status s = tryEdit(object_, name, parts);
    if (!s.ok()) {
      fprintf(stderr, "edit %s: %s\n", name, s.message());
    }
    test_assert(s.ok());
  }
  /* The edit is refused with a message that has `why`, and nothing changes. */
  bool refuses(const char *name, const Edit &parts, const char *why)
  {
    const std::string was = describe();
    const custom::DefSetPtr set = custom::setOf(*lib, object_);
    const int steps = history->size();
    const Status s = tryEdit(object_, name, parts);
    if (s.ok() || !strstr(s.message(), why)) {
      fprintf(stderr, "'%s' doesn't say '%s'\n", s.message(), why);
      return false;
    }
    return describe() == was && history->size() == steps &&
           custom::setOf(*lib, object_) == set && !rt.hasStickyError();
  }
  std::shared_ptr<const PropertyDef> def(const char *name)
  {
    return CustomProperties::find(*lib, object_, name);
  }
  PropValue stored(const char *name)
  {
    return CustomProperties::stored(*lib, object_, name);
  }
  /* A write outside the history. */
  void put(const char *name, const PropValue &v)
  {
    must(setValue(*ctx, at(name), v));
  }
  void healthy()
  {
    test_assert(!rt.hasStickyError() && history->validate().ok() && history->lastNotice().empty());
  }
};

} // namespace

/* Each part given, cleared and left alone. */
static void test_parts()
{
  EditDoc d;
  d.add(d.object_, "first", "INT");
  d.add(d.object_, "edgeSize", "FLOAT", {{"hardMin", flt(0)}, {"hardMax", flt(10)}, {"default", str("2")}});
  d.add(d.object_, "last", "INT");
  const std::string before = d.describe();
  d.edit("edgeSize",
         {{"uiName", str("Size")},
          {"description", str("How big")},
          {"subtype", str("DISTANCE")},
          {"unit", str("LENGTH")},
          {"displayUnit", str("cm")},
          {"hardMax", flt(20)},
          {"softMin", flt(1)},
          {"softMax", flt(5)},
          {"step", flt(0.5)},
          {"precision", PropValue::ofInt(1)},
          {"default", str("3")}});
  std::shared_ptr<const PropertyDef> def = d.def("edgeSize");
  const NumericMeta *m = def->numeric();
  test_assert(strcmp(def->uiName().c_str(), "Size") == 0 && strcmp(def->description().c_str(), "How big") == 0);
  test_assert(def->subtype() == PropSubtype::Distance && m->unit == UnitFamily::Length);
  test_assert(strcmp(m->displayUnit.c_str(), "cm") == 0 && m->precision == 1 && m->step == 0.5);
  test_assert(m->hardMin == 0 && m->hardMax == 20 && m->softMin == 1 && m->softMax == 5);
  /* Unset still, and in its place. */
  test_assert(d.stored("edgeSize").isUndefined() && d.read(d.at("edgeSize")) == flt(3));
  test_assert(d.read("scene.objects[\"O\"].custom[1].uiName") == str("Size"));
  const std::string after = d.describe();
  for (int i = 0; i < 2; i++) {
    d.undo();
    test_assert(d.describe() == before && d.read(d.at("edgeSize")) == flt(2));
    d.redo();
    test_assert(d.describe() == after && d.read(d.at("edgeSize")) == flt(3));
  }

  d.edit("edgeSize",
         {{"uiName", str("")}, {"description", str("")}, {"clear", str("HARD_MIN|HARD_MAX|SOFT_MIN|SOFT_MAX|DEFAULT")}});
  def = d.def("edgeSize");
  m = def->numeric();
  test_assert(strcmp(def->uiName().c_str(), "Edge Size") == 0 && def->description().size() == 0);
  test_assert(m->hardMin == -kInf && m->hardMax == kInf && m->softMin == -kInf && m->softMax == kInf);
  test_assert(d.read(d.at("edgeSize")) == flt(0) && m->step == 0.5 && m->unit == UnitFamily::Length);
  /* Another unit drops the display unit of the old one. */
  d.edit("edgeSize", {{"subtype", str("NONE")}, {"unit", str("TIME")}});
  test_assert(d.def("edgeSize")->numeric()->unit == UnitFamily::Time &&
              d.def("edgeSize")->numeric()->displayUnit.size() == 0);
  /* Optional, and back. */
  d.edit("edgeSize", {{"optional", PropValue::ofBool(true)}});
  test_assert(d.read(d.at("edgeSize")).isUndefined());
  d.edit("edgeSize", {{"optional", PropValue::ofBool(false)}, {"default", str("4")}});
  test_assert(d.read(d.at("edgeSize")) == flt(4));
  /* Of a list, the items'; and the name's own spelling as a UI name. */
  d.add(d.object_, "xs", "LIST", {{"itemKind", str("FLOAT")}, {"default", str("[1, 2]")}});
  d.edit("xs", {{"hardMax", flt(3)}, {"uiName", str("xs")}});
  test_assert(d.def("xs")->listMeta()->item->numeric()->hardMax == 3 && strcmp(d.def("xs")->uiName().c_str(), "xs") == 0);
  test_assert(d.read(d.at("xs")).listSize() == 2);
  /* A pointer's text. */
  d.add(d.object_, "p", "POINTER", {{"target", str("coredcc.Object")}});
  d.write(d.at("p"), d.ptr(d.object_));
  d.edit("p", {{"uiName", str("Friend")}});
  test_assert(!d.read(d.at("p")).isUndefined());
  d.undo();
  test_assert(!d.read(d.at("p")).isUndefined());
  d.healthy();
}

/* add has the two inputs it lacked. */
static void test_add_inputs()
{
  EditDoc d;
  d.add(d.object_, "x", "FLOAT", {{"precision", PropValue::ofInt(5)}, {"unit", str("LENGTH")}, {"displayUnit", str("cm")}});
  const NumericMeta *m = d.def("x")->numeric();
  test_assert(m->precision == 5 && strcmp(m->displayUnit.c_str(), "cm") == 0);
  test_assert(!d.tryAdd(d.object_, "y", "FLOAT", {{"displayUnit", str("cm")}}).ok());
  test_assert(!d.tryAdd(d.object_, "y", "STRING", {{"precision", PropValue::ofInt(1)}}).ok());
}

/* A value outside the new range is clamped; undo brings it back. */
static void test_clamp()
{
  EditDoc d;
  d.add(d.object_, "f", "FLOAT");
  d.add(d.object_, "v", "VEC3");
  d.add(d.object_, "xs", "LIST", {{"itemKind", str("INT")}});
  d.write(d.at("f"), flt(5));
  d.write(d.at("v"), PropValue::ofVec3(-5, 1, 5));
  const int64_t ints[] = {-5, 1, 5};
  const int64_t clamped[] = {-2, 1, 2};
  d.write(d.at("xs"), PropValue::ofInts(ints));
  const std::string before = d.describe();
  for (const char *name : {"f", "v", "xs"}) {
    d.edit(name, {{"hardMin", flt(-2)}, {"hardMax", flt(2)}});
  }
  test_assert(d.stored("f") == flt(2) && d.stored("v") == PropValue::ofVec3(-2, 1, 2));
  test_assert(d.stored("xs") == PropValue::ofInts(clamped));
  const std::string after = d.describe();
  for (int i = 0; i < 2; i++) {
    for (int k = 0; k < 3; k++) {
      d.undo();
    }
    test_assert(d.describe() == before && d.stored("f") == flt(5) && d.stored("xs") == PropValue::ofInts(ints));
    for (int k = 0; k < 3; k++) {
      d.redo();
    }
    test_assert(d.describe() == after && d.stored("f") == flt(2));
  }
  d.healthy();
}

/* Kept soft bounds follow the hard range. */
static void test_soft_bounds()
{
  struct Case {
    Edit edit;
    double min, max;
  };
  const Case cases[] = {
      {{{"hardMax", flt(5)}}, 1, 5},
      {{{"hardMin", flt(2)}, {"default", str("2")}}, 2, 8},
      {{{"hardMax", flt(1)}}, -kInf, kInf},                      /* nothing left */
      {{{"softMin", flt(9)}}, 9, kInf},                          /* contradicts the kept one */
      {{{"softMax", flt(0.5)}}, -kInf, 0.5},
      {{{"clear", str("SOFT_MIN")}}, -kInf, 8},
      {{{"softMin", flt(3)}, {"softMax", flt(3)}}, 3, 3},
  };
  for (const Case &c : cases) {
    EditDoc d;
    d.add(d.object_, "x", "FLOAT", {{"softMin", flt(1)}, {"softMax", flt(8)}});
    d.edit("x", c.edit);
    const NumericMeta *m = d.def("x")->numeric();
    if (m->softMin != c.min || m->softMax != c.max) {
      fprintf(stderr, "soft %g..%g, not %g..%g\n", m->softMin, m->softMax, c.min, c.max);
    }
    test_assert(m->softMin == c.min && m->softMax == c.max);
    /* Bounds that hold the soft range leave it. */
    d.edit("x", {{"hardMax", flt(100)}});
    test_assert(d.def("x")->numeric()->softMin == c.min);
  }
}

/* Items by key: a kept one keeps its number, and one removed isn't taken for a new one. */
static void test_items()
{
  EditDoc d;
  d.add(d.object_, "e", "ENUM", {{"items", keys({"A", "B", "C"})}});
  d.write(d.at("e"), str("C"));
  /* D doesn't get C's number, 2, so the value isn't D. */
  test_assert(d.refuses("e", {{"items", keys({"A", "B", "D"})}}, "uses 'C'"));
  d.write(d.at("e"), str("B"));
  d.edit("e", {{"items", keys({"D", "B", "A"})}});
  const EnumMeta *m = d.def("e")->enumMeta();
  test_assert(m->items.size() == 3 && m->findKey("D")->value == 3 && m->findKey("B")->value == 1 &&
              m->findKey("A")->value == 0);
  test_assert(strcmp(m->findKey("D")->uiName.c_str(), "D") == 0 && d.stored("e") == PropValue::ofEnum(1));
  /* The default stays A, which was the first item. */
  test_assert(d.def("e")->defaultValue() == PropValue::ofEnum(0));
  /* C's number is free by now. */
  d.edit("e", {{"items", keys({"D", "B", "A", "E"})}});
  test_assert(d.def("e")->enumMeta()->findKey("E")->value == 2);
  test_assert(d.refuses("e", {{"items", keys({"D", "B"})}}, "default"));
  d.edit("e", {{"items", keys({"D", "B"})}, {"default", str("D")}});
  test_assert(d.def("e")->defaultValue() == PropValue::ofEnum(3));

  /* Without a default of its own, and unset: the first item, and the new first one when
   * that goes. */
  d.add(d.object_, "u", "ENUM", {{"items", keys({"A", "B"})}});
  d.edit("u", {{"items", keys({"B", "A"})}});
  test_assert(d.read(d.at("u")) == PropValue::ofEnum(0));
  d.add(d.object_, "w", "ENUM", {{"items", keys({"A", "B"})}});
  d.edit("w", {{"items", keys({"B", "C"})}});
  test_assert(d.read(d.at("w")) == PropValue::ofEnum(1) && d.def("w")->enumMeta()->findKey("C")->value == 2);

  d.add(d.object_, "g", "FLAGS", {{"items", keys({"X", "Y", "Z"})}, {"default", str("\"X|Y\"")}});
  d.write(d.at("g"), str("Y|Z"));
  test_assert(d.refuses("g", {{"items", keys({"X", "Y"})}}, "uses 'Z'"));
  test_assert(d.refuses("g", {{"items", keys({"Y", "Z"})}}, "default"));
  d.edit("g", {{"items", keys({"Z", "W", "Y"})}, {"default", str("W")}});
  test_assert(d.stored("g") == PropValue::ofFlags(6) && d.def("g")->defaultValue() == PropValue::ofFlags(8));
  /* An Optional one has no default. */
  d.add(d.object_, "o", "ENUM", {{"items", keys({"A", "B"})}, {"optional", PropValue::ofBool(true)}});
  d.edit("o", {{"items", keys({"B", "A"})}});
  test_assert(d.read(d.at("o")).isUndefined());
  d.healthy();
}

static void test_refusals()
{
  EditDoc d;
  d.add(d.object_, "f", "FLOAT", {{"hardMin", flt(0)}, {"hardMax", flt(10)}, {"default", str("5")}});
  d.add(d.object_, "s", "STRING");
  d.add(d.object_, "o", "FLOAT", {{"optional", PropValue::ofBool(true)}});
  d.add(d.object_, "z", "FLOAT");
  d.add(d.object_, "xs", "LIST", {{"itemKind", str("FLOAT")}});
  d.add(d.object_, "e", "ENUM", {{"items", keys({"A", "B"})}});
  d.add(d.object_, "p", "POINTER", {{"target", str("coredcc.Object")}});
  test_assert(d.refuses("nope", {{"uiName", str("x")}}, "no custom property 'nope'"));
  test_assert(d.refuses("f", {}, "changes nothing"));
  test_assert(d.refuses("f", {{"hardMax", flt(10)}}, "changes nothing"));
  test_assert(d.refuses("z", {{"clear", str("HARD_MIN|DEFAULT")}}, "changes nothing"));
  test_assert(d.refuses("f", {{"hardMax", flt(4)}}, "give another default"));
  test_assert(d.refuses("f", {{"default", str("11")}}, "outside the range"));
  test_assert(d.refuses("f", {{"default", str("abc")}}, "default"));
  test_assert(d.refuses("f", {{"hardMax", flt(1)}, {"clear", str("HARD_MAX")}}, "both given and cleared"));
  test_assert(d.refuses("f", {{"hardMin", flt(11)}}, "empty"));
  test_assert(d.refuses("f", {{"softMax", flt(11)}}, "outside the hard range"));
  test_assert(d.refuses("f", {{"softMin", flt(kInf)}}, "outside the hard range"));
  test_assert(d.refuses("f", {{"softMax", flt(-kInf)}}, "outside the hard range"));
  test_assert(d.refuses("f", {{"softMin", flt(3)}, {"softMax", flt(2)}}, "empty"));
  test_assert(d.refuses("f", {{"optional", PropValue::ofBool(true)}}, "clear DEFAULT"));
  test_assert(d.refuses("f", {{"items", keys({"A"})}}, "only an ENUM or FLAGS"));
  test_assert(d.refuses("f", {{"displayUnit", str("cm")}}, "unit"));
  test_assert(d.refuses("s", {{"hardMin", flt(0)}}, "only for a numeric kind"));
  test_assert(d.refuses("s", {{"clear", str("HARD_MIN")}}, "only for a numeric kind"));
  test_assert(d.refuses("o", {{"default", str("1")}}, "Optional"));
  test_assert(d.refuses("o", {{"hardMin", flt(1)}}, "has to hold"));
  test_assert(d.refuses("z", {{"hardMin", flt(1)}}, "give a default"));
  test_assert(d.refuses("xs", {{"hardMin", flt(1)}}, "a new item has"));
  test_assert(d.refuses("e", {{"items", keys({})}}, "item"));
  test_assert(d.refuses("e", {{"items", keys({"A", "A"})}}, "A"));
  test_assert(d.refuses("p", {{"default", str("null")}}, "no default"));
  test_assert(d.refuses("p", {{"optional", PropValue::ofBool(false)}}, "Optional"));
  /* With a default, or the old one cleared, the same edits work. */
  d.edit("z", {{"hardMin", flt(1)}, {"default", str("1")}});
  d.edit("f", {{"optional", PropValue::ofBool(true)}, {"clear", str("DEFAULT")}});
  test_assert(d.def("f")->isOptional());
  d.healthy();
}

/* Two blocks with one definition but for a default given or not, where it is the kind's
 * own, share a set: making either Optional works. */
static void test_default_not_told_apart()
{
  EditDoc d;
  d.add(d.shape, "x", "FLOAT", {{"default", str("0")}});
  d.add(d.object_, "x", "FLOAT");
  test_assert(CustomProperties::shareDefinitions(*d.lib, d.shape, d.object_));
  d.edit("x", {{"optional", PropValue::ofBool(true)}});
  test_assert(d.def("x")->isOptional());
}

/* Writes outside the history, between the edit, its undo and its redo, stay. */
static void test_writes_outside_history()
{
  EditDoc d;
  d.add(d.object_, "f", "FLOAT");
  d.add(d.object_, "other", "FLOAT");
  d.write(d.at("f"), flt(5));
  d.edit("f", {{"hardMax", flt(3)}});
  d.put("other", flt(9));
  d.put("f", flt(1));
  d.undo();
  test_assert(d.stored("f") == flt(1) && d.stored("other") == flt(9));
  d.put("f", flt(10));
  d.redo();
  test_assert(d.stored("f") == flt(3));
  d.undo();
  test_assert(d.stored("f") == flt(10) && d.stored("other") == flt(9));

  /* A wider range undone: a value only it takes is clamped, though the edit changed none. */
  d.history->clear();
  d.add(d.object_, "g", "FLOAT", {{"hardMax", flt(1)}});
  d.edit("g", {{"hardMax", flt(9)}});
  d.put("g", flt(7));
  d.undo();
  test_assert(d.stored("g") == flt(1));
  /* An item that undo takes away: unset, not a failed undo. */
  d.add(d.object_, "e", "ENUM", {{"items", keys({"A", "B"})}});
  d.edit("e", {{"items", keys({"A", "B", "C"})}});
  d.put("e", str("C"));
  d.undo();
  test_assert(d.stored("e").isUndefined());
  d.put("e", str("B"));
  d.redo();
  test_assert(d.stored("e") == PropValue::ofEnum(1));
  d.healthy();
}

/* In a group with the other commands, undone and redone. */
static void test_group()
{
  EditDoc d;
  const std::string before = d.describe();
  {
    UndoGroup g(*d.ctx, "all");
    d.add(d.object_, "x", "INT");
    d.write(d.at("x"), PropValue::ofInt(8));
    d.edit("x", {{"hardMax", flt(5)}});
    d.write(d.at("x"), PropValue::ofInt(4));
    d.ok(kRenameCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("x")}, {"to", str("y")}});
    d.edit("y", {{"hardMax", flt(3)}});
    d.ok(kRemoveCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("y")}});
    must(g.end());
  }
  const std::string after = d.describe();
  for (int i = 0; i < 2; i++) {
    d.undo();
    test_assert(d.describe() == before);
    d.redo();
    test_assert(d.describe() == after);
    d.healthy();
  }
}

/* An edit leaves the other blocks that shared the set alone; the same edit of each makes
 * them share one again. */
static void test_shared_sets()
{
  EditDoc d;
  d.add(d.object_, "x", "FLOAT");
  d.add(d.shape, "x", "FLOAT");
  d.edit("x", {{"hardMax", flt(2)}});
  test_assert(!CustomProperties::shareDefinitions(*d.lib, d.object_, d.shape));
  test_assert(CustomProperties::find(*d.lib, d.shape, "x")->numeric()->hardMax == kInf);
  must(d.tryEdit(d.shape, "x", {{"hardMax", flt(2)}}));
  test_assert(CustomProperties::shareDefinitions(*d.lib, d.object_, d.shape));
  d.history->clear();
  test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == 1);
}

/* A listener that reads the value when it is told sees the clamped one; a watcher of the
 * value hears it. */
static void test_listeners()
{
  EditDoc d;
  d.add(d.object_, "x", "FLOAT");
  d.write(d.at("x"), flt(5));
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  bus.flush();
  std::vector<PropValue> inside, watched;
  ScopedConnection listener = bus.addChangeListener([&](const BusChange &c) {
    if (c.member == kCustomMember) {
      inside.push_back(d.stored("x"));
    }
  });
  Result<ScopedConnection> w = bus.watch(
      *d.ctx, d.at("x"), [&](const PropValue &v, const Status &) { watched.push_back(v); });
  must(w.status());
  d.edit("x", {{"hardMax", flt(3)}});
  bus.flush();
  test_assert(inside.size() == 1 && inside[0] == flt(3) && watched.size() == 1 && watched[0] == flt(3));
  d.undo();
  bus.flush();
  test_assert(inside.size() == 2 && inside[1] == flt(5) && watched.size() == 2 && watched[1] == flt(5));
}

/* The clamped value and the definition survive a save and a load, with nothing unread. */
static void test_files()
{
  EditDoc d;
  d.add(d.object_, "x", "FLOAT");
  d.add(d.object_, "e", "ENUM", {{"items", keys({"A", "B"})}});
  d.write(d.at("x"), flt(5));
  d.write(d.at("e"), str("B"));
  d.edit("x", {{"hardMax", flt(3)}, {"uiName", str("Ex")}});
  d.edit("e", {{"items", keys({"C", "B"})}});
  Result<BlockPayload> p = writeAttachmentPayload(*d.lib, d.object_, custom::attachmentType());
  must(p.status());
  BlockReader in(*d.lib, *p);
  Result<custom::Data *> data = custom::readData(d.rt, in);
  must(data.status());
  const custom::Slot *x = (*data)->find("x"), *e = (*data)->find("e");
  test_assert(!(*data)->hasUnread() && x && e && x->value == flt(3) && e->value == PropValue::ofEnum(1));
  test_assert(x && x->def->numeric()->hardMax == 3 && strcmp(x->def->uiName().c_str(), "Ex") == 0);
  litestl::alloc::Delete(*data);
}

/* What a newer build wrote in the definition stays, but for the part that is edited. */
static void test_newer_parts()
{
  EditDoc d;
  must(CustomProperties::add(*d.lib, d.object_, PropertyDef::floatProp("x")));
  const custom::DefSetPtr cur = custom::setOf(*d.lib, d.object_);
  custom::SetParts parts = cur->parts();
  Result<PropValue> v = defToValue(parts.defs[0], d.rt);
  must(v.status());
  PropValue data = *v;
  must(fieldedit::setField(data, "glow", PropValue::ofInt(7)));
  must(fieldedit::setField(data, "unit", str("TORQUE")));
  must(fieldedit::setField(data, "access", PropValue::ofInt(int64_t(1) << 40)));
  parts.data.append(data);
  Result<custom::DefSetPtr> set = custom::internSet(*d.lib, std::move(parts));
  must(set.status());
  must(custom::install(*d.lib, d.object_, cur, *set));
  const auto part = [&](const char *name) {
    const custom::DefSetPtr now = custom::setOf(*d.lib, d.object_);
    return now->data.size() == 1 ? now->data[0].field(name).value_or(PropValue()) : PropValue();
  };
  test_assert(d.refuses("x", {{"displayUnit", str("cm")}}, "newer build"));
  test_assert(d.refuses("x", {{"subtype", str("DISTANCE")}}, "newer build"));
  d.edit("x", {{"uiName", str("")}, {"hardMax", flt(4)}, {"optional", PropValue::ofBool(true)}});
  test_assert(part("glow") == PropValue::ofInt(7) && part("unit") == str("TORQUE"));
  test_assert(part("hardMax") == flt(4) && part("access") == PropValue::ofInt((int64_t(1) << 40) | 8));
  test_assert(part("uiName") == str("X") && d.def("x")->numeric()->hardMax == 4);
  d.edit("x", {{"unit", str("LENGTH")}});
  test_assert(part("glow") == PropValue::ofInt(7) && part("unit") == str("LENGTH"));
  /* An edit after a rename doesn't bring the old derived UI name back. */
  d.ok(kRenameCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("x")}, {"to", str("wide")}});
  d.edit("wide", {{"hardMax", flt(3)}});
  test_assert(strcmp(d.def("wide")->uiName().c_str(), "Wide") == 0 && part("glow") == PropValue::ofInt(7));
  test_assert(d.refuses("wide", {{"hardMax", flt(3)}}, "changes nothing"));
  for (int i = 0; i < 4; i++) {
    d.undo();
  }
  test_assert(custom::setOf(*d.lib, d.object_) == *set);
  /* The C++ call gives a whole definition: what is beside the old one goes. */
  d.history->clear();
  must(CustomProperties::edit(*d.lib, d.object_, PropertyDef::floatProp("x").range(0, 1)));
  test_assert(custom::setOf(*d.lib, d.object_)->data.size() == 0);
  /* Also with the definition it has. */
  must(custom::install(*d.lib, d.object_, custom::setOf(*d.lib, d.object_), *set));
  must(CustomProperties::edit(*d.lib, d.object_, *d.def("x")));
  test_assert(custom::setOf(*d.lib, d.object_)->data.size() == 0);
}

/* A property beside an unread field of its name: the field's value could become its own. */
static void test_unread_name()
{
  EditDoc d;
  d.add(d.object_, "x", "FLOAT");
  custom::Data *data = custom::dataOf(*d.lib, d.object_);
  BlockEntry e;
  e.name = "x";
  e.value = flt(5);
  data->unread = std::make_unique<UnreadFields>();
  detail::UnreadAccess::entries(*data->unread).append(e);
  test_assert(d.refuses("x", {{"uiName", str("y")}}, "newer build"));
}

static void test_cpp()
{
  EditDoc d;
  const auto edit = [&](const PropertyDef &def) {
    return CustomProperties::edit(*d.lib, d.object_, def).code();
  };
  must(CustomProperties::add(*d.lib, d.object_, PropertyDef::enumProp("e").item("A", 0).item("B", 1)));
  must(CustomProperties::add(*d.lib, d.object_, PropertyDef::stringProp("s")));
  d.put("e", str("B"));
  d.put("s", str("long"));
  /* Numbers as the caller likes: the value goes by key. */
  test_assert(edit(PropertyDef::enumProp("e").item("B", 0).item("A", 1)) == StatusCode::Ok);
  test_assert(d.stored("e") == PropValue::ofEnum(0));
  test_assert(edit(PropertyDef::enumProp("e").item("A", 0)) == StatusCode::InvalidArgument);
  test_assert(d.stored("e") == PropValue::ofEnum(0) && d.def("e")->enumMeta()->items.size() == 2);
  test_assert(edit(PropertyDef::stringProp("s").maxLength(2)) == StatusCode::OutOfRange);
  test_assert(edit(PropertyDef::stringProp("s")) == StatusCode::Ok); /* as it is */
  test_assert(edit(PropertyDef::intProp("s")) == StatusCode::InvalidArgument);
  test_assert(edit(PropertyDef::stringProp("nope")) == StatusCode::NotFound);
  test_assert(edit(PropertyDef::stringProp("s").access(PropAccess::ReadOnly)) == StatusCode::InvalidArgument);
  test_assert(CustomProperties::propertyCount(*d.lib, d.object_) == 2);

  /* Lists that only C++ makes, edited by the command: a least count, and an item's default. */
  const double one[] = {1};
  must(CustomProperties::add(*d.lib, d.object_, PropertyDef::listProp("n", PropertyDef::floatProp("item"))
                                                    .countRange(1, 3)
                                                    .defaultValue(PropValue::ofNumbers(one))));
  d.edit("n", {{"default", str("[2]")}});
  test_assert(d.read(d.at("n")).listItem(0) == flt(2));
  test_assert(d.refuses("n", {{"default", str("[1, 2, 3, 4]")}}, "3"));
  must(CustomProperties::add(
      *d.lib, d.object_,
      PropertyDef::listProp("m", PropertyDef::floatProp("item").range(1, 10).defaultValue(flt(5)))));
  d.edit("m", {{"hardMax", flt(20)}});
  test_assert(d.refuses("m", {{"hardMax", flt(4)}}, "has to hold 5"));
}

int main()
{
  test_parts();
  test_add_inputs();
  test_clamp();
  test_soft_bounds();
  test_items();
  test_refusals();
  test_default_not_told_apart();
  test_writes_outside_history();
  test_group();
  test_shared_sets();
  test_listeners();
  test_files();
  test_newer_parts();
  test_unread_name();
  test_cpp();
  return test_end();
}
