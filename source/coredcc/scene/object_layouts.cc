#include "coredcc/scene/object_layouts.h"

#include "coredcc/lib/type_names.h"
#include "coredcc/scene/channel_io.h"
#include "coredcc/scene/object.h"

#include <algorithm>
#include <cstring>
#include <optional>

namespace coredcc {

using litestl::util::Vector;

namespace detail {

namespace {

constexpr const char *kOwnNames[kObjOwnFields] = {
    "transformType", "transformVersion", "flags", "locks", "parent", "data"};

/* The own fields' defs: what every layout starts with. */
Vector<PropertyDef> ownDefs()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::stringProp(kOwnNames[kObjTransformType]));
  d.append(PropertyDef::intProp(kOwnNames[kObjTransformVersion]));
  d.append(PropertyDef::intProp(kOwnNames[kObjFlags]));
  d.append(PropertyDef::stringProp(kOwnNames[kObjLocks]));
  d.append(PropertyDef::pointerProp(kOwnNames[kObjParent], StructId::of(kSceneObjectStruct))
               .access(PropAccess::Optional));
  d.append(PropertyDef::pointerProp(kOwnNames[kObjData], StructId::of(kObjectDataStruct))
               .access(PropAccess::Optional));
  return d;
}

} // namespace

/* The plan's roles for `layout`, whose own fields are named as ours. */
void assignRoles(ObjectReadPlan &p)
{
  const FieldLayout &l = *p.layout;
  for (int i = 0; i < l.size(); i++) {
    p.role.append(int8_t(objectFieldOf(l.def(i).apiName().c_str())));
  }
}

namespace {

bool digitsOnly(std::string_view s)
{
  return !s.empty() &&
         std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

/* What a waiting object's plan costs a load: its six defs and layout, as DefSets::setCost
 * measures one, with its margin, and its record name. */
uint64_t pendingCost(size_t nameBytes)
{
  return 2048 + uint64_t(kObjOwnFields) * (sizeof(PropertyDef) + 512) + 4 * uint64_t(nameBytes);
}

} // namespace

const char *objectFieldName(int field)
{
  return field >= 0 && field < kObjOwnFields ? kOwnNames[field] : nullptr;
}

int objectFieldOf(std::string_view name)
{
  for (int i = 0; i < kObjOwnFields; i++) {
    if (name == kOwnNames[i]) {
      return i;
    }
  }
  return -1;
}

std::optional<ObjectRecordName> parseObjectRecord(std::string_view name)
{
  const std::string_view base = kObjectRecord;
  if (name == base) {
    return ObjectRecordName{};
  }
  if (name.size() <= base.size() + 1 || name.substr(0, base.size()) != base ||
      name[base.size()] != ':')
  {
    return std::nullopt;
  }
  const std::string_view rest = name.substr(base.size() + 1);
  const size_t colon = rest.rfind(':');
  if (colon == std::string_view::npos || colon == 0) {
    return std::nullopt;
  }
  const std::string_view digits = rest.substr(colon + 1);
  if (!digitsOnly(digits) || digits.size() > 10 || (digits.size() > 1 && digits[0] == '0')) {
    return std::nullopt;
  }
  uint64_t v = 0;
  for (char c : digits) {
    v = v * 10 + uint64_t(c - '0');
  }
  if (v > uint64_t(INT32_MAX)) {
    return std::nullopt;
  }
  ObjectRecordName out;
  out.numbered = false;
  out.type = std::string(rest.substr(0, colon));
  out.version = uint32_t(v);
  return out;
}

std::string objectRecordName(std::string_view type, uint32_t version)
{
  return std::string(kObjectRecord) + ":" + std::string(type) + ":" + std::to_string(version);
}

} // namespace detail

/* ---- ObjectLayouts ---- */

ObjectLayouts::ObjectLayouts(Runtime *rt) : rt_(rt)
{
}

void ObjectLayouts::nameType(detail::ObjectReadPlan &plan)
{
  plan.typeName = litestl::util::string(plan.type.c_str());
  plan.typeId = TypeId::of(plan.type);
}

const detail::ObjectReadPlanPtr &ObjectLayouts::typed(const TransformType &type)
{
  using namespace detail;
  if (const ObjectReadPlanPtr *found = typed_.lookup_ptr(type.id().value)) {
    return *found;
  }
  Vector<PropertyDef> defs;
  for (const PropertyDef &def : type.channelDefs()) {
    defs.append(def);
  }
  for (PropertyDef &def : ownDefs()) {
    defs.append(std::move(def));
  }
  Result<FieldLayout> made = FieldLayout::make(
      *rt_, objectRecordName(type.name().c_str(), type.version()), std::move(defs));
  ObjectReadPlanPtr out;
  if (made.ok()) {
    auto plan = std::make_shared<ObjectReadPlan>();
    plan->name.numbered = false;
    plan->name.type = type.name().c_str();
    plan->name.version = type.version();
    plan->type = plan->name.type;
    nameType(*plan);
    plan->layout = std::make_shared<const FieldLayout>(std::move(made).value());
    plan->current = true;
    plan->typeOf = &type;
    assignRoles(*plan);
    int32_t first = 0;
    for (int k = 0; k < int(type.channelDefs().size()); k++) {
      plan->channelDef.append(k);
      plan->firstChannel.append(first);
      first += channelsOf(type.channelDefs()[k].kind());
    }
    for (int i = 0; i < kObjOwnFields; i++) {
      plan->channelDef.append(-1);
      plan->firstChannel.append(-1);
    }
    out = std::move(plan);
  }
  typed_.add(type.id().value, out);
  return *typed_.lookup_ptr(type.id().value);
}

