#pragma once

/** \file
 * Payloads: the bytes of one block's data, and the table of the references in it
 * (architecture §8a). Files, duplication and snapshots all go through these.
 *
 * A payload holds no BlockId, by convention: it holds indices into its ref table, which
 * the library stores beside it. Remapping, garbage collection and placeholders then work
 * on the table without the client's code.
 */

#include "coredcc/base/bytes.h"
#include "coredcc/lib/bag_refs.h"
#include "coredcc/lib/block.h"
#include "coredcc/lib/type_names.h"
#include "coredcc/props/bag.h"
#include "coredcc/props/value_io.h"

#include "litestl/util/function.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace coredcc {

class FieldLayout;
class FieldView;
struct FieldDefInfo;
class Library;

/**
 * BlockEntry::unknownTag of an unread field of a payload with a schema (BlockReader::fields):
 * `raw` is the field's type, as the bytes of a record type of that one field after a u32
 * length, then the field's value as RecordReader::skip answered it. `refs` are its rows.
 * Its `value` is Bool true, which marks it as BlockReader::fields's: an entry of this tag
 * read from named entries has no value, and is one of a tag this build doesn't know like
 * any other, so no file can make an entry that BlockWriter::fields would take for a kept
 * field. Never a value's tag (props/value_io.h); BlockWriter::bag writes such an entry as
 * one of an unknown tag, and BlockWriter::fields writes it back as the field it was. One
 * whose bytes aren't a field of that type and those refs fails it with InvalidArgument.
 *
 * A field the record left out (its presence bit clear) that no def takes is kept too, so
 * the schema written back has it where it was: its `value` is Bool false, `raw` the u32
 * length and the type with no value after, and `refs` empty. BlockWriter::fields writes it
 * as left out again; it has no value to give (plainKeptValue, a read by another layout).
 */
inline constexpr uint8_t kKeptFieldTag = 0xff;

/** A named value in a payload. */
struct BlockEntry {
  litestl::util::string name;
  /** Undefined for an entry of a type this build doesn't know. */
  PropValue value;
  /** The blocks the entry references. For a Pointer into a block, the first is the truth
   * for which block; the value's id is a copy. A List or Struct has one for each pointer
   * into a block that it holds, in visitPointers' order. Report these from forEachRef. */
  litestl::util::Vector<RefCell, 1> refs;
  /** Not 0: a type tag this build doesn't know, with its bytes in `raw`; or the tag of a
   * List or Struct that is kept whole: one that holds an item of a tag this build doesn't
   * know, and, from BlockReader::entries, any that has refs (written again from a parsed
   * value, the pointers after one whose block wasn't saved would take the wrong refs). */
  uint8_t unknownTag = 0;
  litestl::util::Vector<uint8_t> raw;
};

namespace detail {
struct UnreadAccess;
}

/**
 * The fields of a payload that a read through BlockReader::fields gave no def: of a later
 * version's, of a type this build doesn't know, or of a value its def wouldn't take. A
 * provider keeps it with its data, reports its references from forEachRef (forEachCell),
 * and gives it to BlockWriter::fields, which writes each field back as it was read.
 *
 * It is opaque. A provider reads it, as BlockEntry, but can't add to it or change it: some
 * of what it holds follows conventions only lib/ knows (a field kept whole, as its type and
 * bytes, has `unknownTag` kKeptFieldTag and those bytes in `raw`), and an entry made
 * outside could break them. Only its references' targets change, by the library.
 */
class UnreadFields {
public:
  UnreadFields() = default;

  bool empty() const
  {
    return entries_.size() == 0;
  }
  /** How many fields it holds. */
  int size() const
  {
    return int(entries_.size());
  }
  /** About what it takes in memory, in bytes, itself included. */
  uint64_t byteSize() const;

  const BlockEntry &operator[](int i) const
  {
    return entries_[i];
  }
  const BlockEntry *begin() const
  {
    return entries_.data();
  }
  const BlockEntry *end() const
  {
    return entries_.data() + entries_.size();
  }

