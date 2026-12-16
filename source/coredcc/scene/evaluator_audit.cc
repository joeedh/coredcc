/* SceneSettings::auditLookups: after an evaluation that patched its lookups, a fresh lookup
 * on the side, compared by handle (docs/plans/2026-12-13-evaluator-structural-changes.md,
 * §5.11). A difference means a block's answers changed with nothing that named it: an
 * unreported change, a cross-block answer, or a bug of the patch. docs/debugging.md says
 * how to read one. */
#include "coredcc/scene/evaluator_util.h"

#include <string>

namespace coredcc::detail {

using litestl::util::Map;
using litestl::util::Vector;
using namespace eval;

namespace {

/* The block whose bounds keepBoxes would keep for `m`, or null. */
BlockId boxKeyOf(const Library &lib,
                 const Vector<SceneBlockType, 4> &types,
                 const SceneMember &m)
{
  const bool own = m.dataSpatial == CapMode::None;
  const int type = own ? m.type : m.dataType;
  if ((own ? m.spatial : m.dataSpatial) != CapMode::Table || !types[type].invalidation) {
    return BlockId();
  }
  return lib.get(own ? m.handle : m.data)->id();
}

Status differs(const Library &lib, BlockHandle h, int place, const char *what)
{
  const Datablock *b = lib.get(h);
  return Status::error(StatusCode::Internal,
                       (std::string("auditLookups: block '") +
                        (b ? b->name().c_str() : "?") + "' at place " +
                        std::to_string(place) + ": " + what +
                        " differs from a fresh lookup")
                           .c_str());
}

} // namespace

Status SceneEvaluator::audit(const Scene &scene, const Library &lib)
{
  const Scene::Counters saved = counters; /* the audit's calls aren't the evaluation's */
  Status s = scene.auditMemberCounts(lib);
  if (s.ok()) {
    s = auditPlaces(scene, lib);
  }
  counters = saved;
  return s;
}

Status SceneEvaluator::auditPlaces(const Scene &scene, const Library &lib)
{
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  /* As lookUp, from the cells (not Scene::objects, whose list another caller counts). */
  Vector<SceneMember> fresh;
  HandleIndex index;
  for (const RefCell &c : scene.cells()) {
    const BlockHandle h = lib.resolveRef(c);
    if (live(lib, h) && index.find(h) < 0) {
      index.add(h);
      fresh.append(memberFor(lib, h, true, nullptr));
    }
  }
  for (int i = 0; i < int(fresh.size()); i++) {
    if (const BlockHandle p = liveBlock(lib, fresh[i].parentId, BlockHandle())) {
      int at = index.find(p);
      if (at < 0) {
        at = index.add(p);
        fresh.append(memberFor(lib, p, false, nullptr));
      }
      fresh[i].parent = at;
    }
  }
  CDCC_TRY(auditVacant());
  if (int(fresh.size()) != int(members_.size()) - vacant_) {
    return Status::error(StatusCode::Internal,
                         ("auditLookups: " + std::to_string(int(members_.size()) - vacant_) +
                          " places hold objects, and a fresh lookup finds " +
                          std::to_string(fresh.size()))
                             .c_str());
  }
  Vector<int> order;
  Vector<uint8_t> cyclic;
  orderByParent(fresh, order, cyclic);
  Vector<int> depth;
  depth.resize(fresh.size());
  for (int i : order) {
    depth[i] = fresh[i].parent < 0 || cyclic[i] ? 0 : depth[fresh[i].parent] + 1;
  }
  Map<BlockId, int> boxUsers;
  for (const SceneMember &f : fresh) {
    const BlockId key = boxKeyOf(lib, types_, f);
    if (!key.isNull()) {
      int *users = nullptr;
      if (boxUsers.add_uninitialized(key, &users)) {
        *users = 0;
      }
      (*users)++;
    }
  }
  const EvaluatedStore &results = front();
  for (int i = 0; i < int(fresh.size()); i++) {
    const SceneMember &f = fresh[i];
    const int at = index_->find(f.handle);
    if (at < 0) {
      return differs(lib, f.handle, -1, "whether it has a place");
    }
    const SceneMember &m = members_[at];
    const auto check = [&](bool same, const char *what) {
      return same ? Status() : differs(lib, f.handle, at, what);
    };
    const int *placed = placeOf_.lookup_ptr(lib.get(f.handle)->id());
    CDCC_TRY(check(placed && *placed == at, "placeOf_"));
    CDCC_TRY(check(m.member == f.member, "member"));
    if (at < int(results.objects.size()) &&
        results.objects[at].status == EvalStatus::ModelFailed)
    {
      continue; /* `read` failed: its ids aren't known */
    }
    const BlockHandle parent = m.parent >= 0 ? members_[m.parent].handle : BlockHandle();
    CDCC_TRY(check(parent == (f.parent >= 0 ? fresh[f.parent].handle : BlockHandle()),
                   "the parent"));
    CDCC_TRY(check(m.parentId == f.parentId && m.dataId == f.dataId, "`read`'s ids"));
    CDCC_TRY(check(m.data == f.data, "the data block"));
    CDCC_TRY(check(m.type == f.type && m.dataType == f.dataType, "the types"));
    CDCC_TRY(check(m.isNull == f.isNull && m.dataIsNull == f.dataIsNull, "a null flag"));
    CDCC_TRY(check(m.transformable == f.transformable && m.spatial == f.spatial &&
                       m.dataSpatial == f.dataSpatial,
                   "an interface mode"));
    CDCC_TRY(check(cyclic_[at] == cyclic[i], "the cycle flag"));
    CDCC_TRY(check(m.parentDepth == depth[i], "the depth"));
    const BlockId key = boxKeyOf(lib, types_, f);
    if (key.isNull()) {
      CDCC_TRY(check(m.box < 0, "the kept box"));
    } else {
      const int *box = boxOf_.lookup_ptr(key);
      CDCC_TRY(check(m.box >= 0 && box && *box == m.box && boxBlock_[m.box] == key,
                     "the kept box"));
      CDCC_TRY(check(boxUsers_[m.box] == *boxUsers.lookup_ptr(key), "the kept box's users"));
    }
    if (spatialKept_[at]) {
      /* What evaluateAll would find now: a stale one would read freed data. */
      const SceneBlockType &t = types_[m.type];
      Spatial sp;
      if (m.data) {
        const SceneBlockType &dt = types_[m.dataType];
        sp = get<Spatial>(
            lib, m.dataSpatial, dt.spatial, m.data, dataOf(lib, m.data, dt));
      }
      if (!sp) {
        sp = get<Spatial>(lib, m.spatial, t.spatial, m.handle, dataOf(lib, m.handle, t));
      }
      CDCC_TRY(check(sp.table() == spatial_[at].table() && sp.self() == spatial_[at].self(),
                     "the kept Spatial"));
    }
  }
  /* The users lists: each place under the ids `read` gave, once. */
  const auto auditLists = [&](const PlaceLists &lists, bool data) -> Status {
    int listed = 0, named = 0;
    for (const auto &pair : lists.heads) {
      for (int u = pair.value, before = -1; u >= 0; before = u, u = lists.next[u]) {
        const BlockId &id = data ? members_[u].dataId : members_[u].parentId;
        if (lists.prev[u] != before || keyOf(clients, id) != pair.key) {
          return differs(lib, members_[u].handle, u, data ? "dataUsers_" : "parentUsers_");
        }
        listed++;
      }
    }
    for (const SceneMember &m : members_) {
      named += !(data ? m.dataId : m.parentId).isNull();
    }
    return listed == named ? Status()
                           : Status::error(StatusCode::Internal,
                                           data ? "auditLookups: dataUsers_ misses a place"
                                                : "auditLookups: parentUsers_ misses a place");
  };
  CDCC_TRY(auditLists(dataUsers_, true));
  CDCC_TRY(auditLists(parentUsers_, false));
  CDCC_TRY(auditTree());
  return auditWalkLists();
}

/* Each place with a parent is in its parent's child list, once, and nothing else is. */
Status SceneEvaluator::auditTree() const
{
  const auto fail = [](int place, const char *what) {
    return Status::error(StatusCode::Internal,
                         ("auditLookups: place " + std::to_string(place) + ": " + what)
                             .c_str());
  };
  const int n = int(members_.size());
  int parented = 0, listed = 0;
  for (int p = 0; p < n; p++) {
    parented += members_[p].parent >= 0;
    const bool linked = childHead_[p] >= 0 || siblingNext_[p] >= 0 ||
                        siblingPrev_[p] >= 0 || boxNext_[p] >= 0 || boxPrev_[p] >= 0;
    if (!members_[p].handle && linked) {
      return fail(p, "a vacant place keeps its links");
    }
    for (int c = childHead_[p], before = -1; c >= 0; before = c, c = siblingNext_[c]) {
      if (members_[c].parent != p || siblingPrev_[c] != before || ++listed > n) {
        return fail(c, "the child lists differ from the parents");
      }
    }
  }
  return listed == parented ? Status() : fail(-1, "a child list misses a place");
}

/* What the next incremental pass starts from: every box that isn't valid and has users,
 * each box's users, every place whose bounds no box keeps, and every failed result. */
Status SceneEvaluator::auditWalkLists() const
{
  const auto fail = [](int at, const char *what) {
    return Status::error(StatusCode::Internal,
                         ("auditLookups: " + std::string(what) + " " + std::to_string(at))
                             .c_str());
  };
  for (int b = 0; b < int(boxes_.size()); b++) {
    if (!boxes_[b].valid && boxUsers_[b] > 0 && !boxListed_[b]) {
      return fail(b, "staleBoxes_ misses the invalid box");
    }
    int users = 0;
    for (int u = boxHead_[b]; u >= 0 && users <= boxUsers_[b]; u = boxNext_[u]) {
      if (members_[u].box != b) {
        return fail(u, "a box's list of users has the place");
      }
      users++;
    }
    if (users != boxUsers_[b]) {
      return fail(b, "the list of users differs from the count of the box");
    }
  }
  const EvaluatedStore &results = front();
  for (int i = 0; i < int(members_.size()); i++) {
    if (unkeptBounds(members_[i]) && !eachPassListed_[i]) {
      return fail(i, "eachPass_ misses the place");
    }
    if (members_[i].handle && results.objects[i].status == EvalStatus::ModelFailed &&
        !failedListed_[i])
    {
      return fail(i, "failed_ misses the place");
    }
  }
  return Status();
}

/* The places that hold no object, and the index the front store has, place by place. */
Status SceneEvaluator::auditVacant() const
{
  const auto fail = [](int place, const char *what) {
    return Status::error(StatusCode::Internal,
                         ("auditLookups: place " + std::to_string(place) + ": " + what)
                             .c_str());
  };
  const EvaluatedStore &results = front();
  const int n = int(members_.size());
  if (int(results.objects.size()) != n || int(index_->handles().size()) != n) {
    return fail(-1, "the results or the index have another number of places");
  }
  int vacant = 0;
  for (int i = 0; i < n; i++) {
    const SceneMember &m = members_[i];
    if (index_->handles()[i] != m.handle || (m.handle && index_->find(m.handle) != i)) {
      return fail(i, "the index names another block");
    }
    if (m.handle) {
      CDCC_TRY(m.parent < 0 || members_[m.parent].handle ? Status()
                                                         : fail(i, "a vacant parent"));
      continue;
    }
    vacant++;
    const bool listed = dataUsers_.next[i] >= 0 || dataUsers_.prev[i] >= 0 ||
                        parentUsers_.next[i] >= 0 || parentUsers_.prev[i] >= 0;
    if (m.member || m.parent >= 0 || m.data || m.box >= 0 || listed || spatialKept_[i]) {
      return fail(i, "a vacant place keeps what its object had");
    }
    if (!results.objects[i].same(ObjectEval::vacant())) {
      return fail(i, "a vacant place's result isn't Vacant");
    }
  }
  return vacant == vacant_ ? Status() : fail(-1, "vacant_ isn't the number of vacant places");
}

} // namespace coredcc::detail
