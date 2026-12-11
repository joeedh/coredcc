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
 * code of coredcc that names one. docs/values.md ("In files") says what a read forgives.
 */

#include "coredcc/lib/block.h"
#include "coredcc/lib/payload_schema.h"
#include "coredcc/props/def.h"

#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <span>
#include <string_view>

namespace coredcc {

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
   */
  static Result<FieldLayout> make(const Runtime &rt,
                                  std::string_view typeName,
                                  litestl::util::Vector<PropertyDef> defs);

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
   * Field `field` was once called `oldName`. Kept for stage F3 of the plan, which makes a
   * read take a field by its former name; a read in this build ignores it.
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

  /** The schema of a record with one field, a pointer: how a reader tells a pointer's
   * Struct from a struct value's. Internal. */
  const SchemaPtr &pointerSchema() const
  {
    return pointer_;
  }

private:
  const Runtime *rt_ = nullptr;
  litestl::util::string typeName_;
  litestl::util::Vector<PropertyDef> defs_;
  SchemaPtr schema_;
  SchemaPtr pointer_;
  litestl::util::Vector<Alias> aliases_;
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
  /** What a dynamic def's hook gets as its owner. */
  virtual const void *owner() const
  {
    return this;
  }

protected:
  ~FieldView() = default;
};

} // namespace coredcc