  /** Calls `fn(RefCell &)` for each reference the fields hold: what forEachRef reports. */
  template <class Fn> void forEachCell(Fn &&fn)
  {
    for (BlockEntry &e : entries_) {
      for (RefCell &c : e.refs) {
        fn(c);
      }
    }
  }

  /** The same fields, in order: names, values, tags, kept bytes, and each reference's kind
   * and target. */
  bool operator==(const UnreadFields &other) const;

  /**
   * A copy, followed by `plain`: entries a provider decoded itself and keeps beside what a
   * read kept (a transform type's channel values that no channel took). Each must have a
   * value and no unknown tag; its `refs` are the rows of the pointers into blocks its value
   * holds, in visitPointers' order. BlockWriter::fields writes each as a field typed from its
   * value, with no def in its meta, so a later read keeps it as any field without a def.
   * InvalidArgument, naming the entry, for one with an unknown tag (only lib/ makes those:
   * a field kept whole has kKeptFieldTag) or an empty name.
   */
  Result<UnreadFields> withPlain(std::span<const BlockEntry> plain) const;

  /** Drops the fields at `at`: indices into it, ascending, each once. A provider drops a
   * field it has decided no longer stands for anything (a value a newer write replaced).
   * Indices out of order or of range do nothing. */
  void remove(std::span<const int> at);

  /** Gives field `at`, a field kept whole, another name (renamedKeptField: its def's name
   * too; its type, bytes and references as they were). InvalidArgument, with nothing
   * changed, for an index out of range, a field that isn't kept whole, or a bad name. */
  Status rename(int at, const Runtime &rt, std::string_view name);

private:
  friend struct detail::UnreadAccess;
  litestl::util::Vector<BlockEntry> entries_;
  /* The schema of a payload of these fields followed by those of the layout whose schema
   * is `layout_`: the one they were read with, when it is that, or the one last written.
   * BlockWriter::fields reuses it. Any change to the fields drops it. */
  mutable std::shared_ptr<const PayloadSchema> schema_, layout_;
};

namespace detail {
/** Writes a block id as an index into the entry's own refs: 0, 1, 2 and so on, one for
 * each pointer into a block in the order they are written. */
class EntryCodec : public ValueCodec {
public:
  using ValueCodec::ValueCodec;
  void writeBlockId(BytesWriter &out, const BlockId &id) override;
  void readBlockId(BytesReader &in, BlockId &id) override;
  void chargeKey(BytesReader &in, uint32_t n) override;
  void charge(BytesReader &in, uint64_t bytes) override;
  /** Sets the entry whose body comes next. */
  void begin(const BlockEntry *e)
  {
    entry = e;
    count = 0;
    inOrder = true;
  }
  const BlockEntry *entry = nullptr;
  /** How many ids the entry's body has written or read. */
  uint32_t count = 0;
  /** Whether the indices read were 0, 1, 2 and so on. */
  bool inOrder = true;
  /** Null: no bound. */
  uint64_t *budget = nullptr;
};
struct PayloadAccess;
struct FieldPlan;
struct FieldRead;
struct Collected;
struct MigrationChain;
} // namespace detail

/** What BlockProvider::serialize and AttachmentProvider::serialize write to. */
class BlockWriter {
public:
  explicit BlockWriter(const Library &lib);

  /** The payload's own bytes, for anything but references. */
  BytesWriter &bytes()
  {
    return bytes_;
  }
  /** Adds the reference to the ref table and writes its index. Every reference forEachRef
   * reports must be written, also deleted targets (what a save nulls is the save's job).
   * Writing one twice is fine. */
  void ref(const RefCell &cell);
  /** Writes one entry. A Pointer into a block needs its ref in `e.refs`, and a List or
   * Struct one for each such pointer it holds, in order (Internal otherwise). Reads back
   * with BlockReader::entries. */
  void entries(std::span<const BlockEntry> all);
  /** entries() of one. */
  void entry(const BlockEntry &e)
  {
    entries(std::span<const BlockEntry>(&e, 1));
  }
  /**
   * The bag's set entries, with `unread` (what BlockReader::bag gave) before them. Which
   * block a pointer is into comes from `refs`, which forEachRef reports. A pointer into a
   * block that has no cell there is Internal, and so is a List or StructValue entry that
   * was set without `refs` (BagRefs::inStep).
   */
  void bag(const PropertyBag &bag,
           const BagRefs &refs,
           std::span<const BlockEntry> unread = {});

