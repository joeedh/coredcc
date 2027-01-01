#pragma once

/** \file
 * GeometryBuffers: what a caller of the render-geometry capability keeps for one block
 * (docs/render-geometry.md). It is the storage a block fills, and what a renderer uploads
 * from.
 */

#include "coredcc/base/sip_hash.h"
#include "coredcc/scene/geometry_tangents.h"
#include "coredcc/scene/material_groups.h"
#include "coredcc/scene/render_geometry.h"

#include <span>
#include <string_view>

namespace coredcc {

class Context;
class InstanceBuffers;

/** Where an attribute's values are from. */
enum class AttributeSource : uint8_t {
  /** The block wrote them. */
  Given,
  /** Normals from the triangles, tangents from MikkTSpace. */
  Computed,
  /** The attribute's default. Also everything of a mesh with no vertices. */
  Default,
};

/**
 * The triangles of one block, kept up to date with `update`.
 *
 * - `init` says which attributes are wanted, once.
 * - `update` asks the block for its version, and fills when that changed. It then checks
 * what was written: whole triangles, every index below the vertex count, every value
 * finite, positions inside a box the block gave. A `normal` that isn't unit length is
 * scaled, and one of no length becomes 0, 0, 1.
 * - An attribute the block doesn't have is filled: with normals computed from the
 * triangles, with tangents computed from the normals and the tangent's UV attribute, or
 * with its default. `attributeSource` says which it was.
 * - A block that can say what changed (RenderGeometry::changes) is asked for those runs
 * only, and those are what `update` marks as changed.
 * - A mesh may have several materials (docs/mesh-materials.md): `materials` has a number
 * for each triangle, `materialNames` what the block calls them, and `groupedIndices` the
 * triangles sorted by them, for one draw call for each.
 * - A failed update empties the buffers. The block isn't asked to fill again until its
 * version changes.
 * - One GeometryBuffers is for one block of one Library. Given another block, another
 * Library, or a block whose implementation changed, it fills everything again.
 * - Or it is for one prototype of a block with instances (the other `update`). Everything
 * after the fill is the same.
 *
 * `update` runs on the thread that owns the Library. The arrays stay with their owner; a
 * render thread gets a copy.
 */
class GeometryBuffers {
public:
  GeometryBuffers() = default;
  GeometryBuffers(const GeometryBuffers &) = delete;
  GeometryBuffers &operator=(const GeometryBuffers &) = delete;

  /** The attributes wanted. InvalidArgument for a name that is empty or given twice, a
   * count outside 1 to 4, or another count than a role's own. FailedPrecondition the
   * second time. */
  Status init(std::span<const GeometryAttribute> attributes);

  /**
   * Gives an attribute another name of the same role, and so the same count: `uv` becomes
   * `uv:lightmap` when a block's active UV set changes (resolveGeometryName). The next
   * update fills everything again, whatever the block's version, and also after a failed
   * update; until then the attribute holds the old name's values.
   *
   * - The name it has already is ok, and changes nothing. A name given and taken back
   * before the next update costs no fill.
   * - An attribute of the block's own (`weights`) may take another name of the block's own.
   * - InvalidArgument for a name of another role, an empty name, a name another attribute
   * has, and an attribute that doesn't exist. FailedPrecondition before `init`.
   */
  Status retarget(int attribute, std::string_view name);

  /**
   * Brings the buffers up to date with `block`, which geometryOwner named.
   *
   * - FailedPrecondition, with nothing touched, before `init` and while a sticky error is
   * pending.
   * - NotFound, and empty buffers, for a block without the capability.
   * - The error of a fill that failed, again, while the block's version is the one that
   * failed. The block isn't called for it.
   */
  Status update(Context &ctx, BlockHandle block);

  /**
   * Fills with `instances.list().prototypes[prototype]`.
   *
   * - A key stands for one mesh for all time within instances.table(). So nothing is
   * asked of the block when the buffers hold that table and key already, under the names
   * they have now, whichever block filled them.
   * - Always a fill of everything: a prototype has no changes to ask for.
   * - The error of a fill that failed, again, for the same table, key and names.
   * - FailedPrecondition, with nothing touched, before `init`, while a sticky error is
   * pending, for instances that aren't valid, and for a list that is older than the
   * block's: `prototype` could be another mesh by now. InvalidArgument, with nothing
   * touched, for a prototype outside the list.
   */
  Status update(Context &ctx, const InstanceBuffers &instances, int32_t prototype);

  /** Whether the last update left geometry (which may be none: no vertices). */
  bool valid() const
  {
    return valid_;
  }
  /** Why not. */
  const Status &error() const
  {
    return error_;
  }

