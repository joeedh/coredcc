#include "coredcc/bind/geometry_facades.h"

#include "coredcc/bind/checked.h"
#include "coredcc/bind/detail.h"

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

void addGeometryBindings(litestl::binding::BindingManager *mgr)
{
  using litestl::binding::Bind;
  litestl::alloc::PermanentGuard guard;
  mgr->add(Bind<GeometrySink>());
  mgr->add(Bind<GeometryChangeSink>());
  BIND_FACADE(mgr,
              "coredcc::geometrySinkWritePositions",
              script::geometrySinkWritePositions,
              MARGS("sink", "first", "values"));
  BIND_FACADE(mgr,
              "coredcc::geometrySinkWriteIndices",
              script::geometrySinkWriteIndices,
              MARGS("sink", "first", "values"));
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
}

} // namespace coredcc::script
