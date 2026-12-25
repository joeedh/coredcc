#include "coredcc/scene/render_geometry.h"

#include "coredcc/scene/carrier.h"
#include "coredcc/scene/geometry_buffers.h"

#include "coredcc/base/runtime.h"

#include "litestl/util/alloc.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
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
  if (name == "face") {
    return {GeometryRole::Face, std::string_view()};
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
  case GeometryRole::Face:
    return 1;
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

const GeometryRuns &GeometrySink::attributeRuns(int attribute) const
{
  static const GeometryRuns none;
  return attribute < 0 || size_t(attribute) >= attributeRuns_.size()
             ? none
             : attributeRuns_[attribute];
}

void GeometrySink::noteWrite(const GeometryRuns &wanted, uint32_t first, uint32_t count)
{
  if (all_ || count == 0 || extra_) {
    return;
  }
  /* The last run that starts at or before `first`: the runs are sorted and apart. */
  size_t lo = 0, hi = wanted.size();
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    if (wanted[int(mid)].first <= first) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  if (lo == 0) {
    extra_ = true;
    return;
  }
  const GeometryRun &run = wanted[int(lo - 1)];
  extra_ = uint64_t(first) + count > uint64_t(run.first) + run.count;
}

Status GeometrySink::fail(StatusCode code, const char *what)
{
  Status s = Status::error(code, (std::string("GeometrySink: ") + what).c_str());
  if (error_.ok()) {
    error_ = s;
  }
  return s;
}

Status
GeometrySink::fits(uint32_t first, size_t count, uint32_t size, const char *what)
{
  if (!began_) {
    return fail(StatusCode::FailedPrecondition, "a write before begin");
  }
  if (first > size || count > size_t(size - first)) {
    return fail(StatusCode::OutOfRange, what);
  }
  return Status();
}

namespace {

/* Whether arrays of these sizes in bytes can be had at once. litestl's allocator ends
 * the process when it can't give a Vector its memory, so the sizes are tried first, with
 * half as much again. */
bool memoryFor(std::initializer_list<size_t> sizes)
{
  void *held[8] = {};
  size_t count = 0;
  bool ok = true;
  for (const size_t bytes : sizes) {
    if (bytes == 0 || count == 8) {
      continue;
    }
    held[count] = std::malloc(bytes + bytes / 2);
    ok = ok && held[count] != nullptr;
    count++;
  }
  for (size_t i = 0; i < count; i++) {
    std::free(held[i]);
  }
  return ok;
}

} // namespace

Status GeometrySink::begin(uint32_t vertexCount, uint32_t indexCount)
{
  if (began_) {
    return fail(StatusCode::FailedPrecondition, "begin was called twice");
  }
  if (indexCount % 3 != 0) {
    return fail(StatusCode::InvalidArgument, "an index count that isn't whole triangles");
  }
  if (vertexCount > kGeometryMaxVertices || indexCount > kGeometryMaxIndices) {
    return fail(StatusCode::OutOfRange, "more vertices or indices than a block may give");
  }
  if (!all_ && (vertexCount != wantVertices_ || indexCount != wantIndices_)) {
    return fail(StatusCode::FailedPrecondition,
                "begin gave other sizes than changes did");
  }
  if (vertexCount > buffers_.vertexCount_ || indexCount > buffers_.indexCount_) {
    /* The arrays that grow, by what each grows to: positions, indices, and the widest an
     * attribute can be for each of them (four floats). */
    const size_t attributes = size_t(buffers_.attributeCount());
    const bool more = vertexCount > buffers_.vertexCount_;
    const bool numbers = !all_ && buffers_.materials_.size() != 0;
    if (!memoryFor({more ? size_t(vertexCount) * 12 : 0,
                    indexCount > buffers_.indexCount_ ? size_t(indexCount) * 4 : 0,
                    more ? size_t(vertexCount) * 16 * attributes : 0,
                    numbers ? size_t(indexCount) / 3 * 4 : 0}))
    {
      return fail(StatusCode::OutOfRange, "no memory for that many vertices or indices");
    }
  }
  began_ = true;
  buffers_.vertexCount_ = vertexCount;
  buffers_.indexCount_ = indexCount;
  buffers_.positions_.resize(size_t(vertexCount) * 3);
  buffers_.indices_.resize(indexCount);
  /* In a fill of everything the first number written makes room for them. */
  if (!all_ && buffers_.materials_.size() != 0) {
    buffers_.materials_.resize(indexCount / 3);
  }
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
  if (!fits(first, count, buffers_.vertexCount_, "positions outside the vertices").ok()) {
    return {};
  }
  noteWrite(positionRuns_, first, count);
  positionsWritten_ += size_t(count) * 3;
  return {buffers_.positions_.data() + size_t(first) * 3, size_t(count) * 3};
}

std::span<uint32_t> GeometrySink::indicesOut(uint32_t first, uint32_t count)
{
  if (!fits(first, count, buffers_.indexCount_, "indices outside the index array").ok()) {
    return {};
  }
  noteWrite(indexRuns_, first, count);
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
  if (!fits(first, count, buffers_.vertexCount_, "an attribute outside the vertices").ok()) {
    return {};
  }
  GeometryBuffers::Attribute &a = buffers_.attributes_[attribute];
  const size_t n = size_t(a.info.componentCount);
  noteWrite(attributeRuns(attribute), first, count);
  attributesWritten_[attribute] += size_t(count) * n;
  return {a.values.data() + size_t(first) * n, size_t(count) * n};
}

Status GeometrySink::beginMaterials()
{
  if (beganMaterials_) {
    return Status();
  }
  litestl::util::Vector<uint32_t> &numbers = buffers_.materials_;
  const size_t triangles = buffers_.indexCount_ / 3;
  if (all_) {
    if (triangles > numbers.size() && !memoryFor({triangles * 4})) {
      return fail(StatusCode::OutOfRange, "no memory for that many material numbers");
    }
    numbers.reserve_exact(triangles);
    numbers.resize(triangles);
  } else if (numbers.size() == 0) {
    return fail(StatusCode::FailedPrecondition,
                "material numbers appeared: changes has to say all for that");
  }
  beganMaterials_ = true;
  return Status();
}

std::span<uint32_t> GeometrySink::materialsOut(uint32_t first, uint32_t count)
{
  const uint32_t triangles = buffers_.indexCount_ / 3;
  if (!fits(first, count, triangles, "material numbers outside the triangles").ok() ||
      count == 0 || !beginMaterials().ok())
  {
    return {};
  }
  noteWrite(materialRuns_, first, count);
  materialsWritten_ += count;
  return {buffers_.materials_.data() + first, size_t(count)};
}

Status GeometrySink::writePositions(uint32_t first, std::span<const float> values)
{
  if (values.size() % 3 != 0) {
    return fail(StatusCode::InvalidArgument, "positions that aren't whole vertices");
  }
  if (values.size() / 3 > (std::numeric_limits<uint32_t>::max)()) {
    return fail(StatusCode::OutOfRange, "positions outside the vertices");
  }
  CDCC_TRY(fits(first, values.size() / 3, buffers_.vertexCount_, "positions outside the vertices"));
  const std::span<float> out = positionsOut(first, uint32_t(values.size() / 3));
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
  CDCC_TRY(fits(first, values.size(), buffers_.indexCount_, "indices outside the index array"));
  const std::span<uint32_t> out = indicesOut(first, uint32_t(values.size()));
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
  CDCC_TRY(fits(first,
                values.size() / size_t(n),
                buffers_.vertexCount_,
                "an attribute outside the vertices"));
  const std::span<float> out =
      attributeOut(attribute, first, uint32_t(values.size() / size_t(n)));
  if (!values.empty()) {
    std::memcpy(out.data(), values.data(), values.size_bytes());
  }
  return Status();
}

Status GeometrySink::writeMaterials(uint32_t first, std::span<const uint32_t> numbers)
{
  CDCC_TRY(fits(first,
                numbers.size(),
                buffers_.indexCount_ / 3,
                "material numbers outside the triangles"));
  if (numbers.empty()) {
    return Status();
  }
  CDCC_TRY(beginMaterials());
  const std::span<uint32_t> out = materialsOut(first, uint32_t(numbers.size()));
  std::memcpy(out.data(), numbers.data(), numbers.size_bytes());
  return Status();
}

void GeometrySink::setBounds(const Box3d &box)
{
  hasBounds_ = true;
  bounds_ = box;
}

void GeometrySink::setSkipped(uint32_t count)
{
  hasSkipped_ = true;
  skipped_ = count;
}

void GeometrySink::setApproximated(uint32_t count)
{
  hasApproximated_ = true;
  approximated_ = count;
}

GeometryChangeSink::GeometryChangeSink(const GeometryBuffers &buffers)
    : buffers_(buffers),
      vertexCount_(buffers.vertexCount()),
      indexCount_(buffers.indexCount())
{
  attributeRuns_.resize(size_t(buffers.attributeCount()));
}

Status GeometryChangeSink::fail(StatusCode code, const char *what)
{
  Status s = Status::error(code, (std::string("GeometryChangeSink: ") + what).c_str());
  if (error_.ok()) {
    error_ = s;
  }
  return s;
}

Status GeometryChangeSink::resize(uint32_t vertexCount, uint32_t indexCount)
{
  if (anyRun_ || resized_) {
    return fail(StatusCode::FailedPrecondition, "resize comes once, before any run");
  }
  if (indexCount % 3 != 0) {
    return fail(StatusCode::InvalidArgument, "an index count that isn't whole triangles");
  }
  if (vertexCount > kGeometryMaxVertices || indexCount > kGeometryMaxIndices) {
    return fail(StatusCode::OutOfRange, "more vertices or indices than a block may give");
  }
  resized_ = true;
  vertexCount_ = vertexCount;
  indexCount_ = indexCount;
  return Status();
}

Status
GeometryChangeSink::add(GeometryRuns &runs, uint32_t first, uint32_t count, uint32_t size)
{
  anyRun_ = true;
  if (first > size || count > size - first) {
    return fail(StatusCode::OutOfRange, "a run outside the sizes");
  }
  if (count != 0) {
    runs.append(GeometryRun{first, count});
  }
  return Status();
}

Status GeometryChangeSink::vertices(uint32_t first, uint32_t count)
{
  return add(vertexRuns_, first, count, vertexCount_);
}

Status GeometryChangeSink::indices(uint32_t first, uint32_t count)
{
  return add(indexRuns_, first, count, indexCount_);
}

Status GeometryChangeSink::materials(uint32_t firstTriangle, uint32_t count)
{
  return add(materialRuns_, firstTriangle, count, indexCount_ / 3);
}

Status
GeometryChangeSink::attribute(std::string_view name, uint32_t first, uint32_t count)
{
  for (int i = 0; i < buffers_.attributeCount(); i++) {
    const litestl::util::string &have = buffers_.attributeInfo(i).name;
    if (std::string_view(have.c_str(), have.size()) == name) {
      return add(attributeRuns_[i], first, count, vertexCount_);
    }
  }
  /* Not asked for: nothing the caller holds changed. */
  anyRun_ = true;
  return Status();
}

Status MaterialNames::add(std::string_view name)
{
  if (names_.size() >= kGeometryMaxMaterials) {
    Status s = Status::error(StatusCode::OutOfRange,
                             ("MaterialNames: more than " +
                              std::to_string(kGeometryMaxMaterials) + " materials")
                                 .c_str());
    if (error_.ok()) {
      error_ = s;
    }
    return s;
  }
  names_.append(litestl::util::string(std::string(name)));
  return Status();
}

void MaterialNames::clear()
{
  names_.clear();
  error_ = Status();
}

lbt::Struct<MaterialNames> *MaterialNames::defineBindings()
{
  static lbt::Struct<MaterialNames> *st = nullptr;
  if (!st) {
    litestl::alloc::PermanentGuard guard;
    st = new lbt::Struct<MaterialNames>("coredcc::MaterialNames", sizeof(MaterialNames));
  }
  return st;
}

lbt::Struct<GeometrySink> *GeometrySink::defineBindings()
{
  static lbt::Struct<GeometrySink> *st = nullptr;
  if (!st) {
    litestl::alloc::PermanentGuard guard;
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

lbt::Struct<GeometryChangeSink> *GeometryChangeSink::defineBindings()
{
  static lbt::Struct<GeometryChangeSink> *st = nullptr;
  if (!st) {
    litestl::alloc::PermanentGuard guard;
    st = new lbt::Struct<GeometryChangeSink>("coredcc::GeometryChangeSink",
                                             sizeof(GeometryChangeSink));
    BIND_STRUCT_METHOD(st, all, MARGS());
    BIND_STRUCT_METHOD(st, resize, MARGS("vertexCount", "indexCount"));
    BIND_STRUCT_METHOD(st, vertices, MARGS("first", "count"));
    BIND_STRUCT_METHOD(st, indices, MARGS("first", "count"));
    BIND_STRUCT_METHOD(st, materials, MARGS("firstTriangle", "count"));
  }
  return st;
}

GeometryOwner geometryOwner(const Library &lib, BlockHandle object)
{
  const detail::Carrier<RenderGeometry> c =
      detail::carrierOf<RenderGeometry>(lib, object);
  return {c.block, c.iface};
}

Result<double> detail::askVersion(Runtime &rt,
                                  const char *who,
                                  litestl::util::function_ref<double()> ask)
{
  if (rt.hasStickyError()) {
    return Status::error(StatusCode::FailedPrecondition,
                         (std::string(who) + "a sticky error is pending; take it first").c_str());
  }
  const double version = ask();
  if (rt.hasStickyError()) {
    return rt.takeStickyError();
  }
  /* A whole number in 1..2^53: what a script's number holds exactly. */
  if (!(version >= 1.0 && version <= 9007199254740992.0 && version == std::floor(version))) {
    return Status::error(
        StatusCode::InvalidArgument,
        (std::string(who) + "a version must be a whole number from 1 to 2^53").c_str());
  }
  return version;
}

Result<double> geometryVersion(Runtime &rt, const RenderGeometry &geometry)
{
  return detail::askVersion(
      rt, "geometryVersion: ", [&geometry] { return geometry.version(); });
}

Status geometryMaterialNames(Runtime &rt,
                             const RenderGeometry &geometry,
                             MaterialNames &out)
{
  out.clear();
  if (rt.hasStickyError()) {
    return Status::error(
        StatusCode::FailedPrecondition,
        "geometryMaterialNames: a sticky error is pending; take it first");
  }
  if (!geometry || !geometry.hasMaterialNames()) {
    return Status();
  }
  geometry.materialNames(out);
  Status status = rt.hasStickyError() ? rt.takeStickyError() : out.error();
  if (!status.ok()) {
    out.clear();
  }
  return status;
}

} // namespace coredcc
