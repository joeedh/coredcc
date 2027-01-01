#pragma once

/** \file
 * The render-geometry capability (docs/render-geometry.md): a block gives a renderer
 * triangles, positions and named attributes, by writing them into arrays the caller keeps
 * (GeometryBuffers, scene/geometry_buffers.h).
 */

#include "coredcc/base/iface/iface.h"
#include "coredcc/base/status.h"
#include "coredcc/bvh/box.h"
#include "coredcc/lib/library.h"

#include "litestl/util/function.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace coredcc {

class GeometryBuffers;

/**
 * What an attribute is for. The roles are coredcc's; None is a name of the block's own.
 *
 * Face is the face a vertex belongs to, for a renderer that draws lines between faces or
 * says which face a pixel shows: one whole number from 0 to kGeometryMaxFace, or -1 for no
 * face. A triangle's three vertices carry the same number, so a block answers it only
 * where its faces don't share vertices, and isn't to split vertices for it. Which face a
 * number is, the block says: it holds for the version the fill gave, and no longer.
 */
enum class GeometryRole : uint8_t { None, Normal, Uv, Color, Tangent, Face };

/** The largest face number: a float holds every whole number up to one more exactly. */
inline constexpr float kGeometryMaxFace = 16777215.0f;

/** An attribute's name taken apart: `uv:lightmap` is Uv and "lightmap", `uv` is Uv and no
 * set. Anything else (`weights`, `uv.a.coord`, `paint:x`) is None, with the whole name as
 * the set. `face` has no sets: `face:x` is None. */
struct GeometryName {
  GeometryRole role = GeometryRole::None;
  std::string_view set;
};
GeometryName parseGeometryName(std::string_view name);
/** Components per vertex of a role's attribute: 3, 2, 4, 4, and 1 for Face; 0 for None. */
int geometryRoleComponentCount(GeometryRole role);