  uint32_t vertexCount() const
  {
    return vertexCount_;
  }
  uint32_t indexCount() const
  {
    return indexCount_;
  }
  /** Three per vertex. */
  const litestl::util::Vector<float> &positions() const
  {
    return positions_;
  }
  /** Three per triangle. */
  const litestl::util::Vector<uint32_t> &indices() const
  {
    return indices_;
  }
  int attributeCount() const
  {
    return int(attributes_.size());
  }
  const GeometryAttribute &attributeInfo(int attribute) const
  {
    return attributes_[attribute].info;
  }
  /** componentCount per vertex. */
  const litestl::util::Vector<float> &attribute(int attribute) const
  {
    return attributes_[attribute].values;
  }
  /** Whether the block gave it; if not, it was computed or filled with its default. */
  bool attributeGiven(int attribute) const
  {
    return attributes_[attribute].given;
  }
  AttributeSource attributeSource(int attribute) const
  {
    const Attribute &a = attributes_[attribute];
    return a.given      ? AttributeSource::Given
           : a.computed ? AttributeSource::Computed
                        : AttributeSource::Default;
  }
  /**
   * For a computed `tangent`: how many vertices have corners that wanted different
   * tangents, where the first one's was kept. A vertex has one tangent, so a mirror seam
   * whose vertices are shared, or a pole given as one vertex, is wrong on one side. A
   * block that needs those exact gives such vertices twice, or writes its own tangents.
   * 0 for any other attribute.
   */
  uint32_t tangentConflicts(int attribute) const
  {
    return attributes_[attribute].conflicts;
  }
  /** Why a `tangent` the block didn't write holds its default, 1, 0, 0, 1, and not
   * computed values. None for any other attribute. */
  TangentFallback tangentFallback(int attribute) const
  {
    return attributes_[attribute].fallback;
  }
  /** Around every position, with bounds a `float` has; empty for no vertices. */
  const Box3d &bounds() const
  {
    return bounds_;
  }
  uint32_t skipped() const
  {
    return skipped_;
  }
  uint32_t approximated() const
  {
    return approximated_;
  }

  /** One material number for each triangle, in the block's order. Empty for a block that
   * gave none: then all are 0.
   *
   * Each number is kGeometryNoMaterial or a number that has a name. When there are no
   * names, each number is below kGeometryMaxMaterials. */
  const litestl::util::Vector<uint32_t> &materials() const
  {
    return materials_;
  }
  /** What the block calls its numbers, in order. Empty for a prototype, and for a block
   * without names. */
  const litestl::util::Vector<litestl::util::string> &materialNames() const
  {
    return materialNames_;
  }
  /** An empty string for a number without a name. */
  std::string_view materialName(uint32_t number) const;

  /**
   * The triangles by material, in one run of indices for each number.
   *
   * - It sorts when a triangle or a number changed since the last call, and else costs
   * nothing. The block's own array is given if its order is right.
   * - A renderer that uploads what this says and then calls clearChanged() has the right
   * indices in its buffer, also when the order went from sorted to right and back. If it
   * called clearChanged() after a change without asking for the groups, the next answer
   * says that everything changed. Asking counts as uploading at the next clearChanged().
   * - Groups go by number alone: two numbers with one name are two groups. A block
   * without numbers has one group, number 0. A mesh without triangles has none.
   * - Valid until the next update, retarget or clearChanged.
   */
  GroupedIndices groupedIndices();

  /** Whether an update since clearChanged() changed anything: a value, a size, a material
   * number or a name. */
  bool changed() const
  {
    return changed_;
  }
  /** Whether everything is to be taken as changed: sizes, positions, indices and every
   * attribute. The lists below are then to be ignored. */
  bool changedAll() const
  {
    return changedAll_;
  }
  /** Whether a size changed. A tail that grew is in the lists too, and the lists never
   * reach past the sizes now. An uploader that has to make its own buffer anew for another
   * size uploads all of it: the lists say what changed, not what a new buffer lacks. */
  bool resized() const
  {
    return resized_;
  }
  /** What changed, as runs: sorted and apart. Positions and each attribute in vertices. */
  const GeometryRuns &changedPositions() const
  {
    return changedPositions_;
  }
  const GeometryRuns &changedAttribute(int attribute) const
  {
    return attributes_[attribute].changed;
  }
  const GeometryRuns &changedIndices() const
  {
    return changedIndices_;
  }
  /** In triangles, in the block's order. A changed triangle is listed too, also if its
   * number is the same. For what to upload, ask groupedIndices(). */
  const GeometryRuns &changedMaterials() const
  {
    return changedMaterials_;
  }
  /** Whether the list of names changed. A number may have another name now without being
   * in changedMaterials(). It is set or not also when changedAll() is. */
  bool materialNamesChanged() const
  {
    return materialNamesChanged_;
  }
  /** Changes add up over updates until this. One uploader reads them, and its owner
   * clears them. */
  void clearChanged();

