#include "coredcc/scene/geometry_buffers.h"

#include "coredcc/api/context.h"
#include "coredcc/scene/geometry_runs.h"
#include "coredcc/scene/instance_buffers.h"

#include <string>
#include <utility>

namespace coredcc {

using detail::addRuns;
using detail::bufferError;
using detail::clipRuns;
using detail::joinRuns;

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

std::string_view GeometryBuffers::materialName(uint32_t number) const
{
  if (number >= materialNames_.size()) {
    return {};
  }
  const litestl::util::string &name = materialNames_[int(number)];
  return std::string_view(name.c_str(), name.size());
}

GroupedIndices GeometryBuffers::groupedIndices()
{
  if (sortDue_) {
    sortDue_ = false;
    sorted_ = groupByMaterial({indices_.data(), indices_.size()},
                              {materials_.data(), materials_.size()},
                              groups_,
                              sortedIndices_);
  }
  const litestl::util::Vector<uint32_t> &indices = sorted_ ? sortedIndices_ : indices_;
  GroupedIndices out;
  out.indices = {indices.data(), indices.size()};
  out.groups = {groups_.data(), groups_.size()};
  /* The runs are of the block's array. They are enough only if the uploader holds that
   * array, and is to go on holding it. */
  out.changedAll = changedAll_ || uploadedStale_ ||
                   (trianglesChanged_ && (sorted_ || uploadedSorted_));
  if (!out.changedAll) {
    out.changed = {changedIndices_.data(), changedIndices_.size()};
  }
  return out;
}

void GeometryBuffers::trianglesChanged()
{
  trianglesChanged_ = true;
  sortDue_ = true;
}

void GeometryBuffers::takeNames(const MaterialNames &names)
{
  bool same = names.count() == materialNames_.size();
  for (size_t i = 0; i < names.count() && same; i++) {
    same = names.names()[int(i)] == materialNames_[int(i)];
  }
  if (!same) {
    materialNames_ = names.names();
    materialNamesChanged_ = true;
    changed_ = true;
  }
}

void GeometryBuffers::clearChanged()
{
  /* While a sort is due, the last change was never told to the uploader. */
  uploadedStale_ = sortDue_;
  uploadedSorted_ = sorted_;
  trianglesChanged_ = false;
  materialNamesChanged_ = false;
  changedMaterials_.resize(0);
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
  materials_.resize(0);
  materialNames_.clear();
}

Status GeometryBuffers::fail(Status status,
                             BlockHandle block,
                             const IfaceTable *table,
                             double version)
{
  /* An uploader has something to drop only if there was something. */
  const bool had = valid_;
  if (had) {
    trianglesChanged();
    materialNamesChanged_ = materialNamesChanged_ || materialNames_.size() != 0;
  }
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
  /* The names belong to the version: read also when no triangle changed. */
  MaterialNames names;
  if (Status named = geometryMaterialNames(rt, geometry, names); !named.ok()) {
    return fail(std::move(named), block, geometry.table(), version);
  }
  /* From no vertices there is nothing to compare with: which attributes the block has is
   * only known from a fill of everything. The same goes for no triangles and numbers. */
  if (!refillNext_ && same && valid_ && vertexCount_ != 0 && indexCount_ != 0 &&
      geometry.hasChanges())
  {
    bool refill = false;
    Status changed = updateChanged(rt, geometry, names, refill);
    if (!refill) {
      if (!changed.ok()) {
        return fail(std::move(changed), block, geometry.table(), version);
      }
      version_ = version;
      takeNames(names);
      return Status();
    }
  }

  beginFill();
  GeometrySink sink(*this);
  Status status = geometry.fill(sink);
  return endFill(rt, std::move(status), sink, names, block, geometry.table(), version);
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
                 MaterialNames(), /* a prototype has numbers only */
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
                                const MaterialNames &names,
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
    status = finish(sink, names.count());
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
  trianglesChanged();
  takeNames(names);
  return Status();
}

Status GeometryBuffers::updateChanged(Runtime &rt,
                                      const RenderGeometry &geometry,
                                      const MaterialNames &names,
                                      bool &refill)
{
  GeometryChangeSink told(*this);
  geometry.changes(version_, told);
  if (rt.hasStickyError()) {
    return rt.takeStickyError();
  }
  CDCC_TRY(told.error_);
  /* To no vertices or no triangles is a fill of everything too: nothing is given by an
   * empty block. */
  if (told.all_ ||
      (told.resized_ && (told.vertexCount_ == 0 || told.indexCount_ == 0)))
  {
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
  /* A block without numbers isn't asked for any. */
  if (materials_.size() != 0) {
    addRuns(sink.materialRuns_, told.materialRuns_);
    for (const GeometryRun &r : sink.indexRuns_) {
      /* Every triangle that the run touches. */
      const uint32_t first = r.first / 3;
      sink.materialRuns_.append(GeometryRun{first, (r.first + r.count + 2) / 3 - first});
    }
    joinRuns(sink.materialRuns_);
  }
  bool any = sink.positionRuns_.size() != 0 || sink.indexRuns_.size() != 0 ||
             sink.materialRuns_.size() != 0;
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

  /* Numbers that aren't written now may have lost their names, or need one now. */
  const bool renumbered =
      names.count() != 0 &&
      (materialNames_.size() == 0 || names.count() < materialNames_.size());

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
    /* Nothing the caller holds changed, except maybe names. */
    return renumbered ? checkMaterials(names.count()) : Status();
  }
  CDCC_TRY(finishChanged(sink, oldVertices, oldIndices, names.count()));
  if (renumbered) {
    CDCC_TRY(checkMaterials(names.count()));
  }

  changed_ = true;
  resized_ = resized_ || sized;
  addRuns(changedPositions_, sink.positionRuns_);
  joinRuns(changedPositions_);
  addRuns(changedIndices_, sink.indexRuns_);
  joinRuns(changedIndices_);
  addRuns(changedMaterials_, sink.materialRuns_);
  joinRuns(changedMaterials_);
  if (sink.indexRuns_.size() != 0 || sink.materialRuns_.size() != 0 ||
      indexCount_ != oldIndices)
  {
    trianglesChanged();
  }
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
    clipRuns(changedMaterials_, indexCount_ / 3);
  }
  return Status();
}

} // namespace coredcc
