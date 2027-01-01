#pragma once

/** \file
 * Active attributes: which named set of a block a bare attribute role means
 * (docs/render-geometry.md, "Active attributes").
 *
 * - A request for `uv` with no set means the block's active UV set, if it has one. The
 * names are kept with the block that carries the geometry, in an attachment of coredcc's,
 * so that no block type has to store them.
 * - A block has the attachment exactly while one of its three names is set.
 * - The names change through the command `core.attribute.setActive` (a write by path with
 * undo runs it), or through `setActiveAttribute` when a host makes or restores a block.
 */

#include "coredcc/api/context.h"
#include "coredcc/lib/library.h"
#include "coredcc/scene/render_geometry.h"

#include <string>
#include <string_view>

namespace coredcc {

class ApiStruct;

/** The attachment type, and the struct of the same name: `uvSet`, `colorSet`, `normalSet`. */
inline constexpr const char *kActiveAttributesType = "coredcc.ActiveAttributes";
/** The member of `coredcc.ObjectData` that leads to that struct. Reserved: a data type's
 * own struct can't have a member of this name. */
inline constexpr const char *kActiveAttributesMember = "activeAttributes";
/** Inputs: `block` (a pointer), `role` (UV, COLOR or NORMAL; UV when omitted) and `set`
 * (empty clears). None is remembered between runs. */
inline constexpr const char *kSetActiveAttributeCommand = "core.attribute.setActive";

/**
 * The active set of `role` on `block`, or empty: for none, for a block without the
 * attachment, and for GeometryRole::None. Tangent reads the UV set: `tangent:<set>`
 * belongs to `uv:<set>`. Copy the view before doing anything else to the block, because a
 * change of the block's names (or a restore of the block) invalidates the view.
 */
std::string_view activeAttribute(const Library &lib, BlockHandle block, GeometryRole role);

/**
 * Writes the active set of `role` (Uv, Color or Normal) on `block`, with no undo; an
 * empty `set` clears it. It attaches the attachment for a block's first name and detaches
 * it with its last, and tells listeners of the block's member (`uvSet` and the others).
 *
 * - For the command, and for a host that saves its own blocks: when it makes or restores
 * one, before the history holds a step of that block. Later, a first name or a cleared
 * last one changes which attachments the block has, and a block-snapshot step recorded
 * before that can no longer be undone.
 * - It doesn't ask whether the block carries geometry, or has such a set.
 * - InvalidArgument for Tangent and None, and for a name with a NUL; NotFound for no such
 * block; FailedPrecondition for a block whose attachment this build couldn't read (from a
 * newer coredcc, or damaged) and keeps as it is.
 */
Status
setActiveAttribute(Library &lib, BlockHandle block, GeometryRole role, std::string_view set);

/**
 * The name to ask `block` for when a material asks for `name`, into `out`:
 *
 * - a name with a set (`uv:detail`), or one that isn't a role's, as it is;
 * - a bare role whose active set is named: `uv` becomes `uv:lightmap`, and `tangent`
 * becomes `tangent:lightmap`, the tangents of the active UV set;
 * - a bare role with no active set, as it is. A block with one unnamed set answers that.
 *
 * A renderer calls it for each name before each update, and gives its GeometryBuffers the
 * result when that differs from the name they have (GeometryBuffers::retarget). The
 * block's version doesn't change with its active set, so this is what notices.
 */
void resolveGeometryName(const Library &lib,
                         BlockHandle block,
                         std::string_view name,
                         std::string &out);

/** Registers `core.attribute.setActive`, once. registerSceneCommands calls it, and so
 * does the first write of a name by path. */
Status registerActiveAttributeCommands(Runtime &rt);

namespace detail {
/** The attachment type and its struct. For registerSceneTypes. */
Status registerActiveAttributes(Runtime &rt);
/** Adds `activeAttributes` to the struct of object data. */
void addActiveAttributesMember(ApiStruct &data);
} // namespace detail

} // namespace coredcc