  /** Checks all that `update` leaves true, and that normals are unit length. For tests
   * and debug builds: it reads every value. */
  Status validate() const;

private:
  friend class GeometrySink;

  struct Attribute {
    GeometryAttribute info;
    GeometryRole role = GeometryRole::None;
    litestl::util::Vector<float> values;
    /* The name the values are of: the one at the last fill of everything. */
    litestl::util::string filled;
    GeometryRuns changed;
    bool given = false;
    bool computed = false;
    /* Of a computed tangent. */
    uint32_t conflicts = 0;
    TangentFallback fallback = TangentFallback::None;
  };

  /* Empties the arrays; the attribute list stays. */
  void clear();
  /* Empties, and remembers `status` and the version that failed (0 for none). */
  Status fail(Status status, BlockHandle block, const IfaceTable *table, double version);
  /* Before a fill of everything. */
  void beginFill();
  /* After one that returned `status`: checks what was written, and keeps it or fails. */
  Status endFill(Runtime &rt,
                 Status status,
                 const GeometrySink &sink,
                 const MaterialNames &names,
                 BlockHandle block,
                 const IfaceTable *table,
                 double version);
  /* What endFill does with a fill that returned ok. */
  Status finish(const GeometrySink &sink, size_t nameCount);
  /* A fill of the runs `changes` listed, and what follows it. Sets `refill` when the
   * block said all. */
  Status updateChanged(Runtime &rt,
                       const RenderGeometry &geometry,
                       const MaterialNames &names,
                       bool &refill);
  Status finishChanged(const GeometrySink &sink,
                       uint32_t oldVertices,
                       uint32_t oldIndices,
                       size_t nameCount);
  /* The names of the version that was just taken. */
  void takeNames(const MaterialNames &names);
  /* A triangle or a material number changed. */
  void trianglesChanged();
  /* The indices of these runs; all of them by default. */
  Status checkIndices(const GeometryRuns *runs = nullptr) const;
  /* That these triangles' numbers are allowed with so many names; all by default. */
  Status checkMaterials(size_t nameCount, const GeometryRuns *runs = nullptr) const;
  /* Three floats for each vertex, in `normals`. */
  void fixNormals(float *normals, const GeometryRuns *runs = nullptr);
  void computeNormals(float *normals);
  /* What a tangent attribute is computed from, as attribute indices: its UV attribute if
   * the block wrote it, and the first `normal` wanted; -1 for none. */
  struct TangentSources {
    int uv = -1;
    int normal = -1;
  };
  TangentSources tangentSources(const Attribute &a) const;
  /* Fills a tangent attribute the block didn't write: computed, or the default. */
  void computeTangents(Attribute &a);
  /* From vertex `first` on. */
  void fillDefault(Attribute &a, uint32_t first = 0);
  Status takeBounds(const GeometrySink &sink);

  bool inited_ = false;
  /* A name changed: the next update fills everything, whatever the versions say. */
  bool refillNext_ = false;
  bool valid_ = false;
  bool changed_ = false;
  bool changedAll_ = false;
  bool resized_ = false;
  bool materialNamesChanged_ = false;
  GeometryRuns changedPositions_;
  GeometryRuns changedIndices_;
  GeometryRuns changedMaterials_;
  Status error_;
  /* What filled them, or failed to. */
  const Library *library_ = nullptr;
  BlockHandle block_;
  /* RenderGeometry's or RenderInstances' table, which are never the same. */
  const IfaceTable *table_ = nullptr;
  /* The prototype's key, while table_ is RenderInstances'. */
  Hash128 key_;
  double version_ = 0.0;
  double failedVersion_ = 0.0;

  uint32_t vertexCount_ = 0;
  uint32_t indexCount_ = 0;
  uint32_t skipped_ = 0;
  uint32_t approximated_ = 0;
  Box3d bounds_;
  litestl::util::Vector<float> positions_;
  litestl::util::Vector<uint32_t> indices_;
  litestl::util::Vector<Attribute> attributes_;
  /* Normals for tangents, when no `normal` is wanted. */
  litestl::util::Vector<float> scratchNormals_;
  litestl::util::Vector<uint32_t> materials_;
  litestl::util::Vector<litestl::util::string> materialNames_;

  /* What groupedIndices gave last. sortedIndices_ is empty while the block's order is
   * right. */
  litestl::util::Vector<MaterialGroup> groups_;
  litestl::util::Vector<uint32_t> sortedIndices_;
  bool sorted_ = false;
  /* A triangle or a number changed since the last groupedIndices, or clearChanged. */
  bool sortDue_ = false;
  bool trianglesChanged_ = false;
  /* What the uploader holds, going by its last clearChanged: a sorted copy, or something
   * that groupedIndices never told it to replace. */
  bool uploadedSorted_ = false;
  bool uploadedStale_ = false;
};

} // namespace coredcc
