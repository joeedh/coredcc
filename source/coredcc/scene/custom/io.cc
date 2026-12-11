/* Custom properties in files (plan §4.9, stage U2): the attachment's payload is fields of
 * its set's schema, through a view over its slots. The definitions are the fields' meta, so
 * blocks that share a set share a schema, and a file holds the definitions once. A read finds
 * the set from the payload's schema (DefSets::forSchema); fields it can't take as
 * definitions are kept unread and written back. */
#include "coredcc/scene/custom/internal.h"

#include "coredcc/base/runtime.h"
#include "coredcc/props/pointer_walk.h"

#include "litestl/util/alloc.h"

namespace coredcc::custom {

namespace {

/* The slots as fields of the set's layout, in its order. */
class SlotView final : public FieldView {
public:
  explicit SlotView(Data &d) : d_(d)
  {
  }
  int count() const override
  {
    return int(d_.slots.size());
  }
  bool isSet(int i) const override
  {
    return !d_.slots[i].value.isUndefined();
  }
  PropValue stored(int i) const override
  {
    return d_.stored(d_.slots[i]);
  }
  /* One per pointer into a block the stored view holds: a null cell's pointer is absent
   * there, so it has none, as a bag's view (BlockWriter::bag) has it. */
  std::span<const RefCell> cells(int i) const override
  {
    cells_.clear();
    if (!d_.cellsOf(d_.slots[i])) {
      return {};
    }
    visitPointers(stored(i), [&](const StableRef &ref) {
      if (ref.owner.kind == OwnerKey::Kind::Block) {
        RefCell c(kCellKind);
        c.target = ref.owner.block;
        cells_.append(c);
      }
      return true;
    });
    return {cells_.data(), size_t(cells_.size())};
  }
  bool set(int i, const PropValue &value) override
  {
    d_.put(d_.slots[i], value); /* coerced by the definition */
    return true;
  }
  void unset(int i) override
  {
    d_.put(d_.slots[i], PropValue());
  }

private:
  Data &d_;
  mutable litestl::util::Vector<RefCell> cells_;
};

} // namespace

Data *Data::clone() const
{
  Data *made = litestl::alloc::New<Data>("coredcc::CustomProperties");
  made->defs = defs;
  made->slots = slots;
  if (cells) {
    /* Their own cells: a duplicate's remap writes the copy's, not these. */
    made->cells = std::make_unique<std::vector<SlotCells>>();
    for (const SlotCells &c : *cells) {
      made->cells->push_back(copyCells(c));
    }
  }
  if (hasUnread()) {
    made->unread = std::make_unique<litestl::util::Vector<BlockEntry>>(*unread);
  }
  return made;
}

Status writeData(Runtime &rt, const Data &data, BlockWriter &out)
{
  const FieldLayout &layout = data.defs ? data.defs->layout : rt.ext<DefSets>().emptyLayout();
  std::span<const BlockEntry> unread;
  if (data.hasUnread()) {
    unread = std::span<const BlockEntry>(data.unread->data(), size_t(data.unread->size()));
  } else if (data.defs) {
    rt.ext<DefSets>().wrote(data.defs);
  }
  /* The view only reads through a write. */
  const SlotView view(const_cast<Data &>(data));
  out.fields(layout, view, unread);
  return Status();
}

Result<Data *> readData(Runtime &rt, BlockReader &in)
{
  const SchemaPtr &schema = in.schema();
  if (!schema) {
    return Status::error(StatusCode::InvalidArgument,
                         "custom properties: a payload without a schema (no build writes one)");
  }
  DefSets &sets = rt.ext<DefSets>();
  Result<DefSetPtr> set = sets.forSchema(schema, in);
  if (!set.ok()) {
    return set.status();
  }
  const int n = *set ? (*set)->size() : 0;
  if (!in.charge(sizeof(Data) + uint64_t(n) * sizeof(Slot))) {
    return Status::error(StatusCode::OutOfRange, "custom properties: past the load's limit");
  }
  Data *made = litestl::alloc::New<Data>("coredcc::CustomProperties");
  made->defs = *set;
  made->slots.reserve_exact(size_t(n));
  for (int i = 0; i < n; i++) {
    Slot s;
    s.def = &made->defs->def(i);
    made->slots.append(std::move(s));
  }
  made->makeCells();
  made->unread = std::make_unique<litestl::util::Vector<BlockEntry>>();
  SlotView view(*made);
  in.fields(made->defs ? made->defs->layout : sets.emptyLayout(), view, *made->unread);
  if (made->unread->size() == 0) {
    made->unread.reset();
  }
  /* The cells of the pointers: as many as the values read hold, which were charged. */
  uint64_t cells = 0;
  for (const Slot &s : made->slots) {
    const RefCells *c = made->cellsOf(s);
    cells += c ? sizeof(RefCells) + uint64_t(c->size()) * sizeof(RefCell) : 0;
  }
  if (cells > 0 && !in.charge(cells)) {
    litestl::alloc::Delete(made);
    return Status::error(StatusCode::OutOfRange, "custom properties: past the load's limit");
  }
  if (Status s = in.finished(); !s.ok()) {
    litestl::alloc::Delete(made);
    return s;
  }
  if (!made->defs && !made->hasUnread()) {
    /* No field at all: coredcc never writes one, as it detaches with the last. */
    litestl::alloc::Delete(made);
    return Status::error(StatusCode::InvalidArgument, "custom properties with no fields");
  }
  return made;
}

} // namespace coredcc::custom
