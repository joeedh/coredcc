#pragma once

/** \file
 * PayloadKind: whether a payload is a block's or an attachment's. */

#include <cstdint>

namespace coredcc {

/**
 * The kind of type a payload is of. Where only these two make sense (payload migrators,
 * the kits a file names) it takes the place of TypeNameKind, whose other kinds name types
 * that have no payload. The values are stored in files (the KITS chunk's section kinds):
 * they never change meaning.
 */
enum class PayloadKind : uint8_t { Block = 0, Attachment = 1 };

} // namespace coredcc