  /**
   * The bag's set entries as fields of `layout`'s schema (lib/field_layout.h), with `unread`
   * (what BlockReader::fields gave) before them. The bag holds the layout's defs, in
   * its order. The payload then has a schema: the layout's, or, with unread fields, one of
   * those fields and then the layout's.
   *
   * It is the payload's only content: Internal if the provider also calls bytes(), ref(),
   * entries(), bag() or fields() again. Which block a pointer is into comes from
   * `refs`, as for bag(). C++ only.
   */
  void fields(const FieldLayout &layout,
              const PropertyBag &bag,
              const BagRefs &refs,
              const UnreadFields &unread = UnreadFields());
  /** The same from a view in place of a bag and its refs (lib/field_layout.h). */
  void fields(const FieldLayout &layout,
              const FieldView &view,
              const UnreadFields &unread = UnreadFields());

  /**
   * Whether another save of the library follows soon (SaveOptions::repeated). A provider
   * whose payload is costly to make may keep what it wrote, and write those bytes again
   * while its data is unchanged. The reused payload must equal a newly written one: while
   * the library audits (Library::setAuditRelations), it is written both ways, and a
   * difference fails the save with Internal.
   */
  bool repeated() const
  {
    return repeated_;
  }

private:
  friend struct detail::PayloadAccess;
  /**
   * Gives the payload a schema (lib/payload_schema.h); null, the default, for none. The
   * library keeps it with the payload and stores it in files. Nothing checks the bytes
   * against it, so a provider doesn't call it: fields() is how a provider writes a payload
   * that matches its schema. Tests reach it through PayloadAccess::setSchema.
   */
  void setSchema(std::shared_ptr<const PayloadSchema> schema)
  {
    if (fieldsBytes_ >= 0) {
      bytes_.fail(Status::error(StatusCode::Internal,
                                "setSchema after fields: fields gives the payload its schema"));
      return;
    }
    schema_ = std::move(schema);
  }


public:
  /** Opaque. */
  static const litestl::binding::types::Struct<BlockWriter> *defineBindings();

private:
  Result<BlockPayload> take(uint32_t version);
  void writeEntry(const BlockEntry &e);
  /** fields() of either form; `bag` is null for a view. */
  void writeFields(const FieldLayout &layout,
                   const FieldView &view,
                   const PropertyBag *bag,
                   const UnreadFields &unread);

  const Library &lib_;
  BytesWriter bytes_;
  litestl::util::Vector<RefCell> refs_;
  std::shared_ptr<const PayloadSchema> schema_;
  detail::EntryCodec codec_;
  /** After fields(): the bytes and rows it wrote, which must be all there is. -1 before. */
  int64_t fieldsBytes_ = -1;
  int64_t fieldsRows_ = 0;
  /* What the writer writes for (PayloadAccess::setSubject): fields() checks its migrators. */
  PayloadKind subjectKind_ = PayloadKind::Block;
  uint32_t subjectVersion_ = 0;
  TypeId subjectType_;
  bool repeated_ = false;
};

/** What BlockProvider::deserialize and AttachmentProvider::deserialize read from. */
class BlockReader {
public:
  /** Reads `payload`, which must outlive the reader. */
  BlockReader(Library &lib, const BlockPayload &payload);

