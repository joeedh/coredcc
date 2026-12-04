/* Active attributes in files and copies (A3b, stage B1): they are saved and loaded with a
 * block that coredcc saves, appended with it, and copied with a duplicate. */
#include "io_doc.h"

#include "coredcc/lib/duplicate.h"
#include "coredcc/scene/active_attributes.h"

test_init;

using namespace scene_test;

namespace {

const TypeId kActive = TypeId::of(kActiveAttributesType);

std::string active(const Library &lib, BlockHandle h, GeometryRole role)
{
  return std::string(activeAttribute(lib, h, role));
}

/* Objects are blocks coredcc saves. The function doesn't ask whether a block carries
 * geometry, so one stands in for a data block here. */
void testSaveAndLoad()
{
  IoDoc d;
  const BlockHandle a = d.object("a", 1.0), plain = d.object("plain", 2.0);
  must(setActiveAttribute(*d.lib, a, GeometryRole::Uv, "lightmap"));
  must(setActiveAttribute(*d.lib, a, GeometryRole::Normal, "hard:edge"));
  const Bytes bytes = save(*d.lib);

  Loaded l(d, bytes);
  const BlockHandle a2 = l.byName("a");
  test_assert(active(l.lib, a2, GeometryRole::Uv) == "lightmap");
  test_assert(active(l.lib, a2, GeometryRole::Tangent) == "lightmap");
  test_assert(active(l.lib, a2, GeometryRole::Normal) == "hard:edge");
  test_assert(active(l.lib, a2, GeometryRole::Color).empty());
  /* A block without names has no attachment, in memory or in the file. */
  test_assert(!l.lib.hasAttachment(l.byName("plain"), kActive));
  test_assert(!d.lib->hasAttachment(plain, kActive));
  /* Saved again, the names are still there. */
  Loaded again(d, save(l.lib));
  test_assert(active(again.lib, again.byName("a"), GeometryRole::Normal) == "hard:edge");
  test_assert(!again.lib.hasAttachment(again.byName("plain"), kActive));
}

void testAppend()
{
  IoDoc a, b;
  const BlockHandle x = a.object("x", 1.0);
  must(setActiveAttribute(*a.lib, x, GeometryRole::Color, "paint"));
  Result<AppendResult> r = appendLibrary(*b.ctx, view(save(*a.lib)));
  must(r.status());
  const BlockHandle x2 = b.lib->find(r->ids.find(a.idOf(x)));
  test_assert(bool(x2) && active(*b.lib, x2, GeometryRole::Color) == "paint");
}

void testDuplicate()
{
  IoDoc d;
  const BlockHandle a = d.object("a", 1.0);
  must(setActiveAttribute(*d.lib, a, GeometryRole::Uv, "lightmap"));
  const BlockId id = d.idOf(a);
  Result<IdMap> ids = duplicateBlocks(*d.lib, std::span<const BlockHandle>(&a, 1));
  must(ids.status());
  const BlockHandle copy = d.lib->find(ids->find(id));
  test_assert(copy != a && active(*d.lib, copy, GeometryRole::Uv) == "lightmap");
  /* Each has its own. */
  must(setActiveAttribute(*d.lib, copy, GeometryRole::Uv, ""));
  test_assert(!d.lib->hasAttachment(copy, kActive));
  test_assert(active(*d.lib, a, GeometryRole::Uv) == "lightmap");
}

} // namespace

int main()
{
  testSaveAndLoad();
  testAppend();
  testDuplicate();
  return test_end();
}
