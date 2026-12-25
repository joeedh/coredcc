#pragma once

/** \file
 * Internal: which block carries a capability for an object.
 */

#include "coredcc/lib/library.h"
#include "coredcc/scene/capabilities.h"

namespace coredcc::detail {

/** A block and its interface I; both null for none. */
template <class I> struct Carrier {
  BlockHandle block;
  I iface;
};

/** An object's data block if that has I, else the object itself if it has; else none. */
template <class I> Carrier<I> carrierOf(const Library &lib, BlockHandle object)
{
  if (const Transformable t = lib.query<Transformable>(object)) {
    ObjectInfo info;
    ChannelBlock channels;
    t.read(info, channels);
    const BlockHandle data = lib.find(info.data);
    if (I found = lib.query<I>(data)) {
      return {data, found};
    }
  }
  if (I found = lib.query<I>(object)) {
    return {object, found};
  }
  return {};
}

} // namespace coredcc::detail
