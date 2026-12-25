#include "coredcc/scene/geometry_buffers.h"

#include "coredcc/api/context.h"
#include "coredcc/scene/instance_buffers.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>

namespace coredcc {

namespace {

bool allFinite(const float *values, size_t count)
{
  /* A sum is finite only if every value is; one pass that vectorizes. */
  float sum = 0.0f;
  for (size_t i = 0; i < count; i++) {
    sum += values[i] * 0.0f;
  }
  return sum == 0.0f;
}

bool runsFinite(const float *values, size_t components, const GeometryRuns &runs)
{
  for (const GeometryRun &r : runs) {
    if (!allFinite(values + size_t(r.first) * components, size_t(r.count) * components)) {
      return false;
    }
  }
  return true;
}

/* Whether each is a face number: whole, from -1 (no face) to kGeometryMaxFace. */
bool allFaces(const float *values, size_t count)
{
  bool ok = true;
  for (size_t i = 0; i < count; i++) {
    const float v = values[i];
    ok = ok && v >= -1.0f && v <= kGeometryMaxFace && v == std::floor(v);
  }
  return ok;
}

bool runsFaces(const float *values, const GeometryRuns &runs)
{
  for (const GeometryRun &r : runs) {
    if (!allFaces(values + r.first, r.count)) {
      return false;
    }
  }
  return true;
}

const char *const kNotAFace =
    "a value of the attribute 'face' that isn't a face number: a whole number from 0 to "
    "16777215, or -1 for no face";

/* Sorts the runs and joins those that touch or overlap. */
void joinRuns(GeometryRuns &runs)
{
  if (runs.size() < 2) {
    return;
  }
  std::sort(runs.data(),
            runs.data() + runs.size(),
            [](const GeometryRun &a, const GeometryRun &b) { return a.first < b.first; });
  size_t last = 0;
  for (size_t i = 1; i < runs.size(); i++) {
    GeometryRun &into = runs[int(last)];
    const GeometryRun r = runs[int(i)];
    const uint64_t end = uint64_t(into.first) + into.count;
    if (r.first <= end) {
      const uint64_t rend = uint64_t(r.first) + r.count;
      into.count = uint32_t((rend > end ? rend : end) - into.first);
    } else {
      runs[int(++last)] = r;
    }
  }
  runs.resize(last + 1);
}

/* Cuts sorted runs off at `size`. */
void clipRuns(GeometryRuns &runs, uint32_t size)
{
  size_t kept = 0;
  for (size_t i = 0; i < runs.size(); i++) {
    GeometryRun r = runs[int(i)];
    if (r.first >= size) {
      break;
    }
    r.count = r.count < size - r.first ? r.count : size - r.first;
    runs[int(kept++)] = r;
  }
  runs.resize(kept);
}

void addRuns(GeometryRuns &into, const GeometryRuns &from)
{
  for (const GeometryRun &r : from) {
    into.append(r);
  }
}

size_t totalOf(const GeometryRuns &runs)
{
  size_t total = 0;
  for (const GeometryRun &r : runs) {
    total += r.count;
  }
  return total;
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
    a.filled = info.name;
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

Status GeometryBuffers::retarget(int attribute, std::string_view name)
{
  if (!inited_) {
    return bufferError(StatusCode::FailedPrecondition, "retarget before init");
  }
  if (attribute < 0 || attribute >= attributeCount()) {
    return bufferError(StatusCode::InvalidArgument, "retarget: no such attribute");
  }
  Attribute &a = attributes_[attribute];
  const std::string_view old(a.info.name.c_str(), a.info.name.size());
  if (name == old) {
    return Status();
  }
  const GeometryRole role = parseGeometryName(name).role;
  if (name.empty() || role != a.role) {
    return bufferError(StatusCode::InvalidArgument,
                       "retarget: '" + std::string(name) + "' isn't of the role of '" +
                           std::string(old) + "'");
  }
  for (const Attribute &other : attributes_) {
    if (std::string_view(other.info.name.c_str(), other.info.name.size()) == name) {
      return bufferError(StatusCode::InvalidArgument,
                         "retarget: another attribute is '" + std::string(name) + "'");
    }
  }
  a.info.name = litestl::util::string(std::string(name).c_str());
  /* Back to the names of the last fill, and there is nothing to fill again. */
  refillNext_ = false;
  for (const Attribute &other : attributes_) {
    refillNext_ = refillNext_ || !(other.info.name == other.filled);
  }
  return Status();
}

void GeometryBuffers::clearChanged()
{
  changed_ = false;
  changedAll_ = false;
  resized_ = false;
  changedPositions_.resize(0);
  changedIndices_.resize(0);
  for (Attribute &a : attributes_) {
    a.changed.resize(0);
  }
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
    a.computed = false;
    a.conflicts = 0;
    a.fallback = TangentFallback::None;
  }
  scratchNormals_.resize(0);
}

Status GeometryBuffers::fail(Status status,
                             BlockHandle block,
                             const IfaceTable *table,
                             double version)
{
  /* An uploader has something to drop only if there was something. */
  const bool had = valid_;
  clear();
  valid_ = false;
  changed_ = changed_ || had;
  changedAll_ = changedAll_ || had;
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
  /* A handle names a block of one Library only. */
  const bool sameLibrary = lib == library_;
  library_ = lib;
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

  const bool same = sameLibrary && block == block_ && geometry.table() == table_;
  /* The pending-error check above stays first, so this never meets one. */
  Result<double> asked = detail::askVersion(
      rt, "GeometryBuffers: ", [&geometry] { return geometry.version(); });
  if (!asked.ok()) {
    return fail(asked.status(), block, geometry.table(), 0.0);
  }
  const double version = *asked;
  /* After a retarget none of the three short ways will do: whether the block has the
   * attribute under its new name is only known from a fill of everything. */
  if (!refillNext_ && same && valid_ && version == version_) {
    return Status();
  }
  if (!refillNext_ && same && !valid_ && failedVersion_ != 0.0 && version == failedVersion_)
  {
    return error_;
  }
  /* From no vertices there is nothing to compare with: which attributes the block has is
   * only known from a fill of everything. */
  if (!refillNext_ && same && valid_ && vertexCount_ != 0 && geometry.hasChanges()) {
    bool refill = false;
    Status changed = updateChanged(rt, geometry, refill);
    if (!refill) {
      if (!changed.ok()) {
        return fail(std::move(changed), block, geometry.table(), version);
      }
      version_ = version;
      return Status();
    }
  }

  beginFill();
  GeometrySink sink(*this);
  Status status = geometry.fill(sink);
  return endFill(rt, std::move(status), sink, block, geometry.table(), version);
}

Status GeometryBuffers::update(Context &ctx,
                               const InstanceBuffers &instances,
                               int32_t prototype)
{
  Runtime &rt = ctx.runtime();
  if (!inited_) {
    return bufferError(StatusCode::FailedPrecondition, "update before init");
  }
  if (rt.hasStickyError()) {
    return bufferError(StatusCode::FailedPrecondition,
                       "a sticky error is pending; take it first");
  }
  if (!instances.valid()) {
    return bufferError(StatusCode::FailedPrecondition,
                       "the instances have no list; update them first");
  }
  const InstanceList &list = instances.list();
  if (prototype < 0 || size_t(prototype) >= list.prototypes.size()) {
    return bufferError(StatusCode::InvalidArgument,
                       "no prototype " + std::to_string(prototype) + ", of " +
                           std::to_string(list.prototypes.size()));
  }
  const Hash128 key = list.prototypes[prototype].key;
  if (!refillNext_ && table_ == instances.table() && key_ == key) {
    return valid_ ? Status() : error_;
  }

  /* `prototype` is an index into the list as the block has it now. */
  const Library *lib = ctx.library();
  const RenderInstances source = lib && lib == instances.library()
                                     ? lib->query<RenderInstances>(instances.block())
                                     : RenderInstances();
  bool current = source && source.table() == instances.table();
  if (current) {
    const Result<double> version = detail::askVersion(
        rt, "GeometryBuffers: ", [&source] { return source.instancesVersion(); });
    CDCC_TRY(version.status());
    current = *version == instances.version();
  }
  if (!current) {
    return bufferError(StatusCode::FailedPrecondition,
                       "the block's instances changed; update them first");
  }

  key_ = key;
  library_ = lib;
  beginFill();
  GeometrySink sink(*this);
  Status status = source.fillPrototype(prototype, sink);
  return endFill(rt,
                 std::move(status),
                 sink,
                 instances.block(),
                 source.table(),
                 instances.version());
}

void GeometryBuffers::beginFill()
{
  refillNext_ = false;
  for (Attribute &a : attributes_) {
    a.given = false;
    a.filled = a.info.name;
  }
}

Status GeometryBuffers::endFill(Runtime &rt,
                                Status status,
                                const GeometrySink &sink,
                                BlockHandle block,
                                const IfaceTable *table,
                                double version)
{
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
    return fail(std::move(status), block, table, version);
  }
  block_ = block;
  table_ = table;
  version_ = version;
  failedVersion_ = 0.0;
  error_ = Status();
  valid_ = true;
  changed_ = true;
  changedAll_ = true;
  return Status();
}

Status GeometryBuffers::updateChanged(Runtime &rt,
                                      const RenderGeometry &geometry,
                                      bool &refill)
{
  GeometryChangeSink told(*this);
  geometry.changes(version_, told);
  if (rt.hasStickyError()) {
    return rt.takeStickyError();
  }
  CDCC_TRY(told.error_);
  /* To no vertices is a fill of everything too: nothing is given by an empty block. */
  if (told.all_ || (told.resized_ && told.vertexCount_ == 0)) {
    refill = true;
    return Status();
  }

  const uint32_t oldVertices = vertexCount_, oldIndices = indexCount_;
  const uint32_t vertices = told.vertexCount_, indices = told.indexCount_;
  const bool sized = vertices != oldVertices || indices != oldIndices;
  /* What to ask for: what was listed, and a tail that grew. */
  GeometrySink sink(*this);
  sink.all_ = false;
  sink.wantVertices_ = vertices;
  sink.wantIndices_ = indices;
  GeometryRuns tail;
  if (vertices > oldVertices) {
    tail.append(GeometryRun{oldVertices, vertices - oldVertices});
  }
  addRuns(sink.positionRuns_, told.vertexRuns_);
  addRuns(sink.positionRuns_, tail);
  joinRuns(sink.positionRuns_);
  addRuns(sink.indexRuns_, told.indexRuns_);
  if (indices > oldIndices) {
    sink.indexRuns_.append(GeometryRun{oldIndices, indices - oldIndices});
  }
  joinRuns(sink.indexRuns_);
  bool any = sink.positionRuns_.size() != 0 || sink.indexRuns_.size() != 0;
  sink.attributeRuns_.resize(size_t(attributeCount()));
  for (int i = 0; i < attributeCount(); i++) {
    /* An attribute the block doesn't have isn't asked for. */
    if (!attributes_[i].given) {
      continue;
    }
    GeometryRuns &runs = sink.attributeRuns_[i];
    addRuns(runs, told.vertexRuns_);
    addRuns(runs, told.attributeRuns_[i]);
    addRuns(runs, tail);
    joinRuns(runs);
    any = any || runs.size() != 0;
  }

  if (any) {
    Status status = geometry.fill(sink);
    if (rt.hasStickyError()) {
      status = rt.takeStickyError();
    }
    CDCC_TRY(status);
    CDCC_TRY(sink.error_);
  } else if (sized) {
    /* Smaller, and nothing else: there is nothing to ask the block for. */
    CDCC_TRY(sink.begin(vertices, indices));
  } else {
    /* Nothing the caller holds changed. */
    return Status();
  }
  CDCC_TRY(finishChanged(sink, oldVertices, oldIndices));

  changed_ = true;
  resized_ = resized_ || sized;
  addRuns(changedPositions_, sink.positionRuns_);
  joinRuns(changedPositions_);
  addRuns(changedIndices_, sink.indexRuns_);
  joinRuns(changedIndices_);
  for (int i = 0; i < attributeCount(); i++) {
    addRuns(attributes_[i].changed, sink.attributeRuns_[i]);
    joinRuns(attributes_[i].changed);
  }
  /* Runs of earlier updates may reach past sizes that shrank since. */
  if (vertexCount_ < oldVertices) {
    clipRuns(changedPositions_, vertexCount_);
    for (Attribute &a : attributes_) {
      clipRuns(a.changed, vertexCount_);
    }
  }
  if (indexCount_ < oldIndices) {
    clipRuns(changedIndices_, indexCount_);
  }
  return Status();
}

Status GeometryBuffers::finishChanged(const GeometrySink &sink,
                                      uint32_t oldVertices,
                                      uint32_t oldIndices)
{
  if (!sink.began_) {
    return bufferError(StatusCode::FailedPrecondition,
                       "fill returned without calling begin");
  }
  if (sink.positionsWritten_ < totalOf(sink.positionRuns_) * 3 ||
      sink.indicesWritten_ < totalOf(sink.indexRuns_))
  {
    return bufferError(StatusCode::FailedPrecondition,
                       "fill wrote less than the runs it was asked for");
  }
  for (int i = 0; i < attributeCount(); i++) {
    const Attribute &a = attributes_[i];
    const std::string name(a.info.name.c_str(), a.info.name.size());
    const size_t written = sink.attributesWritten_[i];
    if (!a.given && written != 0) {
      return bufferError(StatusCode::FailedPrecondition,
                         "the attribute '" + name +
                             "' appeared: changes has to say all for that");
    }
    if (a.given &&
        written < totalOf(sink.attributeRuns_[i]) * size_t(a.info.componentCount))
    {
      return bufferError(StatusCode::FailedPrecondition,
                         "fill wrote less of the attribute '" + name +
                             "' than it was asked for");
    }
  }

  /* A write outside what was asked could be anything: look at everything then. */
  const bool everything = sink.extra_;
  const bool positionsChanged =
      sink.positionRuns_.size() != 0 || vertexCount_ != oldVertices;
  const bool indicesChanged = sink.indexRuns_.size() != 0 || indexCount_ != oldIndices;
  /* Fewer vertices can leave any index pointing past the end. */
  CDCC_TRY(checkIndices(everything || vertexCount_ < oldVertices ? nullptr
                                                                 : &sink.indexRuns_));
  if (everything ? !allFinite(positions_.data(), positions_.size())
                 : !runsFinite(positions_.data(), 3, sink.positionRuns_))
  {
    return bufferError(StatusCode::InvalidArgument, "a position that isn't finite");
  }
  for (int i = 0; i < attributeCount(); i++) {
    Attribute &a = attributes_[i];
    const GeometryRuns &runs = sink.attributeRuns_[i];
    if (a.given) {
      const size_t n = size_t(a.info.componentCount);
      if (everything ? !allFinite(a.values.data(), a.values.size())
                     : !runsFinite(a.values.data(), n, runs))
      {
        const std::string name(a.info.name.c_str(), a.info.name.size());
        return bufferError(StatusCode::InvalidArgument,
                           "a value of the attribute '" + name + "' that isn't finite");
      }
      if (a.role == GeometryRole::Face &&
          (everything ? !allFaces(a.values.data(), a.values.size())
                      : !runsFaces(a.values.data(), runs)))
      {
        return bufferError(StatusCode::InvalidArgument, kNotAFace);
      }
      if (a.role == GeometryRole::Normal) {
        fixNormals(a.values.data(), everything ? nullptr : &runs);
      }
    } else if (a.role == GeometryRole::Normal) {
      /* A triangle's normal reaches all its vertices, so all are made again. */
      if (positionsChanged || indicesChanged) {
        computeNormals(a.values.data());
        a.computed = vertexCount_ != 0;
        a.changed.resize(0);
        if (vertexCount_ != 0) {
          a.changed.append(GeometryRun{0, vertexCount_});
        }
      }
    } else if (a.role != GeometryRole::Tangent && vertexCount_ > oldVertices) {
      fillDefault(a, oldVertices);
      a.changed.append(GeometryRun{oldVertices, vertexCount_ - oldVertices});
      joinRuns(a.changed);
    }
  }
  /* Tangents, once every normal is settled: made again when anything they are made from
   * changed. */
  for (Attribute &a : attributes_) {
    if (a.role != GeometryRole::Tangent || a.given) {
      continue;
    }
    /* What `changes` listed decides, as for what is marked: a write outside it isn't a
     * change. */
    bool again = positionsChanged || indicesChanged;
    const TangentSources from = tangentSources(a);
    for (const int source : {from.uv, from.normal}) {
      again = again || (source >= 0 && sink.attributeRuns_[source].size() != 0);
    }
    if (!again) {
      continue;
    }
    const bool was = a.computed;
    computeTangents(a);
    if (was || a.computed) {
      a.changed.resize(0);
      if (vertexCount_ != 0) {
        a.changed.append(GeometryRun{0, vertexCount_});
      }
    } else if (vertexCount_ > oldVertices) {
      /* The default before and after: only the tail is new. */
      a.changed.append(GeometryRun{oldVertices, vertexCount_ - oldVertices});
      joinRuns(a.changed);
    }
  }
  if (positionsChanged || sink.hasBounds_) {
    CDCC_TRY(takeBounds(sink));
  }
  if (sink.hasSkipped_) {
    skipped_ = sink.skipped_;
  }
  if (sink.hasApproximated_) {
    approximated_ = sink.approximated_;
  }
  return Status();
}

Status GeometryBuffers::takeBounds(const GeometrySink &sink)
{
  /* Every position is looked at, also after a fill of a few runs: a box that the block
   * gives has to hold what it didn't write this time too. */
  const float *p = positions_.data();
  Box3d box;
  for (size_t v = 0; v < vertexCount_; v++) {
    box.include(double(p[v * 3]), double(p[v * 3 + 1]), double(p[v * 3 + 2]));
  }
  if (!sink.hasBounds_ || vertexCount_ == 0) {
    bounds_ = box;
    return Status();
  }
  Box3d given;
  for (int k = 0; k < 3; k++) {
    given.min[k] = floatBelow(sink.bounds_.min[k]);
    given.max[k] = floatAbove(sink.bounds_.max[k]);
    /* Written so that a NaN in the block's box fails too. */
    if (!(given.min[k] <= box.min[k] && box.max[k] <= given.max[k])) {
      return bufferError(StatusCode::InvalidArgument,
                         "a position outside the bounds the block gave");
    }
  }
  bounds_ = given;
  return Status();
}

Status GeometryBuffers::checkIndices(const GeometryRuns *runs) const
{
  const uint32_t *ix = indices_.data();
  uint32_t most = 0;
  if (runs) {
    for (const GeometryRun &r : *runs) {
      const size_t end = size_t(r.first) + r.count;
      for (size_t i = r.first; i < end; i++) {
        most = ix[i] > most ? ix[i] : most;
      }
    }
  } else {
    for (size_t i = 0; i < indexCount_; i++) {
      most = ix[i] > most ? ix[i] : most;
    }
  }
  if (indexCount_ != 0 && most >= vertexCount_) {
    return bufferError(StatusCode::OutOfRange,
                       "an index of " + std::to_string(most) + " with " +
                           std::to_string(vertexCount_) + " vertices");
  }
  return Status();
}

void GeometryBuffers::fixNormals(float *normals, const GeometryRuns *runs)
{
  const GeometryRun whole{0, vertexCount_};
  const GeometryRun *list = runs ? runs->data() : &whole;
  const size_t count = runs ? runs->size() : 1;
  for (size_t r = 0; r < count; r++) {
    float *n = normals + size_t(list[r].first) * 3;
    for (size_t v = 0; v < list[r].count; v++, n += 3) {
      float len2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
      if (len2 > 0.9998f && len2 < 1.0002f) {
        continue;
      }
      if (!(len2 <= (std::numeric_limits<float>::max)())) {
        /* Too long for its square: brought down by its largest part first. */
        const float most =
            (std::max)({std::fabs(n[0]), std::fabs(n[1]), std::fabs(n[2])});
        n[0] = n[0] / most;
        n[1] = n[1] / most;
        n[2] = n[2] / most;
        len2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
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
}

void GeometryBuffers::computeNormals(float *normals)
{
  float *n = normals;
  const float *p = positions_.data();
  const uint32_t *ix = indices_.data();
  for (size_t i = 0; i < size_t(vertexCount_) * 3; i++) {
    n[i] = 0.0f;
  }
  /* Positions past 1e15 would overflow the cross products and their sums: those meshes
   * are brought down by a power of two, which changes no other mesh's result. */
  float most = 0.0f;
  for (size_t i = 0; i < size_t(vertexCount_) * 3; i++) {
    most = (std::max)(most, std::fabs(p[i]));
  }
  const float shrink = most > 1e15f ? std::ldexp(1.0f, -(std::ilogb(most) + 1)) : 1.0f;
  /* A cross product's length is twice the triangle's area, so the sum is area-weighted. */
  for (size_t t = 0; t + 2 < indexCount_; t += 3) {
    const float *q0 = p + size_t(ix[t]) * 3;
    const float *q1 = p + size_t(ix[t + 1]) * 3;
    const float *q2 = p + size_t(ix[t + 2]) * 3;
    float e1[3], e2[3];
    for (int k = 0; k < 3; k++) {
      e1[k] = q1[k] * shrink - q0[k] * shrink;
      e2[k] = q2[k] * shrink - q0[k] * shrink;
    }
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
  fixNormals(normals);
}

GeometryBuffers::TangentSources GeometryBuffers::tangentSources(const Attribute &a) const
{
  const std::string_view set =
      parseGeometryName(std::string_view(a.info.name.c_str(), a.info.name.size())).set;
  const std::string uv = set.empty() ? std::string("uv") : "uv:" + std::string(set);
  TangentSources from;
  for (int i = 0; i < attributeCount(); i++) {
    const Attribute &other = attributes_[i];
    const std::string_view name(other.info.name.c_str(), other.info.name.size());
    if (from.uv < 0 && other.given && name == uv) {
      from.uv = i;
    }
    if (from.normal < 0 && other.role == GeometryRole::Normal) {
      from.normal = i;
    }
  }
  return from;
}

void GeometryBuffers::computeTangents(Attribute &a)
{
  a.computed = false;
  a.conflicts = 0;
  const TangentSources from = tangentSources(a);
  if (from.uv < 0) {
    a.fallback = TangentFallback::NoUv;
    fillDefault(a);
    return;
  }
  const float *normals = nullptr;
  if (from.normal >= 0) {
    normals = attributes_[from.normal].values.data();
  } else {
    scratchNormals_.resize(size_t(vertexCount_) * 3);
    computeNormals(scratchNormals_.data());
    normals = scratchNormals_.data();
  }
  detail::TangentMesh mesh;
  mesh.positions = {positions_.data(), size_t(vertexCount_) * 3};
  mesh.normals = {normals, size_t(vertexCount_) * 3};
  mesh.uvs = {attributes_[from.uv].values.data(), size_t(vertexCount_) * 2};
  mesh.indices = {indices_.data(), size_t(indexCount_)};
  const detail::TangentResult result =
      detail::computeTangents(mesh, {a.values.data(), size_t(vertexCount_) * 4});
  a.fallback = result.fallback;
  if (result.fallback != TangentFallback::None) {
    fillDefault(a);
    return;
  }
  a.computed = true;
  a.conflicts = result.conflicts;
}

void GeometryBuffers::fillDefault(Attribute &a, uint32_t first)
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
  case GeometryRole::Face:
    fill[0] = -1.0f;
    break;
  case GeometryRole::Normal:
  case GeometryRole::None:
    break;
  }
  const size_t n = size_t(a.info.componentCount);
  float *out = a.values.data();
  for (size_t v = first; v < vertexCount_; v++) {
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
    a.computed = false;
    a.conflicts = 0;
    a.fallback = TangentFallback::None;
    if (written != 0 && written < wanted) {
      return bufferError(StatusCode::FailedPrecondition,
                   "fill wrote a part of the attribute '" + name + "'");
    }
    if (a.given && !allFinite(a.values.data(), wanted)) {
      return bufferError(StatusCode::InvalidArgument,
                   "a value of the attribute '" + name + "' that isn't finite");
    }
    if (a.given && a.role == GeometryRole::Face && !allFaces(a.values.data(), wanted)) {
      return bufferError(StatusCode::InvalidArgument, kNotAFace);
    }
  }
  for (Attribute &a : attributes_) {
    if (a.role == GeometryRole::Normal) {
      if (a.given) {
        fixNormals(a.values.data());
      } else {
        computeNormals(a.values.data());
        a.computed = vertexCount_ != 0;
      }
    } else if (!a.given && a.role != GeometryRole::Tangent) {
      fillDefault(a);
    }
  }
  /* Once every normal is settled, whatever the order they were asked for in. */
  for (Attribute &a : attributes_) {
    if (a.role == GeometryRole::Tangent && !a.given) {
      computeTangents(a);
    }
  }

  CDCC_TRY(takeBounds(sink));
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
    if (a.role == GeometryRole::Face && !allFaces(a.values.data(), a.values.size())) {
      return bufferError(StatusCode::Internal, "a face number that isn't one");
    }
    if (a.role == GeometryRole::Tangent && a.computed) {
      const int normal = tangentSources(a).normal;
      const float *n = normal >= 0 ? attributes_[normal].values.data() : nullptr;
      const float *t = a.values.data();
      for (size_t v = 0; v < vertexCount_; v++, t += 4) {
        const float len2 = t[0] * t[0] + t[1] * t[1] + t[2] * t[2];
        const float along =
            n ? t[0] * n[v * 3] + t[1] * n[v * 3 + 1] + t[2] * n[v * 3 + 2] : 0.0f;
        if (!(len2 > 0.999f && len2 < 1.001f) || !(std::fabs(along) < 1e-3f) ||
            (t[3] != 1.0f && t[3] != -1.0f))
        {
          return bufferError(StatusCode::Internal,
                             "a computed tangent that isn't unit length, at a right angle "
                             "to its normal, with a sign of 1 or -1");
        }
      }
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
