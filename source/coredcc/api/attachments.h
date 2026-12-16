#pragma once

#include "coredcc/api/struct.h"

namespace coredcc {

/** The member addAttachments adds. The name is reserved on `coredcc.SceneObject`,
 * `coredcc.Scene` and `coredcc.ObjectData`, and on every struct that inherits one of them. */
inline constexpr const char *kAttachmentsMember = "attachments";
/** The item struct `attachments` names. Nothing registers it: an item's own type is its
 * attachment type's data struct. setValueUndo recognises the collection by it. */
inline constexpr const char *kAttachmentStruct = "coredcc.Attachment";

/**
 * Adds an `attachments` collection to a block's struct (its root: the struct the block
 * type's `dataStruct` names, or a parent of it), keyed by the attachment type's name:
 * `objects["A"].attachments["acme.notes"].text`.
 *
 * - **Where:** coredcc calls it for `coredcc.SceneObject`, `coredcc.Scene` and
 *   `coredcc.ObjectData`, beside addCustomProperties. A host calls it for its own block
 *   structs that inherit none of them.
 * - **Items:** the block's attachments whose type has a data struct, in the order they
 *   were attached. A path through one is canonical as the block plus
 *   `[attachments, "<type>", <member>...]`, never by index, and every accessor below it
 *   sees the block in `self.owner`. coredcc's own two types (`coredcc.ActiveAttributes`,
 *   `coredcc.CustomProperties`) have no data struct, so each keeps its one address
 *   (`activeAttributes`, `custom`) and isn't listed.
 * - **Misses** by key are NotFound, with the reason in the message:
 *   - a registered type without a data struct: "'X' isn't listed in 'attachments': its
 *     type has no data struct";
 *   - an attachment the block holds unread (its kit isn't loaded, or its payload is a
 *     newer build's): "the block's 'X' isn't loaded";
 *   - anything else, a Handle key too: "no such item in 'attachments'".
 *
 *   NotFound, so that a `core.property.set` check of a missing attachment passes
 *   MemberMayBeMissing (below).
 * - **Undo:** setValueUndo of a path through `attachments` doesn't ask the owner block
 *   type's `BlockTypeInfo::setUndo` (an attachment isn't the block type's data). It runs
 *   `core.property.set` with SetPropertyFlags::MemberMayBeMissing, because the attachment
 *   may come or go in the same undo group. A member's own `undoHandler` still wins; one in
 *   an attachment's struct should pass that flag to runSetProperty itself.
 *   - The path is recognised by its canonical key (`attachments` first, then the type and
 *     a member) and by the item struct `coredcc.Attachment`, which only this function
 *     gives. A host root with its own collection named `attachments` keeps its handler.
 *   - **A limit:** a pointer with an `address` callback inside an attachment's struct
 *     restarts the canonical key there. Unless the callback spells
 *     `[attachments, "<type>", ...]` itself, a write below it isn't recognised, and the
 *     block type's handler takes it.
 */
void addAttachments(ApiStruct &st);

} // namespace coredcc
