#include "coredcc/scene/geometry_buffers.h"

#include "coredcc/api/context.h"

#include <cmath>
#include <limits>
#include <string>
#include <utility>

namespace coredcc {

namespace {

/* A whole number in 1..2^53: what a script's number holds exactly. */
bool isVersion(double v)
{
  return v >= 1.0 && v <= 9007199254740992.0 && v == std::floor(v);
}

bool allFinite(const float *values, size_t count)
{
  /* A sum is finite only if every value is; one pass that vectorizes. */
  float sum = 0.0f;
  for (size_t i = 0; i < count; i++) {
    sum += values[i] * 0.0f;
  }
  return sum == 0.0f;
}

Status bufferError(StatusCode code, const std::string &what)
{
  return Status::error(code, ("GeometryBuffers: " + what).c_str());
}

/* The nearest floats outside a double's value, as doubles. */
double floatBelow(double v)
{
  const float f = float(v);
  return double(f) <= v
             ? double(f)
             : double(std::nextafter(f, -std::numeric_limits<float>::infinity()));
}
double floatAbove(double v)
{
  const float f = float(v);
  return double(f) >= v
             ? double(f)
             : double(std::nextafter(f, std::numeric_limits<float>::infinity()));
}

} // namespace

Status GeometryBuffers::init(std::span<const GeometryAttribute> attributes)
{
  if (inited_) {
    return bufferError(StatusCode::FailedPrecondition, "init was called already");
  }
  litestl::util::Vector<Attribute> made;
  for (const GeometryAttribute &info : attributes) {
    const std::string name(info.name.c_str(), info.name.size());
    if (name.empty()) {
      return bufferError(StatusCode::InvalidArgument, "an attribute without a name");
    }
    for (const Attribute &other : made) {
      if (other.info.name == info.name) {
        return bufferError(StatusCode::InvalidArgument,
                     "the attribute '" + name + "' is asked for twice");
      }
    }
    Attribute a;
    a.info = info;
    a.role = parseGeometryName(name).role;
    const int own = geometryRoleComponentCount(a.role);
    if (info.componentCount < 1 || info.componentCount > 4 ||
        (own != 0 && own != info.componentCount))
    {
      return bufferError(StatusCode::InvalidArgument,
                   "the attribute '" + name + "' can't have " +
                       std::to_string(info.componentCount) + " components");
    }
    made.append(std::move(a));
  }
  attributes_ = std::move(made);
  inited_ = true;
  return Status();
}

void GeometryBuffers::clear()
{
  vertexCount_ = 0;
  indexCount_ = 0;
  skipped_ = 0;
  approximated_ = 0;
  bounds_ = Box3d();
  positions_.resize(0);
  indices_.resize(0);
  for (Attribute &a : attributes_) {
    a.values.resize(0);
    a.given = false;
  }
}

Status GeometryBuffers::fail(Status status,
                             BlockHandle block,
                             const IfaceTable *table,
                             double version)
{
  clear();
  valid_ = false;
  changed_ = true;
  changedAll_ = true;
  block_ = block;
  table_ = table;
  version_ = 0.0;
  failedVersion_ = version;
  error_ = status;
  return status;
}

Status GeometryBuffers::update(Context &ctx, BlockHandle block)
{
  Runtime &rt = ctx.runtime();
  if (!inited_) {
    return bufferError(StatusCode::FailedPrecondition, "update before init");
  }
  if (rt.hasStickyError()) {
    return bufferError(StatusCode::FailedPrecondition,
                 "a sticky error is pending; take it first");
  }
  const Library *lib = ctx.library();
  const RenderGeometry geometry =
      lib ? lib->query<RenderGeometry>(block) : RenderGeometry();
  if (!geometry) {
    Status none = bufferError(StatusCode::NotFound, "the block has no render geometry");
    if (valid_) {
      /* It had geometry: an uploader has something to drop. */
      return fail(std::move(none), block, nullptr, 0.0);
    }
    block_ = block;
    table_ = nullptr;
    failedVersion_ = 0.0;
    error_ = none;
    return none;
  }

  const bool same = block == block_ && geometry.table() == table_;
  const double version = geometry.version();
  if (rt.hasStickyError()) {
    return fail(rt.takeStickyError(), block, geometry.table(), 0.0);
  }
  if (!isVersion(version)) {
    return fail(bufferError(StatusCode::InvalidArgument,
                      "a version must be a whole number from 1 to 2^53"),
                block,
                geometry.table(),
                0.0);
  }
  if (same && valid_ && version == version_) {
    return Status();
  }
  if (same && !valid_ && failedVersion_ != 0.0 && version == failedVersion_) {
    return error_;
  }

  for (Attribute &a : attributes_) {
    a.given = false;
  }
  GeometrySink sink(*this);
  Status status = geometry.fill(sink);
  if (rt.hasStickyError()) {
    status = rt.takeStickyError();
  }
  if (status.ok()) {
    status = sink.error_;
  }
  if (status.ok()) {
    status = finish(sink);
  }
  if (!status.ok()) {
    return fail(std::move(status), block, geometry.table(), version);
  }
  block_ = block;
  table_ = geometry.table();
  version_ = version;
  failedVersion_ = 0.0;
  error_ = Status();
  valid_ = true;
  changed_ = true;
  changedAll_ = true;
  return Status();
}

Status GeometryBuffers::checkIndices() const
{
  const uint32_t *ix = indices_.data();
  uint32_t most = 0;
  for (size_t i = 0; i < indexCount_; i++) {
    most = ix[i] > most ? ix[i] : most;
  }
  if (indexCount_ != 0 && most >= vertexCount_) {
    return bufferError(StatusCode::OutOfRange,
                 "an index of " + std::to_string(most) + " with " +
                     std::to_string(vertexCount_) + " vertices");
  }
  return Status();
}

void GeometryBuffers::fixNormals(Attribute &a)
{
  float *n = a.values.data();
  for (size_t v = 0; v < vertexCount_; v++, n += 3) {
    const float len2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
    if (len2 > 0.9998f && len2 < 1.0002f) {
      continue;
    }
    if (len2 < 1e-30f) {
      n[0] = 0.0f;
      n[1] = 0.0f;
      n[2] = 1.0f;
      continue;
    }
    const float scale = 1.0f / std::sqrt(len2);
    n[0] = n[0] * scale;
    n[1] = n[1] * scale;
    n[2] = n[2] * scale;
  }
}

void GeometryBuffers::computeNormals(Attribute &a)
{
  float *n = a.values.data();
  const float *p = positions_.data();
  const uint32_t *ix = indices_.data();
  for (size_t i = 0; i < size_t(vertexCount_) * 3; i++) {
    n[i] = 0.0f;
  }
  /* A cross product's length is twice the triangle's area, so the sum is area-weighted. */
  for (size_t t = 0; t + 2 < indexCount_; t += 3) {
    const float *q0 = p + size_t(ix[t]) * 3;
    const float *q1 = p + size_t(ix[t + 1]) * 3;
    const float *q2 = p + size_t(ix[t + 2]) * 3;
    const float e1[3] = {q1[0] - q0[0], q1[1] - q0[1], q1[2] - q0[2]};
    const float e2[3] = {q2[0] - q0[0], q2[1] - q0[1], q2[2] - q0[2]};
    const float c[3] = {e1[1] * e2[2] - e1[2] * e2[1],
                        e1[2] * e2[0] - e1[0] * e2[2],
                        e1[0] * e2[1] - e1[1] * e2[0]};
    for (int k = 0; k < 3; k++) {
      float *out = n + size_t(ix[t + size_t(k)]) * 3;
      out[0] += c[0];
      out[1] += c[1];
      out[2] += c[2];
    }
  }
  fixNormals(a);
}

void GeometryBuffers::fillDefault(Attribute &a)
{
  float fill[4] = {a.info.fill[0], a.info.fill[1], a.info.fill[2], a.info.fill[3]};
  switch (a.role) {
  case GeometryRole::Uv:
    fill[0] = fill[1] = 0.0f;
    break;
  case GeometryRole::Color:
    fill[0] = fill[1] = fill[2] = fill[3] = 1.0f;
    break;
  case GeometryRole::Tangent:
    fill[0] = fill[3] = 1.0f;
    fill[1] = fill[2] = 0.0f;
    break;
  case GeometryRole::Normal:
  case GeometryRole::None:
    break;
  }
  const size_t n = size_t(a.info.componentCount);
  float *out = a.values.data();
  for (size_t v = 0; v < vertexCount_; v++) {
    for (size_t k = 0; k < n; k++) {
      out[v * n + k] = fill[k];
    }
  }
}

Status GeometryBuffers::finish(const GeometrySink &sink)
{
  if (!sink.began_) {
    return bufferError(StatusCode::FailedPrecondition, "fill returned without calling begin");
  }
  const size_t positionValues = size_t(vertexCount_) * 3;
  if (sink.positionsWritten_ < positionValues) {
    return bufferError(StatusCode::FailedPrecondition,
                 "fill wrote " + std::to_string(sink.positionsWritten_ / 3) + " of " +
                     std::to_string(vertexCount_) + " positions");
  }
  if (sink.indicesWritten_ < indexCount_) {
    return bufferError(StatusCode::FailedPrecondition,
                 "fill wrote " + std::to_string(sink.indicesWritten_) + " of " +
                     std::to_string(indexCount_) + " indices");
  }
  CDCC_TRY(checkIndices());
  if (!allFinite(positions_.data(), positionValues)) {
    return bufferError(StatusCode::InvalidArgument, "a position that isn't finite");
  }

  for (int i = 0; i < attributeCount(); i++) {
    Attribute &a = attributes_[i];
    const std::string name(a.info.name.c_str(), a.info.name.size());
    const size_t wanted = size_t(vertexCount_) * size_t(a.info.componentCount);
    const size_t written = sink.attributesWritten_[i];
    /* With no vertices there is nothing to give: it counts as not given. */
    a.given = written != 0 && written >= wanted;
    if (written != 0 && written < wanted) {
      return bufferError(StatusCode::FailedPrecondition,
                   "fill wrote a part of the attribute '" + name + "'");
    }
    if (a.given && !allFinite(a.values.data(), wanted)) {
      return bufferError(StatusCode::InvalidArgument,
                   "a value of the attribute '" + name + "' that isn't finite");
    }
  }
  for (Attribute &a : attributes_) {
    if (a.role == GeometryRole::Normal) {
      if (a.given) {
        fixNormals(a);
      }
      else {
        computeNormals(a);
      }
    }
    else if (!a.given) {
      fillDefault(a);
    }
  }

  Box3d box;
  const float *p = positions_.data();
  for (size_t v = 0; v < vertexCount_; v++) {
    box.include(double(p[v * 3]), double(p[v * 3 + 1]), double(p[v * 3 + 2]));
  }
  if (sink.hasBounds_ && vertexCount_ != 0) {
    Box3d given;
    for (int k = 0; k < 3; k++) {
      given.min[k] = floatBelow(sink.bounds_.min[k]);
      given.max[k] = floatAbove(sink.bounds_.max[k]);
    }
    for (int k = 0; k < 3; k++) {
      /* Written so that a NaN in the block's box fails too. */
      if (!(given.min[k] <= box.min[k] && box.max[k] <= given.max[k])) {
        return bufferError(StatusCode::InvalidArgument,
                     "a position outside the bounds the block gave");
      }
    }
    box = given;
  }
  bounds_ = box;
  skipped_ = sink.skipped_;
  approximated_ = sink.approximated_;
  return Status();
}

Status GeometryBuffers::validate() const
{
  if (!valid_) {
    return vertexCount_ == 0 && indexCount_ == 0 && positions_.size() == 0 &&
                   indices_.size() == 0
               ? Status()
               : bufferError(StatusCode::Internal, "arrays that aren't empty after a failure");
  }
  if (positions_.size() != size_t(vertexCount_) * 3 || indices_.size() != indexCount_ ||
      indexCount_ % 3 != 0)
  {
    return bufferError(StatusCode::Internal, "arrays that disagree with the counts");
  }
  CDCC_TRY(checkIndices());
  if (!allFinite(positions_.data(), positions_.size())) {
    return bufferError(StatusCode::Internal, "a position that isn't finite");
  }
  const float *p = positions_.data();
  for (size_t v = 0; v < vertexCount_; v++) {
    for (size_t k = 0; k < 3; k++) {
      const double x = double(p[v * 3 + k]);
      if (x < bounds_.min[k] || x > bounds_.max[k]) {
        return bufferError(StatusCode::Internal, "a position outside the bounds");
      }
    }
  }
  for (const Attribute &a : attributes_) {
    if (a.values.size() != size_t(vertexCount_) * size_t(a.info.componentCount) ||
        !allFinite(a.values.data(), a.values.size()))
    {
      return bufferError(StatusCode::Internal, "an attribute of the wrong size, or not finite");
    }
    if (a.role != GeometryRole::Normal) {
      continue;
    }
    const float *n = a.values.data();
    for (size_t v = 0; v < vertexCount_; v++, n += 3) {
      const float len2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
      if (!(len2 > 0.999f && len2 < 1.001f)) {
        return bufferError(StatusCode::Internal, "a normal that isn't unit length");
      }
    }
  }
  return Status();
}

} // namespace coredcc
