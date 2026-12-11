#pragma once

/* The test app's block type of fields, `testapp.Fields` (plan A5, stage F4): a provider that
 * writes its bag with BlockWriter::fields, so a file of it read by a build without the
 * `testapp` kit still says what each field is (readFields, fieldDefs). */
#include "coredcc/api/context.h"
#include "coredcc/lib/library.h"

#include <string>

namespace testapp {

/** Registers the block type. Inside the `testapp` kit's registration. */
void registerFieldsBlocks(coredcc::Runtime &rt);
/** A new Fields block, a GC root, with `label` and `size` set; its id as text (api/ref_text.h),
 * or empty on failure. */
std::string createFieldsBlock(coredcc::Context &ctx, const std::string &label, double size);

} // namespace testapp
