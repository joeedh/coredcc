/* Custom properties: the attachment, its provider, the one change of definitions
 * (install), and the C++ calls. */
#include "coredcc/scene/custom/internal.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/base/kit.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/registry.h"
#include "coredcc/props/pointer_walk.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <string>

namespace coredcc::custom {

namespace lbt = litestl::binding::types;

namespace {

const TypeId kType = TypeId::of(kCustomPropertiesType);

std::string_view nameOf(const PropertyDef &def)
{
  return std::string_view(def.apiName().c_str(), size_t(def.apiName().size()));
}

/* The payload is io.cc's. A provider belongs to one Runtime, whose sets it reads into. */
struct Provider {
  Runtime *rt = nullptr;

  void destroy(void *data)
  {
    litestl::alloc::Delete(static_cast<Data *>(data));
  }
  /* A duplicate keeps the properties: the same set, the values and the unread fields. */
  void *copy(const Datablock &, const void *data, const Datablock &)
  {
    return static_cast<const Data *>(data)->clone();
  }
  Status serialize(const Datablock &, const void *data, BlockWriter &out) const
  {
    return writeData(*rt, *static_cast<const Data *>(data), out);
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Result<Data *> made = readData(*rt, in);
    if (!made.ok()) {
      return made.status();
    }
    in.setData(*made);
    return Status();
  }
  /* In place: the data object stays, and on an error nothing changes. */
  Status assign(const Datablock &, void *data, BlockReader &in)
  {
    Result<Data *> made = readData(*rt, in);
    if (!made.ok()) {
      return made.status();
    }
    Data &d = *static_cast<Data *>(data);
    d.defs = std::move((*made)->defs);
    d.slots = std::move((*made)->slots);
    d.unread = std::move((*made)->unread);
    d.cells = std::move((*made)->cells);
    d.forgetLiveViews();
    litestl::alloc::Delete(*made);
    return Status();
  }
  /* The cells of the properties' pointers, and the rows of unread fields. */
  void forEachRef(const Datablock &, const void *data, RefVisitor &v) const
  {
    Data &d = *static_cast<Data *>(const_cast<void *>(data));
    for (int i = 0; d.cells && i < int(d.cells->size()); i++) {
      if (RefCells *c = (*d.cells)[size_t(i)].get()) {
        c->forEachRef(v);
      }
    }
    if (!d.unread) {
      return;
    }
    d.unread->forEachCell([&](RefCell &c) { v.visit(c); });
  }
  static lbt::Struct<Provider> *defineBindings()
  {
    static lbt::Struct<Provider> *st = nullptr;
    if (!st) {
      litestl::alloc::PermanentGuard guard;
      st = new lbt::Struct<Provider>("coredcc::CustomPropertiesProvider", sizeof(Provider));
      BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
      BIND_STRUCT_METHOD(st, copy, MARGS("from", "data", "to"));
      BIND_STRUCT_METHOD(st, serialize, MARGS("block", "data", "out"));
      BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
      BIND_STRUCT_METHOD(st, assign, MARGS("block", "data", "in"));
      BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "data", "visitor"));
    }
    return st;
  }
};

Status unreadError(const char *who)
{
  return Status::error(StatusCode::FailedPrecondition,
                       (std::string(who) +
                        ": the block's custom properties can't be read (written by a newer "
                        "coredcc, or damaged), and are kept as they are")
                           .c_str());
}

/* Whether `st` (or a parent) has the member addCustomProperties adds. */
bool hasCustomMember(const ApiRegistry &api, StructId st)
{
  const ApiMember *m = api.findMember(st, kCustomMember);
  return m && m->kind() == MemberKind::Collection &&
         m->collection().itemStruct == StructId::of(kCustomPropertyStruct);
}

int slotIndex(const Data &data, std::string_view name)
{
  return data.defs ? data.defs->indexOf(name) : -1;
}

} // namespace

Status checkUnreadName(const Library &lib, BlockHandle block, std::string_view name, const char *who)
{
  const Data *d = dataOf(lib, block);
  if (!d || !d->hasUnread()) {
    return Status();
  }
  for (const BlockEntry &e : *d->unread) {
    if (name == e.name.c_str()) {
      return Status::error(StatusCode::AlreadyExists,
                           (std::string(who) + ": '" + std::string(name) +
                            "' is the name of a property a newer build wrote, which this build "
                            "keeps unread: a property of that name would take its place")
                               .c_str());
    }
  }
  return Status();
}
Slot *Data::find(std::string_view name)
{
  const int i = slotIndex(*this, name);
  return i < 0 ? nullptr : &slots[i];
}

