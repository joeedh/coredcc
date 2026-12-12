/* Objects in files: fields of a schema, a layout per transform type and version
 * (scene/object_layouts.h, docs/schemas.md "Objects: a layout per transform type"). */
#include "coredcc/scene/channel_entries.h"
#include "coredcc/scene/channel_io.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/object_layouts.h"
#include "coredcc/scene/payload_fields.h"

#include "coredcc/lib/read_fields.h"
#include "coredcc/lib/type_names.h"

#include <algorithm>
#include <bit>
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

/* What an object writes: the fields of the layout it is written with. Typed: its channels
 * by the plan's first channels, but those whose refused value stands in their place.
 * Numbered: `channels`. Waiting: its own fields alone. */
class ObjectWriteView final : public FieldView {
public:
  enum class Form { Typed, Numbered, Waiting };

  ObjectWriteView(const Object &o,
                  const FieldLayout &layout,
                  Form form,
                  const ObjectReadPlan *plan,
                  uint32_t version,
                  const std::string &locks,
                  const std::string &type,
                  std::span<const bool> inPlace = {})
      : o_(o), layout_(layout), form_(form), plan_(plan), version_(version), locks_(locks),
        type_(type), inPlace_(inPlace)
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
    case Form::Waiting:
      break;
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
    case Form::Waiting:
      break;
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

  const Object &o_;
  const FieldLayout &layout_;
  Form form_;
  const ObjectReadPlan *plan_;
  uint32_t version_;
  const std::string &locks_;
  const std::string &type_;
  std::span<const bool> inPlace_; /* Typed: channels whose refused value is written */
};

/* The channel def of `type` called `name`, and its first channel; -1 for none. Linear in
 * the type's channels, which the type bounds. */
int channelOf(const TransformType &type, std::string_view name, int32_t &first)
{
  first = 0;
  const auto &defs = type.channelDefs();
  for (int k = 0; k < int(defs.size()); k++) {
    if (name == defs[k].apiName().c_str()) {
      return k;
    }
    first += detail::channelsOf(defs[k].kind());
  }
  return -1;
}

/* Whether channels [first, first + n) of `now` are those of `type`'s defaults, bit for bit. */
bool atDefault(const TransformType &type, const ChannelBlock &now, int32_t first, int32_t n)
{
  const ChannelBlock &d = type.defaults();
  for (int32_t c = first; c < first + n; c++) {
    if (std::bit_cast<uint64_t>(now.get(c)) != std::bit_cast<uint64_t>(d.get(c))) {
      return false;
    }
  }
  return true;
}

} // namespace

/* What a payload's fields set in an object. Own fields are coerced by their defs; channel
 * values come as stored (takesStored), and `known`'s rule (takeValue) decides which it
 * takes. What it doesn't take, lib keeps whole in unreadFields(). */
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
  /* Per field of the layout: a value was taken. Bits, so a read allocates nothing. */
  uint64_t takenLow = 0;
  Vector<bool> takenHigh;
  bool wasTaken(int i) const
  {
    return i < 64 ? (takenLow >> i) & 1 : i - 64 < int(takenHigh.size()) && takenHigh[i - 64];
  }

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
  /* A field another build left out is kept as left out: nothing of the file's schema is
   * lost, and a save that changes nothing gives the schema back. */
  bool keepsAbsent() const override
  {
    return true;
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
    if (v.holdsPointer() || !known_ || !plan_.current ||
        !detail::takeValue(
            known_->channelDefs()[plan_.channelDef[i]], v, plan_.firstChannel[i], o_.channels))
    {
      return false;
    }
    if (i < 64) {
      takenLow |= uint64_t(1) << i;
    } else {
      while (int(takenHigh.size()) <= i - 64) {
        takenHigh.append(false);
      }
      takenHigh[i - 64] = true;
    }
    return true;
  }

  Object &o_;
  const ObjectReadPlan &plan_;
  const TransformType *known_;
};

/* Typed when the type is there with the channels it has, numbered otherwise; a waiting
 * object through the plan it was read with. */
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
  std::string typeName = typeName_.c_str();
  if (pending && file->plan && channels.size() == 0) {
    /* The name its record has: a reader without this build's aliases checks the two. */
    typeName = file->plan->name.type;
    const ObjectWriteView view(
        *this, *file->plan->layout, Form::Waiting, file->plan.get(), version, locks, typeName);
    out.fields(*file->plan->layout, view, file->fields);
    return Status();
  }
  Vector<bool> inPlace;
  if (file_ && file_->refused.size() > 0) {
    dropRefused(named && file ? type : nullptr, channels, plan, &inPlace);
  }
  const UnreadFields &kept = unreadFields();
  const std::span<const BlockEntry> plain = unread();
  Result<UnreadFields> both = plain.empty() ? Result<UnreadFields>(UnreadFields())
                                            : kept.withPlain(plain);
  CDCC_TRY(both.status());
  const UnreadFields &unread = plain.empty() ? kept : *both;
  if (named) {
    const ObjectWriteView view(*this,
                               *plan->layout,
                               Form::Typed,
                               plan,
                               version,
                               locks,
                               typeName,
                               std::span<const bool>(inPlace.data(), size_t(inPlace.size())));
    out.fields(*plan->layout, view, unread);
    return Status();
  }
  const FieldLayout &numbered = *layouts.numbered();
  const ObjectWriteView view(*this, numbered, Form::Numbered, nullptr, version, locks, typeName);
  out.fields(numbered, view, unread);
  return Status();
}