const std::shared_ptr<const FieldLayout> &ObjectLayouts::numbered()
{
  if (!numbered_) {
    Vector<PropertyDef> defs = detail::ownDefs();
    defs.append(PropertyDef::listProp(detail::kObjChannels, PropertyDef::floatProp("channel")));
    Result<FieldLayout> made = FieldLayout::make(*rt_, detail::kObjectRecord, std::move(defs));
    CDCC_CHECK(made.ok(), "coredcc.Object: the numbered layout");
    auto plan = std::make_shared<detail::ObjectReadPlan>();
    plan->layout = std::make_shared<const FieldLayout>(std::move(made).value());
    detail::assignRoles(*plan);
    numbered_ = plan->layout;
    numberedPlan_ = std::move(plan);
  }
  return numbered_;
}

Result<detail::ObjectReadPlanPtr> ObjectLayouts::planFor(const SchemaPtr &schema,
                                                         BlockReader &in)
{
  using namespace detail;
  for (const Recent &r : recent_) {
    if (r.schema == schema.get() && !r.alive.expired()) {
      return r.plan;
    }
  }
  const auto remember = [&](const ObjectReadPlanPtr &plan) {
    Recent &r = recent_[nextRecent_];
    nextRecent_ = (nextRecent_ + 1) % kRecent;
    r.schema = schema.get();
    r.alive = schema;
    r.plan = plan;
    return plan;
  };
  const std::string_view recordName = schema->type().name();
  std::optional<ObjectRecordName> name = parseObjectRecord(recordName);
  if (!name) {
    return Status::error(StatusCode::InvalidArgument,
                         ("an object payload of the schema '" + std::string(recordName) +
                          "', which isn't a coredcc.Object layout this build knows")
                             .c_str());
  }
  if (name->numbered) {
    numbered();
    return remember(numberedPlan_);
  }
  const std::string type(canonicalTypeName(*rt_, TypeNameKind::Transform, name->type));
  const TransformType *known = rt_->ext<TransformRegistry>().find(std::string_view(type));
  if (known && known->version() == name->version) {
    if (const ObjectReadPlanPtr &current = typed(*known)) {
      return remember(current);
    }
  }
  return pending(recordName, std::move(*name), type, in);
}

Result<detail::ObjectReadPlanPtr> ObjectLayouts::pending(std::string_view recordName,
                                                         detail::ObjectRecordName name,
                                                         const std::string &type,
                                                         BlockReader &in)
{
  using namespace detail;
  const std::string key(recordName);
  /* A load is charged for each plan it uses once, whether or not another Library holds
   * the plan already: its limit doesn't depend on what else is open. */
  const uint64_t cost = pendingCost(recordName.size());
  const auto refused = [] {
    return Status::error(StatusCode::OutOfRange, "coredcc.Object: past the load's limit");
  };
  if (auto held = pending_.find(key); held != pending_.end()) {
    if (ObjectReadPlanPtr plan = held->second.lock()) {
      if (!in.chargeOnce(plan, cost)) {
        return refused();
      }
      return plan;
    }
  }
  if (!in.charge(cost)) {
    return refused();
  }
  Result<FieldLayout> made = FieldLayout::make(*rt_, recordName, ownDefs());
  if (!made.ok()) {
    return Status::error(made.status().code(),
                         ("an object payload whose record name this build can't hold: " +
                          std::string(made.status().message()))
                             .c_str());
  }
  auto plan = std::make_shared<ObjectReadPlan>();
  plan->name = std::move(name);
  plan->type = type;
  nameType(*plan);
  plan->layout = std::make_shared<const FieldLayout>(std::move(made).value());
  assignRoles(*plan);
  /* Entries whose plan has gone are swept once they are as many as when last swept. */
  if (pending_.size() >= sweepAt_) {
    std::erase_if(pending_, [](const auto &e) { return e.second.expired(); });
    sweepAt_ = std::max<size_t>(16, 2 * pending_.size());
  }
  pending_[key] = plan;
  static_cast<void>(in.chargeOnce(plan, 0)); /* charged above; the rest of the load isn't */
  return ObjectReadPlanPtr(std::move(plan));
}

int64_t ObjectLayouts::pendingPlans() const
{
  int64_t n = 0;
  for (const auto &e : pending_) {
    n += e.second.expired() ? 0 : 1;
  }
  return n;
}

} // namespace coredcc