SlotCells copyCells(const SlotCells &cells)
{
  return cells ? std::make_unique<RefCells>(*cells) : nullptr;
}

SlotCells newCells(const PropertyDef &def)
{
  const std::optional<Kind> kind = kindOf(def);
  if (!kind || !holdsPointers(*kind)) {
    return nullptr;
  }
  SlotCells c = std::make_unique<RefCells>();
  if (*kind == Kind::Pointer) {
    c->single(kCellKind);
  }
  return c;
}

namespace {

/* A single pointer's one cell: the truth for whether it is set, and to what. */
const RefCell *singleCell(const RefCells *c, const Slot &s)
{
  return c && s.def->kind() == PropKind::Pointer && c->size() == 1 ? &c->cells()[0] : nullptr;
}

} // namespace

bool Data::isSet(const Slot &s) const
{
  if (s.def->kind() == PropKind::Pointer) {
    const RefCell *c = singleCell(cellsOf(s), s);
    return c && !c->isNull();
  }
  return !s.value.isUndefined();
}

RefCells *Data::cellsOf(const Slot &s) const
{
  if (!cells) {
    return nullptr;
  }
  const size_t i = size_t(&s - slots.data());
  return i < cells->size() ? (*cells)[i].get() : nullptr;
}

void Data::makeCells()
{
  forgetLiveViews();
  cells.reset();
  for (int i = 0; i < int(slots.size()); i++) {
    if (SlotCells c = newCells(*slots[i].def)) {
      if (!cells) {
        cells = std::make_unique<std::vector<SlotCells>>(size_t(slots.size()));
      }
      (*cells)[size_t(i)] = std::move(c);
    }
  }
}

void Data::put(Slot &s, const PropValue &v)
{
  forgetLiveViews();
  RefCells *c = cellsOf(s);
  if (s.def->kind() == PropKind::Pointer) {
    /* The cell alone: `value` stays Undefined. */
    if (singleCell(c, s)) {
      const StableRef *r = v.tryPointer();
      c->cells()[0].target =
          r && r->owner.kind == OwnerKey::Kind::Block ? r->owner.block : BlockId();
    }
    return;
  }
  s.value = v;
  if (c) {
    c->assign(v, kCellKind);
  }
}

PropValue Data::stored(const Slot &s) const
{
  const RefCells *c = cellsOf(s);
  if (s.def->kind() == PropKind::Pointer) {
    const RefCell *one = singleCell(c, s);
    if (!one || one->isNull()) {
      return PropValue();
    }
    StableRef r;
    r.owner = OwnerKey::ofBlock(one->target);
    r.type = pointerTarget(*s.def);
    return PropValue::ofPointer(std::move(r));
  }
  return c && !s.value.isUndefined() ? c->value(s.value) : s.value;
}

namespace {

/* Whether the block `id` names is a `target`: its type's data struct inherits from it. */
bool blockIsA(const Library &lib, const BlockId &id, StructId target)
{
  const Datablock *b = lib.get(lib.find(id));
  const BlockTypeRegistry::Entry *e =
      b ? lib.runtime().ext<BlockTypeRegistry>().find(b->type()) : nullptr;
  return e && lib.runtime().ext<ApiRegistry>().isA(e->info.dataStruct, target);
}

} // namespace

PropValue Data::live(const Library &lib, const Slot &s) const
{
  const RefCells *c = cellsOf(s);
  if (s.def->kind() == PropKind::Pointer) {
    const RefCell *one = singleCell(c, s);
    return one && lib.resolveRef(*one) && blockIsA(lib, one->target, pointerTarget(*s.def))
               ? stored(s)
               : PropValue();
  }
  if (!c || s.value.isUndefined()) {
    return s.value;
  }
  const size_t at = size_t(&s - slots.data());
  if (liveViews && at < liveViews->size()) {
    const LiveView &kept = (*liveViews)[at];
    if (kept.lib == &lib && kept.epoch == lib.epoch()) {
      return kept.value;
    }
  }
  PropValue v = liveOfList(lib, s, *c);
  if (!liveViews) {
    liveViews = std::make_unique<std::vector<LiveView>>(size_t(slots.size()));
  }
  if (at < liveViews->size()) {
    (*liveViews)[at] = LiveView{&lib, lib.epoch(), v};
  }
  return v;
}

