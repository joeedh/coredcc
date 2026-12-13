/*
 * The structure key, values() and current() (graph/flat.h) over the random worlds of
 * test_graph_flat_random: after every batch of edits, each def is flattened again.
 * - If the view of the batch before says it is current, the fresh one must be the same.
 * - Any two views of a world with one key must have values of one shape, and render the
 *   same program; two with one key and the same values must agree in everything a
 *   compiler reads. Two that render one program must have one key.
 * The program is written here from the view, not from the key, so the two check each
 * other.
 */
#include "flat_edits.h"

#include "coredcc/graph/flat.h"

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
        s += values ? " = " + text(in.value) : "";
        break;
      case FlatInput::State::Value:
        s += values ? " = " + text(in.value) : "";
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

/* The values' shape: what flat.h promises equal keys share. */
std::string shape(const FlatGraph &f)
{
  std::string s;
  for (const FlatValue &v : f.values()) {
    s += std::to_string(int(v.kind)) + " " + std::to_string(v.node) + "." +
         std::to_string(v.index) + " " + std::to_string(v.interfaceIndex) + " " +
         std::to_string(int(v.value.type())) + "/" + std::to_string(int(v.param.type())) +
         (v.kind == FlatValue::Kind::RootInterface && v.luminance ? " lum" : "") + "\n";
    g_totals.valueParams += v.kind == FlatValue::Kind::ValueParam;
    g_totals.pointers += v.kind == FlatValue::Kind::Pointer;
    g_totals.inputs += v.kind == FlatValue::Kind::Input;
    g_totals.rootInterfaces += v.kind == FlatValue::Kind::RootInterface;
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
  }
  return true;
}

} // namespace

int main(int argc, char **argv)
{
  const int scale = coredcc_test::testScale();
  const uint64_t first = argc > 1 ? uint64_t(atoll(argv[1])) : 1;
  const int worlds = argc > 2 ? atoi(argv[2]) : 20 * scale;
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
  if (argc <= 2 && !retval) { /* the default run must meet each */
    test_assert(t.currentTrue > 0 && t.currentFalse > 0 && t.keyPairs > 0 &&
                t.keyPairsOtherValues > 0 && t.valueParams > 0 && t.pointers > 0 &&
                t.inputs > 0 && t.rootInterfaces > 0);
  }
  return test_end();
}
