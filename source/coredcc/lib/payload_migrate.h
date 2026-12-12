#pragma once

/* Internal to lib/: the chain of migrators that BlockReader::fields runs
 * (payload_migrate.cc). */

#include "coredcc/lib/field_layout.h"
#include "coredcc/lib/payload_migrators.h"

#include "litestl/util/vector.h"

namespace coredcc::detail {

/** The migrators a read runs, in order, from the payload's version `from`. */
struct MigrationChain {
  litestl::util::Vector<const PayloadMigrators::Fn *> steps;
  uint32_t from = 0;
};

/**
 * What both BlockReader::fields and BlockWriter::fields refuse, with FailedPrecondition,
 * for a type of `kind` and `type` that registered `version` (0: none, nothing checked):
 * a layout with former names for a type with migrators, and a lowest migrator at or above
 * `version`, which would never run. So a save can't write what no read takes.
 */
Status checkMigrators(const Runtime &rt,
                      PayloadKind kind,
                      TypeId type,
                      uint32_t version,
                      const FieldLayout &layout);

} // namespace coredcc::detail
