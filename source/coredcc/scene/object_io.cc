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
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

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
 * by the plan's first channels. Numbered: `channels`. Waiting: its own fields alone. */
class ObjectWriteView final : public FieldView {
public:
  enum class Form { Typed, Numbered, Waiting };

  ObjectWriteView(const Object &o,
                  const FieldLayout &layout,
                  Form form,
                  const ObjectReadPlan *plan,
                  uint32_t version,
                  const std::string &locks,
                  const std::string &type)
      : o_(o), layout_(layout), form_(form), plan_(plan), version_(version), locks_(locks),
        type_(type)
  {
    /* An own field named like a kept one is written present, after it, so that a reader
     * by name takes the object's value, its default too, not the kept field's. */
    const auto note = [this](const BlockEntry &e) {
      const char *n = e.name.c_str();
      const int f = detail::objectFieldOf(n);
      keptNames_ |= f >= 0 ? 1u << f : strcmp(n, detail::kObjChannels) == 0 ? kChannelsBit : 0u;
    };
    for (const BlockEntry &e : o.unreadFields()) {
      note(e);
    }
    for (const BlockEntry &e : o.unread()) {
      note(e);
    }
  }
  int count() const override
  {
    return layout_.size();
  }
  bool isSet(int i) const override
  {
    const int role = own(i);
    if (role >= 0 && (keptNames_ >> role) & 1) {
      return true;
    }
    switch (role) {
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
      return true;
    case Form::Numbered:
      return o_.channels.size() > 0 || (keptNames_ & kChannelsBit) != 0;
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

  static constexpr uint32_t kChannelsBit = 1u << detail::kObjOwnFields;
  const Object &o_;
  const FieldLayout &layout_;
  uint32_t keptNames_ = 0; /* bit by own field, and kChannelsBit: a kept field's name */
  Form form_;
  const ObjectReadPlan *plan_;
  uint32_t version_;
  const std::string &locks_;
  const std::string &type_;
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
  bool typeIsPlans = false; /* `transformType` is the plan's type: `type` left empty */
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
  /* A field another build left out is kept as left out: nothing of the file's schema is
   * lost, and a save that changes nothing gives the schema back. */
  bool keepsAbsent() const override
  {
    return true;
  }
  /* A payload of this build's layout keeps what it kept, a field named like an own field
   * or a channel too; another build's is read by name (lastOfName). */
  bool byPosition() const override
  {
    return true;
  }
  /* An own field, and a numbered `channels`, take the last field of their name: the
   * writer's own (written present when it keeps one of that name); earlier ones are kept. A
   * channel takes each in turn, and the last accepted stands. */
  bool lastOfName(int i) const override
  {
    return plan_.role[i] >= 0 || plan_.name.numbered;
  }
  bool set(int i, const PropValue &v) override
  {
    switch (plan_.role[i]) {
    case detail::kObjTransformType:
      typeSet = true;
      typeIsPlans = !plan_.name.numbered && std::string_view(v.asString().c_str()) == plan_.type;
      if (!typeIsPlans) {
        type = v.asString().c_str();
      }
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
      RefCell &cell = plan_.role[i] == detail::kObjParent ? o_.parent.cell() : o_.data.cell();
      if (v.isUndefined()) { /* present and null: written after a kept field of its name */
        cell.target = BlockId();
        return true;
      }
      if (!ref || ref->owner.kind != OwnerKey::Kind::Block) {
        return false;
      }
      cell.target = ref->owner.block;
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
  const UnreadFields &kept = unreadFields();
  const std::span<const BlockEntry> plain = unread();
  Result<UnreadFields> both = plain.empty() ? Result<UnreadFields>(UnreadFields())
                                            : kept.withPlain(plain);
  CDCC_TRY(both.status());
  const UnreadFields &unread = plain.empty() ? kept : *both;
  if (named) {
    const ObjectWriteView view(
        *this, *plan->layout, Form::Typed, plan, version, locks, typeName);
    out.fields(*plan->layout, view, unread);
    return Status();
  }
  const FieldLayout &numbered = *layouts.numbered();
  const ObjectWriteView view(*this, numbered, Form::Numbered, nullptr, version, locks, typeName);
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
  const TransformType *known = plan.current ? plan.typeOf : nullptr;
  if (known) {
    channels = known->defaults();
  }
  /* FileData only for an object that keeps something of the file. */
  UnreadFields kept;
  ObjectReadView view(*this, plan, known);
  in.fields(*plan.layout, view, kept);
  CDCC_TRY(in.finished());

  uint32_t version = plan.name.version;
  if (plan.name.numbered) {
    if (view.type.empty()) {
      return Status::error(StatusCode::InvalidArgument,
                           "an object payload without a transform type: the file is damaged");
    }
    const std::string type(canonicalTypeName(*rt_, TypeNameKind::Transform, view.type));
    version = uint32_t(view.version);
    known = rt_->ext<TransformRegistry>().find(std::string_view(type));
    known = known && known->version() == version ? known : nullptr;
    if (known) {
      channels = known->defaults();
    }
    setTransformType(type);
  } else if ((view.typeSet && !view.typeIsPlans &&
              canonicalTypeName(*rt_, TypeNameKind::Transform, view.type) != plan.type) ||
             uint32_t(view.version) != version)
  {
    return Status::error(StatusCode::InvalidArgument,
                         ("an object payload whose fields disagree with its schema's name '" +
                          std::string(in.schema()->type().name()) + "'")
                             .c_str());
  } else {
    if (plan.typeId != type_) {
      locks_ = 0;
    }
    typeName_ = plan.typeName;
    type_ = plan.typeId;
    if (!plan.registered) { /* for setTransformTypeId, as setTransformType does */
      rt_->registerId<IdDomain::Type>(plan.type).status().ignore();
      plan.registered = true;
    }
  }
  /* The object's copies of its type's name: its own, and its file data's. */
  if (!in.charge(2 * uint64_t(typeName_.size()))) {
    return Status::error(StatusCode::OutOfRange, "coredcc.Object: past the load's limit");
  }
  const bool pending = plan.name.numbered ? view.numbers.size() == 0 && !known : !plan.current;
  const bool versionKnown = known && view.numbers.size() == 0;
  if (view.numbers.size() > 0) {
    channels.resize(int32_t(view.numbers.size()));
    for (int32_t i = 0; i < int32_t(view.numbers.size()); i++) {
      channels.set(i, view.numbers[i]);
    }
  }
  if (!pending && kept.empty() && view.locks.empty() && (versionKnown || version == 0)) {
    file_.reset(); /* what dropFileData would leave */
    locks_ = 0;
    return Status();
  }
  file_.make();
  file_->fields = std::move(kept);
  file_->type = typeName_;
  file_->version = version;
  file_->pending = pending;
  file_->locks = string(view.locks.c_str());
  if (pending && !plan.name.numbered) {
    file_->plan = *made;
  }
  if (!pending) {
    takeLocks(known);
  }
  dropFileData(versionKnown);
  return Status();
}

Status Object::assign(BlockReader &in)
{
  Object read(rt_);
  CDCC_TRY(read.readFrom(in));
  /* All of it, file data too: every write holds the kept fields, whatever the type, so a
   * payload without them is of a state that had none (master kept the old file data, which
   * a snapshot taken under another type didn't hold). */
  type_ = read.type_;
  typeName_ = std::move(read.typeName_);
  locks_ = read.locks_;
  flags = read.flags;
  parent = std::move(read.parent);
  data = std::move(read.data);
  channels = std::move(read.channels);
  file_ = std::move(read.file_);
  return Status();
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
  return resolveFile(false);
}

namespace {

/* A kept field the record left out (kKeptFieldTag's absent form): it carries no value. */
bool isAbsent(const BlockEntry &e)
{
  return e.unknownTag == kKeptFieldTag && e.value.type() == PropValue::Type::Bool &&
         !e.value.asBool();
}

/* takeChannel for a value a kept field gave: a Quat's four numbers come as a Vec4, as a
 * fixed array of four is stored. False for a kept field whole (no value to give). */
bool offerChannel(const TransformType &type, const BlockEntry &e, ChannelBlock &out)
{
  if (e.unknownTag != 0 || e.refs.size() > 0) {
    return false;
  }
  int32_t first = 0;
  const int k = channelOf(type, e.name.c_str(), first);
  if (k < 0) {
    return false;
  }
  const PropertyDef &def = type.channelDefs()[k];
  if (def.kind() == PropKind::Quat && e.value.type() == PropValue::Type::Vec4) {
    const double q[4] = {
        e.value.component(0), e.value.component(1), e.value.component(2), e.value.component(3)};
    return detail::takeValue(def, PropValue::ofComponents(PropValue::Type::Quat, q), first, out);
  }
  return detail::takeValue(def, e.value, first, out);
}

bool sameKept(const BlockEntry &a, const BlockEntry &b)
{
  if (a.raw.size() != b.raw.size() || a.refs.size() != b.refs.size()) {
    return false;
  }
  for (int k = 0; k < int(a.raw.size()); k++) {
    if (a.raw[k] != b.raw[k]) {
      return false;
    }
  }
  for (int k = 0; k < int(a.refs.size()); k++) {
    if (a.refs[k].kind != b.refs[k].kind || !(a.refs[k].target == b.refs[k].target)) {
      return false;
    }
  }
  return true;
}

} // namespace

/* Master's rule, on the fields kept while the object waited. At the type's version each
 * plain field is offered to the channel of its name, which consumes those it accepts (the
 * last stands). From another version every field goes to the upgrade (ChannelEntries) as
 * master offered it: a plain one as its value, any other whole (its value None); then the
 * channels consume what they accept. A field the upgrade left as it was stays kept whole,
 * definition and type intact; one it added or rewrote is unread(), written plain. A field
 * the record left out that is named like a channel is consumed: it has no value. */
bool Object::resolveFile(bool keepRefs)
{
  if (!fileOfType() || !file_->pending || file_->upgradeFailed) {
    return false;
  }
  const TransformType *type = rt_->ext<TransformRegistry>().find(type_);
  if (!type) {
    return false;
  }
  UnreadFields &fields = file_->fields;
  ChannelBlock read = type->defaults();
  Vector<int> used; /* consumed or removed, ascending */
  Vector<BlockEntry> rest;
  std::vector<std::pair<int, std::string>> renames;
  bool changed = false;
  int32_t first = 0;
  if (file_->version == type->version()) {
    for (int j = 0; j < fields.size(); j++) {
      const BlockEntry &f = fields[j];
      bool take = isAbsent(f) && channelOf(*type, f.name.c_str(), first) >= 0;
      if (!take && !isAbsent(f)) {
        if (std::optional<PropValue> v = plainKeptValue(f)) {
          BlockEntry e;
          e.name = f.name;
          e.value = std::move(*v);
          take = offerChannel(*type, e, read);
        }
      }
      if (take) {
        used.append(j);
      }
    }
  } else {
    Vector<BlockEntry> entries;
    for (int j = 0; j < fields.size(); j++) {
      const BlockEntry &f = fields[j];
      if (isAbsent(f)) {
        continue;
      }
      std::optional<PropValue> v = plainKeptValue(f);
      if (v) {
        BlockEntry e;
        e.name = f.name;
        e.value = std::move(*v);
        entries.append(std::move(e));
      } else {
        entries.append(f);
      }
    }
    if (!upgrade(*type, entries)) {
      return false;
    }
    /* Each original stays whole if an untaken entry is it as it was: first under its own
     * name, then under another (a rename, which keeps its type, bytes and references). */
    Vector<int> stays; /* per original: -1, or the entry that keeps it */
    stays.resize(fields.size());
    for (int j = 0; j < fields.size(); j++) {
      stays[j] = -1;
    }
    Vector<bool> left; /* per entry: untaken, and not yet matched */
    left.resize(entries.size());
    for (int k = 0; k < int(entries.size()); k++) {
      left[k] = !offerChannel(*type, entries[k], read);
    }
    const auto same = [&](const BlockEntry &e, int j) {
      return e.unknownTag == kKeptFieldTag
                 ? sameKept(e, fields[j])
                 : e.unknownTag == 0 && e.refs.size() == 0 && plainKeptValue(fields[j]) == e.value;
    };
    for (const bool renamed : {false, true}) {
      for (int k = 0; k < int(entries.size()); k++) {
        for (int j = 0; left[k] && j < fields.size(); j++) {
          if (stays[j] < 0 && !isAbsent(fields[j]) &&
              (entries[k].name == fields[j].name) != renamed && same(entries[k], j))
          {
            stays[j] = k;
            left[k] = false;
          }
        }
      }
    }
    for (int k = 0; k < int(entries.size()); k++) {
      if (left[k] && entries[k].unknownTag == 0 && entries[k].refs.size() == 0) {
        rest.append(std::move(entries[k])); /* added or rewritten: a plain value */
      }
    }
    for (int j = 0; j < fields.size(); j++) {
      const bool absentChannel =
          isAbsent(fields[j]) && channelOf(*type, fields[j].name.c_str(), first) >= 0;
      if (absentChannel || (stays[j] < 0 && !isAbsent(fields[j]))) {
        used.append(j);
        changed = changed || fields[j].refs.size() > 0;
      } else if (stays[j] >= 0 && !(entries[stays[j]].name == fields[j].name)) {
        renames.emplace_back(j, std::string(entries[stays[j]].name.c_str()));
      }
    }
  }
  if (changed && keepRefs) {
    return false;
  }
  for (const auto &[j, name] : renames) {
    /* A name no field can have (the upgrade's own error) leaves it under the old one. */
    fields.rename(j, *rt_, name).ignore();
  }
  fields.remove(std::span<const int>(used.data(), size_t(used.size())));
  channels = std::move(read);
  file_->unread.clear();
  file_->unread.reserve_exact(size_t(rest.size()));
  for (BlockEntry &e : rest) {
    file_->unread.append(std::move(e));
  }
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
