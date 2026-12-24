#include "coredcc/command/list_commands.h"

#include "coredcc/api/resolve.h"
#include "coredcc/base/kit.h"
#include "coredcc/command/set_property.h"

#include "litestl/binding/binding.h"

#include <string>
#include <utility>

namespace coredcc {

namespace lbt = litestl::binding::types;
using litestl::util::Vector;

namespace {

enum class ListOp { Insert, Remove, Move };

Status err(StatusCode code, const std::string &msg)
{
  return Status::error(code, msg.c_str());
}

/* `v` at place `index`, with the items from there on one further. */
void insertAt(Vector<PropValue> &items, int index, PropValue v)
{
  items.append(std::move(v));
  for (int i = int(items.size()) - 1; i > index; i--) {
    std::swap(items[i], items[i - 1]);
  }
}

int64_t intInput(Context &ctx, const char *name)
{
  const PropValue *v = ctx.inputs()->get(name);
  return v && v->tryInt() ? *v->tryInt() : -1;
}

/* The command of one op. Its edit is a sub-command (core.property.set, or what the
 * member's undo handler runs), so it has nothing of its own to undo. */
template <ListOp Op> struct ListEdit {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    const PropValue *pathValue = ctx.inputs()->get("path");
    const std::string path = pathValue && pathValue->tryString()
                                 ? pathValue->asString().c_str()
                                 : "";
    Result<ResolvedPath> rp = resolveForWrite(ctx, path);
    if (!rp.ok()) {
      return rp.status();
    }
    Result<PropertyDef> def = getMeta(ctx, *rp);
    if (!def.ok()) {
      return def.status();
    }
    if (def->kind() != PropKind::List || !def->listMeta()->item) {
      return err(StatusCode::InvalidArgument,
                 "'" + path + "' is a " + propKindName(def->kind()) + ", not a list");
    }
    CDCC_TRY(checkStoredFits(ctx, *rp));
    /* The stored view: a link to a block that isn't Live stays in its place. */
    Result<PropValue> cur = getStoredValue(ctx, *rp);
    if (!cur.ok()) {
      return cur.status();
    }
    if (cur->isUndefined()) {
      /* An Optional list that is unset isn't an empty one: set an empty list first. */
      return err(StatusCode::FailedPrecondition,
                 "'" + path + "' has no value to change a part of");
    }
    if (cur->type() != PropValue::Type::List) {
      return err(StatusCode::Internal, "'" + path + "' holds a value that isn't a list");
    }
    /* 5. A NoUndo member's write makes no undo step, so this command's record would
     * undo nothing and redo the edit a second time. */
    if (Result<PropertyDef> member = getMemberMeta(ctx, *rp);
        member.ok() && member->hasAccess(PropAccess::NoUndo))
    {
      return err(StatusCode::FailedPrecondition,
                 "'" + path + "' is written without undo: set the whole list");
    }
    const int64_t n = int64_t(cur->listSize());
    Vector<PropValue> items;
    for (int64_t i = 0; i < n; i++) {
      items.append(cur->listItem(size_t(i)));
    }
    const auto outside = [&](const char *name, int64_t i) {
      return err(StatusCode::OutOfRange,
                 std::string(name) + " " + std::to_string(i) + ": '" + path + "' has " +
                     std::to_string(n) + " items");
    };
    int64_t index = intInput(ctx, "index");
    if (Op == ListOp::Insert) {
      index = index == -1 ? n : index;
      const int64_t from = intInput(ctx, "from");
      if (index < 0 || index > n) {
        return outside("index", index);
      }
      if (from < -1 || from >= n) {
        return outside("from", from);
      }
      insertAt(items,
               int(index),
               from == -1 ? def->listMeta()->item->defaultValue()
                          : cur->listItem(size_t(from)));
    } else if (Op == ListOp::Remove) {
      index = index == -1 ? n - 1 : index;
      if (index < 0 || index >= n) {
        return outside("index", index);
      }
      items.remove_at(int(index));
    } else {
      const int64_t from = intInput(ctx, "from");
      index = intInput(ctx, "to");
      if (from < 0 || from >= n) {
        return outside("from", from);
      }
      if (index < 0 || index >= n) {
        return outside("to", index);
      }
      PropValue moved = items[int(from)];
      items.remove_at(int(from));
      insertAt(items, int(index), std::move(moved));
    }
    Result<PropValue> made = PropValue::makeList(std::move(items));
    if (!made.ok()) {
      return made.status();
    }
    /* The def's count range, and the member's undo, are setValueUndo's to apply. */
    CDCC_TRY(setValueUndo(ctx, path, *made));
    return ctx.outputs()->set("index", PropValue::ofInt(index));
  }
  void undo(Context &)
  {
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<ListEdit> *defineBindings()
  {
    auto *st = new lbt::Struct<ListEdit>(Op == ListOp::Insert   ? "coredcc::ListInsertCommand"
                                         : Op == ListOp::Remove ? "coredcc::ListRemoveCommand"
                                                                : "coredcc::ListMoveCommand",
                                         sizeof(ListEdit));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};

template <ListOp Op> Status add(Runtime &rt, CommandDef def)
{
  if (rt.ext<CommandRegistry>().find(def.name().c_str())) {
    return Status();
  }
  def.input(PropertyDef::stringProp("path").access(PropAccess::NotRemembered))
      .output(PropertyDef::intProp("index"));
  return addNativeCommand<ListEdit<Op>>(rt, std::move(def)).status();
}

PropertyDef place(const char *name)
{
  return PropertyDef::intProp(name)
      .defaultValue(PropValue::ofInt(-1))
      .access(PropAccess::NotRemembered);
}

} // namespace

Status registerListCommands(Runtime &rt)
{
  CoreKitScope kitScope(rt);
  CDCC_TRY(add<ListOp::Insert>(rt,
                               CommandDef(kListInsertCommand)
                                   .uiName("Insert Item")
                                   .input(place("index"))
                                   .input(place("from"))));
  CDCC_TRY(add<ListOp::Remove>(
      rt, CommandDef(kListRemoveCommand).uiName("Remove Item").input(place("index"))));
  return add<ListOp::Move>(rt,
                           CommandDef(kListMoveCommand)
                               .uiName("Move Item")
                               .input(place("from"))
                               .input(place("to")));
}

} // namespace coredcc