/* FileData is the object's own, also when it is const: dropping a refused value is what
 * any later write would do, and a snapshot written before has it. */
void Object::dropRefused(const TransformType *type,
                         const ChannelBlock &now,
                         const ObjectReadPlan *layout,
                         Vector<bool> *inPlace) const
{
  FileData &f = *file_.get();
  if (inPlace && layout) {
    inPlace->resize(layout->layout->size());
  }
  Vector<int> drop;
  Vector<int32_t> stay;
  for (int32_t j : f.refused) {
    int32_t first = 0;
    const int k = type ? channelOf(*type, f.fields[j].name.c_str(), first) : -1;
    const bool keep =
        k >= 0 && atDefault(*type, now, first, detail::channelsOf(type->channelDefs()[k].kind()));
    if (!keep) {
      drop.append(j);
      continue;
    }
    if (inPlace && layout) {
      (*inPlace)[layout->layout->indexOf(f.fields[j].name.c_str())] = true;
    }
    stay.append(j - int32_t(drop.size()));
  }
  if (drop.size() > 0) {
    f.fields.remove(std::span<const int>(drop.data(), size_t(drop.size())));
    f.refused = std::move(stay);
  }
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
  const TransformType *known = plan.current ? plan.typeOf : nullptr;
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
  file_->pending = plan.name.numbered ? view.numbers.size() == 0 && !known : !plan.current;
  file_->locks = string(view.locks.c_str());
  if (file_->pending && !plan.name.numbered) {
    file_->plan = *made;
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
  if (plan.current) {
    /* Kept fields of a channel's name that gave it nothing: refused values. */
    const UnreadFields &f = file_->fields;
    for (int32_t j = 0; j < f.size(); j++) {
      const int i = plan.layout->indexOf(f[j].name.c_str());
      if (i >= 0 && plan.role[i] < 0 && !view.wasTaken(i)) {
        file_->refused.append(j);
      }
    }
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
  const FileData *f = fileOfType();
  return f ? f->fields : none;
}

/* If there is nothing in it. `versionKnown`: the type's own version is what would be
 * written. */
void Object::dropFileData(bool versionKnown)
{
  if (!file_->pending) {
    file_->plan.reset();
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

bool Object::resolve()
{
  resolveFile();
  return false;
}

/* The waiting fields offered to the type's channels: each of a plain type
 * (plainKeptValue) and without references. At the type's version those a channel takes go,
 * and the rest stay as they came. From an older version all such fields go through the
 * upgrade as values, and what no channel then takes is unread(). */
void Object::resolveFile()
{
  if (!fileOfType() || !file_->pending || file_->upgradeFailed) {
    return;
  }
  const TransformType *type = rt_->ext<TransformRegistry>().find(type_);
  if (!type) {
    return;
  }
  UnreadFields &fields = file_->fields;
  Vector<int> used;
  if (file_->version == type->version()) {
    ChannelBlock read = type->defaults();
    Vector<bool> given;
    given.resize(int(type->channelDefs().size()));
    for (int j = 0; j < fields.size(); j++) {
      int32_t first = 0;
      const int k = channelOf(*type, fields[j].name.c_str(), first);
      std::optional<PropValue> v = k >= 0 ? plainKeptValue(fields[j]) : std::nullopt;
      const PropertyDef *def = k >= 0 ? &type->channelDefs()[k] : nullptr;
      if (v && def->kind() == PropKind::Quat && v->type() == PropValue::Type::Vec4) {
        const double q[4] = {v->component(0), v->component(1), v->component(2), v->component(3)};
        v = PropValue::ofComponents(PropValue::Type::Quat, q); /* as a read gives it */
      }
      if (v && detail::takeValue(*def, *v, first, read)) {
        used.append(j);
        given[k] = true;
      }
    }
    fields.remove(std::span<const int>(used.data(), size_t(used.size())));
    channels = std::move(read);
    for (int32_t j = 0; j < fields.size(); j++) {
      int32_t first = 0;
      const int k = channelOf(*type, fields[j].name.c_str(), first);
      if (k >= 0 && !given[k]) {
        file_->refused.append(j);
      }
    }
  } else {
    Vector<BlockEntry> entries;
    for (int j = 0; j < fields.size(); j++) {
      if (std::optional<PropValue> v = plainKeptValue(fields[j])) {
        BlockEntry e;
        e.name = fields[j].name;
        e.value = std::move(*v);
        entries.append(std::move(e));
        used.append(j);
      }
    }
    if (!upgrade(*type, entries)) {
      return;
    }
    channels = detail::takeChannels(*type, entries);
    fields.remove(std::span<const int>(used.data(), size_t(used.size())));
    file_->unread.clear();
    file_->unread.reserve_exact(size_t(entries.size()));
    for (BlockEntry &e : entries) {
      file_->unread.append(std::move(e));
    }
  }
  file_->pending = false;
  takeLocks(type);
  dropFileData(true);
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
                      file_->fields.byteSize() +
                      uint64_t(file_->refused.size()) * sizeof(int32_t)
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
