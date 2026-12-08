/* The inventory of plan 13 (docs/plans/2026-12-02-optional-props.md §4.4, and
 * docs/optional-audit.md): every Pointer def that the Document and the test app register,
 * and every command input and output that has no explicit default, one line each. It is
 * compared with the golden file optional_inventory.txt beside this file, so a new def
 * changes that file in the same commit, and docs/optional-audit.md decides it.
 *
 * ctest gives the golden file's path in COREDCC_INVENTORY_GOLDEN. It isn't compiled in:
 * the build cache is shared between checkouts, and would hand this one an object file
 * with another checkout's path. Run it through ctest with COREDCC_UPDATE_INVENTORY=1 set
 * to write the golden file instead.
 *
 * A line is `<role> <owner>.<name> <kind>[-><target>] <state>[ cell]`:
 * - role: member (of a struct), input, output, param (of a node type), setting (of a
 *   tool), or field and item inside one of those (`input x.ramp.stops[].tint`);
 * - target: the struct, `*` for any, or the candidates `a|b` of a pointer that refines;
 * - state: `optional`; `default` (an explicit one); and otherwise `required` for an
 *   input or a field of one, `implicit` for the rest (a member, an output, a param);
 * - cell: a member whose pointer is held in a RefCell;
 * - fromContext: an input that a run which doesn't give it captures from the context
 *   (script-inputs §4.2), so a run needn't give it even when it is required.
 *
 * It also runs each command's canRun once per required input, with that one left out and
 * the others given: start refuses it, naming the input, before the command's own canRun
 * (plan 13 O3's negative test for each required input). */

#ifndef _CRT_SECURE_NO_WARNINGS /* a host's build may define it already */
#define _CRT_SECURE_NO_WARNINGS /* fopen and getenv */
#endif

#include "coredcc/api/struct.h"
#include "coredcc/bind/document.h"
#include "coredcc/command/command.h"
#include "coredcc/command/executor.h"
#include "coredcc/command/last_used.h"
#include "coredcc/graph/api.h"
#include "coredcc/graph/node_type.h"
#include "coredcc/testapp/host.h"
#include "coredcc/tool/settings.h"
#include "coredcc/tool/tool.h"

#include "litestl/tests/test_util.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

test_init;

using namespace coredcc;

namespace {

enum class Role { Member, Input, Output, Param, Setting };

const char *roleName(Role r)
{
  switch (r) {
  case Role::Member:
    return "member";
  case Role::Input:
    return "input";
  case Role::Output:
    return "output";
  case Role::Param:
    return "param";
  case Role::Setting:
    return "setting";
  }
  return "";
}

/* A node type's own structs, `coredcc.GraphNode:<type>` and the like, as one: `...:*`. */
std::string perType(const std::string &name)
{
  for (const char *prefix : {kGraphNodeStruct, kGraphParamsStruct, kGraphInputsStruct}) {
    const size_t n = strlen(prefix);
    if (name.compare(0, n, prefix) == 0 && name.size() > n && name[n] == ':') {
      return std::string(prefix) + ":*";
    }
  }
  return name;
}

std::string structName(const Runtime &rt, StructId id)
{
  if (!id) {
    return "*";
  }
  const char *name = rt.nameOf(id);
  return name ? perType(name) : "?";
}

struct Lister {
  const Runtime &rt;
  std::vector<std::string> &lines;

  /* `def`, and the items and fields inside it that count. `inside`: `def` is an item or
   * (`field`) a field inside a def of `role`. */
  void def(Role role,
           const std::string &place,
           const PropertyDef &d,
           bool inside,
           const ApiMember *member,
           bool field = false)
  {
    const bool pointer = d.kind() == PropKind::Pointer;
    const bool io = role == Role::Input || role == Role::Output;
    /* A value def counts where "required" means something: an input, an output, and a
     * field of a struct given as an input. */
    const bool value = !pointer && io && !d.hasExplicitDefault() &&
                       (!inside || (role == Role::Input && field));
    if (pointer || value) {
      std::string line =
          std::string(inside ? (field ? "field" : "item") : roleName(role)) + " " +
          place + " " + propKindName(d.kind());
      if (pointer) {
        line += "->" + target(d, member);
      }
      line += d.isOptional()           ? " optional"
              : d.hasExplicitDefault() ? " default"
              : role == Role::Input    ? " required"
                                       : " implicit";
      if (member && member->kind() == MemberKind::Pointer && member->pointer().cell) {
        line += " cell";
      }
      if (d.isFromContext()) {
        line += " fromContext";
      }
      lines.push_back(line);
    }
    if (const ListMeta *m = d.listMeta(); m && m->item) {
      def(role, place + "[]", *m->item, true, nullptr);
    }
    if (const StructMeta *m = d.structMeta()) {
      for (int i = 0; i < m->count(); i++) {
        def(role,
            place + "." + m->at(i).apiName().c_str(),
            m->at(i),
            true,
            nullptr,
            true);
      }
    }
  }

