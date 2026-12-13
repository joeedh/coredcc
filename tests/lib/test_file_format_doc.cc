/* The example in docs/file-format.md: a file of one block whose payload has one field,
 * saved by this build, as a hex dump. The test fails when the bytes change, so the
 * document can't fall behind the format; run it through ctest with
 * COREDCC_UPDATE_FORMAT_DOC=1 to print the dump to put there instead. */
#ifndef _CRT_SECURE_NO_WARNINGS /* a host's build may define it already */
#define _CRT_SECURE_NO_WARNINGS /* fopen and getenv */
#endif
#include "fields_fixture.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

test_init;

using namespace fields_test;

namespace {

const char *const kBegin = "<!-- hex dump: begin -->\n```text\n";
const char *const kEnd = "```\n<!-- hex dump: end -->";

/* 16 bytes a line: the offset, the bytes in two groups of 8, and the printable ones. */
std::string hexDump(const Bytes &b)
{
  std::string out;
  char cell[16];
  for (int at = 0; at < int(b.size()); at += 16) {
    snprintf(cell, sizeof(cell), "%04x  ", at);
    std::string hex = cell, text;
    for (int i = at; i < at + 16; i++) {
      if (i < int(b.size())) {
        snprintf(cell, sizeof(cell), "%02x ", b[i]);
        hex += cell;
        text += std::isprint(b[i]) ? char(b[i]) : '.';
      } else {
        hex += "   ";
      }
      hex += i == at + 7 ? " " : "";
    }
    out += hex + " " + text + "\n";
  }
  return out;
}

std::string readFile(const char *path)
{
  std::string out;
  FILE *f = path ? fopen(path, "rb") : nullptr;
  if (!f) {
    return out;
  }
  char buf[4096];
  size_t n = 0;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
    out.append(buf, n);
  }
  fclose(f);
  /* The checkout may have CRLF line ends. */
  std::string lf;
  for (char c : out) {
    if (c != '\r') {
      lf += c;
    }
  }
  return lf;
}

Bytes example()
{
  Vector<PropertyDef> defs;
  defs.append(PropertyDef::floatProp("size"));
  FldWorld w(std::move(defs), 1);
  Fld *f = litestl::alloc::New<Fld>("Fld");
  f->bag = bagOf(w.fld.layout);
  Result<BlockHandle> h = w.lib.createWithId(kFld, BlockId{ClientId::of(kCoredccClient), LocalId{7, 1}}, "lamp", f);
  test_assert(h.ok());
  w.root(*h);
  w.set(*h, "size", PropValue::ofFloat(0.5));
  return w.save();
}

/* FNV-1a 64 written out again, apart from base/id.h, over the bytes the document names. */
uint64_t fnv(const char *bytes)
{
  uint64_t h = 0xcbf29ce484222325ull;
  for (const char *c = bytes; *c; c++) {
    h = (h ^ uint8_t(*c)) * 0x100000001b3ull;
  }
  return h;
}

/* docs/file-format.md's worked examples of ids, one per prefix. */
void test_ids()
{
  test_assert(fnv("type:coredcc.Object") == 0x97fc5ece87720a05ull);
  test_assert(fnv("struct:coredcc.Object") == 0x840d303c64aafb4eull);
  test_assert(fnv("client:coredcc") == 0xc14e25e66670ce5bull);
  test_assert(TypeId::of("coredcc.Object").value == 0x97fc5ece87720a05ull);
  test_assert(StructId::of("coredcc.Object").value == 0x840d303c64aafb4eull);
  test_assert(ClientId::of("coredcc").value == 0xc14e25e66670ce5bull);
  /* As an Int (def data's `target`), two's complement. */
  test_assert(PropValue::ofInt(int64_t(0x840d303c64aafb4eull)).asInt() == -8931429450060727474ll);
}

} // namespace

int main()
{
  test_ids();
  const std::string dump = hexDump(example());
  if (getenv("COREDCC_UPDATE_FORMAT_DOC")) {
    printf("%s%s%s\n", kBegin, dump.c_str(), kEnd);
  }
  const std::string doc = readFile(getenv("COREDCC_FORMAT_DOC"));
  test_assert(!doc.empty());
  const size_t begin = doc.find(kBegin);
  const size_t end = doc.find(kEnd);
  test_assert(begin != std::string::npos && end != std::string::npos && end > begin);
  const size_t from = begin + strlen(kBegin);
  const std::string inDoc = doc.substr(from, end - from);
  if (inDoc != dump) {
    fprintf(stderr, "docs/file-format.md's hex dump differs from this build's file:\n%s", dump.c_str());
  }
  test_assert(inDoc == dump);
  return test_end();
}
