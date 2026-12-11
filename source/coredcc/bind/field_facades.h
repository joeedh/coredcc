#pragma once

/** \file
 * What scripts read of blocks whose kit isn't loaded (plan A5, stage F4): which blocks are
 * placeholders and which kit each needs, and a payload's fields and their defs, read without
 * the provider (lib/read_fields.h). None of it changes the document, and none of it works in
 * a slot.
 */

#include "coredcc/bind/facades.h"

namespace coredcc::script {

/**
 * The document's placeholders whose type isn't registered, as JSON: `[{block, name, type,
 * kit, kitVersion, attachments: [{type, kit, kitVersion}]}]`. `kit` is the kit the file said
 * the type comes from (lib/file_kits.h), or null when it said none; `attachments` are the
 * block's attachments whose type isn't registered. A live block with such an attachment is
 * listed too, with `type` its own. The first 10,000.
 */
StringResult listPlaceholders(Context &ctx);

/**
 * readFields (lib/read_fields.h) of the block whose id text (api/ref_text.h) is `block`, or
 * of its attachment of type `attachment` when that isn't empty: a struct value. NotFound
 * for no such block or attachment.
 */
ValueResult readFields(Context &ctx, const string &block, const string &attachment);

/**
 * fieldDefs of the same, as JSON: `[{name, def, why, ignored, laterType}]`, where `def` is
 * an object of `kind` (propKindName) and what bind/meta.h's writePropertyMeta writes (null
 * when there is none) and `why` is the
 * reason there is none, as `{code, message}`, or null.
 */
StringResult fieldDefs(Context &ctx, const string &block, const string &attachment);

} // namespace coredcc::script
