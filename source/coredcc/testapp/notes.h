#pragma once

/* The test app's attachment type, `testapp.Note` (the attachments plan, stage A3): a text and
 * a pointer to an object, with a data struct of the same name, so a script reaches it as
 * `<block>.attachments["testapp.Note"]`. Any block can have one; the script test puts it
 * on a box. */
#include "coredcc/base/runtime.h"

namespace testapp {

/** Registers the attachment type and its struct. Inside the `testapp` kit's registration. */
void registerNotes(coredcc::Runtime &rt);

} // namespace testapp
