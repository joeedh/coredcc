#include "coredcc/bind/geometry_facades.h"

#include "coredcc/bind/checked.h"
#include "coredcc/api/ref_text.h"
#include "coredcc/bind/detail.h"
#include "coredcc/lib/provider.h"
#include "coredcc/lib/registry.h"
#include "coredcc/scene/active_attributes.h"

#include "litestl/binding/binding.h"
#include "litestl/binding/manager.h"
#include "litestl/util/alloc.h"

#include <string>

namespace coredcc::script {

using detail::error;
using detail::view;

namespace {

const GeometryRuns &runsOf(const GeometrySink &sink, int32_t array)
{
  if (array == kGeometryPositions) {
    return sink.positionRuns();
  }
  if (array == kGeometryIndices) {
    return sink.indexRuns();
  }
  if (array == kGeometryMaterials) {
    return sink.materialRuns();
  }
  /* None, for an attribute that doesn't exist. */
  return sink.attributeRuns(array);
}

} // namespace

Status geometrySinkWritePositions(GeometrySink &sink,
                                  uint32_t first,
                                  std::span<const float> values)
{
  return sink.writePositions(first, values);
}

Status
geometrySinkWriteIndices(GeometrySink &sink, uint32_t first, std::span<const uint32_t> values)
{
  return sink.writeIndices(first, values);
}

Status geometrySinkWriteMaterials(GeometrySink &sink,
                                  uint32_t first,
                                  std::span<const uint32_t> numbers)
{
  return sink.writeMaterials(first, numbers);
}

Status geometrySinkWriteAttribute(GeometrySink &sink,
                                  int32_t attribute,
                                  uint32_t first,
                                  std::span<const float> values)
{
  return sink.writeAttribute(attribute, first, values);
}

string geometrySinkAttributeName(const GeometrySink &sink, int32_t attribute)
{
  const std::string_view name = sink.attributeName(attribute);
  return string(std::string(name).c_str());
}

void geometrySinkSetBounds(GeometrySink &sink,
                           double minX,
                           double minY,
                           double minZ,
                           double maxX,
                           double maxY,
                           double maxZ)
{
  Box3d box;
  box.put(0, minX, maxX);
  box.put(1, minY, maxY);
  box.put(2, minZ, maxZ);
  sink.setBounds(box);
}

int32_t geometrySinkRunCount(const GeometrySink &sink, int32_t array)
{
  return int32_t(runsOf(sink, array).size());
}

Status geometrySinkReadRuns(const GeometrySink &sink, int32_t array, std::span<uint32_t> out)
{
  const GeometryRuns &runs = runsOf(sink, array);
  if (out.size() != size_t(runs.size()) * 2) {
    return error(StatusCode::InvalidArgument,
                 "geometrySinkReadRuns: " + std::to_string(runs.size()) +
                     " runs need " + std::to_string(size_t(runs.size()) * 2) +
                     " numbers, not " + std::to_string(out.size()));
  }
  size_t at = 0;
  for (const GeometryRun &r : runs) {
    out[at++] = r.first;
    out[at++] = r.count;
  }
  return Status();
}

Status geometryChangesAttribute(GeometryChangeSink &sink,
                                const string &name,
                                uint32_t first,
                                uint32_t count)
{
  return sink.attribute(view(name), first, count);
}

Status materialNamesAdd(MaterialNames &names, const string &name)
{
  return names.add(view(name));
}

namespace {

/* The block that pointer text names, and the role a name is: null and None for neither. */
struct ActiveTarget {
  BlockHandle block;
  GeometryRole role = GeometryRole::None;
  Status status;
};

ActiveTarget activeTarget(Context &ctx,
                          const char *what,
                          const string &block,
                          const string &role,
                          const char *roles)
{
  ActiveTarget t;
  /* The command's keys are upper case (UV); either spelling is taken. */
  std::string lower(view(role));
  for (char &c : lower) {
    c = c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
  }
  const GeometryName parsed = parseGeometryName(lower);
  t.role = parsed.set.empty() ? parsed.role : GeometryRole::None;
  if (t.role == GeometryRole::Face) {
    t.role = GeometryRole::None; /* it has no sets, so none is active */
  }
  Library *lib = ctx.library();
  if (!lib) {
    t.status = error(StatusCode::FailedPrecondition,
                     std::string(what) + ": the context has no library");
    return t;
  }
  Result<StableRef> ref = parseRef(ctx.runtime(), view(block));
  t.block = lib && ref.ok() && ref->owner.kind == OwnerKey::Kind::Block && ref->key.size() == 0
                ? lib->find(ref->owner.block)
                : BlockHandle();
  if (!t.block) {
    t.status = error(StatusCode::NotFound,
                     std::string(what) + ": '" + block.c_str() + "' isn't a block");
  } else if (t.role == GeometryRole::None) {
    t.status = error(StatusCode::InvalidArgument,
                     std::string(what) + ": '" + role.c_str() + "' isn't a role (" + roles + ")");
  }
  return t;
}

} // namespace

StringResult activeAttribute(Context &ctx, const string &block, const string &role)
{
  if (Status s = detail::slotGate(ctx, "activeAttribute", {}, detail::Gate::Read); !s.ok()) {
    return detail::failed<StringResult>(std::move(s));
  }
  ActiveTarget t =
      activeTarget(ctx, "activeAttribute", block, role, "uv, color, normal, tangent");
  if (!t.status.ok()) {
    return detail::failed<StringResult>(std::move(t.status));
  }
  const std::string_view set = coredcc::activeAttribute(*ctx.library(), t.block, t.role);
  return detail::ok<StringResult>(string(std::string(set).c_str()));
}

Status setActiveAttribute(Context &ctx,
                          const string &block,
                          const string &role,
                          const string &set)
{
  CDCC_TRY(detail::slotGate(ctx, "setActiveAttribute", {}));
  CDCC_TRY(ctx.runtime().busyIfEvaluating("setActiveAttribute"));
  ActiveTarget t = activeTarget(ctx, "setActiveAttribute", block, role, "uv, color, normal");
  CDCC_TRY(t.status);
  if (t.role == GeometryRole::Tangent) {
    return error(StatusCode::InvalidArgument,
                 "setActiveAttribute: 'tangent' has no set of its own: it reads the UV set's");
  }
  /* A block coredcc saves has its names saved with it, and may have steps in the history
   * that a name appearing or going outside it would break. Only a host's own are restored
   * this way. */
  const Library &lib = *ctx.library();
  const BlockProvider provider =
      ctx.runtime().ext<BlockTypeRegistry>().provider(lib.get(t.block)->type());
  if (provider && provider.hasSerialize()) {
    return error(StatusCode::FailedPrecondition,
                 "setActiveAttribute: coredcc saves this block, and its active attributes "
                 "with it; change them with undo (core.attribute.setActive, or set the path)");
  }
  return coredcc::setActiveAttribute(*ctx.library(), t.block, t.role, view(set));
}

void addGeometryBindings(litestl::binding::BindingManager *mgr)
{
  using litestl::binding::Bind;
  litestl::alloc::PermanentGuard guard;
  mgr->add(Bind<GeometrySink>());
  mgr->add(Bind<GeometryChangeSink>());
  mgr->add(Bind<MaterialNames>());
  BIND_FACADE(mgr,
              "coredcc::geometrySinkWritePositions",
              script::geometrySinkWritePositions,
              MARGS("sink", "first", "values"));
  BIND_FACADE(mgr,
              "coredcc::geometrySinkWriteIndices",
              script::geometrySinkWriteIndices,
              MARGS("sink", "first", "values"));
  BIND_FACADE(mgr,
              "coredcc::geometrySinkWriteMaterials",
              script::geometrySinkWriteMaterials,
              MARGS("sink", "first", "numbers"));
  BIND_FACADE(mgr,
              "coredcc::geometrySinkWriteAttribute",
              script::geometrySinkWriteAttribute,
              MARGS("sink", "attribute", "first", "values"));
  BIND_FACADE(mgr,
              "coredcc::geometrySinkAttributeName",
              script::geometrySinkAttributeName,
              MARGS("sink", "attribute"));
  BIND_FACADE(mgr,
              "coredcc::geometrySinkSetBounds",
              script::geometrySinkSetBounds,
              MARGS("sink", "minX", "minY", "minZ", "maxX", "maxY", "maxZ"));
  BIND_FACADE(mgr,
              "coredcc::geometrySinkRunCount",
              script::geometrySinkRunCount,
              MARGS("sink", "array"));
  BIND_FACADE(mgr,
              "coredcc::geometrySinkReadRuns",
              script::geometrySinkReadRuns,
              MARGS("sink", "array", "out"));
  BIND_FACADE(mgr,
              "coredcc::geometryChangesAttribute",
              script::geometryChangesAttribute,
              MARGS("sink", "name", "first", "count"));
  BIND_FACADE(
      mgr, "coredcc::materialNamesAdd", script::materialNamesAdd, MARGS("names", "name"));
  BIND_FACADE(mgr,
              "coredcc::activeAttribute",
              script::activeAttribute,
              MARGS("ctx", "block", "role"));
  BIND_FACADE(mgr,
              "coredcc::setActiveAttribute",
              script::setActiveAttribute,
              MARGS("ctx", "block", "role", "set"));
}

} // namespace coredcc::script
