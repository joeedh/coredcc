#pragma once

/** \file
 * The build id of the image that coredcc is linked into: a number that is new for each
 * link. cmake/plugin_host.mjs writes it into the linked file (docs/plugins.md, "For a
 * host").
 */

#include <string>

namespace coredcc {

/** The build id of this image, 32 hex digits. Empty for an image that wasn't given one,
 * which can't load plugins. */
std::string pluginHostBuildId();

/** An address in this image. A plugin compares it to find out that it was linked to the
 * image that loads it, and not to a second copy of it. */
const void *pluginHostKey();

} // namespace coredcc