  /**
   * The payload version it was written with, at most the registered one. After fields()
   * ran the type's migrators on it (lib/payload_migrators.h) and read the result, the
   * registered version instead, so a provider that reads with fields() doesn't branch on
   * the version. A type without migrators gets the stored version: nothing migrated the
   * payload, and a provider that fixes old values by hand can tell old from new.
   */
  uint32_t version() const
  {
    return migrated_ ? subjectVersion_ : payload_.version;
  }
  /** The payload's schema (fields() gives a payload one), or null for none. C++ only. */
  const std::shared_ptr<const PayloadSchema> &schema() const
  {
    return payload_.schema;
  }
  /** After fields(), fails the reader with Internal: fields() reads the whole payload. */
  BytesReader &bytes()
  {
    afterFields("bytes");
    return bytes_;
  }
  /** Sets the cell's target. The cell keeps its own kind. */
  void ref(RefCell &cell);
  /** Appends the entries one BlockWriter::entries() call wrote. A List or Struct that has
   * refs comes whole, as an unknown one does (BlockEntry::unknownTag): keep it, report
   * its refs, and write it again. A block that keeps such a value reads it with bag(). */
  void entries(litestl::util::Vector<BlockEntry> &out);
  /** The same, one at a time. `fn` says whether it kept the entry: one that it only read
   * doesn't count toward the LoadLimits. */
  void entries(litestl::util::function<bool(BlockEntry &)> fn);
  /** Sets the entries into the bag, and the cells of its pointers into blocks. Those no
   * def takes, or whose value it would change (a number out of its range), land in
   * `unread`: keep them, report their refs from forEachRef, and write them again, so a
   * file survives a build that doesn't know them. */
  void bag(PropertyBag &bag, BagRefs &refs, litestl::util::Vector<BlockEntry> &unread);
  /**
   * Reads what BlockWriter::fields wrote into the bag, which holds `layout`'s defs in its
   * order, and the cells of its pointers into blocks. A payload without a schema is read as
   * bag() reads it, so a provider that moved from bag() to fields() reads its older files
   * with no branch. bag() and entries() on a payload with a schema fail with Unsupported.
   *
   * What isn't taken lands in `unread` (UnreadFields): a field no def has (by name), one
   * whose value its def wouldn't take as it is, and one of a type this build doesn't know.
   * Keep them, report their refs from forEachRef, and give them to BlockWriter::fields.
   * A name that appears twice is tried in order: the last that its def takes is the value.
   * A field (or entry) stored under a former name of a def (FieldLayout::formerly) goes to
   * that def, by the same rule: a name and its former name are two fields of one def.
   *
   * The type's migrators (lib/payload_migrators.h) run first, in order, on the payload's
   * fields as a struct value. They run when the library said what the reader reads for,
   * and the payload is of an older version than the type's. The read fails on a gap in
   * the migrator chain (or on a migrator that fails).
   *
   * It must be the only read of the payload: called after anything else read from it, or a
   * second time, it fails with Internal, and so does any read after it. C++ only.
   */
  void fields(const FieldLayout &layout, PropertyBag &bag, BagRefs &refs, UnreadFields &unread);
  /** The same into a view (lib/field_layout.h). Each value is coerced by the layout's def
   * before FieldView::set gets it. */
  void fields(const FieldLayout &layout, FieldView &view, UnreadFields &unread);
  /** The defs the schema's fields carry as meta (lib/read_fields.h), in its order; empty
   * for a payload without a schema. For a provider that reads an older or newer layout by
   * what the writer's defs said, beside fields(). Doesn't read the payload. */
  litestl::util::Vector<FieldDefInfo> fieldDefs() const;
  /** Ok when everything was read, without a failure: what an `assign` checks before it
   * moves what it read in. */
  Status finished() const;
  /** Counts memory that is about to be allocated, so that the load's LoadLimits bound it.
   * False, and a failure, when there isn't that much left. */
  bool charge(uint64_t bytes);
  /** charge, once per load for `key` (memory a provider shares between the blocks of a
   * load, such as a read plan): a second block of the same load that uses it is charged
   * nothing, whatever other Libraries hold. Outside a load, each call charges. The load
   * holds `key` until it ends, so its address isn't reused meanwhile. */
  bool chargeOnce(const std::shared_ptr<const void> &key, uint64_t bytes);
  /** The new data, on success: what the record's clientData becomes. Not null. */
  void setData(void *data)
  {
    data_ = data;
  }
  /** For ids and names. Other blocks may not have their data yet. */
  Library &library() const
  {
    return lib_;
  }