  std::string target(const PropertyDef &d, const ApiMember *member)
  {
    if (member && !member->pointer().target && member->pointer().candidates.size() > 0) {
      std::string out;
      for (StructId c : member->pointer().candidates) {
        out += (out.empty() ? "" : "|") + structName(rt, c);
      }
      return out;
    }
    return structName(rt, member ? member->pointer().target : d.target()->target);
  }
};

bool generated(const Runtime &rt, const ApiStruct &s)
{
  /* Copies of command inputs and tool settings, and a node type's params and inputs,
   * which the commands' and node types' lines already cover. */
  const std::string name = perType(s.name().c_str());
  return s.parentId() == LastUsedStore::baseStruct() ||
         s.parentId() == ToolSettingsStore::baseStruct() ||
         name == std::string(kGraphParamsStruct) + ":*" ||
         name == std::string(kGraphInputsStruct) + ":*" || !rt.nameOf(s.id());
}

void inventory(Runtime &rt, std::vector<std::string> &lines)
{
  Lister l{rt, lines};
  const ApiRegistry &reg = rt.ext<ApiRegistry>();
  for (int i = 0; i < reg.structCount(); i++) {
    const ApiStruct &s = reg.structAt(i);
    if (generated(rt, s)) {
      continue;
    }
    for (int j = 0; j < s.memberCount(); j++) {
      const ApiMember &m = s.member(j);
      if (m.kind() != MemberKind::Collection) {
        l.def(Role::Member,
              perType(s.name().c_str()) + "." + m.name(),
              m.def(),
              false,
              m.kind() == MemberKind::Pointer ? &m : nullptr);
      }
    }
  }
  const CommandRegistry &commands = rt.ext<CommandRegistry>();
  for (int i = 0; i < commands.size(); i++) {
    const CommandDef &c = commands.at(i);
    const std::string id = c.name().c_str();
    for (int j = 0; j < c.inputCount(); j++) {
      l.def(Role::Input,
            id + "." + c.inputDef(j).apiName().c_str(),
            c.inputDef(j),
            false,
            nullptr);
    }
    for (int j = 0; j < c.outputCount(); j++) {
      l.def(Role::Output,
            id + "." + c.outputDef(j).apiName().c_str(),
            c.outputDef(j),
            false,
            nullptr);
    }
  }
  const NodeTypeRegistry &types = rt.ext<NodeTypeRegistry>();
  for (int i = 0; i < types.size(); i++) {
    const NodeType &t = types.at(i);
    for (const NodeParamDef &p : t.params) {
      l.def(Role::Param,
            std::string(t.name.c_str()) + "." + p.def.apiName().c_str(),
            p.def,
            false,
            nullptr);
    }
  }
  const ToolRegistry &tools = rt.ext<ToolRegistry>();
  for (int i = 0; i < tools.size(); i++) {
    const ToolDef &t = tools.at(i);
    for (int j = 0; j < t.settingCount(); j++) {
      l.def(Role::Setting,
            std::string(t.name().c_str()) + "." + t.settingDef(j).apiName().c_str(),
            t.settingDef(j),
            false,
            nullptr);
    }
  }
}

/* A value `d` takes, for an input that must be given: its implicit default, or a pointer
 * to a block that needn't exist, since the required check comes before canRun. */
PropValue someValue(const PropertyDef &d)
{
  if (d.kind() != PropKind::Pointer) {
    return d.defaultValue();
  }
  StableRef r;
  r.owner = OwnerKey::ofBlock(BlockId{ClientId::of("x"), {1, 1}});
  r.type = d.target()->target;
  return PropValue::ofPointer(r);
}

/* For every command and each of its required inputs but fromContext ones: canRun with the
 * others given and that one left out is refused, naming it; with all given, no input is
 * named. Returns how many inputs it checked. */
int requiredRefused(Context &ctx)
{
  Runtime &rt = ctx.runtime();
  const CommandRegistry &commands = rt.ext<CommandRegistry>();
  int checked = 0;
  for (int i = 0; i < commands.size(); i++) {
    const CommandDef &c = commands.at(i);
    const PropertyBag fresh = c.newInputs();
    for (int skip = -1; skip < fresh.size(); skip++) {
      if (skip >= 0 && (!fresh.isRequired(skip) || fresh.def(skip).isFromContext())) {
        continue; /* a fromContext input is captured when it isn't given */
      }
      PropertyBag in = fresh;
      for (int j = 0; j < in.size(); j++) {
        if (j != skip && in.isRequired(j)) {
          test_assert(in.setAt(rt, j, someValue(in.def(j))).ok());
        }
      }
      const Status s = ctx.executor()->canRun(ctx, c, std::move(in));
      if (skip < 0) {
        test_assert(s.ok() || !strstr(s.message(), "' needs input '"));
        continue;
      }
      const std::string want = "'" + std::string(c.name().c_str()) + "' needs input '" +
                               fresh.def(skip).apiName().c_str() + "'";
      if (s.code() != StatusCode::FailedPrecondition || want != s.message()) {
        fprintf(stderr, "%s: %s\n", want.c_str(), s.ok() ? "ok" : s.message());
      }
      test_assert(s.code() == StatusCode::FailedPrecondition && want == s.message());
      checked++;
    }
  }
  test_assert(!rt.hasStickyError());
  return checked;
}

std::string readFile(const char *path)
{
  std::string out;
  FILE *f = fopen(path, "rb");
  if (!f) {
    return out;
  }
  char buf[4096];
  for (size_t n; (n = fread(buf, 1, sizeof(buf), f)) > 0;) {
    out.append(buf, n);
  }
  fclose(f);
  /* A checkout may have turned the newlines into CRLF. */
  out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
  return out;
}

} // namespace