PropValue Data::liveOfList(const Library &lib, const Slot &s, const RefCells &c) const
{
  PropValue v = c.liveValue(lib, s.value);
  /* A file may name a block of another struct (plan §5): it reads as absent, as a block
   * that isn't Live does, and the stored view keeps it. */
  const StructId target = pointerTarget(*s.def);
  bool wrong = false;
  visitPointers(v, [&](const StableRef &ref) {
    wrong = ref.owner.kind == OwnerKey::Kind::Block && !blockIsA(lib, ref.owner.block, target);
    return !wrong;
  });
  if (!wrong) {
    return v;
  }
  return mapPointers(v, [&](const StableRef &ref) -> std::optional<PropValue> {
    if (ref.owner.kind == OwnerKey::Kind::Block && !blockIsA(lib, ref.owner.block, target)) {
      return PropValue();
    }
    return std::nullopt;
  });
}

const TypeId &attachmentType()
{
  return kType;
}

Data *dataOf(const Library &lib, BlockHandle block)
{
  return static_cast<Data *>(lib.attachment(block, kType));
}

DefSetPtr setOf(const Library &lib, BlockHandle block)
{
  const Data *d = dataOf(lib, block);
  return d ? d->defs : nullptr;
}

Status checkBlock(const Library &lib, BlockHandle block, const char *who)
{
  const Datablock *b = lib.get(block);
  if (!b) {
    return Status::error(StatusCode::NotFound, (std::string(who) + ": no such block").c_str());
  }
  if (b->state() != BlockState::Live) {
    return Status::error(StatusCode::FailedPrecondition,
                         (std::string(who) + ": the block isn't live").c_str());
  }
  Runtime &rt = lib.runtime();
  const BlockTypeRegistry::Entry *e = rt.ext<BlockTypeRegistry>().find(b->type());
  if (!e || !hasCustomMember(rt.ext<ApiRegistry>(), e->info.dataStruct)) {
    const char *type = rt.nameOf(b->type());
    return Status::error(StatusCode::FailedPrecondition,
                         (std::string(who) + ": the struct of a '" + (type ? type : "?") +
                          "' block has no member `custom` (addCustomProperties)")
                             .c_str());
  }
  if (lib.hasAttachment(block, kType) && !dataOf(lib, block)) {
    return unreadError(who);
  }
  return Status();
}

