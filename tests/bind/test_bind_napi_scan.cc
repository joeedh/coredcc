/* The scan of signatures that N-API can't marshal (bind/napi/scan.h): coredcc's bindings
 * have none, and it finds the ones a manager does have. */
#include "litestl/tests/test_util.h"

#include "coredcc/bind/manager.h"
#include "coredcc/bind/napi/scan.h"

#include "litestl/binding/binding.h"
#include "litestl/binding/manager.h"
#include "litestl/util/alloc.h"

#include <cstdio>
#include <cstring>

test_init;

namespace sn = coredcc::script::napi;

namespace {

int32_t addOne(int32_t v)
{
  return v + 1;
}
void bumpByRef(int32_t &v)
{
  v++;
}
void bumpByPointer(int32_t *v)
{
  (*v)++;
}

/* A struct with a field N-API can't write (a pointer to an int) beside ones it can. */
struct Fields {
  int32_t plain = 0;
  int32_t *counter = nullptr;
  Fields *next = nullptr;

  static litestl::binding::types::Struct<Fields> *defineBindings()
  {
    static litestl::binding::types::Struct<Fields> *st = nullptr;
    if (!st) {
      litestl::alloc::PermanentGuard guard;
      st = new litestl::binding::types::Struct<Fields>("scan::Fields", sizeof(Fields));
      BIND_STRUCT_MEMBER(st, plain);
      BIND_STRUCT_MEMBER(st, counter);
      BIND_STRUCT_MEMBER(st, next);
    }
    return st;
  }
};

bool anyMentions(const litestl::util::Vector<litestl::util::string> &lines,
                 const char *what)
{
  for (const auto &line : lines) {
    if (strstr(line.c_str(), what)) {
      return true;
    }
  }
  return false;
}

void test_coredcc_bindings()
{
  const auto issues = sn::unsupportedSignatures(*coredcc::script::bindings());
  for (const auto &line : issues) {
    fprintf(stderr, "  %s\n", line.c_str());
  }
  test_assert(issues.size() == 0);
}

void test_finds_unsupported()
{
  litestl::alloc::PermanentGuard guard;
  auto *mgr = new litestl::binding::BindingManager();
  BIND_FUNCTION(mgr, "scan::addOne", addOne, MARGS("v"));
  BIND_FUNCTION(mgr, "scan::bumpByRef", bumpByRef, MARGS("v"));
  BIND_FUNCTION(mgr, "scan::bumpByPointer", bumpByPointer, MARGS("v"));
  const auto issues = sn::unsupportedSignatures(*mgr);
  test_assert(issues.size() == 2);
  test_assert(anyMentions(issues, "scan::bumpByRef(v)"));
  test_assert(anyMentions(issues, "scan::bumpByPointer(v)"));
  test_assert(!anyMentions(issues, "addOne"));
}

void test_finds_unsupported_fields()
{
  litestl::alloc::PermanentGuard guard;
  auto *mgr = new litestl::binding::BindingManager();
  mgr->add(litestl::binding::Bind<Fields>());
  const auto issues = sn::unsupportedSignatures(*mgr);
  for (const auto &line : issues) {
    fprintf(stderr, "  %s\n", line.c_str());
  }
  test_assert(issues.size() == 1);
  test_assert(anyMentions(issues, "scan::Fields.counter"));
}

} // namespace

int main()
{
  test_coredcc_bindings();
  test_finds_unsupported();
  test_finds_unsupported_fields();
  return test_end();
}
