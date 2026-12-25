#pragma once

/* The test app's row of boxes, `testapp.BoxRow`: a block with instances (RenderInstances)
 * and triangles of its own (RenderGeometry). The triangles are a plank; the instances are
 * boxes on it, small and tall in turn, and half of them are mirrored. */
#include "coredcc/api/context.h"
#include "coredcc/lib/library.h"

#include <cstdint>
#include <string>

namespace testapp {

struct BoxRow {
  static constexpr int32_t kMost = 100000;

  /* Of a small box: half its edge. */
  double half = 0.25;
  int32_t count = 6;
};

/** Registers the block type, its capabilities and its struct (`half`, `count`). */
void registerBoxRow(coredcc::Runtime &rt);
/** A new block, as createBox makes one. */
std::string createBoxRow(coredcc::Context &ctx, double half, int32_t count);

} // namespace testapp