Status install(Library &lib,
               BlockHandle block,
               const DefSetPtr &expected,
               const DefSetPtr &target,
               const Moves &moves)
{
  const Datablock *b = lib.get(block);
  if (!b) {
    return Status::error(StatusCode::NotFound, "custom properties: no such block");
  }
  if (lib.hasAttachment(block, kType) && !dataOf(lib, block)) {
    return unreadError("custom properties");
  }
  Data *cur = dataOf(lib, block);
  if ((cur ? cur->defs.get() : nullptr) != expected.get()) {
    return Status::error(StatusCode::FailedPrecondition,
                         "custom properties: the block's definitions aren't those this step "
                         "was made for (were they changed outside the history?)");
  }
  /* The slots the target has, before anything changes, without spare room. Not by
   * contract(): litestl's move-assigns into raw memory, which crashes a PropValue. */
  litestl::util::Vector<Slot, 1> next;
  next.reserve_exact(target ? size_t(target->size()) : 0);
  /* Their cells, by index, as Data::cells holds them. */
  std::unique_ptr<std::vector<SlotCells>> nextCells;
  bool keptIn = false;
  /* Whether cells come or go, which the Library's relations must hear of. */
  bool refs = false;
  std::optional<EditedValue> edited;
  for (int i = 0; target && i < target->size(); i++) {
    const PropertyDef &def = target->def(i);
    const std::string_view name = nameOf(def);
    const std::string_view source =
        !moves.renamedFrom.empty() && name == moves.renamedTo ? moves.renamedFrom : name;
    Slot s;
    s.def = &def;
    SlotCells cells = newCells(def);
    const std::optional<Kind> kind = kindOf(def);
    const Slot *old = cur ? cur->find(source) : nullptr;
    if (old && kindOf(*old->def) == kind) {
      s.value = old->value;
      if (!moves.editedName.empty() && name == moves.editedName) {
        if (!moves.forward && moves.edited && *moves.edited && (*moves.edited)->now == old->value) {
          s.value = (*moves.edited)->was;
        } else {
          Result<PropValue> carried = carriedValue(*old->def, def, old->value);
          if (!carried.ok() && moves.strict) {
            return carried.status();
          }
          s.value = carried.ok() ? std::move(carried).value() : PropValue();
        }
        if (s.value != old->value) {
          edited = EditedValue{old->value, s.value};
        }
      }
      if (const RefCells *c = cur->cellsOf(*old)) {
        cells = std::make_unique<RefCells>(*c);
      }
    } else if (!old && moves.kept && *moves.kept && name == moves.keptName &&
               (*moves.kept)->kind == kind)
    {
      s.value = (*moves.kept)->value;
      if ((*moves.kept)->cells) {
        cells = copyCells((*moves.kept)->cells);
      }
      keptIn = true;
    }
    if (cells) {
      refs = refs || cells->size() > 0;
      if (!nextCells) {
        nextCells = std::make_unique<std::vector<SlotCells>>(size_t(target->size()));
      }
      (*nextCells)[size_t(i)] = std::move(cells);
    }
    next.append(std::move(s));
  }
  std::optional<KeptSlot> keptOut;
  if (moves.kept && cur && !moves.keptName.empty() &&
      (!target || target->indexOf(moves.keptName) < 0))
  {
    if (const Slot *old = cur->find(moves.keptName)) {
      const RefCells *c = cur->cellsOf(*old);
      keptOut = KeptSlot{litestl::util::string(std::string(moves.keptName).c_str()),
                         *kindOf(*old->def),
                         old->value,
                         c ? std::make_unique<RefCells>(*c) : nullptr};
    }
  }
  for (int i = 0; cur && cur->cells && i < int(cur->cells->size()); i++) {
    const RefCells *c = (*cur->cells)[size_t(i)].get();
    refs = refs || (c && c->size() > 0);
  }

  ChangeBus &bus = lib.runtime().ext<ChangeBus>();
  const OwnerKey owner = OwnerKey::ofBlock(b->id());
  bool attachments = false;
  if (!target && cur && cur->hasUnread()) {
    /* Fields of a newer build's are left: the attachment stays for them. */
    cur->defs = nullptr;
    cur->slots.clear();
    cur->cells.reset();
  } else if (!target) {
    if (cur) {
      Result<void *> detached = lib.detach(block, kType);
      if (!detached.ok()) {
        return detached.status();
      }
      litestl::alloc::Delete(static_cast<Data *>(*detached));
      attachments = true;
    }
  } else if (!cur) {
    Data *made = litestl::alloc::New<Data>("coredcc::CustomProperties");
    made->defs = target;
    made->slots = std::move(next);
    made->cells = std::move(nextCells);
    if (Status s = lib.attach(block, kType, made); !s.ok()) {
      litestl::alloc::Delete(made);
      return s;
    }
    attachments = true;
  } else {
    cur->defs = target;
    cur->slots = std::move(next);
    cur->cells = std::move(nextCells);
    cur->forgetLiveViews();
  }
  if (moves.edited && moves.forward) {
    *moves.edited = std::move(edited);
  }
  if (keptIn) {
    moves.kept->reset();
  }
  if (keptOut) {
    *moves.kept = std::move(keptOut);
  }
  if (refs) {
    lib.noteRefsChanged(block);
  }
  if (attachments) {
    bus.notify(owner, "attachments");
  }
  bus.notify(owner, kCustomMember);
  return Status();
}

