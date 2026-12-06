/* List, struct and bytes values (docs/values.md): what it costs to make, copy, compare,
 * coerce, store, write and read a large list. Not a test: run it on an idle machine, with
 * the tool, which builds it first.
 *
 *   node tools/bench.mjs values [-- [--count N]]
 *
 * One line per case, in ms, for a list of N Ints (100,000 by default), then for a list of
 * N/10 struct values of two fields, one of them an enum, then for a list of N pointers to
 * blocks beside the text of their ids. */
#include "coredcc/api/ref_text.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/block_id.h"
#include "coredcc/base/bytes.h"
#include "coredcc/base/runtime.h"
#include "coredcc/command/literal.h"
#include "coredcc/lib/block_list.h"
#include "coredcc/lib/registry.h"
#include "coredcc/parse/invocation.h"
#include "coredcc/props/bag.h"
#include "coredcc/props/def.h"
#include "coredcc/props/value.h"
#include "coredcc/props/value_io.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace coredcc;
using litestl::util::Vector;

namespace {

void must(const Status &s)
{
  if (!s.ok()) {
    fprintf(stderr, "failed: %s\n", s.message());
    exit(1);
  }
}

template <class Fn> double timeOf(Fn &&fn)
{
  const auto from = std::chrono::steady_clock::now();
  fn();
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                   from)
      .count();
}

void line(const char *what, double ms)
{
  printf("  %-44s %9.3f ms\n", what, ms);
}

/* Every case for one def and a value of it. */
void run(const char *title, const PropertyDef &def, const PropValue &value, size_t count)
{
  printf("%s (%zu items, %zu bytes held)\n", title, count, value.deepBytes());
  Runtime rt;
  volatile uint64_t sink = 0;

  PropValue copy;
  line("copy (shares the payload)", timeOf([&] { copy = value; }));
  line("compare with the copy", timeOf([&] { sink = sink + (copy == value); }));
  line("hash", timeOf([&] { sink = sink + value.computeHash(); }));

  /* An equal value made apart: compared item by item. */
  Vector<PropValue> items;
  line("read every item", timeOf([&] {
         for (size_t i = 0; i < count; i++) {
           items.append(value.listItem(i));
         }
       }));
  PropValue apart;
  line("make a list of the items", timeOf([&] { apart = PropValue::ofList(std::move(items)); }));
  line("compare with one made apart", timeOf([&] { sink = sink + (apart == value); }));

  Result<PropValue> coerced = PropValue();
  line("coerce (conforms: comes back as it is)", timeOf([&] { coerced = coerce(def, value); }));
  must(coerced.status());
  if (!coerced->sharesPayload(value)) {
    fprintf(stderr, "a conforming value didn't come back with its payload\n");
    exit(1);
  }

  PropertyBag bag;
  must(bag.add(def));
  line("set in a bag", timeOf([&] { must(bag.setAt(0, value)); }));
  line("set it again (a watcher's write of the same)", timeOf([&] { must(bag.setAt(0, value)); }));

  NameTable names;
  ValueCodec codec(rt, &names);
  Vector<uint8_t> bytes;
  line("write the bag to a file", timeOf([&] {
         BytesWriter out;
         writeBag(out, bag, codec);
         must(out.status());
         bytes = out.take();
       }));
  printf("  %-44s %9zu bytes\n", "in the file", size_t(bytes.size()));
  PropertyBag loaded;
  must(loaded.add(def));
  line("read it back", timeOf([&] {
         BytesReader in({bytes.data(), size_t(bytes.size())});
         Vector<BagIssue> issues;
         readBag(in, loaded, codec, issues);
         must(in.status());
         if (issues.size() > 0 || !loaded.wasSet(0)) {
           fprintf(stderr, "the bag didn't take what it wrote\n");
           exit(1);
         }
       }));
  line("compare what was read", timeOf([&] { sink = sink + (loaded.value(0) == value); }));

  Result<std::string> text = std::string();
  line("as a literal", timeOf([&] { text = formatLiteral(rt, def, value); }));
  must(text.status());
  printf("  %-44s %9zu bytes\n", "of text", text->size());
  if (text->size() < (size_t(1) << 20) - 16) {
    Result<Invocation> inv = Invocation();
    const std::string invocation = "c(v=" + *text + ")";
    line("parse the literal", timeOf([&] { inv = parseInvocation(invocation); }));
    must(inv.status());
    Result<PropValue> back = PropValue();
    line("convert it by the def",
         timeOf([&] { back = parseLiteral(rt, def, inv->args[0].value); }));
    must(back.status());
  } else {
    printf("  %-44s\n", "(over an invocation's 1 MiB: not parsed)");
  }
  (void)sink;
}

/* A list of pointers to blocks, as a command's `objects` input holds, beside the text of
 * ids that such an input was. Nothing writes such a list to a file. */
