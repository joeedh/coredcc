#pragma once

/** \file
 * The render-instances capability (docs/render-instances.md): a block gives a few meshes,
 * its prototypes, and a list of the places to draw them at. A renderer keeps the list in
 * an InstanceBuffers (scene/instance_buffers.h), and each prototype's mesh in a
 * GeometryBuffers.
 */

#include "coredcc/base/iface/iface.h"
#include "coredcc/base/sip_hash.h"
#include "coredcc/base/status.h"
#include "coredcc/bvh/box.h"
#include "coredcc/lib/library.h"
#include "coredcc/scene/render_geometry.h"

#include "litestl/math/matrix_bindings.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <cstdint>

namespace coredcc {

using litestl::math::mat4d;

/** The most instances one block may give. */
inline constexpr uint32_t kInstancesMax = uint32_t(1) << 22;

/** A mesh that a block draws at several places. */
struct InstancePrototype {
  /** Stands for the mesh: its triangles with their material numbers. Within one block
   * type, equal keys mean that fillPrototype gives equal meshes, in every block and at
   * any time. So a mesh never changes: a prototype that changes gets another key.
   *
   * - Equal triangles with other material numbers are another mesh, and need another key.
   * - The key doesn't stand for `materials`: two prototypes with one key may have
   * different ones, and share the mesh.
   * - Two keys for equal meshes are allowed, and so is one key twice in a list. Not 0. */
  Hash128 key;
  /** Around the mesh, in the prototype's own space. Empty for a mesh of no vertices. */
  Box3d bounds;
  /** For each material number of the mesh, an index into InstanceList::materials, or -1
   * for none.
   *
   * - A mesh of one material writes no numbers, which makes them all 0, and has one entry
   * here.
   * - A number past the end has no material, which isn't an error. So empty means none
   * for the whole mesh. */
  litestl::util::Vector<int32_t> materials;
};

/**
 * The instances of one block. The last four arrays have one entry for each instance
 * (`transforms` has 12 numbers); an instance's place is its index in them.
 *
 * A block that knows how many it has calls `reserve_exact` on each array first: an array
 * that grows by appending can hold up to twice the memory.
 */
struct InstanceList {
  /** Added to every instance's position, in the block's space. It is in doubles, so that
   * instances far from the block's own origin lose nothing. Best near their middle. */
  double3 origin = double3(0.0, 0.0, 0.0);
  litestl::util::Vector<InstancePrototype> prototypes;
  /** Names, such as `timber`. What a name refers to is the host's matter. */
  litestl::util::Vector<litestl::util::string> materials;

  /** Three rows of four numbers, m0 to m11. The prototype's point (x, y, z) goes to
   * `origin + (m0 x + m1 y + m2 z + m3, m4 x + ... + m7, m8 x + ... + m11)` in the
   * block's space. Any finite numbers are allowed: uneven size, shear, mirrored, flat. */
  litestl::util::Vector<float> transforms;
  /** Indices into `prototypes`. */
  litestl::util::Vector<uint32_t> prototype;
  /** Name the instances: a key stays with its instance for as long as the block says that
   * it is the same one, while its place may change with every version. Not 0, and no two
   * are equal. */
  litestl::util::Vector<Hash128> keys;
  /** Empty, or indices into `materials`. Each replaces all of its prototype's, also for
   * triangles that have none there; -1 leaves the prototype's. */
  litestl::util::Vector<int32_t> material;

  /** Instances. */
  size_t count() const
  {
    return prototype.size();
  }

  /** Opaque: only native blocks give instances. */
  static litestl::binding::types::Struct<InstanceList> *defineBindings();
};

/**
 * Prototype to block space, for the instance at `place`: column-major and affine, as
 * TransformState::world is. The object's ObjectEval::dataWorld comes after it.
 *
 * A negative determinant of the two together reverses the winding of the triangles.
 */
mat4d instanceMatrix(const InstanceList &list, size_t place);
/**
 * The material of the instance at `place`, for its triangles with the material number
 * `number`: the instance's own, else its prototype's for that number, else -1, which
 * leaves the object's own. A prototype has nothing for kGeometryNoMaterial.
 */
int32_t instanceMaterial(const InstanceList &list, size_t place, uint32_t number);
/** Around all instances, in the block's space: for Spatial::localBounds, which has to
 * contain them. It needs no InstanceIndex. Instances whose box is empty or isn't finite
 * don't count, as they can't be found by InstanceIndex. */
Box3d instanceBounds(const InstanceList &list);

/**
 * Meshes drawn at many places. None of the slots may change anything, and all are called
 * on the thread that owns the Library. A block may implement RenderGeometry too: that
 * gives its own triangles, and this its instances, each with its own version.
 *
 * - `instancesVersion`: a whole number from 1 to 2^53. Equal versions mean an equal list,
 * as for RenderGeometry::version.
 * - `readInstances`: writes the whole list. The caller gives an empty one.
 * - `fillPrototype`: writes the mesh of `prototypes[prototype]` of the list as it is now,
 * in the prototype's own space, as RenderGeometry::fill does. It is always asked for
 * everything. A renderer may ask again at any time, with other attributes.
 * - `instanceKey`: the key of the instance at `place` of the list as it is now; 0 for no
 * such place.
 */
struct RenderInstances : IfaceRef {
  double instancesVersion() const
  {
    return CDCC_CALL(instancesVersion);
  }
  Status readInstances(InstanceList &out) const
  {
    return CDCC_CALL(readInstances, out);
  }
  Status fillPrototype(int32_t prototype, GeometrySink &sink) const
  {
    return CDCC_CALL(fillPrototype, prototype, sink);
  }
  Hash128 instanceKey(int32_t place) const
  {
    return CDCC_CALL(instanceKey, place);
  }

  CDCC_INTERFACE(RenderInstances, "coredcc::RenderInstances")
  {
    BIND_STRUCT_METHOD(st, instancesVersion, MARGS());
    BIND_STRUCT_METHOD(st, readInstances, MARGS("out"));
    BIND_STRUCT_METHOD(st, fillPrototype, MARGS("prototype", "sink"));
    BIND_STRUCT_METHOD(st, instanceKey, MARGS("place"));
  }
};

/** The block that carries an object's instances, and its capability. */
struct InstanceOwner {
  BlockHandle block;
  RenderInstances instances;

  explicit operator bool() const
  {
    return bool(instances);
  }
};
/** Returns the object's data block if that block has the capability. Otherwise returns
 * the object itself if the object has it, and nothing if neither does. It is found
 * independently of geometryOwner, and can be another block. */
InstanceOwner instanceOwner(const Library &lib, BlockHandle object);

} // namespace coredcc
