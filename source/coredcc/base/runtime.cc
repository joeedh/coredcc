#ifdef _WIN32
#define _CRT_RAND_S /* rand_s, backed by RtlGenRandom */
#endif
#include "coredcc/base/runtime.h"

#include "coredcc/base/iface/registry.h"
#include "coredcc/base/kit.h"

#include "litestl/util/alloc.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifndef _WIN32
#include <unistd.h> /* getentropy */
#endif
#include <string>
#include <utility>

namespace coredcc {

using litestl::util::string;

Runtime::Runtime()
    : ifaces_(litestl::alloc::New<IfaceRegistry>("coredcc::IfaceRegistry", this)),
      kits_(litestl::alloc::New<KitRegistry>("coredcc::KitRegistry", this))
{
}

Runtime::~Runtime()
{
  /* Pop one at a time: a destructor may still look up an older extension. */
  while (exts_.size() > 0) {
    ExtSlot slot = exts_.pop_back();
    slot.destroy(slot.obj);
  }
  litestl::alloc::Delete(kits_);
  litestl::alloc::Delete(ifaces_);
}

int Runtime::openExtScope(const char *extName)
{
  if (strncmp(extName, "coredcc.", 8) != 0) {
    return 0;
  }
  return kits_->openScope(kits_->core());
}

void Runtime::closeExtScope(int scope)
{
  if (scope != 0) {
    const Status closed = kits_->closeScope(scope);
    CDCC_CHECK(closed.ok(), "an extension's constructor left a kit scope open");
  }
}

Status Runtime::validateAll() const
{
  CDCC_TRY(ifaces_->validateAll());
  CDCC_TRY(kits_->validate());
  for (const ExtSlot &slot : exts_) {
    if (slot.validate) {
      CDCC_TRY(slot.validate(slot.obj));
    }
  }
  return Status();
}

Status Runtime::busyIfEvaluating(const char *what) const
{
  if (!evaluating()) {
    return Status();
  }
  return Status::error(StatusCode::Busy,
                       (std::string(what) + ": a graph is evaluating").c_str());
}

void Runtime::setStickyError(Status status)
{
  if (stickyError_.ok()) {
    stickyError_ = std::move(status);
  }
}

Status Runtime::takeStickyError()
{
  return std::exchange(stickyError_, Status());
}

const char *readKindName(ReadKind kind)
{
  switch (kind) {
  case ReadKind::Active:
    return "an .active step";
  case ReadKind::RuntimeMember:
    return "a read of a runtime owner's member";
  case ReadKind::RuntimeHop:
    return "a step out of a runtime owner";
  case ReadKind::DynamicDef:
    return "a dynamic def";
  case ReadKind::Capture:
    return "a fromContext capture";
  case ReadKind::SubStart:
    return "a sub-command's start";
  case ReadKind::SubEnd:
    return "a sub-command's result";
  }
  return "a read";
}

void Runtime::warn(std::string_view message)
{
  if (warn_) {
    warn_(message);
    return;
  }
  fprintf(stderr, "coredcc: warning: %.*s\n", int(message.size()), message.data());
}

void Runtime::setWarningHandler(WarnFn fn)
{
  warn_ = std::move(fn);
}

namespace {
LocalId osRandomLocalId()
{
  uint64_t words[2] = {0, 0};
#ifdef _WIN32
  unsigned int parts[4];
  for (unsigned int &p : parts) {
    CDCC_CHECK(rand_s(&p) == 0, "rand_s failed");
  }
  words[0] = (uint64_t(parts[0]) << 32) | parts[1];
  words[1] = (uint64_t(parts[2]) << 32) | parts[3];
#else
  CDCC_CHECK(getentropy(words, sizeof(words)) == 0, "getentropy failed");
#endif
  return LocalId{words[0], words[1]};
}
} // namespace

void Runtime::setGuidSource(GuidSource source)
{
  guidSource_ = std::move(source);
}

LocalId Runtime::newLocalId()
{
  for (int attempt = 0; attempt < 4; attempt++) {
    const LocalId id = guidSource_ ? guidSource_() : osRandomLocalId();
    if (!id.isNull()) {
      return id;
    }
  }
  CDCC_CHECK(false, "the GUID source keeps returning the null id");
  return LocalId{};
}

const LocalId &Runtime::secretKey()
{
  while (secretKey_.isNull()) {
    secretKey_ = osRandomLocalId();
  }
  return secretKey_;
}

Result<uint64_t> Runtime::registerName(IdDomain domain, std::string_view name)
{
  if (name.empty()) {
    return Status::error(StatusCode::InvalidArgument, "an id name must not be empty");
  }
  return debugRegisterNameAs(domain, hashId(domain, name), name);
}

Result<uint64_t>
Runtime::debugRegisterNameAs(IdDomain domain, uint64_t id, std::string_view name)
{
  if (id == 0) {
    return Status::error(StatusCode::InvalidArgument, "name hashes to the null id");
  }
  string owned(std::string(name).c_str());
  auto &names = names_[int(domain)];
  if (const string *existing = names.lookup_ptr(id)) {
    if (*existing == owned) {
      return id;
    }
    char msg[512];
    snprintf(msg,
             sizeof(msg),
             "id collision in domain '%.*s': '%s' and '%s' hash to %016llx",
             int(idDomainTag(domain).size()),
             idDomainTag(domain).data(),
             existing->c_str(),
             owned.c_str(),
             (unsigned long long)id);
    return Status::error(StatusCode::AlreadyExists, msg);
  }
  names.add(id, owned);
  return id;
}

const char *Runtime::nameOf(IdDomain domain, uint64_t id) const
{
  const string *s = names_[int(domain)].lookup_ptr(id);
  return s ? s->c_str() : nullptr;
}

} // namespace coredcc
