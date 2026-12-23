#include "coredcc/lib/block_io.h"

#include "coredcc/lib/field_map.h"
#include "coredcc/lib/io/fill.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/lib/read_fields.h"
#include "coredcc/props/pointer_walk.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

namespace coredcc {

using litestl::util::Map;
using litestl::util::Vector;

namespace {

/* A name, a tag, a ref count and an empty body. */
constexpr size_t kMinEntryBytes = 13;
constexpr size_t kRefIndexBytes = 4;

std::span<const uint8_t> view(const Vector<uint8_t> &v)
{
  return std::span<const uint8_t>(v.data(), size_t(v.size()));
}

bool isBlockPointer(const PropValue &v)
{
  const StableRef *ref = v.tryPointer();
  return ref && ref->owner.kind == OwnerKey::Kind::Block;
}

/* Writing only looks names up, so a const Library's table is safe here. */
NameTable *tableOf(const Library &lib)
{
  return &const_cast<Library &>(lib).fileNames();
}

} // namespace

/* ---- entries ---- */

void detail::EntryCodec::writeBlockId(BytesWriter &out, const BlockId &)
{
  if (!entry || count >= uint32_t(entry->refs.size())) {
    out.fail(Status::error(StatusCode::Internal,
                           "a payload entry points into a block, but has no ref for it"));
  }
  out.u32(count++); /* the entry's refs, in the order its pointers are written */
}

void detail::EntryCodec::readBlockId(BytesReader &in, BlockId &id)
{
  const uint32_t i = in.u32();
  if (!entry || i >= uint32_t(entry->refs.size())) {
    in.fail(StatusCode::InvalidArgument,
            "a payload entry points at a ref it doesn't have");
    return;
  }
  inOrder = inOrder && i == count;
  count++;
  id = entry->refs[int(i)].target;
}

/* What an entry allocates is a multiple of its bytes: hundreds for a small one. */
static bool chargeBudget(uint64_t *budget, uint64_t bytes, BytesReader &in)
{
  if (budget && bytes > *budget) {
    in.fail(StatusCode::OutOfRange, "the entries need more memory than allowed");
    return false;
  }
  if (budget) {
    *budget -= bytes;
  }
  return in.ok();
}

void detail::EntryCodec::chargeKey(BytesReader &in, uint32_t n)
{
  chargeBudget(budget, uint64_t(n) * sizeof(KeySegment) * 3, in);
}

void detail::EntryCodec::charge(BytesReader &in, uint64_t bytes)
{
  chargeBudget(budget, bytes, in);
}

/* A List or Struct, whose body may hold an item of a tag this build doesn't know. */
static bool holdsParts(uint8_t tag)
{
  return tag == uint8_t(ValueTag::List) || tag == uint8_t(ValueTag::Struct);
}

/* ---- BlockWriter ---- */

BlockWriter::BlockWriter(const Library &lib) : lib_(lib), codec_(lib.runtime(), tableOf(lib))
{
}

uint64_t UnreadFields::byteSize() const
{
  uint64_t n = sizeof(UnreadFields);
  for (const BlockEntry &e : entries_) {
    n += sizeof(BlockEntry) + uint64_t(e.name.size()) + uint64_t(e.raw.size());
    if (e.refs.size() > 1) {
      n += uint64_t(e.refs.size()) * sizeof(RefCell); /* past the inline one */
    }
    if (e.value.depth() > 0 || e.value.type() == PropValue::Type::Bytes ||
        e.value.type() == PropValue::Type::String)
    {
      n += uint64_t(e.value.deepBytes());
    }
  }
  /* The schema kept for writing them, and its intern key if it is interned (block_fields.cc:
   * about the kept fields' types again), whole: what holds it with them is not counted, so
   * the size of one object doesn't depend on others, and a budget errs high. */
  if (schema_) {
    n += sizeof(PayloadSchema) + 2 * uint64_t(schema_->bytes().size());
  }
  return n;
}

Status UnreadFields::rename(int at, const Runtime &rt, std::string_view name)
{
  if (at < 0 || at >= int(entries_.size())) {
    return Status::error(StatusCode::InvalidArgument, "UnreadFields::rename: no such field");
  }
  Result<BlockEntry> renamed = renamedKeptField(rt, entries_[at], name);
  CDCC_TRY(renamed.status());
  entries_[at] = std::move(renamed).value();
  schema_.reset();
  layout_.reset();
  return Status();
}

Result<UnreadFields> UnreadFields::withPlain(std::span<const BlockEntry> plain) const
{
  UnreadFields out = *this;
  out.schema_.reset();
  out.layout_.reset();
  for (const BlockEntry &e : plain) {
    if (e.unknownTag != 0 || e.name.size() == 0) {
      return Status::error(StatusCode::InvalidArgument,
                           ("withPlain: the entry '" + std::string(e.name.c_str()) +
                            "' isn't a plain value (an unknown tag, or no name)")
                               .c_str());
    }
    out.entries_.append(e);
  }
  return out;
}

void UnreadFields::remove(std::span<const int> at)
{
  for (size_t k = 0; k < at.size(); k++) {
    if (at[k] < 0 || at[k] >= int(entries_.size()) || (k > 0 && at[k] <= at[k - 1])) {
      return;
    }
  }
  if (at.empty()) {
    return;
  }
  litestl::util::Vector<BlockEntry> rest;
  rest.reserve_exact(size_t(entries_.size()) - at.size());
  size_t next = 0;
  for (int i = 0; i < int(entries_.size()); i++) {
    if (next < at.size() && at[next] == i) {
      next++;
    } else {
      rest.append(std::move(entries_[i]));
    }
  }
  entries_ = std::move(rest);
  schema_.reset();
  layout_.reset();
}

bool UnreadFields::operator==(const UnreadFields &other) const
{
  if (entries_.size() != other.entries_.size()) {
    return false;
  }
  for (int i = 0; i < int(entries_.size()); i++) {
    const BlockEntry &a = entries_[i], &b = other.entries_[i];
    if (!(a.name == b.name) || !(a.value == b.value) || a.unknownTag != b.unknownTag ||
        a.raw.size() != b.raw.size() || a.refs.size() != b.refs.size())
    {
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
  }
  return true;
}

void BlockWriter::ref(const RefCell &cell)
{
  bytes_.u32(uint32_t(refs_.size()));
  RefCell row(cell.kind);
  row.target = cell.target;
  refs_.append(row);
}

void BlockWriter::writeEntry(const BlockEntry &e)
{
  if (e.unknownTag != 0 && isKnownValueTag(e.unknownTag) && !holdsParts(e.unknownTag)) {
    bytes_.fail(
        Status::error(StatusCode::Internal,
                      "a payload entry with raw bytes has the tag of a known type"));
    return;
  }
  bytes_.str(e.name.c_str());
  bytes_.u8(e.unknownTag ? e.unknownTag : uint8_t(valueTag(e.value.type())));
  bytes_.u32(uint32_t(e.refs.size()));
  for (const RefCell &cell : e.refs) {
    ref(cell);
  }
  if (e.unknownTag) {
    bytes_.blob(view(e.raw));
    return;
  }
  const size_t body = bytes_.beginSection();
  codec_.begin(&e);
  writeValueBody(bytes_, e.value, codec_);
  codec_.begin(nullptr);
  bytes_.endSection(body);
}

void BlockWriter::entries(std::span<const BlockEntry> all)
{
  bytes_.u32(uint32_t(all.size()));
  for (const BlockEntry &e : all) {
    writeEntry(e);
  }
}

void BlockWriter::bag(const PropertyBag &bag,
                      const BagRefs &refs,
                      std::span<const BlockEntry> unread)
{
  uint32_t n = uint32_t(unread.size());
  for (int i = 0; i < bag.size(); i++) {
    n += refs.isSet(bag, i) ? 1 : 0;
  }
  bytes_.u32(n);
  /* Unread ones first: if the bag has since set the same name, that one wins on read. */
  for (const BlockEntry &e : unread) {
    writeEntry(e);
  }
  for (int i = 0; i < bag.size(); i++) {
    if (!refs.isSet(bag, i)) {
      continue;
    }
    BlockEntry e;
    const PropertyDef &def = bag.def(i);
    e.name = def.apiName();
    if (def.kind() != PropKind::Pointer && def.holdsPointer()) {
      if (!refs.inStep(bag, i)) {
        bytes_.fail(Status::error(
            StatusCode::Internal,
            (std::string("a bag's '") + e.name.c_str() +
             "' holds pointers that its BagRefs has no cells for: it was set without it")
                .c_str()));
        return;
      }
      /* The stored view, and a ref for each pointer into a block that it holds. */
      const PropValue stored = refs.value(bag, i);
      e.value = def.holdsEnum() ? storedValue(def.resolved(&bag), stored) : stored;
      visitPointers(e.value, [&](const StableRef &ref) {
        if (ref.owner.kind == OwnerKey::Kind::Block) {
          RefCell cell(refs.kind());
          cell.target = ref.owner.block;
          e.refs.append(cell);
        }
        return true;
      });
      writeEntry(e);
      continue;
    }
    e.value = def.kind() == PropKind::Pointer ? refs.value(bag, i) : storedBagValue(bag, i);
    const RefCell *cell = refs.find(e.name.c_str());
    if (cell && isBlockPointer(e.value)) {
      e.refs.append(*cell);
    }
    writeEntry(e); /* without its cell, it fails */
  }
}

Result<BlockPayload> BlockWriter::take(uint32_t version)
{
  if (!bytes_.status().ok()) {
    return bytes_.status();
  }
  if (fieldsBytes_ >= 0 && (int64_t(bytes_.data().size()) != fieldsBytes_ ||
                            int64_t(refs_.size()) != fieldsRows_))
  {
    return Status::error(StatusCode::Internal,
                         "a payload of fields holds nothing else: serialize also wrote bytes, "
                         "refs or entries");
  }
  BlockPayload p;
  p.version = version;
  p.bytes = bytes_.take();
  p.refs = std::move(refs_);
  refs_ = Vector<RefCell>();
  p.schema = std::move(schema_);
  return p;
}

/* ---- BlockReader ---- */

BlockReader::BlockReader(Library &lib, const BlockPayload &payload)
    : lib_(lib), payload_(payload), bytes_(view(payload.bytes)),
      codec_(lib.runtime(), &lib.fileNames())
{
}

const RefCell *BlockReader::row()
{
  const uint32_t i = bytes_.u32();
  if (!bytes_.ok()) {
    return nullptr;
  }
  if (i >= uint32_t(payload_.refs.size())) {
    bytes_.fail(StatusCode::InvalidArgument, "an index outside the block's ref table");
    return nullptr;
  }
  return &payload_.refs[int(i)];
}

void BlockReader::ref(RefCell &cell)
{
  const RefCell *from = afterFields("ref") ? nullptr : row();
  cell.target = from ? from->target : BlockId();
  cell.cache = BlockHandle();
}

uint32_t BlockReader::entryCount()
{
  const uint32_t n = bytes_.count(kMinEntryBytes);
  return charge(uint64_t(n) * sizeof(BlockEntry) * 4) ? n : 0;
}

bool BlockReader::charge(uint64_t bytes)
{
  return chargeBudget(codec_.budget, bytes, bytes_);
}

bool BlockReader::keepWhole(BlockEntry &e, const Body &body)
{
  if (!charge(body.bytes.size())) {
    return false;
  }
  e.unknownTag = body.tag;
  e.value = PropValue();
  e.raw.resize<false>(body.bytes.size());
  if (!body.bytes.empty()) {
    memcpy(e.raw.data(), body.bytes.data(), body.bytes.size());
  }
  return true;
}

/* A List or Struct with refs: what is kept whole unless a bag takes it. */
static bool hasRows(const BlockEntry &e, uint8_t tag)
{
  return !e.unknownTag && holdsParts(tag) && e.refs.size() > 0;
}

bool BlockReader::readEntry(BlockEntry &e, Body &out)
{
  e.name = std::string(bytes_.str()).c_str();
  const uint8_t tag = bytes_.u8();
  const uint32_t refs = bytes_.count(kRefIndexBytes);
  if (!charge(uint64_t(refs) * sizeof(RefCell) * 4)) {
    return false;
  }
  for (uint32_t i = 0; i < refs; i++) {
    const RefCell *from = row();
    if (!from) {
      return false;
    }
    RefCell cell(from->kind);
    cell.target = from->target;
    e.refs.append(cell);
  }
  const std::span<const uint8_t> raw = bytes_.blob();
  if (!bytes_.ok()) {
    return false;
  }
  out.tag = tag;
  out.bytes = raw;
  return readEntryBody(e, tag, raw);
}

bool BlockReader::readEntryBody(BlockEntry &e, uint8_t tag, std::span<const uint8_t> raw)
{
  const auto keepRaw = [&]() {
    e.unknownTag = tag;
    e.value = PropValue();
    if (!raw.empty()) {
      e.raw.resize<false>(raw.size());
      memcpy(e.raw.data(), raw.data(), raw.size());
    }
    return true;
  };
  if (!isKnownValueTag(tag)) {
    return keepRaw();
  }
  BytesReader body(raw);
  codec_.begin(&e);
  e.value = readValueBody(body, ValueTag(tag), codec_);
  /* A list or struct reads each of its refs once, in order. */
  const bool refsFit = codec_.inOrder && codec_.count == uint32_t(e.refs.size());
  codec_.begin(nullptr);
  if (body.ok() && !body.atEnd()) {
    body.fail(StatusCode::InvalidArgument, "a value with bytes left over");
  }
  /* A list or struct with an item of a newer build's in it is kept whole, as an entry of
   * an unknown tag is: dropping the item would shift the ones after it for good. So is
   * one whose refs aren't what this build writes. */
  if (holdsParts(tag) &&
      (body.status().code() == StatusCode::Unsupported || (body.ok() && !refsFit)))
  {
    return charge(raw.size()) && keepRaw();
  }
  bytes_.fail(body.status());
  return bytes_.ok();
}

bool BlockReader::afterFields(const char *what)
{
  if (!fieldsRead_) {
    return false;
  }
  bytes_.fail(StatusCode::Internal,
              (std::string(what) + ": fields() read the whole payload; nothing comes after it")
                  .c_str());
  return true;
}

bool BlockReader::refuseSchema(const char *what)
{
  if (afterFields(what)) {
    return true;
  }
  if (!payload_.schema) {
    return false;
  }
  bytes_.fail(StatusCode::Unsupported,
              (std::string(what) + ": the payload has a schema; read it with fields").c_str());
  return true;
}

void BlockReader::entries(Vector<BlockEntry> &out)
{
  if (refuseSchema("entries")) {
    return;
  }
  const uint32_t n = entryCount();
  for (uint32_t i = 0; i < n; i++) {
    BlockEntry e;
    Body body;
    if (!readEntry(e, body) || (hasRows(e, body.tag) && !keepWhole(e, body))) {
      return;
    }
    out.append(std::move(e));
  }
}

void BlockReader::entries(litestl::util::function<bool(BlockEntry &)> fn)
{
  if (refuseSchema("entries")) {
    return;
  }
  const uint32_t n = bytes_.count(kMinEntryBytes);
  for (uint32_t i = 0; i < n; i++) {
    const uint64_t left = codec_.budget ? *codec_.budget : 0;
    BlockEntry e;
    Body body;
    if (!charge(sizeof(BlockEntry) * 4) || !readEntry(e, body) ||
        (hasRows(e, body.tag) && !keepWhole(e, body)))
    {
      return;
    }
    if (!fn(e) && codec_.budget) {
      *codec_.budget = left;
    }
  }
}

/* Whether coercing `from` to `to` lost nothing: an enum's key or a number of another type
 * is as good, a clamped number isn't. In a list each item is asked; in a struct value
 * each field `from` has, so that a field the def has gained, which `to` has at its
 * default, is no loss. */
bool detail::keptValue(const PropValue &from, const PropValue &to)
{
  if (from.type() == PropValue::Type::List && to.type() == PropValue::Type::List) {
    if (from.sharesPayload(to)) {
      return true;
    }
    if (from.listSize() != to.listSize()) {
      return false;
    }
    for (size_t i = 0; i < from.listSize(); i++) {
      if (!keptValue(from.listItem(i), to.listItem(i))) {
        return false;
      }
    }
    return true;
  }
  if (from.type() == PropValue::Type::Struct && to.type() == PropValue::Type::Struct) {
    if (from.sharesPayload(to)) {
      return true;
    }
    for (size_t i = 0; i < from.structSize(); i++) {
      const std::optional<PropValue> kept = to.field(from.structName(i).c_str());
      if (!kept || !keptValue(from.structValue(i), *kept)) {
        return false;
      }
    }
    return true;
  }
  if (from.type() == PropValue::Type::Pointer && to.type() == PropValue::Type::Pointer) {
    /* A type narrowed to the def's target is no loss. */
    return sameTarget(from.asPointer(), to.asPointer());
  }
  if (from.type() == to.type()) {
    return from == to;
  }
  if (to.type() == PropValue::Type::List && from.componentCount() > 1) {
    /* A vector that a def, now a list, took: each component as a number alone. */
    if (size_t(from.componentCount()) != to.listSize()) {
      return false;
    }
    for (int i = 0; i < from.componentCount(); i++) {
      if (!keptValue(PropValue::ofFloat(from.component(i)), to.listItem(size_t(i)))) {
        return false;
      }
    }
    return true;
  }
  if (from.depth() > 0 || to.depth() > 0 || from.type() == PropValue::Type::Bytes ||
      to.type() == PropValue::Type::Bytes)
  {
    /* A list of keys that became flags is the stored form; nothing else compound turns
     * into another type without loss that this can vouch for. */
    return from.type() == PropValue::Type::List && to.type() == PropValue::Type::Flags;
  }
  if (const std::optional<int64_t> i = from.tryInt(); i && to.tryFloat()) {
    const double d = *to.tryFloat();
    return d == double(*i) && std::fabs(d) < 0x1p63 && int64_t(d) == *i;
  }
  if (const std::optional<double> d = from.tryFloat(); d && to.tryInt()) {
    return double(*to.tryInt()) == *d;
  }
  return true;
}

/* Sets the entry, unless the value would change. */
bool detail::setExactly(const Runtime &rt,
                        PropertyBag &bag,
                        BagRefs &refs,
                        int at,
                        const PropValue &value)
{
  const bool wasSet = refs.isSet(bag, at);
  const PropValue before = refs.value(bag, at);
  if (!refs.setAt(rt, bag, at, value).ok()) {
    /* A required pointer set to null, or whose row a save nulled: not set, never unread.
     * The last field of its name stands, so one set earlier in the read is undone. */
    const bool nulled = value.isUndefined() && bag.def(at).kind() == PropKind::Pointer;
    if (nulled && wasSet) {
      refs.reset(bag, bag.def(at).apiName().c_str()).ignore();
    }
    return nulled;
  }
  if (keptValue(value, bag.value(at))) {
    return true;
  }
  (wasSet ? refs.setAt(bag, at, before) : refs.reset(bag, bag.def(at).apiName().c_str()))
      .ignore();
  return false;
}

namespace {

/* BlockReader::bag's target: the bag's entries by name. */
struct BagByName final : BlockReader::FieldTarget {
  const Runtime &rt;
  PropertyBag &bag;
  BagRefs &refs;
  BagByName(const Runtime &r, PropertyBag &b, BagRefs &f) : rt(r), bag(b), refs(f)
  {
  }
  int indexOf(std::string_view name) const override
  {
    return bag.indexOf(name);
  }
  bool take(int at, const PropValue &value) override
  {
    return detail::setExactly(rt, bag, refs, at, value);
  }
};

} // namespace

bool BlockReader::plainEntry(const BlockEntry &e, uint8_t tag) const
{
  /* One ref for a pointer into a block, or a null one for a row a save nulled, and those a
   * list or struct read; else none. Anything more is a newer build's. */
  const bool nulled = tag == uint8_t(ValueTag::Pointer) && e.value.isUndefined() &&
                      e.refs.size() == 1 && e.refs[0].isNull();
  return !e.unknownTag && (hasRows(e, tag) || nulled ||
                           e.refs.size() <= (isBlockPointer(e.value) ? 1u : 0u));
}

bool BlockReader::offer(FieldTarget &target, BlockEntry &e, uint8_t tag)
{
  const int at = plainEntry(e, tag) ? target.indexOf(e.name.c_str()) : -1;
  return at >= 0 && target.take(at, e.value);
}

bool BlockReader::keepAside(BlockEntry &e, const Body &body, Vector<BlockEntry> &unread)
{
  if (hasRows(e, body.tag) && !keepWhole(e, body)) {
    return false;
  }
  unread.append(std::move(e));
  return true;
}

void BlockReader::readEntriesInto(FieldTarget &target, Vector<BlockEntry> &unread)
{
  const uint32_t n = entryCount();
  for (uint32_t i = 0; i < n; i++) {
    BlockEntry e;
    Body body;
    if (!readEntry(e, body)) {
      return;
    }
    if (!offer(target, e, body.tag) && !keepAside(e, body, unread)) {
      return;
    }
  }
}

void BlockReader::bag(PropertyBag &bag, BagRefs &refs, Vector<BlockEntry> &unread)
{
  if (refuseSchema("bag")) {
    return;
  }
  BagByName target(lib_.runtime(), bag, refs);
  readEntriesInto(target, unread);
}

/* ---- whole payloads ---- */

namespace {

Status readyFor(const Library &lib, const char *what)
{
  if (lib.busy()) {
    return Status::error(StatusCode::Busy,
                         (std::string(what) + ": the library is busy").c_str());
  }
  if (lib.runtime().hasStickyError()) {
    return Status::error(
        StatusCode::FailedPrecondition,
        (std::string(what) + ": a sticky error is pending; take it first").c_str());
  }
  return Status();
}

/* The block's type, if its data goes through payloads. */
Result<const BlockTypeRegistry::Entry *>
payloadType(const Library &lib, const Datablock &b, const char *what)
{
  const BlockTypeRegistry::Entry *e =
      lib.runtime().ext<BlockTypeRegistry>().find(b.type());
  if (!e || e->info.storage != BlockStorage::Payload) {
    const std::string type = e ? std::string(" (") + e->info.name.c_str() + ")" : std::string();
    return Status::error(StatusCode::Unsupported,
                         (std::string(what) + ": the type of '" + b.name().c_str() + "'" +
                          type + " has no serialize and deserialize")
                             .c_str());
  }
  return e;
}

Status notFound(const char *what)
{
  return Status::error(StatusCode::NotFound,
                       (std::string(what) + ": no such block").c_str());
}

Status badState(const char *what, const Datablock &b, const char *want)
{
  return Status::error(StatusCode::FailedPrecondition,
                       (std::string(what) + ": block '" + b.name().c_str() + "' is " +
                        blockStateName(b.state()) + ", not " + want)
                           .c_str());
}

} // namespace

namespace {

/* Takes the sticky error that a foreign provider left. */
Status outcome(const Library &lib, Status s)
{
  return lib.runtime().hasStickyError() ? lib.runtime().takeStickyError() : s;
}

using ForeachCell = litestl::util::function<void(RefCell &)>;

/* Whether `payload`'s table and the references that `each` visits agree. */
Status compareRefs(const Library &lib,
                   const std::string &what,
                   const BlockPayload &payload,
                   litestl::util::function<Status(ForeachCell)> each)
{
  /* Bit 0: strong, bit 1: weak. */
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  const BlockIdHasher hasher(lib.runtime().newLocalId());
  const auto note = [&](Map<BlockIdKey, int> &to, const RefCell &cell) {
    if (!cell.target.isNull()) {
      const BlockIdKey id = hasher.key(clients.canonical(cell.target));
      const int *have = to.lookup_ptr(id);
      to.add_overwrite(id, (have ? *have : 0) | (isStrong(cell.kind) ? 1 : 2));
    }
  };
  Map<BlockIdKey, int> rows, refs;
  for (const RefCell &cell : payload.refs) {
    note(rows, cell);
  }
  CDCC_TRY(outcome(lib, each([&](RefCell &cell) { note(refs, cell); })));
  const auto differs = [](const Map<BlockIdKey, int> &a, const Map<BlockIdKey, int> &b) {
    for (const auto &pair : a) {
      const int *other = b.lookup_ptr(pair.key);
      if (!other || (pair.value & ~*other)) {
        return true;
      }
    }
    return false;
  };
  if (differs(refs, rows)) {
    return Status::error(
        StatusCode::Internal,
        (what + ": forEachRef reports a reference that serialize didn't write to "
                "the ref table (or of another strength)")
            .c_str());
  }
  if (differs(rows, refs)) {
    return Status::error(StatusCode::Internal,
                         (what +
                          ": serialize wrote a reference that forEachRef doesn't report "
                          "(or of another strength)")
                             .c_str());
  }
  return Status();
}

std::string quoted(const litestl::util::string &name)
{
  return "'" + std::string(name.c_str()) + "'";
}

/* A provider may write what it kept (BlockWriter::repeated), if that is what it would
 * write otherwise. A copy that isn't loads without an error, as an older state. */
Status checkKept(const std::string &what,
                 const BlockPayload &kept,
                 const BlockPayload &fresh)
{
  bool same = kept.bytes.size() == fresh.bytes.size() &&
              std::equal(kept.bytes.begin(), kept.bytes.end(), fresh.bytes.begin()) &&
              kept.refs.size() == fresh.refs.size() &&
              sameSchema(kept.schema, fresh.schema);
  for (int i = 0; same && i < int(kept.refs.size()); i++) {
    same = kept.refs[i].target == fresh.refs[i].target &&
           kept.refs[i].kind == fresh.refs[i].kind;
  }
  return same ? Status()
              : Status::error(StatusCode::Internal,
                              (what + ": serialize wrote something else for a repeated "
                                      "save than for another")
                                  .c_str());
}

} // namespace

Status detail::PayloadAccess::checkRefs(const Library &lib,
                                        BlockHandle h,
                                        const BlockPayload &payload)
{
  const Datablock *b = lib.get(h);
  return compareRefs(lib, b ? quoted(b->name()) : "'?'", payload, [&](ForeachCell fn) {
    return lib.forEachDataRef(h, std::move(fn));
  });
}

Status detail::PayloadAccess::checkRefs(const Library &lib,
                                        BlockHandle h,
                                        const AttachmentTypeRegistry::Entry &type,
                                        const void *data,
                                        const BlockPayload &payload)
{
  const Datablock &b = *lib.get(h);
  return compareRefs(
      lib,
      quoted(b.name()) + ", attachment " + quoted(type.info.name),
      payload,
      [&](ForeachCell fn) {
        const AttachmentProvider p = type.provider.get();
        if (p.hasForeachRef()) {
          RefVisitor v(
              [](void *to, RefCell &cell) { (*static_cast<ForeachCell *>(to))(cell); },
              &fn);
          p.forEachRef(b, data, v);
        }
        return Status();
      });
}

Result<BlockPayload>
detail::PayloadAccess::write(const Library &lib, BlockHandle h, bool repeated)
{
  const Datablock *b = lib.get(h);
  if (!b) {
    return notFound("writePayload");
  }
  if (b->dataState() != BlockState::Live || b->state() == BlockState::Doomed) {
    return badState("writePayload", *b, "Live or InHistory");
  }
  Result<const BlockTypeRegistry::Entry *> type = payloadType(lib, *b, "writePayload");
  if (!type.ok()) {
    return type.status();
  }
  const bool compared = repeated && lib.auditsRelations();
  Result<BlockPayload> fresh = compared ? write(lib, h) : BlockPayload();
  CDCC_TRY(fresh.status());
  BlockWriter out(lib);
  setSubject(out, PayloadKind::Block, (*type)->id, (*type)->info.payloadVersion);
  out.repeated_ = repeated;
  CDCC_TRY(outcome(lib, (*type)->provider.get().serialize(*b, out)));
  Result<BlockPayload> p = take(out, (*type)->info.payloadVersion);
  if (p.ok() && lib.auditsRelations()) {
    CDCC_TRY(checkRefs(lib, h, *p));
    if (compared) {
      CDCC_TRY(checkKept(quoted(b->name()), *p, *fresh));
    }
  }
  return p;
}

Result<BlockPayload>
detail::PayloadAccess::writeAttachment(const Library &lib,
                                       BlockHandle h,
                                       const AttachmentTypeRegistry::Entry &type,
                                       const void *data,
                                       bool repeated)
{
  const bool compared = repeated && lib.auditsRelations();
  Result<BlockPayload> fresh =
      compared ? writeAttachment(lib, h, type, data) : BlockPayload();
  CDCC_TRY(fresh.status());
  BlockWriter out(lib);
  setSubject(out, PayloadKind::Attachment, type.id, type.info.payloadVersion);
  out.repeated_ = repeated;
  CDCC_TRY(outcome(lib, type.provider.get().serialize(*lib.get(h), data, out)));
  Result<BlockPayload> p = take(out, type.info.payloadVersion);
  if (p.ok() && lib.auditsRelations()) {
    CDCC_TRY(checkRefs(lib, h, type, data, *p));
    if (compared) {
      CDCC_TRY(checkKept(quoted(lib.get(h)->name()) + ", attachment " +
                             quoted(type.info.name),
                         *p,
                         *fresh));
    }
  }
  return p;
}

Result<BlockPayload> writePayload(const Library &lib, BlockHandle h)
{
  CDCC_TRY(readyFor(lib, "writePayload"));
  detail::LibraryFiller::Scope scope(lib);
  return detail::PayloadAccess::write(lib, h);
}

Status checkPayloadRefs(const Library &lib, BlockHandle h, const BlockPayload &payload)
{
  CDCC_TRY(readyFor(lib, "checkPayloadRefs"));
  detail::LibraryFiller::Scope scope(lib);
  return detail::PayloadAccess::checkRefs(lib, h, payload);
}

Status readPayload(Library &lib, BlockHandle h, const BlockPayload &payload)
{
  CDCC_TRY(readyFor(lib, "readPayload"));
  const Datablock *b = lib.get(h);
  if (!b) {
    return notFound("readPayload");
  }
  if (b->state() != BlockState::Live) {
    return badState("readPayload", *b, "Live");
  }
  if (b->clientData()) {
    return Status::error(
        StatusCode::FailedPrecondition,
        ("readPayload: block '" + std::string(b->name().c_str()) + "' has data").c_str());
  }
  Result<const BlockTypeRegistry::Entry *> type = payloadType(lib, *b, "readPayload");
  if (!type.ok()) {
    return type.status();
  }
  if (payload.version > (*type)->info.payloadVersion) {
    return Status::error(StatusCode::Unsupported,
                         ("readPayload: '" + std::string(b->name().c_str()) +
                          "' was written by a newer version of its type")
                             .c_str());
  }
  return detail::LibraryFiller::read(lib, h, **type, payload);
}

} // namespace coredcc
