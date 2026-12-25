#pragma once

/* A scene document with a data block type whose instances can be picked (test.Town), made
 * of the shapes of pick_doc.h. */

#include "pick_doc.h"

#include "coredcc/scene/instance_index.h"
#include "coredcc/scene/render_instances.h"

#include <utility>
#include <vector>

namespace scene_test {

/* Shapes of its own, and instances of prototypes. Its own come first, as
 * InstanceIndex::pick wants it. */
struct Town {
  std::vector<Geo> prototypes;
  Geo own;
  InstanceList list;
  double versionValue = 1.0;
  mutable InstanceIndex kept;
  mutable double keptVersion = 0.0;
  /* The instances whose shapes were asked for, in this order. */
  mutable std::vector<int32_t> visited;
  mutable int builds = 0;
  /* Raised by instanceKey, when set. */
  Runtime *raise = nullptr;

  const InstanceIndex &index() const
  {
    if (keptVersion != versionValue) {
      must(kept.build(list));
      keptVersion = versionValue;
      builds++;
    }
    return kept;
  }

  Box3d localBounds() const
  {
    Box3d box = instanceBounds(list);
    if (!own.box.empty()) {
      box.include(own.box);
    }
    return box;
  }
  uint32_t domains() const
  {
    return 7u | domainBit(ElementDomain::Instance);
  }
  void closestElements(const NearQuery &, NearSink &) const
  {
  }
  void pick(const PickQuery &query, PickSink &sink) const
  {
    own.pick(query, sink);
    index().pick(query,
                 sink,
                 [this](int32_t prototype, const PickQuery &placed, PickSink &found) {
                   visited.push_back(prototype);
                   prototypes[size_t(prototype)].pick(placed, found);
                 });
  }
  Vector<int32_t> elementsInRegion(const RegionQuery &query, ElementDomain domain) const
  {
    return domain == ElementDomain::Instance ? index().inRegion(query)
                                             : own.elementsInRegion(query, domain);
  }

  double instancesVersion() const
  {
    return versionValue;
  }
  Status readInstances(InstanceList &out) const
  {
    out = list;
    return Status();
  }
  Status fillPrototype(int32_t, GeometrySink &sink) const
  {
    return sink.begin(0, 0);
  }
  Hash128 instanceKey(int32_t place) const
  {
    if (raise) {
      raise->setStickyError(boom("key"));
    }
    return place >= 0 && size_t(place) < list.count() ? list.keys[place] : Hash128();
  }

  static lbt::Struct<Town> *defineBindings()
  {
    auto *st = new lbt::Struct<Town>("test::Town", sizeof(Town));
    BIND_STRUCT_METHOD(st, localBounds, MARGS());
    BIND_STRUCT_METHOD(st, domains, MARGS());
    BIND_STRUCT_METHOD(st, closestElements, MARGS("query", "sink"));
    BIND_STRUCT_METHOD(st, pick, MARGS("query", "sink"));
    BIND_STRUCT_METHOD(st, elementsInRegion, MARGS("query", "domain"));
    BIND_STRUCT_METHOD(st, instancesVersion, MARGS());
    BIND_STRUCT_METHOD(st, readInstances, MARGS("out"));
    BIND_STRUCT_METHOD(st, fillPrototype, MARGS("prototype", "sink"));
    BIND_STRUCT_METHOD(st, instanceKey, MARGS("place"));
    return st;
  }

  void prototype(std::vector<Prim> prims)
  {
    Geo g;
    g.prims = std::move(prims);
    g.build();
    InstancePrototype p;
    p.key = Hash128{prototypes.size() + 1, 7};
    p.bounds = g.box;
    list.prototypes.append(p);
    prototypes.push_back(std::move(g));
  }
  /* The key is the number of instances so far, and 100. */
  void add(uint32_t prototype, const Linear &m, const double3 &at)
  {
    for (int row = 0; row < 3; row++) {
      for (int c = 0; c < 3; c++) {
        list.transforms.append(float(m.col[c][row]));
      }
      list.transforms.append(float(at[row]));
    }
    list.prototype.append(prototype);
    list.keys.append(Hash128{list.count() + 99, 0});
  }
  void add(uint32_t prototype, const double3 &at)
  {
    add(prototype, Linear::identity(), at);
  }
};

struct TownDoc : PickDoc {
  TownDoc()
  {
    /* The second one has no RenderInstances, and the third one no Spatial. */
    for (const char *type : {"test.Town", "test.Unnamed", "test.Unseen"}) {
      addSlotType(type);
    }
    must(registerImpl<Spatial, Town>(rt, "test.Town"));
    must(registerImpl<RenderInstances, Town>(rt, "test.Town"));
    must(registerImpl<Spatial, Town>(rt, "test.Unnamed"));
    must(registerImpl<RenderInstances, Town>(rt, "test.Unseen"));
  }
  Town &town(BlockHandle h)
  {
    return *static_cast<Town *>(slot(h).data);
  }
  /** Its bounds are asked for again. */
  void changed(BlockHandle h)
  {
    rt.ext<ChangeBus>().notify(OwnerKey::ofBlock(idOf(h)));
  }
  BlockHandle townBlock(const char *type = "test.Town")
  {
    return addSlot<Town>(type, "town");
  }
};

} // namespace scene_test