Status registerAttachment(Runtime &rt)
{
  AttachmentTypeRegistry &types = rt.ext<AttachmentTypeRegistry>();
  if (types.find(kType)) {
    return Status();
  }
  const std::string impl = std::string(kCustomPropertiesType) + "#provider";
  CDCC_TRY((registerImpl<AttachmentProvider, Provider>(rt, impl)));
  Provider *made = litestl::alloc::New<Provider>("provider");
  made->rt = &rt;
  Result<Owned<AttachmentProvider>> provider = own<AttachmentProvider>(rt, impl, made);
  if (!provider.ok()) {
    return provider.status();
  }
  AttachmentTypeInfo info;
  info.name = kCustomPropertiesType;
  /* No data struct: the datapath reaches the properties through `custom`. Version 1 is
   * the first that files hold: until stage U2 the type was Transient. */
  info.payloadVersion = 1;
  info.onDuplicate = DuplicatePolicy::Copy;
  info.affectsMembers.append(litestl::util::string(kCustomMember));
  return types.add(std::move(info), std::move(provider).value()).status();
}

} // namespace coredcc::custom

namespace coredcc {

using namespace custom;

Status CustomProperties::add(Library &lib, BlockHandle block, const PropertyDef &def)
{
  constexpr const char *kWho = "CustomProperties::add";
  CDCC_TRY(checkBlock(lib, block, kWho));
  const DefSetPtr cur = setOf(lib, block);
  CDCC_TRY(checkNewDef(cur.get(), def, kWho));
  CDCC_TRY(checkTarget(lib.runtime(), def, kWho));
  CDCC_TRY(checkUnreadName(lib, block, def.apiName().c_str(), kWho));
  SetParts parts;
  if (cur) {
    parts = cur->parts();
  }
  appendDef(parts, def);
  Result<DefSetPtr> next = internSet(lib, std::move(parts));
  return next.ok() ? install(lib, block, cur, *next) : next.status();
}

Status CustomProperties::remove(Library &lib, BlockHandle block, std::string_view name)
{
  constexpr const char *kWho = "CustomProperties::remove";
  CDCC_TRY(checkBlock(lib, block, kWho));
  const DefSetPtr cur = setOf(lib, block);
  const int i = cur ? cur->indexOf(name) : -1;
  if (i < 0) {
    return Status::error(
        StatusCode::NotFound,
        (std::string(kWho) + ": no custom property '" + std::string(name) + "'").c_str());
  }
  SetParts parts = cur->parts();
  removeAt(parts, i);
  Result<DefSetPtr> next = internSet(lib, std::move(parts));
  return next.ok() ? install(lib, block, cur, *next) : next.status();
}

Status CustomProperties::rename(Library &lib,
                                BlockHandle block,
                                std::string_view name,
                                std::string_view to)
{
  constexpr const char *kWho = "CustomProperties::rename";
  CDCC_TRY(checkBlock(lib, block, kWho));
  CDCC_TRY(checkName(to, kWho));
  const DefSetPtr cur = setOf(lib, block);
  const int i = cur ? cur->indexOf(name) : -1;
  if (i < 0) {
    return Status::error(
        StatusCode::NotFound,
        (std::string(kWho) + ": no custom property '" + std::string(name) + "'").c_str());
  }
  if (name == to) {
    return Status();
  }
  if (cur->indexOf(to) >= 0) {
    return Status::error(StatusCode::AlreadyExists,
                         (std::string(kWho) + ": the block has a custom property '" +
                          std::string(to) + "'")
                             .c_str());
  }
  CDCC_TRY(checkUnreadName(lib, block, to, kWho));
  SetParts parts = cur->parts();
  renameAt(parts, i, to);
  Moves moves;
  moves.renamedFrom = name;
  moves.renamedTo = to;
  Result<DefSetPtr> next = internSet(lib, std::move(parts));
  return next.ok() ? install(lib, block, cur, *next, moves) : next.status();
}

Status CustomProperties::edit(Library &lib, BlockHandle block, const PropertyDef &def)
{
  constexpr const char *kWho = "CustomProperties::edit";
  CDCC_TRY(checkBlock(lib, block, kWho));
  const std::string name = def.apiName().c_str();
  const DefSetPtr cur = setOf(lib, block);
  const int i = cur ? cur->indexOf(name) : -1;
  if (i < 0) {
    return Status::error(StatusCode::NotFound,
                         (std::string(kWho) + ": no custom property '" + name + "'").c_str());
  }
  CDCC_TRY(checkNewDef(nullptr, def, kWho));
  if (kindOf(def) != kindOf(cur->def(i)) || pointerTarget(def) != pointerTarget(cur->def(i))) {
    return Status::error(StatusCode::InvalidArgument,
                         (std::string(kWho) + ": '" + name +
                          "': an edit can't change the kind, or a pointer's target")
                             .c_str());
  }
  CDCC_TRY(checkUnreadName(lib, block, name, kWho));
  SetParts parts = cur->parts();
  const bool newer = i < int(parts.data.size()) && !parts.data[i].isUndefined();
  if (cur->def(i).sameAs(def) && !newer) {
    return Status();
  }
  replaceAt(parts, i, EditedDef{def, PropValue(), nullptr});
  Moves moves;
  moves.editedName = name;
  moves.strict = true;
  Result<DefSetPtr> next = internSet(lib, std::move(parts));
  return next.ok() ? install(lib, block, cur, *next, moves) : next.status();
}

int CustomProperties::propertyCount(const Library &lib, BlockHandle block)
{
  const Data *d = dataOf(lib, block);
  return d ? int(d->slots.size()) : 0;
}

/* A slot's def lives in the set, which is shared: the pointer shares the set's ownership. */
std::shared_ptr<const PropertyDef>
CustomProperties::def(const Library &lib, BlockHandle block, int i)
{
  const Data *d = dataOf(lib, block);
  if (!d || i < 0 || i >= int(d->slots.size())) {
    return nullptr;
  }
  return std::shared_ptr<const PropertyDef>(d->defs, d->slots[i].def);
}

std::shared_ptr<const PropertyDef>
CustomProperties::find(const Library &lib, BlockHandle block, std::string_view name)
{
  Data *d = dataOf(lib, block);
  const Slot *s = d ? d->find(name) : nullptr;
  return s ? std::shared_ptr<const PropertyDef>(d->defs, s->def) : nullptr;
}

PropValue
CustomProperties::stored(const Library &lib, BlockHandle block, std::string_view name)
{
  Data *d = dataOf(lib, block);
  const Slot *s = d ? d->find(name) : nullptr;
  return s ? d->stored(*s) : PropValue();
}

uint64_t CustomProperties::byteSize(const Library &lib, BlockHandle block)
{
  const Data *d = dataOf(lib, block);
  if (!d) {
    return 0;
  }
  uint64_t n = sizeof(Data);
  if (!d->slots.hasStaticStorage()) {
    n += uint64_t(d->slots.size()) * sizeof(Slot); /* contracted: no spare capacity */
  }
  for (const Slot &s : d->slots) {
    const PropValue &v = s.value;
    if (v.type() == PropValue::Type::String) {
      n += sizeof(litestl::util::string) + uint64_t(v.asString().size());
    } else if (v.type() == PropValue::Type::Mat4) {
      n += 16 * sizeof(double);
    } else if (v.depth() > 0 || v.type() == PropValue::Type::Bytes) {
      n += uint64_t(v.deepBytes());
    }
    if (const RefCells *c = d->cellsOf(s)) {
      /* Past a Vector's inline room, the cells and the ids of the stored view's cache. */
      const int inline_ = litestl::util::Vector<RefCell>::staticSize;
      const int past = c->size() > inline_ ? c->size() : 0;
      n += sizeof(RefCells) + uint64_t(past) * (sizeof(RefCell) + sizeof(BlockId));
    }
  }
  if (d->cells) {
    n += sizeof(std::vector<SlotCells>) + uint64_t(d->cells->size()) * sizeof(SlotCells);
  }
  if (d->liveViews) {
    /* A kept view shares its list with the stored value unless some item reads absent. */
    n += sizeof(std::vector<Data::LiveView>) + uint64_t(d->liveViews->size()) * sizeof(Data::LiveView);
  }
  return n;
}

bool CustomProperties::shareDefinitions(const Library &lib, BlockHandle a, BlockHandle b)
{
  const Data *x = dataOf(lib, a), *y = dataOf(lib, b);
  return x && y && x->defs == y->defs;
}

int CustomProperties::liveDefinitionSetCount(Runtime &rt)
{
  return rt.ext<DefSets>().liveCount();
}

Status registerCustomProperties(Runtime &rt)
{
  CoreKitScope kitScope(rt);
  CDCC_TRY(registerStructs(rt));
  return registerAttachment(rt);
}

} // namespace coredcc
