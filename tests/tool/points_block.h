#pragma once

/* test.Points: a data block of points that implements TransformableElements and Symmetry,
 * for the element commands. */

#include "../scene/scene_doc.h"

#include "coredcc/tool/elements.h"

#include <functional>
#include <vector>

namespace tool_test {

using namespace scene_test;

/* Points with a selection, weights and mirror partners found from where they start. */
struct Points {
  std::vector<double3> pos;
  std::vector<uint8_t> selected;
  std::vector<double> weight;
  std::vector<int32_t> mirror[3];
  double stamp = 1.0;
  uint32_t symAxes = 0;
  uint32_t invalidated = 0;
  int writes = 0;
  /* Called by each gather. */
  std::function<void()> onGather;
  /* What setPositions returns, after it wrote. */
  std::function<Status()> onWrite;

  void build()
  {
    selected.assign(pos.size(), 0);
    weight.assign(pos.size(), 1.0);
    for (int axis = 0; axis < 3; axis++) {
      mirror[axis].assign(pos.size(), -1);
      for (size_t i = 0; i < pos.size(); i++) {
        double3 m = pos[i];
        m[axis] = -m[axis];
        for (size_t j = 0; j < pos.size(); j++) {
          if ((pos[j] - m).length() < 1e-12) {
            mirror[axis][i] = int32_t(j);
          }
        }
      }
    }
  }
  Box3d localBounds() const
  {
    Box3d b;
    for (const double3 &p : pos) {
      b.include(p[0], p[1], p[2]);
    }
    return b;
  }
  uint32_t domains() const
  {
    return 1;
  }
  void closestElements(const NearQuery &, NearSink &) const
  {
  }
  void invalidate(uint32_t kinds)
  {
    invalidated |= kinds;
  }
  double topoStamp() const
  {
    return stamp;
  }
  int32_t elementCount(ElementDomain) const
  {
    return int32_t(pos.size());
  }
  Vector<double> positions(const Vector<int32_t> &handles, ElementDomain) const
  {
    Vector<double> out;
    for (int32_t h : handles) {
      for (int k = 0; k < 3; k++) {
        out.append(pos[size_t(h)][k]);
      }
    }
    return out;
  }
  Status gather(ElementDomain domain, ElementSet &out) const
  {
    if (onGather) {
      onGather();
    }
    if (domain != ElementDomain::Point) {
      return Status();
    }
    for (size_t i = 0; i < pos.size(); i++) {
      if (selected[i]) {
        out.add(int32_t(i), pos[i][0], pos[i][1], pos[i][2], weight[i]);
      }
    }
    return Status();
  }
  Status setPositions(const Vector<int32_t> &handles, const Vector<double> &p)
  {
    writes++;
    for (int i = 0; i < int(handles.size()); i++) {
      pos[size_t(handles[i])] = double3(p[3 * i], p[3 * i + 1], p[3 * i + 2]);
    }
    return onWrite ? onWrite() : Status();
  }
  uint32_t axes() const
  {
    return symAxes;
  }
  Vector<int32_t> partners(const Vector<int32_t> &handles, int32_t axis) const
  {
    Vector<int32_t> out;
    for (int32_t h : handles) {
      out.append(mirror[axis][size_t(h)]);
    }
    return out;
  }
  static lbt::Struct<Points> *defineBindings()
  {
    auto *st = new lbt::Struct<Points>("test::Points", sizeof(Points));
    BIND_STRUCT_METHOD(st, localBounds, MARGS());
    BIND_STRUCT_METHOD(st, domains, MARGS());
    BIND_STRUCT_METHOD(st, closestElements, MARGS("query", "sink"));
    BIND_STRUCT_METHOD(st, invalidate, MARGS("kinds"));
    BIND_STRUCT_METHOD(st, topoStamp, MARGS());
    BIND_STRUCT_METHOD(st, elementCount, MARGS("domain"));
    BIND_STRUCT_METHOD(st, positions, MARGS("handles", "domain"));
    BIND_STRUCT_METHOD(st, gather, MARGS("domain", "out"));
    BIND_STRUCT_METHOD(st, setPositions, MARGS("handles", "positions"));
    BIND_STRUCT_METHOD(st, axes, MARGS());
    BIND_STRUCT_METHOD(st, partners, MARGS("handles", "axis"));
    return st;
  }
};

/* Registers the type, before the first block of it. */
inline void addPointsType(Doc &d)
{
  d.addSlotType("test.Points");
  must(registerImpl<Spatial, Points>(d.rt, "test.Points"));
  must(registerImpl<Invalidation, Points>(d.rt, "test.Points"));
  must(registerImpl<ElementAccess, Points>(d.rt, "test.Points"));
  must(registerImpl<TransformableElements, Points>(d.rt, "test.Points"));
  must(registerImpl<Symmetry, Points>(d.rt, "test.Points"));
  ApiStruct st("test.Points");
  st.parent(StructId::of(kObjectDataStruct));
  must(d.rt.ext<ApiRegistry>().add(std::move(st)).status());
}

} // namespace tool_test
