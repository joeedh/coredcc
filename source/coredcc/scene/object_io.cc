/* Objects in files: fields of a schema, a layout per transform type and version
 * (scene/object_layouts.h, docs/schemas.md "Objects: a layout per transform type"). */
#include "coredcc/scene/channel_entries.h"
#include "coredcc/scene/channel_io.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/object_layouts.h"
#include "coredcc/scene/payload_fields.h"

#include "coredcc/lib/type_names.h"

#include <algorithm>
#include <bit>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace coredcc {

using detail::ObjectReadPlan;
using litestl::util::string;
using litestl::util::Vector;

namespace {

/* Version 2: fields of a schema. Version 1 was named entries, which this build doesn't
 * read. */
constexpr uint32_t kSchemaPayload = 2;

constexpr const char *kOldObject =
    "this object was saved before objects had a schema, and only a build from before that "
    "change can read it: this build keeps it and saves it unchanged, so open the file in "
    "such a build to work with it";

/* The name of channel `i` without a name, in `locks`. No def has one like it. */
std::string numberName(int i)
{
  return "#" + std::to_string(i);
}

/* A channel value as unread() keeps it: an Enum as its key, by the def it was read with,
 * as ChannelEntries has always given it. */
PropValue asEntryValue(const PropertyDef &def, const PropValue &v)
{
  const std::optional<int64_t> e = v.tryEnum();
  const EnumItem *item = e && def.enumMeta() ? def.enumMeta()->findValue(*e) : nullptr;
  return item ? PropValue::ofString(item->key.c_str()) : v;
}

/* What an object writes: the fields of the layout it is written with. Typed: its channels
 * by the plan's first channels. Numbered: `channels`. Stored: what a pending object read,
 * from `entries`. */
class ObjectWriteView final : public FieldView {
public:
  enum class Form { Typed, Numbered, Stored };

  ObjectWriteView(const Object &o,
                  const FieldLayout &layout,
                  Form form,
                  const ObjectReadPlan *plan,
                  std::span<const BlockEntry> entries,
                  uint32_t version,
                  const std::string &locks,
                  const std::string &type,
                  std::span<const bool> inPlace = {})
      : o_(o), layout_(layout), form_(form), plan_(plan), entries_(entries),
        version_(version), locks_(locks), type_(type), inPlace_(inPlace)
  {
  }
  int count() const override
  {
    return layout_.size();
  }
  bool isSet(int i) const override
  {
    switch (own(i)) {
    case detail::kObjTransformType:
      return true;
    case detail::kObjTransformVersion:
      return version_ != 0;
    case detail::kObjFlags:
      return o_.flags != ObjectFlags::None;
    case detail::kObjLocks:
      return !locks_.empty();
    case detail::kObjParent:
      return !o_.parent.target().isNull();
    case detail::kObjData:
      return !o_.data.target().isNull();
    default:
      break;
    }
    switch (form_) {
    case Form::Typed:
      return !(i < int(inPlace_.size()) && inPlace_[i]);
    case Form::Numbered:
      return o_.channels.size() > 0;
    case Form::Stored:
      return entry(i) != nullptr;
    }
    return false;
  }
  PropValue stored(int i) const override
  {
    switch (own(i)) {
    case detail::kObjTransformType:
      return PropValue::ofString(type_.c_str());
    case detail::kObjTransformVersion:
      return PropValue::ofInt(int64_t(version_));
    case detail::kObjFlags:
      return PropValue::ofInt(int64_t(uint32_t(o_.flags)));
    case detail::kObjLocks:
      return PropValue::ofString(locks_.c_str());
    case detail::kObjParent:
    case detail::kObjData: {
      const RefCell &c = own(i) == detail::kObjParent ? o_.parent.cell() : o_.data.cell();
      StableRef ref;
      ref.owner = OwnerKey::ofBlock(c.target);
      ref.type = layout_.def(i).target()->target; /* the def's: left out of the bytes */
      return PropValue::ofPointer(std::move(ref));
    }
    default:
      break;
    }
    switch (form_) {
    case Form::Typed:
      return detail::decodeChannels(layout_.def(i), plan_->firstChannel[i], o_.channels);
    case Form::Numbered: {
      Vector<PropValue> items;
      for (int32_t c = 0; c < o_.channels.size(); c++) {
        items.append(PropValue::ofFloat(o_.channels.get(c)));
      }
      return PropValue::ofList(std::move(items));
    }
    case Form::Stored: {
      const BlockEntry *e = entry(i);
      const PropertyDef &def = layout_.def(i);
      const string *key = e ? e->value.tryString() : nullptr;
      const EnumItem *item = key && def.kind() == PropKind::Enum && def.enumMeta()
                                 ? def.enumMeta()->findKey(key->c_str())
                                 : nullptr;
      return item ? PropValue::ofEnum(item->value) : e ? e->value : PropValue();
    }
    }
    return PropValue();
  }
  std::span<const RefCell> cells(int i) const override
  {
    const int f = own(i);
    const RefCell *c = f == detail::kObjParent ? &o_.parent.cell()
                       : f == detail::kObjData ? &o_.data.cell()
                                               : nullptr;
    return c && !c->isNull() ? std::span<const RefCell>(c, 1) : std::span<const RefCell>();
  }
  bool set(int, const PropValue &) override
  {
    return false;
  }
  void unset(int) override
  {
  }

private:
  int own(int i) const
  {
    return plan_ ? plan_->role[i] : detail::objectFieldOf(layout_.def(i).apiName().c_str());
  }
  /* The last entry of field i's name. */
  const BlockEntry *entry(int i) const
  {
    const string &name = layout_.def(i).apiName();
    for (size_t k = entries_.size(); k-- > 0;) {
      if (entries_[k].name == name) {
        return &entries_[k];
      }
    }
    return nullptr;
  }

