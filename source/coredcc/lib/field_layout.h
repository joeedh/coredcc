#pragma once

/** \file
 * Fields of a schema (docs/plans/2026-12-11-a5-schemas-and-custom-props.md §4.5): a payload
 * written as one record of a litestl record type that a list of defs maps onto, so that
 * the names and types are written once per type in a file, not once per block.
 *
 * A provider keeps a FieldLayout, made once from its Runtime, and changes two calls:
 *
 *     out.bag(bag, refs, unread)      becomes   out.fields(layout, bag, refs, unread)
 *     in.bag(bag, refs, unread)       becomes   in.fields(layout, bag, refs, unread)
 *
 * and raises its payloadVersion. in.fields reads payloads of named entries too, so the
 * files of the type from before the move load with no branch. A provider without a bag
 * per block gives a FieldView instead.
 *
 * How each def kind maps onto a field type is in lib/field_map.h; lib/field_map/ is the only
 * code of coredcc that names one. docs/schemas.md ("What a read forgives") says what a read
 * forgives, and docs/file-format.md gives the bytes.
 */

#include "coredcc/lib/block.h"
#include "coredcc/lib/payload_schema.h"
#include "coredcc/props/def.h"

#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <memory>
#include <span>
#include <string_view>

namespace coredcc {

class NameTable;
class Runtime;

/**
 * The record type a list of defs maps onto, and the defs. Made once, kept by a provider as
 * a member (not a static: it belongs to one Runtime, whose names a pointer's parts use).
 * Copies share the schema.
 */
class FieldLayout {
public:
  /**
   * Maps `defs` onto a record type named `typeName`, a field per def in their order, each
   * named by the def's API name. InvalidArgument for a def that doesn't validate, a
   * Collection (a bag can't hold one), two defs of one name, a list of struct values
   * without fields (litestl refuses an array whose item takes no bytes), or a type name
   * litestl refuses (1 to 1,024 bytes).
   *
   * Each field's meta is its def as data (props/def_data.h), so two layouts whose defs differ
   * in a UI name or a range have different schemas. Also InvalidArgument, naming the def, for
   * one nested deeper than kDefMaxNesting, or whose data passes the 64 KiB a meta holds.
   */
  static Result<FieldLayout> make(const Runtime &rt,
                                  std::string_view typeName,
                                  litestl::util::Vector<PropertyDef> defs);
  /**
   * The same, with data[i], where it isn't Undefined, as field i's meta in place of defs[i]
   * as data: for a def that defFromValue built from a newer build's data (its `ignored`),
   * which keeps what this build doesn't know until it is edited here. InvalidArgument,
   * naming the def, for data[i] that isn't def data (defFromValue refuses it) or is of
   * another kind or name than defs[i].
   *
   * `names`, when given, names the targets the Runtime doesn't (a Library's fileNames(), or
   * the table fieldDefs gave with the defs), in each field's meta and in its pointers'
   * `type` meta. A target with a name in neither is written by its raw id.
   */
  static Result<FieldLayout> make(const Runtime &rt,
                                  std::string_view typeName,
                                  litestl::util::Vector<PropertyDef> defs,
                                  std::span<const PropValue> data,
                                  const NameTable *names = nullptr);

  /** Empty: no defs and no schema. */
  FieldLayout() = default;

  bool valid() const
  {
    return bool(schema_);
  }
  int size() const
  {
    return int(defs_.size());
  }
  const PropertyDef &def(int i) const
  {
    return defs_[i];
  }
  /** The index of the def called `name`, or -1. */
  int indexOf(std::string_view name) const;
  /** The schema a payload of these fields has, when it has no unread fields. */
  const SchemaPtr &schema() const
  {
    return schema_;
  }
  const Runtime *runtime() const
  {
    return rt_;
  }
  const litestl::util::string &typeName() const
  {
    return typeName_;
  }

  /**
   * The def `field` was once called `oldName` (plan A5 §4.6, level 2): BlockReader::fields
   * gives a top-level field or named entry stored as `oldName` to it, in both payload
   * shapes, and BlockWriter::fields writes it by its current name. Call it before the
   * layout is used; a def may have several former names (a field renamed twice).
   *
   * Refused, and not kept: a `field` that isn't one of the defs, an `oldName` that is empty,
   * holds a NUL, is the name of a def (whose own field it would take), or is already a
   * former name. The first refusal is kept in status(), and fields() then fails with
   * Internal, so a provider's mistake shows at its first read or write.
   */
  FieldLayout &formerly(std::string_view field, std::string_view oldName);
  struct Alias {
    litestl::util::string field;
    litestl::util::string formerly;
  };
  std::span<const Alias> aliases() const
  {
    return {aliases_.data(), size_t(aliases_.size())};
  }
  /** Ok, or the first former name formerly() refused. */
  const Status &status() const
  {
    return status_;
  }
  /** The index of the def that takes a field stored as `name`: the def of that name, or
   * the one that names it as a former name; -1 for none. */
  int takerOf(std::string_view name) const;

  /** The schema of a record with one field, a pointer: how a reader tells a pointer's
   * Struct from a struct value's. Internal. */
  const SchemaPtr &pointerSchema() const
  {
    return pointer_;
  }

