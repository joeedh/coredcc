/* Objects in files. */
#include "coredcc/scene/channel_entries.h"
#include "coredcc/scene/channel_io.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/payload_fields.h"

#include "coredcc/lib/type_names.h"

#include <algorithm>
#include <string>

namespace coredcc {

using litestl::util::string;
using litestl::util::Vector;

namespace {

constexpr const char *kType = "transformType";
constexpr const char *kVersion = "transformVersion";
constexpr const char *kFlags = "flags";
constexpr const char *kLocks = "locks";
constexpr const char *kParent = "parent";
constexpr const char *kData = "data";

std::span<const BlockEntry> spanOf(const Vector<BlockEntry> &v)
{
  return std::span<const BlockEntry>(v.data(), size_t(v.size()));
}

/* The name of channel `i` without a name. No def has one like it. */
std::string numberName(int i)
{
  return "#" + std::to_string(i);
}

} // namespace

/* Two lists of entries: the object's fields, and its channels, by name. They are numbered
 * instead when they have no names: the type isn't there, or has another count. */
void Object::write(BlockWriter &out) const
{
  const TransformType *type = rt_->ext<TransformRegistry>().find(type_);
  const FileData *file = fileOfType();
  const bool pending = file && file->pending;
  const bool named = type && !pending && channels.size() == type->channelCount();

  Vector<BlockEntry> fields;
  for (const BlockEntry &e : unreadFields()) {
    fields.append(e);
  }
  fields.append(detail::valueField(kType, PropValue::ofString(typeName_.c_str())));
  const uint32_t version = named ? type->version() : file ? file->version : 0;
  if (version) {
    fields.append(detail::valueField(kVersion, PropValue::ofInt(version)));
  }
  if (flags != ObjectFlags::None) {
    fields.append(detail::valueField(kFlags, PropValue::ofFlags(uint32_t(flags))));
  }
  /* Numbered as the channels are, when those have no names. */
  std::string locks = file ? file->locks.c_str() : "";
  const auto add = [&locks](const std::string &name) {
    locks += locks.empty() || name.empty() ? name : " " + name;
  };
  if (named) {
    add(detail::lockNames(*type, locks_));
  }
  for (int i = 0; i < EvalContext::kMaxLocks && !named; i++) {
    add((locks_ >> i) & 1 ? numberName(i) : "");
  }
  if (!locks.empty()) {
    fields.append(detail::valueField(kLocks, PropValue::ofString(locks.c_str())));
  }
  if (!parent.target().isNull()) {
    fields.append(detail::refField(kParent, std::span<const RefCell>(&parent.cell(), 1)));
  }
  if (!data.target().isNull()) {
    fields.append(detail::refField(kData, std::span<const RefCell>(&data.cell(), 1)));
  }
  out.entries(spanOf(fields));

  Vector<BlockEntry> entries;
  for (const BlockEntry &e : unread()) {
    entries.append(e);
  }
  if (named) {
    detail::appendChannels(*type, channels, entries);
  } else {
    for (int32_t i = 0; i < channels.size(); i++) {
      entries.append(
          detail::valueField(numberName(i).c_str(), PropValue::ofFloat(channels.get(i))));
    }
  }
  out.entries(spanOf(entries));
}

void Object::readFrom(BlockReader &in)
{
  std::string type, locks;
  uint32_t version = 0;
  file_.make();
  detail::readFields(in, file_->fields, [&](const BlockEntry &e) {
    if (detail::isValueField(e, kType, PropValue::Type::String)) {
      type = e.value.asString().c_str();
      return true;
    }
    if (detail::isValueField(e, kVersion, PropValue::Type::Int) && e.value.asInt() >= 0 &&
        e.value.asInt() <= INT32_MAX)
    {
      version = uint32_t(e.value.asInt());
      return true;
    }
    if (detail::isValueField(e, kFlags, PropValue::Type::Flags)) {
      flags = ObjectFlags(uint32_t(e.value.asFlags()));
      return true;
    }
    if (detail::isValueField(e, kLocks, PropValue::Type::String)) {
      locks = e.value.asString().c_str();
      return true;
    }
    return detail::takeRef(e, kParent, parent.cell()) ||
           detail::takeRef(e, kData, data.cell());
  });
  type = std::string(canonicalTypeName(*rt_, TypeNameKind::Transform, type));
  const TransformType *known = rt_->ext<TransformRegistry>().find(std::string_view(type));
  if (known && known->version() != version) {
    known = nullptr; /* resolve() may know what to do */
  }
  if (known) {
    channels = known->defaults();
  }
  Vector<double> numbers;
  detail::readFields(in, file_->unread, [&](const BlockEntry &e) {
    if (e.name.c_str()[0] != '#') {
      return known && detail::takeChannel(*known, e, channels);
    }
    const std::string next = numberName(int(numbers.size()));
    if (!detail::isValueField(e, next.c_str(), PropValue::Type::Float)) {
      return false;
    }
    numbers.append(e.value.asFloat());
    return true;
  });
  if (!in.bytes().ok()) {
    return;
  }
  setTransformType(type);
  file_->type = typeName_;
  file_->version = version;
  file_->pending = numbers.size() == 0 && !known;
  file_->locks = string(locks.c_str());
  if (!file_->pending) {
    takeLocks(known);
  }
  if (numbers.size() > 0) {
    channels.resize(int32_t(numbers.size()));
    for (int32_t i = 0; i < int32_t(numbers.size()); i++) {
      channels.set(i, numbers[i]);
    }
  }
  dropFileData(known && numbers.size() == 0);
}

Status Object::assign(BlockReader &in)
{
  Object read(rt_);
  read.readFrom(in);
  CDCC_TRY(in.finished());
  const bool keepFile = !read.file_ && file_ && file_->type != read.typeName_;
  type_ = read.type_;
  typeName_ = std::move(read.typeName_);
  locks_ = read.locks_;
  flags = read.flags;
  parent = std::move(read.parent);
  data = std::move(read.data);
  channels = std::move(read.channels);
  if (!keepFile) {
    file_ = std::move(read.file_);
  }
  return Status();
}

/* If there is nothing in it. `versionKnown`: the type's own version is what would be
 * written. */
void Object::dropFileData(bool versionKnown)
{
  if (!file_->pending && file_->fields.size() == 0 && file_->unread.size() == 0 &&
      file_->locks.size() == 0 && (versionKnown || file_->version == 0))
  {
    file_.reset();
  }
}

/* Whether it reads from `version`, as `entries`. An error is sticky: whoever asked gets
 * it, once. */
bool Object::upgrade(const TransformType &type, Vector<BlockEntry> &entries)
{
  const uint32_t from = file_->version;
  if (from == type.version()) {
    return true;
  }
  if (from > type.version() || rt_->hasStickyError()) {
    return false;
  }
  if (!type.model().hasUpgrade()) {
    return true;
  }
  ChannelEntries in(entries);
  Status s = type.model().upgrade(from, in);
  if (rt_->hasStickyError()) {
    s = rt_->takeStickyError();
  }
  file_->upgradeFailed = !s.ok();
  if (!s.ok()) {
    rt_->setStickyError(Status::error(s.code(),
                                      ("upgrading the channels of a '" +
                                       std::string(type.name().c_str()) + "', version " +
                                       std::to_string(from) + ": " + s.message())
                                          .c_str()));
  }
  return s.ok();
}

namespace {

/* Whether the two have the same references, in order. */
bool sameRefs(const Vector<BlockEntry> &a, const Vector<BlockEntry> &b)
{
  Vector<const RefCell *> x, y;
  for (const BlockEntry &e : a) {
    for (const RefCell &c : e.refs) {
      x.append(&c);
    }
  }
  for (const BlockEntry &e : b) {
    for (const RefCell &c : e.refs) {
      y.append(&c);
    }
  }
  if (x.size() != y.size()) {
    return false;
  }
  for (int i = 0; i < int(x.size()); i++) {
    if (!(x[i]->target == y[i]->target) || x[i]->kind != y[i]->kind) {
      return false;
    }
  }
  return true;
}

} // namespace

bool Object::resolve()
{
  return resolveFile(false);
}

bool Object::resolveFile(bool keepRefs)
{
  if (!fileOfType() || !file_->pending || file_->upgradeFailed) {
    return false;
  }
  const TransformType *type = rt_->ext<TransformRegistry>().find(type_);
  if (!type) {
    return false;
  }
  Vector<BlockEntry> entries = file_->unread;
  if (!upgrade(*type, entries)) {
    return false;
  }
  ChannelBlock read = detail::takeChannels(*type, entries);
  const bool changed = !sameRefs(file_->unread, entries);
  if (changed && keepRefs) {
    return false;
  }
  channels = std::move(read);
  file_->unread = std::move(entries);
  file_->pending = false;
  takeLocks(type);
  dropFileData(true);
  return changed;
}

/* Those that are in the file's locks and that this build knows. */
void Object::takeLocks(const TransformType *type)
{
  std::string names = file_->locks.c_str(), rest;
  locks_ = 0;
  if (type) {
    locks_ = detail::lockMask(*type, names, &rest);
    names = std::move(rest);
    rest.clear();
  }
  for (size_t at = 0; at < names.size();) {
    const size_t end = std::min(names.find(' ', at), names.size());
    const std::string name = names.substr(at, end - at);
    at = end + 1;
    int bit = -1;
    for (int i = 0; i < EvalContext::kMaxLocks; i++) {
      bit = name == numberName(i) ? i : bit;
    }
    if (bit >= 0) {
      locks_ |= uint64_t(1) << bit;
    } else if (!name.empty()) {
      rest += rest.empty() ? name : " " + name;
    }
  }
  file_->locks = string(rest.c_str());
}

uint64_t Object::byteSize() const
{
  return sizeof(Object) + uint64_t(channels.size()) * sizeof(double) +
         (file_ ? sizeof(FileData) + detail::fieldsMemSize(file_->unread) +
                      detail::fieldsMemSize(file_->fields)
                : 0);
}

/* ---- ChannelEntries ---- */

PropValue ChannelEntries::get(const string &name) const
{
  for (int i = int(entries_.size()) - 1; i >= 0; i--) {
    if (entries_[i].name == name) {
      return entries_[i].unknownTag ? PropValue() : entries_[i].value;
    }
  }
  return PropValue();
}

void ChannelEntries::set(const string &name, const PropValue &value)
{
  remove(name);
  entries_.append(detail::valueField(name.c_str(), value));
}

bool ChannelEntries::remove(const string &name)
{
  Vector<BlockEntry> rest;
  for (BlockEntry &e : entries_) {
    if (!(e.name == name)) {
      rest.append(std::move(e));
    }
  }
  const bool any = rest.size() < entries_.size();
  entries_ = std::move(rest);
  return any;
}

bool ChannelEntries::rename(const string &from, const string &to)
{
  if (!detail::hasField(entries_, from.c_str())) {
    return false;
  }
  if (!(from == to)) {
    remove(to);
  }
  for (BlockEntry &e : entries_) {
    if (e.name == from) {
      e.name = to;
    }
  }
  return true;
}

} // namespace coredcc
