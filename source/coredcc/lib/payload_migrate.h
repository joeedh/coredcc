#pragma once

/* Internal to lib/: the chain of migrators that BlockReader::fields runs
 * (payload_migrate.cc). */

#include "coredcc/lib/payload_migrators.h"

#include "litestl/util/vector.h"

namespace coredcc::detail {

/** The migrators a read runs, in order, from the payload's version `from`. */
struct MigrationChain {
  litestl::util::Vector<const PayloadMigrators::Fn *> steps;
  uint32_t from = 0;
};

} // namespace coredcc::detail
