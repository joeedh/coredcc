/*
 * The structure key, values() and current() (graph/flat.h) over the random worlds of
 * test_graph_flat_random: after every batch of edits, each def is flattened again.
 * - If the view of the batch before says it is current, the fresh one must be the same.
 * - Any two views of a world with one key must have values of one shape, and render the
 *   same program; two with one key and the same values must agree in everything a
 *   compiler reads. Two that render one program must have one key.
 * The program is written here from the view, not from the key, so the two check each
 * other; but it reads the same fields the key writer does, so it can't show that a field
 * is missing from both. The directed field tests (test_graph_flat_key) do that.
 * - Every 10th batch, pairs made on purpose: a copy of each def must give the same key
 *   and values, and that copy with value-only edits the same key and other values.
 */
#include "flat_edits.h"

#include "coredcc/graph/flat.h"
#include "coredcc/lib/duplicate.h"

#include <map>
#include <string>
#include <vector>

test_init;

using namespace random_graph;

namespace {

struct Totals {
  uint64_t views = 0, currentTrue = 0, currentFalse = 0, freshCompared = 0;
  uint64_t keyPairs = 0, keyPairsOtherValues = 0, programPairs = 0;
  uint64_t valueParams = 0, pointers = 0, inputs = 0, rootInterfaces = 0;
  /* Strings in the key; copies; copies with value-only edits, and of each kind (a
   * literal, a root interface default, a value param, a pointer). */
  uint64_t strings = 0, recursive = 0, copies = 0, editedPairs = 0, edited[4] = {};
};
Totals g_totals;

std::string name(const SocketType *t)
{
  return t ? t->name.c_str() : "?";
}

std::string text(const GraphValue &v)
{
  std::string s = graphValueTypeName(v.type());
  for (int i = 0; i < v.componentCount(); i++) {
    s += " " + std::to_string(v.components()[i]);
  }
  if (v.type() == GraphValue::Type::Bool) {
    s += v.asBool() ? " true" : " false";
  }
  if (v.type() == GraphValue::Type::Int) {
    s += " " + std::to_string(v.asInt());
  }
  if (v.type() == GraphValue::Type::String) {
    s += std::string(" '") + v.asString().c_str() + "'";
  }
  return s;
}

bool isString(const GraphValue &v)
{
  return v.type() == GraphValue::Type::String;
}

/* What a compiler reads, as text. With `values`, the numbers too: a Value input's, a
 * value param's, a RootInterface's default and a pointer's block. */
std::string program(const FlatGraph &f, bool values)
{
  std::string s = std::string("kind ") + f.kind.c_str() + "; roots";
  for (int r : f.roots) {
    s += " " + std::to_string(r);
  }
  s += "\n";
  std::map<int, int> cycles;
  for (int i = 0; i < int(f.errors.size()); i++) {
    if (f.errors[i].kind == FlatError::Kind::Cycle) {
      cycles[i] = int(cycles.size());
    }
    if (f.errors[i].kind == FlatError::Kind::TooManyGroups) {
      s += "too many groups\n";
    }
  }
  auto cycle = [&](int e) { return cycles.count(e) ? cycles[e] : -1; };
  for (const FlatNode &n : f.nodes) {
    s += std::string(n.typeName.c_str()) + " v" + std::to_string(n.typeVersion) + "/" +
         std::to_string(n.type ? n.type->version : 0) + " r" +
         std::to_string(int(n.role)) + (n.unknownType ? " unknown" : "") +
         (n.otherKind ? " other" : "") + " c" + std::to_string(cycle(n.cycle)) + "\n";
    for (const FlatInput &in : n.inputs) {
      s += std::string("  ") + in.key.c_str() + ":" + (in.type ? "" : "?") +
           in.typeName.c_str() + " s" + std::to_string(int(in.state));
      std::string chain = " [";
      for (const SocketType *t : in.chain) {
        chain += name(t) + " ";
      }
      chain += "]";
      switch (in.state) {
      case FlatInput::State::Linked:
        s += " " + std::to_string(in.node) + "." + std::to_string(in.output) + chain;
        break;
      case FlatInput::State::RootInterface:
        s += " i" + std::to_string(in.interfaceIndex) + chain;
        s += values || isString(in.value) ? " = " + text(in.value) : "";
        break;
      case FlatInput::State::Value: /* a string is structure */
        s += values || isString(in.value) ? " = " + text(in.value) : "";
        break;
      case FlatInput::State::Error:
        s += " e" + std::to_string(int(f.errors[in.error].kind)) + "/" +
             std::to_string(cycle(in.error));
        break;
      default:
        break;
      }
      s += "\n";
    }
    for (const FlatOutput &o : n.outputs) {
      s += std::string("  > ") + o.key.c_str() + ":" + (o.type ? "" : "?") +
           o.typeName.c_str() + "\n";
    }
    for (const FlatParam &p : n.params) {
      s += std::string("  p ") + p.name.c_str();
      if (p.pointer) {
        s += std::string(p.target.isNull() ? " none" : " some") + " " +
             std::to_string(p.targetType.value);
        s += values ? " = " + std::to_string(p.target.local.lo) : "";
      } else if (p.structural) {
        s += std::string(" = ") + p.value.toString().c_str();
      } else {
        s += " t" + std::to_string(int(p.value.type()));
        s += values ? std::string(" = ") + p.value.toString().c_str() : "";
      }
      s += "\n";
    }
  }
  return s;
}

/* The values' shape: what flat.h promises equal keys share. `count` adds to the totals.
 */
std::string shape(const FlatGraph &f, bool count = true)
{
  std::string s;
  for (const FlatValue &v : f.values()) {
    s += std::to_string(int(v.kind)) + " " + std::to_string(v.node) + "." +
         std::to_string(v.index) + " " + std::to_string(v.interfaceIndex) + " " +
         std::to_string(int(v.value.type())) + "/" + std::to_string(int(v.param.type())) +
         (v.kind == FlatValue::Kind::RootInterface && v.luminance ? " lum" : "") + "\n";
    g_totals.valueParams += count && v.kind == FlatValue::Kind::ValueParam;
    g_totals.pointers += count && v.kind == FlatValue::Kind::Pointer;
    g_totals.inputs += count && v.kind == FlatValue::Kind::Input;
    g_totals.rootInterfaces += count && v.kind == FlatValue::Kind::RootInterface;
    test_assert(!isString(v.value)); /* in the key instead */
  }
  for (const FlatNode &n : f.nodes) {
    for (const FlatInput &in : n.inputs) {
      g_totals.strings += count && isString(in.value) &&
                          (in.state == FlatInput::State::Value ||
                           in.state == FlatInput::State::RootInterface);
    }
  }
  return s;
}

std::string valuesText(const FlatGraph &f)
{
  std::string s;
  for (const FlatValue &v : f.values()) {
    s += text(v.value) + " " + v.param.toString().c_str() + " " +
         std::to_string(v.target.local.lo) + "\n";
  }
  return s;
}

/* Everything, ids and texts included, but the stamps. */
std::string everything(const FlatGraph &f)
{
  std::string s = program(f, true);
  for (const FlatNode &n : f.nodes) {
    s += std::string(n.at.toString().c_str());
    for (const FlatInput &in : n.inputs) {
      s += " " + std::to_string(int(in.from)) + in.origin.toString().c_str() + "/" +
           std::to_string(in.interfaceId) + "/" + text(in.value) + "/" +
           (in.luminance ? "l" : "") + std::to_string(in.error);
      for (const SocketType *t : in.chain) {
        s += name(t);
      }
    }
    for (const FlatParam &p : n.params) {
      s += std::string(" ") + (p.isSet ? "set" : "") + p.value.toString().c_str() +
           std::to_string(p.target.local.hi);
    }
    s += "\n";
  }
  for (const FlatError &e : f.errors) {
    s += "error " + std::to_string(int(e.kind)) + " " + e.status.toString().c_str() +
         " " + e.at.toString().c_str() + "." + e.socket.c_str() + "\n";
  }
  for (const FlatWarning &w : f.warnings) {
    s += "warning " + std::to_string(int(w.kind)) + " " + w.text.c_str() + " " +
         w.at.toString().c_str() + "." + w.socket.c_str() + "\n";
  }
  for (const FlatSource &src : f.sources) {
    s += "source " + std::to_string(src.serial) + " " +
         std::to_string(src.contentVersion) + "\n";
  }
  return s + "groups " + std::to_string(f.groups) + "\n";
}

/* A view as the world keeps it, to compare with those that come after. */
struct Seen {
  litestl::util::Vector<uint8_t> key;
  std::string program, shape, values, full;
};

bool sameBytes(const litestl::util::Vector<uint8_t> &a,
               const litestl::util::Vector<uint8_t> &b)
{
  return a.size() == b.size() &&
         (a.size() == 0 || memcmp(a.data(), b.data(), size_t(a.size())) == 0);
}

class Checker {
public:
  bool view(const FlatGraph &f)
  {
    g_totals.views++;
    Seen s{
        f.structureKey(), program(f, false), shape(f), valuesText(f), program(f, true)};
    const Hash128 h = f.structureHash();
    bool good = true;
    auto fail = [&](const char *what, const std::string &a, const std::string &b) {
      printf("seed %llu, batch %d: %s\n%s\n---\n%s\n",
             (unsigned long long)g_seed,
             g_batch,
             what,
             a.c_str(),
             b.c_str());
      good = false;
    };
    for (const Seen &o : byHash_[{h.lo, h.hi}]) {
      if (!sameBytes(o.key, s.key)) {
        fail("one hash, two keys", o.program, s.program);
        continue;
      }
      g_totals.keyPairs++;
      g_totals.keyPairsOtherValues += o.values != s.values;
      if (o.program != s.program) {
        fail("one key, two programs", o.program, s.program);
      } else if (o.shape != s.shape) {
        fail("one key, values of two shapes", o.shape, s.shape);
      } else if (o.values == s.values && o.full != s.full) {
        fail("one key and the same values, but a compiler reads otherwise",
             o.full,
             s.full);
      }
    }
    for (const Seen &o : byProgram_[s.program]) {
      g_totals.programPairs++;
      if (!sameBytes(o.key, s.key)) {
        fail("one program, two keys", o.program, s.program);
      }
    }
    if (byProgram_[s.program].size() < 4) {
      byProgram_[s.program].push_back(s);
      byHash_[{h.lo, h.hi}].push_back(std::move(s));
    }
    return good;
  }

private:
  std::map<std::pair<uint64_t, uint64_t>, std::vector<Seen>> byHash_;
  std::map<std::string, std::vector<Seen>> byProgram_;
};

std::vector<NodeId> rootsOf(const GraphDef &d)
{
  std::vector<NodeId> roots;
  d.forEachNode([&](const GraphNode &n) {
    const NodeRole role = n.type() ? n.type()->role : NodeRole::Kernel;
    if (role != NodeRole::Group && role != NodeRole::Input) {
      roots.push_back(n.id());
    }
  });
  return roots;
}

struct Last {
  bool has = false;
  std::vector<NodeId> roots;
  FlatGraph view;
};

/* Checks the def's last view against a fresh one, and keeps a new one. */
bool step(World &w, int d, Last &last, Checker &checker)
{
  const Graph &g = w.defs[size_t(d)];
  if (!w.live(g)) {
    last.has = false;
    return true;
  }
  if (last.has) {
    if (last.view.current(*g.def)) {
      g_totals.currentTrue++;
      Result<FlatGraph> again = flattenGraph(*g.def, last.roots);
      test_assert(again.ok());
      if (!again.ok()) {
        return false;
      }
      g_totals.freshCompared++;
      const std::string a = everything(last.view), b = everything(*again);
      if (a != b) {
        printf("seed %llu, batch %d: current, but a fresh view differs\n%s\n---\n%s\n",
               (unsigned long long)g_seed,
               g_batch,
               a.c_str(),
               b.c_str());
        return false;
      }
    } else {
      g_totals.currentFalse++;
    }
  }
  last.roots = rootsOf(*g.def);
  Result<FlatGraph> f = flattenGraph(*g.def, last.roots);
  test_assert(f.ok());
  last.view = std::move(f).value();
  last.has = true;
  test_assert(last.view.current(*g.def));
  return checker.view(last.view);
}

/* ---- pairs made on purpose ----
 * Pairs that happen to share a key are mostly a def flattened twice. These are built to
 * share one: a copy of the def (other block ids), which must give the same key and
 * values; then that copy with value-only edits, which must give the same key and other
 * values. */

/* Another value of `v`'s type; undefined for one with no number (a string, a payload). */
PropValue otherValue(const GraphValue &v)
{
  using T = GraphValue::Type;
  switch (v.type()) {
  case T::Bool:
    return GraphValue::ofBool(!v.asBool()).toProp();
  case T::Int:
    return GraphValue::ofInt(v.asInt() == 3 ? 2 : v.asInt() + 1).toProp();
  case T::Float:
  case T::Vec2:
  case T::Vec3:
  case T::Vec4: {
    double c[4] = {};
    for (int i = 0; i < v.componentCount(); i++) {
      c[i] = v.components()[i];
    }
    c[0] = c[0] == 1 ? 2 : 1;
    return GraphValue::ofComponents(v.type(), c).toProp();
  }
  default:
    return PropValue();
  }
}

bool exists(World &w, BlockId id)
{
  return !id.isNull() && w.lib.get(w.lib.find(id)) != nullptr;
}

/* Value-only edits to `copy`, a copy of the def of view `f`: one of each kind it has. */
void valueEdits(World &w, GraphDef &copy, const FlatGraph &f, bool done[4])
{
  for (const FlatNode &n : f.nodes) {
    if (n.at.groups.size() != 0) {
      continue; /* in another def, which the copy shares */
    }
    for (const FlatInput &in : n.inputs) {
      using From = FlatInput::From;
      using State = FlatInput::State;
      const bool own = (in.from == From::Literal || in.from == From::NodeDefault) &&
                       in.origin.groups.size() == 0 && in.origin.node == n.at.node;
      const PropValue v = otherValue(in.value);
      if (!done[0] && in.state == State::Value && own && !v.isUndefined()) {
        done[0] = copy.setLiteral(n.at.node, in.key.c_str(), v).ok();
      }
      if (!done[1] && in.state == State::RootInterface && !v.isUndefined()) {
        done[1] = copy.setInterfaceDefault(in.interfaceId, v).ok();
      }
    }
    for (const FlatParam &p : n.params) {
      if (!done[2] && !p.structural && !p.pointer) {
        const Result<GraphValue> was = GraphValue::fromProp(p.value);
        const PropValue v = was.ok() ? otherValue(*was) : PropValue();
        done[2] = !v.isUndefined() && copy.setParam(n.at.node, p.name.c_str(), v).ok();
      }
      if (!done[3] && p.pointer && exists(w, p.target)) {
        for (BlockId t : w.things) {
          if (!done[3] && t != p.target && exists(w, t)) {
            done[3] =
                copy.setParam(n.at.node, p.name.c_str(), pointerTo(t, kThingStruct)).ok();
          }
        }
      }
    }
  }
}

bool onPurpose(World &w, int d, const Last &last)
{
  /* A group that contains its def stops where it meets that def again: a copy meets
   * itself a level later, so it is another view. */
  for (const FlatError &e : last.view.errors) {
    if (e.kind == FlatError::Kind::GroupRecursive) {
      g_totals.recursive++;
      return true;
    }
  }
  const Graph &g = w.defs[size_t(d)];
  const BlockHandle one[] = {g.h};
  Result<IdMap> ids = duplicateBlocks(w.lib, one);
  test_assert(ids.ok());
  const BlockHandle h = ids.ok() ? w.lib.find(ids->find(g.id)) : BlockHandle();
  GraphDef *copy = graphDefOf(w.lib, h);
  test_assert(copy != nullptr);
  if (!copy) {
    return false;
  }
  bool good = true;
  auto fail = [&](const char *what, const FlatGraph &a, const FlatGraph &b) {
    printf("seed %llu, batch %d, def %d: %s\n%s\n---\n%s\n",
           (unsigned long long)g_seed,
           g_batch,
           d,
           what,
           (program(a, true) + valuesText(a)).c_str(),
           (program(b, true) + valuesText(b)).c_str());
    good = false;
  };
  const FlatGraph &f = last.view;
  Result<FlatGraph> same = flattenGraph(*copy, last.roots);
  test_assert(same.ok());
  if (same.ok()) {
    g_totals.copies++;
    if (!sameBytes(f.structureKey(), same->structureKey()) ||
        valuesText(f) != valuesText(*same))
    {
      fail("a copy, with other block ids: another key or other values", f, *same);
    }
  }
  bool done[4] = {};
  valueEdits(w, *copy, f, done);
  Result<FlatGraph> edited = flattenGraph(*copy, last.roots);
  test_assert(edited.ok());
  if (good && edited.ok() && (done[0] || done[1] || done[2] || done[3])) {
    for (int i = 0; i < 4; i++) {
      g_totals.edited[i] += done[i];
    }
    g_totals.editedPairs++;
    if (!sameBytes(f.structureKey(), edited->structureKey())) {
      fail("value-only edits: another key", f, *edited);
    } else if (shape(f, false) != shape(*edited, false)) {
      fail("value-only edits: values of another shape", f, *edited);
    } else if (valuesText(f) == valuesText(*edited)) {
      fail("value-only edits: the same values", f, *edited);
    }
  }
  test_assert(w.lib.markDeleted(h).ok());
  return good;
}

bool runWorld(uint64_t seed, int batches)
{
  g_seed = seed;
  const bool undo = seed % 2 == 1; /* edits by commands, undone and redone */
  World w(seed, undo);
  SplitMix64 rng(seed);
  std::vector<Client> clients(1);
  clients[0].def = 0;
  clients[0].inst = std::make_unique<GraphInstance>(&w.rt, &w.lib, w.defs[0].id);
  clients[0].batch = std::make_unique<GraphInstance>(&w.rt, &w.lib, w.defs[0].id);
  Editor editor(w, rng, clients);
  Extra extra(w, rng);
  auto edit = [&]() { undo || rng.below(3) ? editor.edit() : extra.edit(); };
  for (int i = 0; i < 100; i++) {
    edit();
  }
  Checker checker;
  std::vector<Last> last(kDefs);
  for (g_batch = 0; g_batch < batches; g_batch++) {
    /* Often nothing, so that current() is true. */
    for (int i = int(rng.below(6)) - 2; i >= 0; i--) {
      edit();
    }
    for (int d = 0; d < kDefs; d++) {
      if (!step(w, d, last[size_t(d)], checker)) {
        return false;
      }
    }
    /* Not every batch: a copy moves the Library's epoch, so current() is false after. */
    for (int d = 0; g_batch % 10 == 9 && d < kDefs; d++) {
      if (last[size_t(d)].has && !onPurpose(w, d, last[size_t(d)])) {
        return false;
      }
    }
  }
  return true;
}

} // namespace

