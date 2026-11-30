/* The S0 warning probe (P6b step 6): includes a header the spike wrote into the clone's
 * ubertopo/ tree, which warns unless UberTopo's headers are system headers here. */
#include "ubertopo/coredcc_spike_probe.h"

int coredcc_spike_probe_user()
{
  return coredcc_spike_probe(1u, 2);
}
