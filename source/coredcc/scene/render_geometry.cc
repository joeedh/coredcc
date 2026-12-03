#include "coredcc/scene/render_geometry.h"

#include "coredcc/scene/capabilities.h"
#include "coredcc/scene/geometry_buffers.h"

#include <cstring>
#include <limits>
#include <string>

namespace coredcc {

namespace lbt = litestl::binding::types;

GeometryName parseGeometryName(std::string_view name)
{
  static constexpr struct {
    std::string_view text;
    GeometryRole role;
  } kRoles[] = {{"normal", GeometryRole::Normal},
                {"uv", GeometryRole::Uv},
                {"color", GeometryRole::Color},
                {"tangent", GeometryRole::Tangent}};
  const size_t colon = name.find(':');
  const std::string_view head = name.substr(0, colon);
  for (const auto &r : kRoles) {
    if (head == r.text) {
      const std::string_view set =
          colon == std::string_view::npos ? std::string_view() : name.substr(colon + 1);
      /* `uv:` names no set, so it isn't a role's name. */
      if (colon == std::string_view::npos || !set.empty()) {
        return {r.role, set};
      }
    }
  }
  return {GeometryRole::None, name};
}

int geometryRoleComponentCount(GeometryRole role)
{
  switch (role) {
  case GeometryRole::Normal:
    return 3;
  case GeometryRole::Uv:
    return 2;
  case GeometryRole::Color:
  case GeometryRole::Tangent:
    return 4;
  case GeometryRole::None:
    break;
  }
  return 0;
}

int GeometrySink::attributeCount() const
{
  return buffers_.attributeCount();
}

std::string_view GeometrySink::attributeName(int attribute) const
{
  if (attribute < 0 || attribute >= buffers_.attributeCount()) {
    return {};
  }
  const litestl::util::string &name = buffers_.attributeInfo(attribute).name;
  return std::string_view(name.c_str(), name.size());
}

int GeometrySink::attributeComponentCount(int attribute) const
{
  return attribute < 0 || attribute >= buffers_.attributeCount()
             ? 0
             : buffers_.attributeInfo(attribute).componentCount;
}

Status GeometrySink::fail(StatusCode code, const char *what)
{
  Status s = Status::error(code, (std::string("GeometrySink: ") + what).c_str());
  if (error_.ok()) {
    error_ = s;
  }
  return s;
}

bool GeometrySink::fits(uint32_t first, size_t count, uint32_t size, const char *what)
{
  if (!began_) {
    fail(StatusCode::FailedPrecondition, "a write before begin").ignore();
    return false;
  }
  if (first > size || count > size_t(size - first)) {
    fail(StatusCode::OutOfRange, what).ignore();
    return false;
  }
  return true;
}

Status GeometrySink::begin(uint32_t vertexCount, uint32_t indexCount)
{
  if (began_) {
    return fail(StatusCode::FailedPrecondition, "begin was called twice");
  }
  if (indexCount % 3 != 0) {
    return fail(StatusCode::InvalidArgument, "an index count that isn't whole triangles");
  }
  /* litestl's Vector is indexed by int. */
  constexpr uint32_t kMost = uint32_t((std::numeric_limits<int32_t>::max)()) / 4;
  if (vertexCount > kMost || indexCount > kMost) {
    return fail(StatusCode::OutOfRange, "more vertices or indices than the arrays hold");
  }
  began_ = true;
  buffers_.vertexCount_ = vertexCount;
  buffers_.indexCount_ = indexCount;
  buffers_.positions_.resize(size_t(vertexCount) * 3);
  buffers_.indices_.resize(indexCount);
  attributesWritten_.resize(size_t(buffers_.attributeCount()));
  for (int i = 0; i < buffers_.attributeCount(); i++) {
    GeometryBuffers::Attribute &a = buffers_.attributes_[i];
    a.values.resize(size_t(vertexCount) * size_t(a.info.componentCount));
    attributesWritten_[i] = 0;
  }
  return Status();
}

std::span<float> GeometrySink::positionsOut(uint32_t first, uint32_t count)
{
  if (!fits(first, count, buffers_.vertexCount_, "positions outside the vertices")) {
    return {};
  }
  positionsWritten_ += size_t(count) * 3;
  return {buffers_.positions_.data() + size_t(first) * 3, size_t(count) * 3};
}

std::span<uint32_t> GeometrySink::indicesOut(uint32_t first, uint32_t count)
{
  if (!fits(first, count, buffers_.indexCount_, "indices outside the index array")) {
    return {};
  }
  indicesWritten_ += count;
  return {buffers_.indices_.data() + first, size_t(count)};
}

std::span<float>
GeometrySink::attributeOut(int attribute, uint32_t first, uint32_t count)
{
  if (attribute < 0 || attribute >= buffers_.attributeCount()) {
    fail(StatusCode::InvalidArgument, "an attribute that wasn't asked for").ignore();
    return {};
  }
  if (!fits(first, count, buffers_.vertexCount_, "an attribute outside the vertices")) {
    return {};
  }
  GeometryBuffers::Attribute &a = buffers_.attributes_[attribute];
  const size_t n = size_t(a.info.componentCount);
  attributesWritten_[attribute] += size_t(count) * n;
  return {a.values.data() + size_t(first) * n, size_t(count) * n};
}

Status GeometrySink::writePositions(uint32_t first, std::span<const float> values)
{
  if (values.size() % 3 != 0) {
    return fail(StatusCode::InvalidArgument, "positions that aren't whole vertices");
  }
  if (values.size() / 3 > (std::numeric_limits<uint32_t>::max)()) {
    return fail(StatusCode::OutOfRange, "positions outside the vertices");
  }
  const std::span<float> out = positionsOut(first, uint32_t(values.size() / 3));
  if (out.size() != values.size()) {
    return error_;
  }
  if (!values.empty()) {
    std::memcpy(out.data(), values.data(), values.size_bytes());
  }
  return Status();
}

Status GeometrySink::writeIndices(uint32_t first, std::span<const uint32_t> values)
{
  if (values.size() > (std::numeric_limits<uint32_t>::max)()) {
    return fail(StatusCode::OutOfRange, "indices outside the index array");
  }
  const std::span<uint32_t> out = indicesOut(first, uint32_t(values.size()));
  if (out.size() != values.size()) {
    return error_;
  }
  if (!values.empty()) {
    std::memcpy(out.data(), values.data(), values.size_bytes());
  }
  return Status();
}

Status
GeometrySink::writeAttribute(int attribute, uint32_t first, std::span<const float> values)
{
  const int n = attributeComponentCount(attribute);
  if (n == 0) {
    return fail(StatusCode::InvalidArgument, "an attribute that wasn't asked for");
  }
  if (values.size() % size_t(n) != 0) {
    return fail(StatusCode::InvalidArgument, "an attribute that isn't whole vertices");
  }
  if (values.size() / size_t(n) > (std::numeric_limits<uint32_t>::max)()) {
    return fail(StatusCode::OutOfRange, "an attribute outside the vertices");
  }
  const std::span<float> out =
      attributeOut(attribute, first, uint32_t(values.size() / size_t(n)));
  if (out.size() != values.size()) {
    return error_;
  }
  if (!values.empty()) {
    std::memcpy(out.data(), values.data(), values.size_bytes());
  }
  return Status();
}

void GeometrySink::setBounds(const Box3d &box)
{
  hasBounds_ = true;
  bounds_ = box;
}

void GeometrySink::setSkipped(uint32_t count)
{
  skipped_ = count;
}

void GeometrySink::setApproximated(uint32_t count)
{
  approximated_ = count;
}

lbt::Struct<GeometrySink> *GeometrySink::defineBindings()
{
  static lbt::Struct<GeometrySink> *st = nullptr;
  if (!st) {
    /* What a script writes with are facades, which take typed arrays (bind/). */
    st = new lbt::Struct<GeometrySink>("coredcc::GeometrySink", sizeof(GeometrySink));
    BIND_STRUCT_METHOD(st, attributeCount, MARGS());
    BIND_STRUCT_METHOD(st, attributeComponentCount, MARGS("attribute"));
    BIND_STRUCT_METHOD(st, wantsAll, MARGS());
    BIND_STRUCT_METHOD(st, begin, MARGS("vertexCount", "indexCount"));
    BIND_STRUCT_METHOD(st, setSkipped, MARGS("count"));
    BIND_STRUCT_METHOD(st, setApproximated, MARGS("count"));
  }
  return st;
}

GeometryOwner geometryOwner(const Library &lib, BlockHandle object)
{
  if (const Transformable t = lib.query<Transformable>(object)) {
    ObjectInfo info;
    ChannelBlock channels;
    t.read(info, channels);
    const BlockHandle data = lib.find(info.data);
    if (RenderGeometry found = lib.query<RenderGeometry>(data)) {
      return {data, found};
    }
  }
  if (RenderGeometry found = lib.query<RenderGeometry>(object)) {
    return {object, found};
  }
  return {};
}

} // namespace coredcc
