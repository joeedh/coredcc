/* Every unit family, 0 to kUnitFamilyCount, against every list that names families by hand
 * (docs/plans/2026-12-16-attachments-on-the-datapath.md, §9.4). The compiler finds a
 * switch that misses a family; nothing finds a list that does, but this test.
 *
 * - its name round-trips (unitFamilyName, unitFamilyOfName), and so does its def-data key
 *   (defdata::unitKey, and a def written and read again);
 * - core.customProperty.add's `unit` input has its key, as the family's number, and a
 *   property added with it has the family;
 * - the script binding names it;
 * - a family with more than one unit has a scene field and a coredcc.UnitSettings member,
 *   the same name, whose items are its units' names;
 * - every unit's name is an identifier (an item key of that member).
 *
 * The TS union (bind/ts/index.ts) is checked against the binding by
 * tests/wasm/enums.types.ts, in wasm-st-debug. */
#include "custom_doc.h"

#include "coredcc/api/format.h"
#include "coredcc/base/text.h"
#include "coredcc/props/def_data.h"
#include "coredcc/props/unit_settings.h"

#include "litestl/binding/binding_enum.h"

#include <cstdio>
#include <cstring>
#include <string>

test_init;

using namespace coredcc;
using namespace scene_test;
using litestl::util::Vector;

namespace {

Vector<BlockEntry> sceneEntries(CustomDoc &d)
{
  const Result<BlockPayload> p = writePayload(*d.lib, d.scene);
  must(p.status());
  BlockReader in(*d.lib, *p);
  Vector<BlockEntry> all;
  in.entries(all);
  return all;
}

void checkNames(UnitFamily f)
{
  const char *name = unitFamilyName(f);
  test_assert(strcmp(name, "?") != 0);
  test_assert(unitFamilyOfName(name) == f);
  const auto *bound = static_cast<const litestl::binding::types::Enum *>(
      litestl::binding::Binder<UnitFamily>::bind());
  test_assert(int(bound->items.size()) == kUnitFamilyCount);
  test_assert(int(f) < int(bound->items.size()) && bound->items[int(f)].value == int(f) &&
              strcmp(bound->items[int(f)].name.c_str(), name) == 0);
}

void checkDefData(CustomDoc &d, UnitFamily f)
{
  const char *key = defdata::unitKey(f);
  test_assert(strcmp(key, "?") != 0);
  const Result<PropValue> v = defToValue(PropertyDef::floatProp("x").unit(f), d.rt);
  must(v.status());
  bool ignored = true;
  const Result<PropertyDef> back = defFromValue(*v, d.rt, nullptr, &ignored);
  must(back.status());
  test_assert(!ignored && back->numeric()->unit == f);
}

void checkCustomProperty(CustomDoc &d, UnitFamily f)
{
  const CommandDef *def = d.rt.ext<CommandRegistry>().find(kAddCustomPropertyCommand);
  const EnumMeta *unit = nullptr;
  for (int i = 0; i < def->inputCount(); i++) {
    if (strcmp(def->inputDef(i).apiName().c_str(), "unit") == 0) {
      unit = def->inputDef(i).enumMeta();
    }
  }
  test_assert(unit && int(unit->items.size()) == kUnitFamilyCount);
  const EnumItem *item = unit ? unit->findValue(int(f)) : nullptr;
  test_assert(item && strcmp(item->key.c_str(), defdata::unitKey(f)) == 0);

  const std::string name = std::string("p") + std::to_string(int(f));
  d.add(d.object_,
        name.c_str(),
        "FLOAT",
        {{"unit", PropValue::ofString(defdata::unitKey(f))}});
  const Result<PropertyDef> meta = getMeta(*d.ctx, CustomDoc::at(name));
  must(meta.status());
  test_assert(meta->numeric()->unit == f);
}

/* Setting the display unit changes one field of the scene's payload. */
void checkSceneSetting(CustomDoc &d, UnitFamily f)
{
  for (int u = 0; u < UnitSettings::unitCount(f); u++) {
    const units::Unit unit = d.sc().units.unitAt(f, u);
    if (!isIdentifier(unit.name)) {
      fprintf(stderr, "%s: the unit name '%s' isn't an identifier\n",
              unitFamilyName(f), unit.name);
      test_assert(false);
    }
  }
  if (UnitSettings::unitCount(f) < 2) {
    return;
  }
  const int dflt = UnitSettings().displayIndex(f), other = dflt == 0 ? 1 : 0;
  const Vector<BlockEntry> before = sceneEntries(d);
  must(d.sc().units.setDisplayIndex(f, other));
  const Vector<BlockEntry> after = sceneEntries(d);
  must(d.sc().units.setDisplayIndex(f, dflt));
  test_assert(before.size() == after.size());
  int changed = 0;
  std::string field;
  for (int i = 0; i < int(before.size()) && i < int(after.size()); i++) {
    if (!(before[i].value == after[i].value)) {
      changed++;
      field = after[i].name.c_str();
      test_assert(after[i].value ==
                  PropValue::ofString(d.sc().units.unitAt(f, other).symbol));
    }
  }
  if (changed != 1) {
    fprintf(stderr, "%s: %d scene fields changed\n", unitFamilyName(f), changed);
  }
  test_assert(changed == 1);

  const ApiMember *m =
      d.rt.ext<ApiRegistry>().findMember(StructId::of(kUnitSettingsStruct), field);
  if (!m) {
    fprintf(stderr, "%s: no member '%s' of %s\n", unitFamilyName(f), field.c_str(),
            kUnitSettingsStruct);
  }
  test_assert(m && m->def().enumMeta());
  const EnumMeta *items = m ? m->def().enumMeta() : nullptr;
  test_assert(items && int(items->items.size()) == UnitSettings::unitCount(f));
  for (int u = 0; items && u < UnitSettings::unitCount(f); u++) {
    const EnumItem *it = items->findValue(u);
    test_assert(it && strcmp(it->key.c_str(), d.sc().units.unitAt(f, u).name) == 0);
  }
}

void testEveryFamily()
{
  CustomDoc d;
  for (int i = 0; i < kUnitFamilyCount; i++) {
    const UnitFamily f = UnitFamily(i);
    checkNames(f);
    checkDefData(d, f);
    checkCustomProperty(d, f);
    checkSceneSetting(d, f);
  }
  test_assert(!unitFamilyOfName(unitFamilyName(UnitFamily(kUnitFamilyCount))));
}

} // namespace

int main()
{
  testEveryFamily();
  return test_end();
}
