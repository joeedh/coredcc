/*
 * FlatGraph's structure key, its values and `current` (graph/flat.h): what a host that
 * compiles a view needs to recompile only when the program would differ.
 */
#include "coredcc/graph/flat.h"

#include "coredcc/base/assert.h"
#include "coredcc/base/bytes.h"
#include "coredcc/graph/def.h"
#include "coredcc/graph/kind.h"
#include "coredcc/graph/provider.h"
#include "coredcc/graph/socket_type.h"
#include "coredcc/lib/library.h"
#include "coredcc/props/value_io.h"

namespace coredcc {

using litestl::util::Vector;

namespace {

/* The format of the key. Raise it when anything below writes other bytes. */
constexpr uint8_t kKeyFormat = 1;

/* "coredcc." and "flatkey1": a fixed key, so hashes compare across sessions. */
constexpr LocalId kHashKey{0x2e63636465726f63ull, 0x3179656b74616c66ull};

/* Record tags. Each record starts with one, so that two kinds of record can't be read as
 * each other. */
enum Tag : uint8_t {
  kNode = 'N',
  kInput = 'I',
  kOutput = 'O',
  kStructural = 'S',
  kValueParam = 'V',
  kPointer = 'P',
  kGraphError = 'E',
};

/* A Value input's literal, or a RootInterface's default, that is a string. A program
 * can't take a string as a uniform, so the string is part of the structure: it goes in
 * the key and not in values(). */
bool stringLiteral(const FlatInput &in)
{
  return (in.state == FlatInput::State::Value ||
          in.state == FlatInput::State::RootInterface) &&
         in.value.type() == GraphValue::Type::String;
}

class KeyWriter {
public:
  explicit KeyWriter(const FlatGraph &f) : f_(f), codec_(*f.runtime, nullptr)
  {
    /* A cycle by its order among the view's cycles, which the structure gives. */
    int cycles = 0;
    for (const FlatError &e : f.errors) {
      cycleOrdinal_.append(e.kind == FlatError::Kind::Cycle ? cycles++ : -1);
    }
  }

  Vector<uint8_t> write()
  {
    out_.u8(kKeyFormat);
    out_.str(f_.kind.c_str());
    out_.u32(uint32_t(f_.roots.size()));
    for (int r : f_.roots) {
      out_.i32(r);
    }
    out_.u32(uint32_t(f_.nodes.size()));
    for (const FlatNode &n : f_.nodes) {
      node(n);
    }
    /* Errors that no node or input names: the whole call failed. */
    Vector<uint8_t> loose;
    for (const FlatError &e : f_.errors) {
      if (e.kind == FlatError::Kind::TooManyGroups) {
        loose.append(uint8_t(e.kind));
      }
    }
    out_.u32(uint32_t(loose.size()));
    for (uint8_t k : loose) {
      out_.u8(kGraphError);
      out_.u8(k);
    }
    return out_.take();
  }

private:
  int cycle(int error) const
  {
    return error >= 0 && error < int(cycleOrdinal_.size()) ? cycleOrdinal_[error] : -1;
  }

  /* A registered type by its name; one that isn't, by a mark and the name it had (empty
   * in a chain, which has none). */
  void socketType(const SocketType *type, const char *name)
  {
    out_.u8(type ? 1 : 0);
    out_.str(type ? type->name.c_str() : name);
  }

  void chain(const FlatInput &in)
  {
    out_.u32(uint32_t(in.chain.size()));
    for (const SocketType *t : in.chain) {
      socketType(t, "");
    }
  }

  void input(const FlatInput &in)
  {
    out_.u8(kInput);
    out_.str(in.key.c_str());
    socketType(in.type, in.typeName.c_str());
    out_.u8(uint8_t(in.state));
    switch (in.state) {
    case FlatInput::State::Linked:
      out_.i32(in.node);
      out_.i32(in.output);
      chain(in);
      break;
    case FlatInput::State::RootInterface:
      out_.i32(in.interfaceIndex);
      chain(in);
      literal(in);
      break;
    case FlatInput::State::Error: {
      const bool known = in.error >= 0 && in.error < int(f_.errors.size());
      out_.u8(known ? uint8_t(f_.errors[in.error].kind) : 0xff);
      out_.i32(cycle(in.error));
      break;
    }
    case FlatInput::State::Value: /* converted already: its type is the input's */
      literal(in);
      break;
    case FlatInput::State::Nothing:
    case FlatInput::State::NotFollowed:
      break;
    }
  }

  /* Whether the value is a string; then the string, written as a param's value is. */
  void literal(const FlatInput &in)
  {
    const bool keyed = stringLiteral(in);
    out_.boolean(keyed);
    if (keyed) {
      writeValue(out_, in.value.toProp(), codec_);
    }
  }