/** An attribute a caller wants: one to four floats per vertex. */
struct GeometryAttribute {
  /** A role, a role and a set (`uv:lightmap`), or a name of the block's own. */
  litestl::util::string name;
  /** 1 to 4. A role's own count, for a role. */
  int componentCount = 0;
  /** What a vertex gets when the block doesn't have the attribute, for a name that has no
   * role. A role has its own: uv 0, 0; color 1, 1, 1, 1; tangent 1, 0, 0, 1; face -1;
   * normals are computed from the triangles. */
  float fill[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

/** The most vertices and indices one block may give: `begin` refuses more. With them no
 * array's size in bytes passes 32 bits, which matters for a WASM build. */
inline constexpr uint32_t kGeometryMaxVertices = uint32_t(1) << 26;
inline constexpr uint32_t kGeometryMaxIndices = uint32_t(3) << 26;

/** The number of a triangle without a material: the object's own is used. */
inline constexpr uint32_t kGeometryNoMaterial = 0xFFFFFFFFu;
/** The most materials one mesh may have. Numbers are below it. */
inline constexpr uint32_t kGeometryMaxMaterials = 65536;

/** A run of vertices, of indices, or of triangles. */
struct GeometryRun {
  uint32_t first = 0;
  uint32_t count = 0;
};
using GeometryRuns = litestl::util::Vector<GeometryRun>;

/**
 * What RenderGeometry::fill and RenderInstances::fillPrototype write to: a view of one
 * GeometryBuffers, and of what this call wants.
 *
 * The block calls `begin` once, with the sizes it has now, and then writes runs, in any
 * order and any number of calls. The block may write more than was asked (up to
 * everything), but not less. The block leaves alone an attribute that it doesn't have.
 *
 * Material numbers are optional (docs/mesh-materials.md): a mesh whose triangles all have
 * one material writes none. A fill of everything that writes some has to write one for
 * each triangle.
 *
 * What is asked is everything (`wantsAll`), or runs of each array: sorted, apart, and
 * inside the sizes the block last reported.
 *
 * Every write returns a Status. A failed one fails the caller's update whether or not the
 * block passes it on: a write before `begin`, a second `begin`, a run outside the arrays,
 * an attribute that doesn't exist, values that aren't whole vertices.
 */
class GeometrySink {
public:
  explicit GeometrySink(GeometryBuffers &buffers) : buffers_(buffers)
  {
  }
  GeometrySink(const GeometrySink &) = delete;
  GeometrySink &operator=(const GeometrySink &) = delete;

  /** The attributes wanted. */
  int attributeCount() const;
  /** Empty for an index that doesn't exist. */
  std::string_view attributeName(int attribute) const;
  /** 0 for an index that doesn't exist. */
  int attributeComponentCount(int attribute) const;
  /** Whether everything is wanted: all positions, indices and attributes. */
  bool wantsAll() const
  {
    return all_;
  }
  /** The runs wanted when not everything is: of positions, of one attribute, of indices.
   * None for an attribute that doesn't exist. */
  const GeometryRuns &positionRuns() const
  {
    return positionRuns_;
  }
  const GeometryRuns &attributeRuns(int attribute) const;
  const GeometryRuns &indexRuns() const
  {
    return indexRuns_;
  }

  /** The runs of triangles whose material numbers are wanted, when not everything is. All
   * of them have to be written. None if the last fill of everything had no numbers. */
  const GeometryRuns &materialRuns() const
  {
    return materialRuns_;
  }

  /** The sizes now: vertices, and indices (three per triangle). The arrays are resized,
   * keeping what they had; new elements are zero. OutOfRange past kGeometryMaxVertices or
   * kGeometryMaxIndices, and for sizes there is no memory for. */
  Status begin(uint32_t vertexCount, uint32_t indexCount);
  /** Three floats per vertex, from vertex `first`. */
  Status writePositions(uint32_t first, std::span<const float> values);
  /** From index `first`. Counter-clockwise seen from the front. */
  Status writeIndices(uint32_t first, std::span<const uint32_t> values);
  /** attributeComponentCount(attribute) floats per vertex, from vertex `first`. */
  Status writeAttribute(int attribute, uint32_t first, std::span<const float> values);

  /** One material number for each triangle, from triangle `first`: the place of its name
   * in RenderGeometry::materialNames, or kGeometryNoMaterial.
   *
   * - The first call makes room for all numbers. OutOfRange if there is no memory.
   * - FailedPrecondition when not everything is wanted and the last fill of everything
   * had no numbers: a block whose numbers appear or go says `all` in its changes. */
  Status writeMaterials(uint32_t first, std::span<const uint32_t> numbers);

  /** The same runs, for writing in place: 3 * count floats, and so on. An empty span for a
   * run that can't be written, which fails the update as a failed write does. */
  std::span<float> positionsOut(uint32_t first, uint32_t count);
  std::span<uint32_t> indicesOut(uint32_t first, uint32_t count);
  std::span<float> attributeOut(int attribute, uint32_t first, uint32_t count);
  std::span<uint32_t> materialsOut(uint32_t first, uint32_t count);

  /** (optional) A box around every position. The positions written in this fill must lie
   * inside it. */
  void setBounds(const Box3d &box);
  /** (optional) How many parts of the block's geometry were left out: faces that can't be
   * triangulated, say. A total for the block. */
  void setSkipped(uint32_t count);
  /** (optional) How many parts were given as stand-ins. A total for the block. */
  void setApproximated(uint32_t count);

  static litestl::binding::types::Struct<GeometrySink> *defineBindings();

private:
  friend class GeometryBuffers;

  Status fail(StatusCode code, const char *what);
  /* Whether `count` elements from `first` fit in `size`: ok, or the failure, which the
   * sink then remembers. */
  Status fits(uint32_t first, size_t count, uint32_t size, const char *what);

  /* Before the first number is written: room for all of them. */
  Status beginMaterials();
  /* Notes a write that isn't inside one wanted run. */
  void noteWrite(const GeometryRuns &wanted, uint32_t first, uint32_t count);

  GeometryBuffers &buffers_;
  bool all_ = true;
  /* A write went outside what was wanted: everything is checked again. */
  bool extra_ = false;
  /* With runs: the sizes `begin` has to give. */
  uint32_t wantVertices_ = 0;
  uint32_t wantIndices_ = 0;
  GeometryRuns positionRuns_;
  GeometryRuns indexRuns_;
  litestl::util::Vector<GeometryRuns> attributeRuns_;
  GeometryRuns materialRuns_;
  bool hasSkipped_ = false;
  bool hasApproximated_ = false;
  bool began_ = false;
  bool beganMaterials_ = false;
  bool hasBounds_ = false;
  Box3d bounds_;
  uint32_t skipped_ = 0;
  uint32_t approximated_ = 0;
  /* Values written to each array, added up: overlaps count twice. */
  size_t positionsWritten_ = 0;
  size_t indicesWritten_ = 0;
  litestl::util::Vector<size_t> attributesWritten_;
  size_t materialsWritten_ = 0;
  /* The first write that failed. */
  Status error_;
};

/**
 * What RenderGeometry::changes tells: what differs between an earlier version and now.
 * Every run is in the numbering the block has now.
 *
 * - `all`: everything.
 * - `resize`: the sizes now, before any run, when a size changed. What is past the old
 * sizes counts as changed without being listed.
 * - `vertices`: positions and every attribute of these vertices.
 * - `attribute`: one attribute of these vertices. A name the caller didn't ask for is
 * ignored.
 * - `indices`: also the material numbers of every triangle that the run touches.
 * - `materials`: the numbers of these triangles, and not the triangles. What is computed
 * from the triangles, normals and tangents, is kept.
 * - Nothing at all: the version changed and the geometry didn't.
 *
 * A face that changed size moves all that follows it: the block lists from that face to
 * the end, or says `all`. A run outside the sizes, or a `resize` after a run, fails the
 * caller's update.
 */
class GeometryChangeSink {
public:
  explicit GeometryChangeSink(const GeometryBuffers &buffers);
  GeometryChangeSink(const GeometryChangeSink &) = delete;
  GeometryChangeSink &operator=(const GeometryChangeSink &) = delete;

  void all()
  {
    all_ = true;
  }
  Status resize(uint32_t vertexCount, uint32_t indexCount);
  Status vertices(uint32_t first, uint32_t count);
  Status attribute(std::string_view name, uint32_t first, uint32_t count);
  Status indices(uint32_t first, uint32_t count);
  /** For a mesh whose last fill of everything had no numbers, nothing is asked for. */
  Status materials(uint32_t firstTriangle, uint32_t count);

  static litestl::binding::types::Struct<GeometryChangeSink> *defineBindings();

private:
  friend class GeometryBuffers;

  Status fail(StatusCode code, const char *what);
  Status add(GeometryRuns &runs, uint32_t first, uint32_t count, uint32_t size);

  const GeometryBuffers &buffers_;
  bool all_ = false;
  bool resized_ = false;
  bool anyRun_ = false;
  uint32_t vertexCount_ = 0;
  uint32_t indexCount_ = 0;
  GeometryRuns vertexRuns_;
  GeometryRuns indexRuns_;
  litestl::util::Vector<GeometryRuns> attributeRuns_;
  GeometryRuns materialRuns_;
  Status error_;
};

/**
 * What RenderGeometry::materialNames writes to: what a mesh's material numbers are
 * called, such as `brick`. What a name refers to is the host's matter.
 */
class MaterialNames {
public:
  /** Names the next number: the first call says what 0 is called.
   *
   * - An empty name says that no material is stated: the object's own is used.
   * - Two numbers may have the same name.
   * - OutOfRange past kGeometryMaxMaterials names. The caller's update then fails, also if
   * the block doesn't look at this Status. */
  Status add(std::string_view name);
  /** How many there are. */
  size_t count() const
  {
    return names_.size();
  }
  const litestl::util::Vector<litestl::util::string> &names() const
  {
    return names_;
  }
  /** The first `add` that failed. */
  const Status &error() const
  {
    return error_;
  }
  void clear();

  /** Opaque: a script adds names through a facade (bind/geometry_facades.h). */
  static litestl::binding::types::Struct<MaterialNames> *defineBindings();

private:
  litestl::util::Vector<litestl::util::string> names_;
  Status error_;
};

/**
 * Triangles for a renderer. All coordinates are the block's own. None of the slots may
 * change anything.
 *
 * - `version`: a whole number above 0, at most 2^53. Equal versions mean equal content: a
 * value never comes back for other content. A counter that only grows does that, and so
 * does a number made from the content.
 * - `fill`: writes what `sink` asks for.
 * - `changes` (optional): says what changed since `since`, a value `version` gave
 * earlier. Nothing orders two versions: a block that can't say what happened between
 * `since` and now says `all`. Without the slot, every other version is a fill of
 * everything.
 * - `materialNames` (optional): adds the names of the material numbers, in order. They
 * belong to the version, as the triangles do. No names is the same as no slot. When there
 * are names, every number has to have one, or be kGeometryNoMaterial.
 */
struct RenderGeometry : IfaceRef {
  double version() const
  {
    return CDCC_CALL(version);
  }
  Status fill(GeometrySink &sink) const
  {
    return CDCC_CALL(fill, sink);
  }
  bool hasChanges() const
  {
    return CDCC_HAS(changes);
  }
  void changes(double since, GeometryChangeSink &sink) const
  {
    CDCC_CALL(changes, since, sink);
  }
  bool hasMaterialNames() const
  {
    return CDCC_HAS(materialNames);
  }
  void materialNames(MaterialNames &out) const
  {
    CDCC_CALL(materialNames, out);
  }

  CDCC_INTERFACE(RenderGeometry, "coredcc::RenderGeometry")
  {
    BIND_STRUCT_METHOD(st, version, MARGS());
    BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
    BIND_OPTIONAL_METHOD(st, changes, MARGS("since", "sink"));
    BIND_OPTIONAL_METHOD(st, materialNames, MARGS("out"));
  }
};

/** The block that carries an object's geometry, and its capability. */
struct GeometryOwner {
  BlockHandle block;
  RenderGeometry geometry;

  explicit operator bool() const
  {
    return bool(geometry);
  }
};
/** Returns the object's data block if that block has the capability. Otherwise returns
 * the object itself if the object has it, and nothing if neither does. Either way the
 * geometry is in the data's space (ObjectEval::dataWorld). */
GeometryOwner geometryOwner(const Library &lib, BlockHandle object);

/**
 * Asks `geometry` for its version, as GeometryBuffers::update does, for a host that probes
 * versions itself (a script's `version` can throw).
 * - **FailedPrecondition while a sticky error is pending,** without calling the block or
 *   taking the error: it isn't this block's.
 * - **The block's own failure** (a script's throw, which leaves a sticky error) is taken and
 *   returned, so none is left behind.
 * - **InvalidArgument** for a value that isn't a whole number from 1 to 2^53.
 */
Result<double> geometryVersion(Runtime &rt, const RenderGeometry &geometry);

/**
 * The names of `geometry`'s material numbers, as GeometryBuffers::update asks for them.
 * It is for a host that wants them without a mesh: a panel that lists a block's materials.
 * - `out` is emptied first. No names, and ok, for a block without the slot.
 * - **FailedPrecondition while a sticky error is pending,** as for geometryVersion.
 * - **The block's own failure** (a throw, or more names than are allowed) is returned,
 *   with no names and no sticky error left behind.
 */
Status geometryMaterialNames(Runtime &rt,
                             const RenderGeometry &geometry,
                             MaterialNames &out);

namespace detail {
/** What geometryVersion does, for any slot that gives a version: `ask` calls it, and
 * `who` comes in front of the messages ("GeometryBuffers: "). */
Result<double>
askVersion(Runtime &rt, const char *who, litestl::util::function_ref<double()> ask);
} // namespace detail

} // namespace coredcc