  const Object &o_;
  const FieldLayout &layout_;
  Form form_;
  const ObjectReadPlan *plan_;
  std::span<const BlockEntry> entries_;
  uint32_t version_;
  const std::string &locks_;
  const std::string &type_;
  std::span<const bool> inPlace_; /* Typed: channels whose refused value is written */
};

} // namespace

/* What a payload's fields set in an object. Own fields are coerced by their defs; channel
 * values come as stored (takesStored), and `known`'s rule (takeValue) decides which it
 * takes. The rest go to unread(): all of them while the object waits for its type. */
class ObjectReadView final : public FieldView {
public:
  ObjectReadView(Object &o, const ObjectReadPlan &plan, const TransformType *known)
      : o_(o), plan_(plan), known_(known)
  {
  }
  std::string type, locks;
  bool typeSet = false;
  int64_t version = 0;
  Vector<double> numbers;

  int count() const override
  {
    return plan_.layout->size();
  }
  bool isSet(int) const override
  {
    return false;
  }
  PropValue stored(int) const override
  {
    return PropValue();
  }
  std::span<const RefCell> cells(int) const override
  {
    return {};
  }
  bool takesStored(int i) const override
  {
    return plan_.role[i] < 0;
  }
  bool set(int i, const PropValue &v) override
  {
    switch (plan_.role[i]) {
    case detail::kObjTransformType:
      type = v.asString().c_str();
      typeSet = true;
      return true;
    case detail::kObjTransformVersion:
      if (v.asInt() < 0 || v.asInt() > INT32_MAX) {
        return false;
      }
      version = v.asInt();
      return true;
    case detail::kObjFlags:
      if (v.asInt() < 0 || v.asInt() > int64_t(UINT32_MAX)) {
        return false;
      }
      o_.flags = ObjectFlags(uint32_t(v.asInt()));
      return true;
    case detail::kObjLocks:
      locks = v.asString().c_str();
      return true;
    case detail::kObjParent:
    case detail::kObjData: {
      const StableRef *ref = v.tryPointer();
      if (!ref || ref->owner.kind != OwnerKey::Kind::Block) {
        return false;
      }
      (plan_.role[i] == detail::kObjParent ? o_.parent.cell() : o_.data.cell()).target =
          ref->owner.block;
      return true;
    }
    default:
      return plan_.name.numbered ? number(v) : channel(i, v);
    }
  }
  void unset(int i) override
  {
    if (plan_.role[i] == detail::kObjParent || plan_.role[i] == detail::kObjData) {
      (plan_.role[i] == detail::kObjParent ? o_.parent.cell() : o_.data.cell()).target =
          BlockId();
    }
  }

private:
  /* The numbered `channels`: each item a Float, or an Int a double holds. */
  bool number(const PropValue &v)
  {
    if (v.type() != PropValue::Type::List) {
      return false;
    }
    numbers.clear();
    const bool all = v.listEach([this](size_t, const PropValue &item) {
      const std::optional<int64_t> n = item.tryInt();
      if (item.type() != PropValue::Type::Float && !(n && detail::exactInt(*n))) {
        return false;
      }
      numbers.append(n ? double(*n) : item.asFloat());
      return true;
    });
    if (!all) {
      numbers.clear();
    }
    return all;
  }
  bool channel(int i, const PropValue &v)
  {
    if (v.holdsPointer()) {
      return false; /* a kept field of the name, with its rows: unreadFields() */
    }
    if (known_ && plan_.current &&
        detail::takeValue(known_->channelDefs()[plan_.channelDef[i]],
                          v,
                          plan_.firstChannel[i],
                          o_.channels))
    {
      return true;
    }
    BlockEntry e;
    e.name = plan_.layout->def(i).apiName();
    e.value = plan_.current ? v : asEntryValue(plan_.layout->def(i), v);
    if (known_ && !plan_.current && detail::takeChannel(*known_, e, o_.channels)) {
      return true;
    }
    keep(std::move(e));
    return true;
  }
  /* In unread(): the last of a name replaces an earlier one, as a channel would take it. */
  void keep(BlockEntry &&e)
  {
    Vector<BlockEntry> &unread = o_.file_->unread;
    if (!unreadAt_) {
      unreadAt_ = std::make_unique<std::map<std::string, int>>(); /* MSVC's allocates */
    }
    const auto [at, fresh] =
        unreadAt_->try_emplace(std::string(e.name.c_str()), int(unread.size()));
    if (fresh) {
      unread.append(std::move(e));
    } else {
      unread[at->second] = std::move(e);
    }
  }