int main(int argc, char **argv)
{
  const int scale = coredcc_test::testScale();
  const uint64_t first = argc > 1 ? uint64_t(atoll(argv[1])) : 1;
  const int worlds = argc > 2 ? atoi(argv[2]) : 30 * scale;
  for (int i = 0; i < worlds && !retval; i++) {
    test_assert(runWorld(first + uint64_t(i), 100));
  }
  const Totals &t = g_totals;
  printf(
      "seeds %llu to %llu: %llu views; current %llu times (each compared with a fresh "
      "view), not current %llu times; %llu pairs with one key (%llu with other values), "
      "%llu pairs with one program\n",
      (unsigned long long)first,
      (unsigned long long)(first + uint64_t(worlds) - 1),
      (unsigned long long)t.views,
      (unsigned long long)t.currentTrue,
      (unsigned long long)t.currentFalse,
      (unsigned long long)t.keyPairs,
      (unsigned long long)t.keyPairsOtherValues,
      (unsigned long long)t.programPairs);
  printf("values met: %llu value params, %llu pointers, %llu inputs, %llu root interface "
         "inputs\n",
         (unsigned long long)t.valueParams,
         (unsigned long long)t.pointers,
         (unsigned long long)t.inputs,
         (unsigned long long)t.rootInterfaces);
  printf("strings in the key: %llu; not copied (recursive) %llu; copies: %llu; copies "
         "with value-only edits: %llu (%llu literals, %llu root interface defaults, %llu "
         "value params, %llu "
         "pointers)\n",
         (unsigned long long)t.strings,
         (unsigned long long)t.recursive,
         (unsigned long long)t.copies,
         (unsigned long long)t.editedPairs,
         (unsigned long long)t.edited[0],
         (unsigned long long)t.edited[1],
         (unsigned long long)t.edited[2],
         (unsigned long long)t.edited[3]);
  if (argc <= 2 && !retval) { /* the default run must meet each */
    test_assert(t.currentTrue > 0 && t.currentFalse > 0 && t.keyPairs > 0 &&
                t.keyPairsOtherValues > 0 && t.valueParams > 0 && t.pointers > 0 &&
                t.inputs > 0 && t.rootInterfaces > 0 && t.strings > 0 && t.copies > 0);
    for (uint64_t n : t.edited) {
      test_assert(n > 0);
    }
  }
  return test_end();
}