  /** Opaque. */
  static const litestl::binding::types::Struct<BlockReader> *defineBindings();

private:
  friend struct detail::PayloadAccess;
  /** A row of the table by a stored index; null (and a failure) for a bad index. */
  const RefCell *row();
  /** What readEntry read an entry's value from. */
  struct Body {
    uint8_t tag = 0;
    std::span<const uint8_t> bytes;
  };
  bool readEntry(BlockEntry &e, Body &out);
  /** readEntry's second half: `e` has its name and refs, and `raw` is its body. */
  bool readEntryBody(BlockEntry &e, uint8_t tag, std::span<const uint8_t> raw);
  /** Makes `e` an entry kept whole: its value's bytes, and no value. */
  bool keepWhole(BlockEntry &e, const Body &body);
  uint32_t entryCount();
  /** True, failing the reader, when bag() and entries() can't read: Unsupported when the
   * payload has a schema, Internal after fields(). */
  bool refuseSchema(const char *what);
  /** Internal, and true, after fields(), which reads the whole payload. */
  bool afterFields(const char *what);

public:
  /** What fields() sets values into: a bag and its refs, or a view (lib/block_fields.cc).
   * Internal. */
  struct FieldTarget {
    /** The index of the def called `name`, or -1. */
    virtual int indexOf(std::string_view name) const = 0;
    /** Sets entry `at` to `value` unless its def would change it. */
    virtual bool take(int at, const PropValue &value) = 0;
    /** FieldView::keepsAbsent. */
    virtual bool keepsAbsent() const
    {
      return false;
    }
    /** FieldView::byPosition. */
    virtual bool byPosition() const
    {
      return false;
    }
    /** FieldView::lastOfName. */
    virtual bool lastOfName(int at) const
    {
      (void)at;
      return false;
    }

  protected:
    ~FieldTarget() = default;
  };

private:
  /** `unread` keeps the payload's schema when writing them with `layout` gives it. */
  void readFields(const FieldLayout &layout, FieldTarget &target, UnreadFields &unread);
  /** A payload of named entries into the target, as bag() reads one into a bag. */
  void readEntriesInto(FieldTarget &target, litestl::util::Vector<BlockEntry> &unread);
  /** readEntriesInto for fields(), which reads an entry of tag kKeptFieldTag holding a kept
   * field (bag() wrote it) as that field again (readKeptEntry). */
  void readEntriesIntoFields(const FieldLayout &layout,
                             FieldTarget &target,
                             litestl::util::Vector<BlockEntry> &unread);
  bool readKeptEntry(const FieldLayout &layout,
                     FieldTarget &target,
                     const BlockEntry &e,
                     litestl::util::Vector<BlockEntry> &unread);
  /** Whether the target took `e`, an entry whose body had `tag`. */
  bool offer(FieldTarget &target, BlockEntry &e, uint8_t tag);
  /** Whether `e` is an entry a def may take: one whose value this build read whole. */
  bool plainEntry(const BlockEntry &e, uint8_t tag) const;
  /** Appends `e`, which no def took, to `unread`; a List or Struct with refs whole. */
  bool keepAside(BlockEntry &e, const Body &body, litestl::util::Vector<BlockEntry> &unread);