  Object &o_;
  const ObjectReadPlan &plan_;
  const TransformType *known_;
  std::unique_ptr<std::map<std::string, int>> unreadAt_;
};

/* Typed when the type is there with the channels it has, numbered otherwise; a pending
 * object through the layout its channels were read with. */
Status Object::write(BlockWriter &out) const
{
  ObjectLayouts &layouts = rt_->ext<ObjectLayouts>();
  const TransformType *type = rt_->ext<TransformRegistry>().find(type_);
  const FileData *file = fileOfType();
  const bool pending = file && file->pending;
  const ObjectReadPlan *plan = nullptr;
  if (type && !pending && channels.size() == type->channelCount()) {
    plan = layouts.typed(*type).get();
  }
  const bool named = plan != nullptr;

  const uint32_t version = named ? type->version() : file ? file->version : 0;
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

  using Form = ObjectWriteView::Form;
  const UnreadFields &kept = unreadFields();
  std::string typeName = typeName_.c_str();
  if (pending && file->stored && channels.size() == 0) {
    /* The name its record has: a reader without this build's aliases checks the two. */
    const std::optional<detail::ObjectRecordName> rec =
        detail::parseObjectRecord(file->stored->schema()->type().name());
    typeName = rec && !rec->numbered ? rec->type : typeName;
    const ObjectWriteView view(
        *this, *file->stored, Form::Stored, nullptr, unread(), version, locks, typeName);
    out.fields(*file->stored, view, kept);
    return Status();
  }
  /* A value a channel refused, in its place while the channel is as the read left it;
   * once the channel is set, the channel. */
  std::span<const BlockEntry> plain = unread();
  Vector<BlockEntry> rest;
  Vector<bool> inPlace;
  if (named && !plain.empty()) {
    inPlace.resize(plan->layout->size());
    const bool same = file->asRead.size() == channels.size();
    for (const BlockEntry &e : plain) {
      const int i = plan->layout->indexOf(e.name.c_str());
      const int k = i >= detail::kObjOwnFields ? plan->channelDef[i] : -1;
      bool kept = k < 0;
      if (k >= 0 && same) {
        const int32_t first = plan->firstChannel[i];
        kept = true;
        for (int32_t c = first; c < first + detail::channelsOf(type->channelDefs()[k].kind());
             c++)
        {
          kept = kept && std::bit_cast<uint64_t>(channels.get(c)) ==
                             std::bit_cast<uint64_t>(file->asRead.get(c));
        }
        inPlace[i] = kept;
      }
      if (kept) {
        rest.append(e);
      }
    }
    plain = std::span<const BlockEntry>(rest.data(), size_t(rest.size()));
  }
  Result<UnreadFields> both = plain.empty() ? Result<UnreadFields>(UnreadFields())
                                            : kept.withPlain(plain);
  CDCC_TRY(both.status());
  const UnreadFields &unread = plain.empty() ? kept : *both;
  if (named) {
    const ObjectWriteView view(*this,
                               *plan->layout,
                               Form::Typed,
                               plan,
                               {},
                               version,
                               locks,
                               typeName,
                               std::span<const bool>(inPlace.data(), size_t(inPlace.size())));
    out.fields(*plan->layout, view, unread);
    return Status();
  }
  const FieldLayout &numbered = *layouts.numbered();
  const ObjectWriteView view(
      *this, numbered, Form::Numbered, nullptr, {}, version, locks, typeName);
  out.fields(numbered, view, unread);
  return Status();
}

