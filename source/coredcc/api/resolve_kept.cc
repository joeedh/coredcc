#include "coredcc/api/resolve_kept.h"

#include "coredcc/api/struct.h"
#include "coredcc/props/pointer_walk.h"

#include <algorithm>
#include <string>

namespace coredcc::detail {

using litestl::util::Vector;

namespace {

struct Check {
  Context &ctx;
  /* The target hashes of the stored view's pointers: as the walk meets them, and sorted. */
  Vector<uint64_t> inOrder;
  Vector<uint64_t> sorted;
  bool isSorted = false;
  /* How many pointers of the new value the walk has met. */
  size_t met = 0;
  /* Where the pointer that failed is, from the member: `[3].to`. */
  std::string where;

  bool has(const StableRef &ref)
  {
    const uint64_t h = targetHash(ref);
    const size_t i = met++;
    if (i < size_t(inOrder.size()) && inOrder[int(i)] == h) {
      return true;
    }
    if (!isSorted) {
      sorted = inOrder;
      std::sort(sorted.data(), sorted.data() + sorted.size());
      isSorted = true;
    }
    return std::binary_search(sorted.data(), sorted.data() + sorted.size(), h);
  }

  Status pointer(const PropertyDef &def, const StableRef &ref)
  {
    if (has(ref)) {
      return Status();
    }
    Result<ResolvedPath> to = resolve(ctx, ref);
    if (!to.ok()) {
      return to.status();
    }
    if (to->kind != ResolvedPath::Kind::Struct) {
      return Status::error(StatusCode::TypeMismatch, "the value isn't a struct");
    }
    const TargetMeta *meta = def.target();
    if (meta && meta->target &&
        !ctx.runtime().ext<ApiRegistry>().isA(to->ptr.type, meta->target))
    {
      return Status::error(StatusCode::TypeMismatch,
                           "the target is of the wrong struct type");
    }
    return Status();
  }

  Status at(const PropertyDef &def, const PropValue &v)
  {
    if (const StableRef *ref = v.tryPointer()) {
      return pointer(def, *ref);
    }
    if (!v.holdsPointer()) {
      return Status();
    }
    Status s;
    if (v.type() == PropValue::Type::List) {
      const PropertyDef *item = def.listMeta() ? def.listMeta()->item.get() : nullptr;
      v.listEach([&](size_t i, const PropValue &x) {
        s = item ? at(*item, x) : Status();
        if (!s.ok()) {
          where = "[" + std::to_string(i) + "]" + where;
        }
        return s.ok();
      });
      return s;
    }
    for (size_t i = 0; s.ok() && i < v.structSize(); i++) {
      const char *name = v.structName(i).c_str();
      const PropertyDef *field = def.structMeta() ? def.structMeta()->find(name) : nullptr;
      s = field ? at(*field, v.structValue(i)) : Status();
      if (!s.ok()) {
        where = std::string(".") + name + where;
      }
    }
    return s;
  }
};

} // namespace

Status checkKeptTargets(Context &ctx,
                        const PropertyDef &def,
                        std::string_view member,
                        const PropValue &value,
                        const PropValue &stored)
{
  Check check{ctx, {}, {}, false, 0, {}};
  visitPointers(stored, [&](const StableRef &ref) {
    check.inOrder.append(targetHash(ref));
    return true;
  });
  Status s = check.at(def, value);
  return s.ok() ? s : placedError(s, std::string(member) + check.where, "");
}

} // namespace coredcc::detail