  /* Migration (lib/payload_migrate.cc). */
  /** The migrators to run, none when there is nothing to migrate; false, failing the
   * reader, for a gap in the chain, a newer payload, or a layout with former names for a
   * type with migrators. */
  bool chainOf(const FieldLayout &layout, detail::MigrationChain &out);
  void migrateEntries(const detail::MigrationChain &chain,
                      FieldTarget &target,
                      litestl::util::Vector<BlockEntry> &unread);
  void migrateRecord(const detail::MigrationChain &chain,
                     detail::FieldRead &c,
                     const FieldLayout &layout,
                     const litestl::util::Vector<detail::FieldPlan> *plans,
                     FieldTarget &target,
                     litestl::util::Vector<BlockEntry> &unread);
  /** Runs the chain on the payload's fields, `items` in the payload's order, then gives
   * the result to the target; `keepStored(k, value)` keeps item k unread as stored. */
  bool runChain(const detail::MigrationChain &chain,
                litestl::util::Vector<detail::Collected> &items,
                FieldTarget &target,
                litestl::util::Vector<BlockEntry> &unread,
                const litestl::util::function<bool(int, PropValue &&)> &keepStored);

  Library &lib_;
  const BlockPayload &payload_;
  BytesReader bytes_;
  detail::EntryCodec codec_;
  void *data_ = nullptr;
  bool fieldsRead_ = false;
  bool migrated_ = false; /* fields() ran a chain of migrators and read its result */
  /** What the reader reads for (PayloadAccess::setSubject); version 0: not said. */
  PayloadKind subjectKind_ = PayloadKind::Block;
  uint32_t subjectVersion_ = 0;
  TypeId subjectType_;
};

/** What BlockProvider::duplicate gives its copy to. */
class BlockCopy {
public:
  /** The new data, on success. Not null. */
  void setData(void *data)
  {
    data_ = data;
  }

  /** Opaque. */
  static const litestl::binding::types::Struct<BlockCopy> *defineBindings();

private:
  friend struct detail::PayloadAccess;
  void *data_ = nullptr;
};

/**
 * Serializes a Live or InHistory block's data. Unsupported for a type without serialize
 * and deserialize. With the library's relations audit on, also checkPayloadRefs.
 */
Result<BlockPayload> writePayload(const Library &lib, BlockHandle h);

/**
 * Internal unless the payload's ref table and the provider's forEachRef name the same
 * blocks with the same strengths. A save without the relations audit reports this as an
 * issue.
 */
Status checkPayloadRefs(const Library &lib, BlockHandle h, const BlockPayload &payload);

/**
 * Gives a Live block that has no data yet (a null clientData) the data in `payload`.
 * Unsupported for a payload newer than the registered type.
 *
 * On an error the block still has no data. A provider that returns an error has freed
 * what it made. One that returns ok after the reader failed, or without reading to the
 * end (the next save would lose the rest), gets its data back through `destroy`.
 */
Status readPayload(Library &lib, BlockHandle h, const BlockPayload &payload);

/** Whether a block snapshot can restore the block: the block's type (and each of its
 * persistent attachments' types) has to have `assign`. Returns Unsupported, naming the
 * type, if one doesn't. */
Status checkAssignable(const Library &lib, BlockHandle h);

/**
 * Reads `payload` into the existing data of a block that has it (Live, or InHistory from
 * Live), through the provider's `assign`. Unsupported for a type without it, or a payload
 * newer than the registered type. On an error the provider has changed nothing, unless it
 * broke its contract (Internal: it returned ok without reading to the end).
 *
 * A coredcc.Object takes all the payload holds, its kept fields included, so a payload a host
 * built itself without them leaves the object none (before the object schema, an object kept
 * those it had for another transform type, hidden, when the payload had none).
 */
Status assignPayload(Library &lib, BlockHandle h, const BlockPayload &payload);

/** The payload of the block's persistent attachment of `type`. */
Result<BlockPayload>
writeAttachmentPayload(const Library &lib, BlockHandle h, TypeId type);
/** assignPayload for the block's attachment of `type`, through its provider's `assign`.
 */
Status assignAttachmentPayload(Library &lib,
                               BlockHandle h,
                               TypeId type,
                               const BlockPayload &payload);
/** The types of the block's persistent attachments (those whose type has serialize), in
 * the block's order. Opaque ones aren't among them. */
litestl::util::Vector<TypeId> persistentAttachments(const Library &lib, BlockHandle h);

} // namespace coredcc