Status Object::readFrom(BlockReader &in)
{
  if (in.version() == 1 && !in.schema()) {
    return Status::error(StatusCode::Unsupported, kOldObject);
  }
  if (in.version() != kSchemaPayload) {
    return Status::error(StatusCode::InvalidArgument,
                         ("an object payload of version " + std::to_string(in.version()) +
                          (in.schema() ? ", with a schema" : "") + ": the file is damaged")
                             .c_str());
  }
  if (!in.schema()) {
    return Status::error(StatusCode::InvalidArgument,
                         "an object payload without a schema: the file is damaged");
  }
  Result<detail::ObjectReadPlanPtr> made = rt_->ext<ObjectLayouts>().planFor(in.schema(), in);
  CDCC_TRY(made.status());
  const ObjectReadPlan &plan = **made;
  TransformRegistry &types = rt_->ext<TransformRegistry>();
  const TransformType *known = nullptr;
  if (!plan.name.numbered) {
    known = plan.current ? plan.typeOf : types.find(std::string_view(plan.type));
    known = known && known->version() == plan.name.version ? known : nullptr;
  }
  if (known) {
    channels = known->defaults();
  }
  file_.make();
  ObjectReadView view(*this, plan, known);
  in.fields(*plan.layout, view, file_->fields);
  CDCC_TRY(in.finished());

  std::string type = plan.type;
  uint32_t version = plan.name.version;
  if (plan.name.numbered && view.type.empty()) {
    return Status::error(StatusCode::InvalidArgument,
                         "an object payload without a transform type: the file is damaged");
  }
  if (plan.name.numbered) {
    type = std::string(canonicalTypeName(*rt_, TypeNameKind::Transform, view.type));
    version = uint32_t(view.version);
    known = types.find(std::string_view(type));
    known = known && known->version() == version ? known : nullptr;
    if (known) {
      channels = known->defaults();
    }
  } else if ((view.typeSet &&
              canonicalTypeName(*rt_, TypeNameKind::Transform, view.type) != type) ||
             uint32_t(view.version) != version)
  {
    return Status::error(StatusCode::InvalidArgument,
                         ("an object payload whose fields disagree with its schema's name '" +
                          std::string(in.schema()->type().name()) + "'")
                             .c_str());
  }
  setTransformType(type);
  file_->type = typeName_;
  file_->version = version;
  file_->pending = view.numbers.size() == 0 && !known;
  file_->locks = string(view.locks.c_str());
  if (file_->pending && !plan.name.numbered) {
    file_->stored = plan.layout;
  }
  if (!file_->pending) {
    takeLocks(known);
  }
  if (view.numbers.size() > 0) {
    channels.resize(int32_t(view.numbers.size()));
    for (int32_t i = 0; i < int32_t(view.numbers.size()); i++) {
      channels.set(i, view.numbers[i]);
    }
  }
  if (known && view.numbers.size() == 0 && file_->unread.size() > 0) {
    file_->asRead = channels;
  }
  dropFileData(known && view.numbers.size() == 0);
  return Status();
}

Status Object::assign(BlockReader &in)
{
  Object read(rt_);
  CDCC_TRY(read.readFrom(in));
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

const UnreadFields &Object::unreadFields() const
{
  static const UnreadFields none;
  return file_ ? file_->fields : none;
}

/* If there is nothing in it. `versionKnown`: the type's own version is what would be
 * written. */
void Object::dropFileData(bool versionKnown)
{
  if (!file_->pending) {
    file_->stored.reset();
  }
  if (!file_->pending && file_->fields.empty() && file_->unread.size() == 0 &&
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
  if (file_->unread.size() > 0) {
    file_->asRead = channels;
  }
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
                      file_->fields.byteSize()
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