int main()
{
  std::vector<std::string> lines;
  int required = 0;
  {
    script::ScriptDocument doc;
    inventory(doc.context().runtime(), lines);
    test_assert(doc.context().runtime().validateAll().ok());
    required += requiredRefused(doc.context());
    /* "" is no pointer, which a required Pointer input refuses as the invocation is read,
     * before the run starts. */
    const Status empty = canInvoke(doc.context(), "core.stroke.apply(object='')");
    test_assert(empty.code() == StatusCode::InvalidArgument &&
                strstr(empty.message(), "object: needs a value (it isn't Optional)"));
  }
  testapp::Host *host = testapp::create();
  inventory(testapp::context(*host)->runtime(), lines);
  test_assert(testapp::context(*host)->runtime().validateAll().ok());
  required += requiredRefused(*testapp::context(*host));
  testapp::destroy(host);
  /* As many as the `input ... required` lines, counted in each runtime. */
  int requiredLines = 0;
  for (const std::string &line : lines) {
    requiredLines += line.rfind("input ", 0) == 0 && line.size() > 9 &&
                     line.compare(line.size() - 9, 9, " required") == 0;
  }
  test_assert(required == requiredLines && requiredLines > 40);

  std::sort(lines.begin(), lines.end());
  lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
  std::string got = "# The optional-props inventory: "
                    "tests/bind/test_optional_inventory.cc says what a line\n"
                    "# is, and docs/optional-audit.md decides each.\n";
  for (const std::string &line : lines) {
    got += line + "\n";
  }

  const char *path = getenv("COREDCC_INVENTORY_GOLDEN");
  if (!path) {
    fprintf(stderr, "COREDCC_INVENTORY_GOLDEN isn't set: run this through ctest\n");
    test_assert(path != nullptr);
    return test_end();
  }
  if (getenv("COREDCC_UPDATE_INVENTORY")) {
    FILE *f = fopen(path, "wb");
    test_assert(f != nullptr);
    if (f) {
      fwrite(got.data(), 1, got.size(), f);
      fclose(f);
    }
    return test_end();
  }
  const std::string want = readFile(path);
  if (want.empty()) {
    fprintf(stderr, "the golden file %s is missing or empty\n", path);
  }
  if (got != want) {
    /* The first line that differs, and the counts. */
    size_t at = 0;
    while (at < got.size() && at < want.size() && got[at] == want[at]) {
      at++;
    }
    const size_t start = got.rfind('\n', at == 0 ? 0 : at - 1);
    const size_t from = start == std::string::npos ? 0 : start + 1;
    fprintf(stderr,
            "the inventory differs from %s (COREDCC_UPDATE_INVENTORY=1 writes it):\n"
            "got  %s\nwant %s\n",
            path,
            got.substr(from, got.find('\n', from) - from).c_str(),
            from < want.size() ? want.substr(from, want.find('\n', from) - from).c_str()
                               : "(the end)");
  }
  test_assert(got == want);
  return test_end();
}