  /* `def` is the param's, for a node of a registered type. */
  void param(const FlatParam &p, const PropertyDef *def)
  {
    if (p.pointer) {
      out_.u8(kPointer);
      out_.str(p.name.c_str());
      out_.boolean(!p.target.isNull());
      out_.u64(p.targetType.value);
      return;
    }
    if (!p.structural) {
      out_.u8(kValueParam);
      out_.str(p.name.c_str());
      out_.u8(uint8_t(valueTag(p.value.type())));
      return;
    }
    out_.u8(kStructural);
    out_.str(p.name.c_str());
    if (p.value.holdsPointer()) { /* no path stores one; a tag no value has */
      out_.u8(0xff);
      return;
    }
    writeValue(
        out_, def ? storedValue(*def, p.value) : p.value, codec_); /* enums by key */
  }

  void node(const FlatNode &n)
  {
    out_.u8(kNode);
    out_.str(n.typeName.c_str());
    out_.u32(n.typeVersion);
    out_.u32(n.type ? n.type->version : 0);
    out_.u8(uint8_t((n.unknownType ? 1 : 0) | (n.otherKind ? 2 : 0)));
    out_.u8(uint8_t(n.role));
    out_.i32(cycle(n.cycle));
    out_.u32(uint32_t(n.inputs.size()));
    for (const FlatInput &in : n.inputs) {
      input(in);
    }
    out_.u32(uint32_t(n.outputs.size()));
    for (const FlatOutput &o : n.outputs) {
      out_.u8(kOutput);
      out_.str(o.key.c_str());
      socketType(o.type, o.typeName.c_str());
    }
    out_.u32(uint32_t(n.params.size()));
    for (int i = 0; i < int(n.params.size()); i++) {
      /* A registered type's params are its own, in its order. */
      const bool typed = n.type && n.type->params.size() == n.params.size();
      param(n.params[i], typed ? &n.type->params[i].def : nullptr);
    }
  }

  const FlatGraph &f_;
  ValueCodec codec_;
  BytesWriter out_;
  Vector<int> cycleOrdinal_;
};

} // namespace

Vector<uint8_t> FlatGraph::structureKey() const
{
  CDCC_CHECK(runtime, "FlatGraph::structureKey: a view that flattenGraph didn't make");
  return KeyWriter(*this).write();
}

Hash128 FlatGraph::structureHash() const
{
  const Vector<uint8_t> key = structureKey();
  return sipHash128(kHashKey, std::span<const uint8_t>(key.data(), size_t(key.size())));
}

Vector<FlatValue> FlatGraph::values() const
{
  Vector<FlatValue> out;
  for (int n = 0; n < int(nodes.size()); n++) {
    const FlatNode &node = nodes[n];
    for (int i = 0; i < int(node.inputs.size()); i++) {
      const FlatInput &in = node.inputs[i];
      const bool filled = in.state == FlatInput::State::Value ||
                          in.state == FlatInput::State::RootInterface;
      if (!filled || stringLiteral(in)) {
        continue;
      }
      FlatValue v;
      v.kind = in.state == FlatInput::State::Value ? FlatValue::Kind::Input
                                                   : FlatValue::Kind::RootInterface;
      v.node = n;
      v.index = i;
      v.interfaceIndex =
          v.kind == FlatValue::Kind::RootInterface ? in.interfaceIndex : -1;
      v.value = in.value;
      v.luminance = in.luminance;
      out.append(std::move(v));
    }
    for (int i = 0; i < int(node.params.size()); i++) {
      const FlatParam &p = node.params[i];
      if (p.structural) {
        continue;
      }
      FlatValue v;
      v.kind = p.pointer ? FlatValue::Kind::Pointer : FlatValue::Kind::ValueParam;
      v.node = n;
      v.index = i;
      if (p.pointer) {
        v.target = p.target;
      } else {
        v.param = p.value;
      }
      out.append(std::move(v));
    }
  }
  return out;
}

bool FlatGraph::current(const GraphDef &root) const
{
  if (sources.size() == 0 || root.serial() != sources[0].serial ||
      root.contentVersion() != sources[0].contentVersion)
  {
    return false;
  }
  Runtime &rt = root.runtime();
  if (&rt != runtime || rt.ext<NodeTypeRegistry>().stamp() != nodeTypes ||
      rt.ext<SocketTypeRegistry>().stamp() != socketTypes ||
      rt.ext<GraphKindRegistry>().stamp() != kinds)
  {
    return false;
  }
  const Library *lib = root.library();
  if (!lib) {
    return epoch == 0 && sources.size() == 1;
  }
  lib->find(BlockId()); /* an alias added since re-keys the records, which moves it */
  if (lib->epoch() != epoch) {
    return false;
  }
  for (int i = 1; i < int(sources.size()); i++) {
    const GraphDef *d = graphDefOf(*lib, lib->find(sources[i].block));
    if (!d || d->serial() != sources[i].serial ||
        d->contentVersion() != sources[i].contentVersion)
    {
      return false;
    }
  }
  return true;
}

} // namespace coredcc