void pointers(size_t count)
{
  Runtime rt;
  ApiRegistry &reg = rt.ext<ApiRegistry>();
  must(reg.add(ApiStruct("bench.Base")).status());
  ApiStruct derived("bench.Derived");
  derived.parent(StructId::of("bench.Base"));
  must(reg.add(std::move(derived)).status());
  const PropertyDef def = PropertyDef::listProp(
      "objects",
      PropertyDef::pointerProp("object", StructId::of("bench.Base"))
          .access(PropAccess::Optional));
  Result<ClientId> client = rt.ext<ClientRegistry>().add("bench");
  must(client.status());
  std::vector<BlockId> ids(count);
  for (BlockId &id : ids) {
    id.client = *client;
    id.local = rt.newLocalId();
  }
  volatile uint64_t sink = 0;

  PropValue list;
  line("make it, a pointer at a time", timeOf([&] {
         Vector<PropValue> items;
         for (const BlockId &id : ids) {
           StableRef r;
           r.owner = OwnerKey::ofBlock(id);
           r.type = StructId::of("bench.Derived");
           items.append(PropValue::ofPointer(std::move(r)));
         }
         list = PropValue::ofList(std::move(items));
       }));
  printf("  %-44s %9zu bytes\n", "held", list.deepBytes());
  Result<PropValue> narrow = PropValue();
  line("coerce with the Runtime (retypes each)",
       timeOf([&] { narrow = coerce(rt, def, list); }));
  must(narrow.status());
  Result<PropValue> same = PropValue();
  line("coerce what conforms", timeOf([&] { same = coerce(def, *narrow); }));
  must(same.status());
  PropertyBag bag;
  must(bag.add(def));
  line("set in a bag", timeOf([&] { must(bag.setAt(0, *narrow)); }));
  line("read each one's block id", timeOf([&] {
         for (size_t i = 0; i < count; i++) {
           const PropValue item = narrow->listItem(i);
           sink = sink + item.tryPointer()->owner.block.computeHash();
         }
       }));
  Result<std::string> text = std::string();
  line("as a literal", timeOf([&] { text = formatLiteral(rt, def, *narrow); }));
  must(text.status());
  printf("  %-44s %9zu bytes\n", "of text", text->size());
  if (text->size() < (size_t(1) << 20) - 16) {
    Result<Invocation> inv = Invocation();
    const std::string invocation = "c(v=" + *text + ")";
    line("parse the literal", timeOf([&] { inv = parseInvocation(invocation); }));
    must(inv.status());
    Result<PropValue> back = PropValue();
    line("convert it by the def",
         timeOf([&] { back = parseLiteral(rt, def, inv->args[0].value); }));
    must(back.status());
  } else {
    printf("  %-44s\n", "(over an invocation's 1 MiB: not parsed)");
  }
  /* As a command's `objects` is: the items point to any block, and the refs are untyped
   * (lib/block_list.h). */
  printf(" as `objects`\n");
  const PropertyDef any = blockListProp("objects");
  PropValue blocks;
  line("blockList", timeOf([&] { blocks = blockList({ids.data(), ids.size()}); }));
  Result<PropValue> taken = PropValue();
  line("coerce with the Runtime", timeOf([&] { taken = coerce(rt, any, blocks); }));
  must(taken.status());
  PropertyBag in;
  must(in.add(any));
  line("set in a bag", timeOf([&] { must(in.setAt(0, blocks)); }));
  line("blockIdsOf", timeOf([&] {
         Result<Vector<BlockId>> read = blockIdsOf(in.value(0), "objects");
         must(read.status());
         sink = sink + uint64_t(read->size());
       }));
  Result<std::string> anyText = formatLiteral(rt, any, blocks);
  must(anyText.status());
  printf("  %-44s %9zu bytes\n", "as a literal", anyText->size());
  /* The same blocks as the text of their ids. */
  printf(" as text\n");
  std::string idText;
  line("ids as text: format",
       timeOf([&] { idText = formatBlockIds(rt, {ids.data(), ids.size()}); }));
  printf("  %-44s %9zu bytes\n", "of text", idText.size());
  line("ids as text: parse", timeOf([&] {
         Result<Vector<BlockId>> parsed = parseBlockIds(rt, idText);
         must(parsed.status());
         sink = sink + uint64_t(parsed->size());
       }));
  (void)sink;
}

} // namespace

int main(int argc, char **argv)
{
  size_t count = 100000;
  for (int i = 1; i + 1 < argc; i++) {
    if (strcmp(argv[i], "--count") == 0) {
      count = size_t(atoll(argv[i + 1]));
    }
  }
  {
    std::vector<int64_t> ints(count);
    for (size_t i = 0; i < count; i++) {
      ints[i] = int64_t(i) * 3;
    }
    PropValue list;
    printf("A list of Ints\n");
    line("make it from a span", timeOf([&] { list = PropValue::ofInts(ints); }));
    run("a list of Ints",
        PropertyDef::listProp("faces", PropertyDef::intProp("face")),
        list,
        count);
  }
  {
    const size_t n = count / 10;
    Vector<PropertyDef> stop;
    stop.append(PropertyDef::floatProp("position").range(0, 1));
    stop.append(PropertyDef::enumProp("mode").item("KEEP", 0).item("NEGATE", 1));
    const PropertyDef def =
        PropertyDef::listProp("stops", PropertyDef::structProp("stop", std::move(stop)));
    Vector<PropValue> stops;
    PropValue list;
    printf("A list of struct values\n");
    line("make it, a struct at a time", timeOf([&] {
           for (size_t i = 0; i < n; i++) {
             Vector<PropValue::Field> f;
             f.append({litestl::util::string("position"), PropValue::ofFloat(double(i) / double(n))});
             f.append({litestl::util::string("mode"), PropValue::ofEnum(int64_t(i & 1))});
             stops.append(PropValue::ofStruct(std::move(f)));
           }
           list = PropValue::ofList(std::move(stops));
         }));
    run("a list of struct values", def, list, n);
  }
  printf("A list of pointers to blocks (%zu items)\n", count);
  pointers(count);
  return 0;
}