  /** A layout of at least this many defs finds names through an index (a sorted table of
   * name hashes, shared by copies); a smaller one scans its defs. */
  static constexpr int kIndexFrom = 16;

private:
  struct NameIndex;
  /* Builds index_ from the defs: -1, or the position of a def whose name an earlier has. */
  int makeIndex();
  /* The def that takes `name` by index_ (its own name or a former one), or -1. */
  int indexed(std::string_view name) const;
  const char *nameAt(int def, int alias) const;

  const Runtime *rt_ = nullptr;
  litestl::util::string typeName_;
  litestl::util::Vector<PropertyDef> defs_;
  SchemaPtr schema_;
  SchemaPtr pointer_; /* the Runtime's one (field_map/types.cc) */
  litestl::util::Vector<Alias> aliases_;
  Status status_;
  /* Null below kIndexFrom defs. Copies share it; formerly() makes a new one. */
  std::shared_ptr<const NameIndex> index_;
};

/**
 * What BlockWriter::fields writes from and BlockReader::fields reads into, in place of a
 * PropertyBag and its BagRefs: one field per def of the layout, in its order. For a
 * provider that keeps its values some other way (custom properties, a host's table of C++
 * fields), so it needs no bag per block.
 */
class FieldView {
public:
  /** The layout's size: Internal otherwise. */
  virtual int count() const = 0;
  /** Whether field i is written. */
  virtual bool isSet(int i) const = 0;
  /**
   * Field i as a file holds it: a pointer into a block names the block of its cell, and one
   * whose cell is null is Undefined (absent, inside a list). An Enum or Flags of a dynamic
   * def may be given as its keys (props/value_io.h, storedValue) or as its number.
   */
  virtual PropValue stored(int i) const = 0;
  /** Field i's cells: one per pointer into a block that stored(i) holds, in visitPointers'
   * order. Their kinds are the rows' kinds. Valid until the next call. */
  virtual std::span<const RefCell> cells(int i) const = 0;
  /**
   * A read sets field i to `value`, which the layout's def has coerced (a dynamic def
   * resolved with owner()). Its pointers into blocks name their blocks: keep a cell for
   * each, as BagRefs does. False to refuse it: it goes to unread. A name that appears
   * twice in a payload may set a field twice; the last one stands.
   */
  virtual bool set(int i, const PropValue &value) = 0;
  /**
   * A read leaves field i not set, as a fresh view has it. Called for a required pointer
   * that the payload holds as set to null: a pointer with no parts, or one whose row a save
   * nulled. It may follow a set() of the same field from an earlier field of its name (or
   * of a former name), which it undoes, since the last one stands. (An Optional pointer
   * gets set() with Undefined.)
   */
  virtual void unset(int i) = 0;
  /**
   * Whether a read gives field i to set() as stored: decoded by the field's type alone (a
   * number as its bits, NaN and values outside the def's range included; a vector as its
   * components; a static Enum matched by key to the layout def's item value, or its key as a
   * String when no item has it), without the def's coercion and its check that nothing was
   * lost. The view then decides what it takes. False by default.
   */
  virtual bool takesStored(int i) const
  {
    (void)i;
    return false;
  }
  /**
   * Whether a read keeps the file's fields that no def of the layout takes and that the
   * record leaves out (their presence bit clear), as kept fields in kKeptFieldTag's absent
   * form, so a write of them gives back the schema read. For a view that writes back what
   * it can't read, such as an object waiting for its transform type. False by default:
   * such a field is dropped.
   */
  virtual bool keepsAbsent() const
  {
    return false;
  }
  /**
   * Whether a read goes by position when the payload's schema ends in exactly this layout's
   * schema (its record name, and each field's name, def and type): those last fields are
   * the layout's own, and every field before them is kept whole, offered to no def. That is
   * a payload this build wrote, through an undo, a copy or a reload, so what it kept stays
   * kept although a def of this build would take it by its name. Any other schema is read
   * by name. For a view whose kept fields may be named like its own (an object: a field an
   * upgrade renamed onto an own field's name, or one kept under another transform type).
   * False by default: every read is by name.
   */
  virtual bool byPosition() const
  {
    return false;
  }
  /**
   * Whether def i, in a read by name, takes only the last field of the payload's schema
   * that its name or a former name maps to: every earlier one is kept whole, offered to no
   * def, shown to no migrator, though i would take it. For a field whose writer writes it
   * present whenever it keeps a field of that name (an object's own fields), so the last one
   * is the writer's own and the earlier ones are kept fields. When that last one is absent
   * from a payload, i takes nothing: it keeps its default. Asked only of a view whose
   * byPosition() is true. False by default: each field of the name is offered to i in turn,
   * an accepted one is consumed, and the last accepted stands.
   */
  virtual bool lastOfName(int i) const
  {
    (void)i;
    return false;
  }
  /** What a dynamic def's hook gets as its owner: the object the fields are of, as a bag's
   * owner is. Null by default, which a hook must take (it gets null for a def it resolves
   * with no owner too); a view of a type with dynamic defs returns its object. */
  virtual const void *owner() const
  {
    return nullptr;
  }

protected:
  ~FieldView() = default;
};

} // namespace coredcc
