#include "coredcc/scene/object_layouts.h"

#include "coredcc/lib/read_fields.h"
#include "coredcc/lib/type_names.h"
#include "coredcc/props/def_data.h"
#include "coredcc/scene/channel_io.h"
#include "coredcc/scene/object.h"

#include <algorithm>
#include <cstring>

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

/* Whether a stored def of own field `f` is of the kind this build writes. */
bool ownKind(int f, const PropertyDef &def)
{
  switch (f) {
  case kObjTransformType:
  case kObjLocks:
    return def.kind() == PropKind::String;
  case kObjTransformVersion:
  case kObjFlags:
    return def.kind() == PropKind::Int;
  default:
    return def.kind() == PropKind::Pointer;
  }
}

/* The plan's roles for `layout`, whose own fields are named as ours. */
void assignRoles(ObjectReadPlan &p)
{
  const FieldLayout &l = *p.layout;
  for (int i = 0; i < l.size(); i++) {
    p.role.append(int8_t(objectFieldOf(l.def(i).apiName().c_str())));
  }
}

bool digitsOnly(std::string_view s)
{
  return !s.empty() &&
         std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

/* A stored layout's cost to a load: its defs, its schema made again, the plan. Measured
 * like DefSets::setCost, with its margin. */
uint64_t planCost(int fields, uint64_t schemaBytes)
{
  return 2048 + uint64_t(fields) * (sizeof(PropertyDef) + 512) + 4 * schemaBytes;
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

std::shared_ptr<const FieldLayout> ObjectLayouts::typed(const TransformType &type)
{
  if (const Typed *t = typed_.lookup_ptr(type.id().value)) {
    return t->layout;
  }
  Vector<PropertyDef> defs = detail::ownDefs();
  for (const PropertyDef &def : type.channelDefs()) {
    defs.append(def);
  }
  Result<FieldLayout> made = FieldLayout::make(
      *rt_, detail::objectRecordName(type.name().c_str(), type.version()), std::move(defs));
  Typed t;
  if (made.ok()) {
    t.layout = std::make_shared<const FieldLayout>(std::move(made).value());
  }
  typed_.add(type.id().value, t);
  return t.layout;
}

const std::shared_ptr<const FieldLayout> &ObjectLayouts::numbered()
{
  if (!numbered_) {
    Vector<PropertyDef> defs = detail::ownDefs();
    defs.append(PropertyDef::listProp(detail::kObjChannels, PropertyDef::floatProp("channel")));
    Result<FieldLayout> made = FieldLayout::make(*rt_, detail::kObjectRecord, std::move(defs));
    CDCC_CHECK(made.ok(), "coredcc.Object: the numbered layout");
    numbered_ = std::make_shared<const FieldLayout>(std::move(made).value());
  }
  return numbered_;
}

Result<detail::ObjectReadPlanPtr> ObjectLayouts::planFor(const SchemaPtr &schema,
                                                         BlockReader &in)
{
  if (Entry *e = plans_.lookup_ptr(schema.get()); e && !e->schema.expired()) {
    return e->plan;
  }
  Result<detail::ObjectReadPlanPtr> made = makePlan(schema, in);
  if (!made.ok()) {
    return made;
  }
  plans_.add_overwrite(schema.get(), Entry{schema, *made});
  if (int(plans_.size()) >= sweepAt_) {
    sweep();
  }
  return made;
}

void ObjectLayouts::sweep()
{
  Vector<const void *> gone;
  for (const void *const &key : plans_.keys()) {
    if (plans_.lookup_ptr(key)->schema.expired()) {
      gone.append(key);
    }
  }
  for (const void *key : gone) {
    plans_.remove(key);
  }
  sweepAt_ = std::max(64, 2 * int(plans_.size()));
}

Result<detail::ObjectReadPlanPtr> ObjectLayouts::makePlan(const SchemaPtr &schema,
                                                          BlockReader &in)
{
  using namespace detail;
  const std::string_view recordName = schema->type().name();
  std::optional<ObjectRecordName> name = parseObjectRecord(recordName);
  if (!name) {
    return Status::error(StatusCode::InvalidArgument,
                         ("an object payload of the schema '" + std::string(recordName) +
                          "', which isn't a coredcc.Object layout this build knows")
                             .c_str());
  }
  auto plan = std::make_shared<ObjectReadPlan>();
  plan->name = *name;
  if (name->numbered) {
    plan->layout = numbered();
    assignRoles(*plan);
    return ObjectReadPlanPtr(std::move(plan));
  }
  plan->type = std::string(canonicalTypeName(*rt_, TypeNameKind::Transform, name->type));
  const TransformType *type = rt_->ext<TransformRegistry>().find(std::string_view(plan->type));
  if (type && type->version() == name->version) {
    std::shared_ptr<const FieldLayout> current = typed(*type);
    if (current && sameSchema(current->schema(), schema)) {
      plan->layout = std::move(current);
      plan->current = true;
      assignRoles(*plan);
      int32_t first = 0;
      for (int i = 0; i < kObjOwnFields; i++) {
        plan->channelDef.append(-1);
        plan->firstChannel.append(-1);
      }
      for (int k = 0; k < int(type->channelDefs().size()); k++) {
        plan->channelDef.append(k);
        plan->firstChannel.append(first);
        first += channelsOf(type->channelDefs()[k].kind());
      }
      return ObjectReadPlanPtr(std::move(plan));
    }
  }
  /* A stored layout: what the file's own defs say. */
  const litestl::io::RecordType &rt = schema->type();
  uint64_t metaBytes = 0;
  for (int i = 0; i < rt.fieldCount(); i++) {
    metaBytes += uint64_t(rt.field(i).meta().size());
  }
  if (!in.charge(planCost(rt.fieldCount(), uint64_t(schema->bytes().size())) + 2 * metaBytes)) {
    return Status::error(StatusCode::OutOfRange, "coredcc.Object: past the load's limit");
  }
  auto names = std::make_shared<NameTable>();
  const Vector<FieldDefInfo> infos = fieldDefs(*rt_, *schema, names.get());
  Vector<int> picked;
  for (int i = 0; i < int(infos.size()); i++) {
    const FieldDefInfo &f = infos[i];
    if (!f.def || f.isLaterType || f.isNamedEntry) {
      continue;
    }
    const int own = objectFieldOf(f.name.c_str());
    if (own >= 0 ? !ownKind(own, *f.def) : f.def->holdsPointer()) {
      continue;
    }
    bool later = false;
    for (int k = i + 1; k < int(infos.size()) && !later; k++) {
      later = infos[k].name == f.name;
    }
    if (!later) {
      picked.append(i);
    }
  }
  Vector<PropertyDef> defs;
  Vector<PropValue> data;
  for (int i : picked) {
    defs.append(*infos[i].def);
    PropValue d;
    if (infos[i].ignored) {
      Result<PropValue> v = defValueFromBytes(rt.field(i).meta(), *rt_, names.get());
      if (!v.ok()) {
        return v.status();
      }
      d = std::move(v).value();
    }
    data.append(std::move(d));
  }
  Result<FieldLayout> made = FieldLayout::make(*rt_,
                                               recordName,
                                               std::move(defs),
                                               {data.data(), size_t(data.size())},
                                               names->bytes() > 0 ? names.get() : nullptr);
  if (!made.ok()) {
    return Status::error(made.status().code(),
                         ("an object payload whose fields this build can't hold: " +
                          std::string(made.status().message()))
                             .c_str());
  }
  plan->layout = std::make_shared<const FieldLayout>(std::move(made).value());
  assignRoles(*plan);
  return ObjectReadPlanPtr(std::move(plan));
}

} // namespace coredcc
