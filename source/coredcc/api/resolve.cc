#include "coredcc/api/resolve.h"

#include "coredcc/api/resolve_inside.h"
#include "coredcc/api/resolve_parts.h"

#include "coredcc/base/text.h"
#include "coredcc/lib/library.h"
#include "coredcc/parse/path_cache.h"

#include <cstring>
#include <memory>
#include <optional>
#include <string>

namespace coredcc {

using litestl::util::Vector;

Status detail::atSegment(const PathSegment &seg, const Status &s)
{
  const std::string msg =
      std::string(s.message()) + " (at offset " + std::to_string(seg.offset) + ")";
  Status out = Status::error(s.code(), msg.c_str());
  for (const litestl::util::string &sg : s.suggestions()) {
    out.suggest(sg.c_str());
  }
  return out;
}

namespace detail::resolver {

Status at(const PathSegment &seg, const Status &s)
{
  return detail::atSegment(seg, s);
}

Status err(StatusCode code, const std::string &msg)
{
  return Status::error(code, msg.c_str());
}

/* An item by key: through `find` when the collection has it, which may fail, else
 * `lookup`. Null is no such item. */
Result<PointerRef> findItem(const CollectionAccessor &c,
                            const PointerRef &self,
                            Context &ctx,
                            const KeySegment &key)
{
  if (c.find) {
    return c.find(self, ctx, key);
  }
  return c.lookup(self, ctx, key);
}

PointerRef blockPointer(Context &ctx, const OwnerKey &owner);

/* The struct an owner's keys start from: a block's data, or a runtime owner. */
PointerRef ownerRoot(Context &ctx, const ApiRegistry &reg, const OwnerKey &owner)
{
  return owner.kind == OwnerKey::Kind::Block ? blockPointer(ctx, owner)
                                             : reg.runtimeOwner(owner);
}

/* The walk shared by paths and StableRefs: the current struct, its owner and the key
 * from that owner, and what the resolution touched. */
struct Walk {
  Context &ctx;
  ApiRegistry &reg;
  PointerRef cur;
  OwnerKey owner;
  Vector<KeySegment, 2> key;
  ResolvedPath out;
  /** A trailing `.active` names the collection's activeMember. */
  bool forWrite = false;
  /** Why the walk failed, when the data had nothing there. */
  ResolveMiss miss = ResolveMiss::None;

  /* Moves into `next`, reached through member `m` (and an item key). Canonical paths
   * keep no hops that can be reassigned:
   * - crossing into another owner restarts the key there, so `next` must be that
   *   owner's root struct (its type comes from the owner when unset);
   * - a settable pointer inside one owner restarts from its `address`;
   * - collection items and fixed pointers append to the key. */
  Status enter(PointerRef next, const ApiMember &m, const KeySegment *itemKey)
  {
    if (m.kind() == MemberKind::Pointer && m.pointer().anyBlock) {
      return enterBlock(next, m);
    }
    if (!next.owner.isNull() && !(next.owner == owner)) {
      const PointerRef root = ownerRoot(ctx, reg, next.owner);
      if (root.isNull() || root.data != next.data) {
        return err(
            StatusCode::Unsupported,
            std::string("'") + m.name() +
                "' returned a struct of another owner that isn't the owner's root; "
                "return the root, or leave the owner unset");
      }
      if (!next.type) {
        next.type = root.type;
      }
      owner = next.owner;
      key.clear();
    } else if (m.kind() == MemberKind::Pointer && m.pointer().address) {
      StableRef a = m.pointer().address(cur, ctx, next);
      if (a.owner.isNull()) {
        return err(StatusCode::Internal,
                   std::string("pointer '") + m.name() +
                       "': its address callback gave no owner");
      }
      owner = a.owner;
      key.clear();
      for (const KeySegment &k : a.key) {
        key.append(k);
      }
    } else if (m.kind() == MemberKind::Pointer && m.pointer().set) {
      return err(
          StatusCode::Unsupported,
          std::string("pointer '") + m.name() +
              "' is settable and points inside its own owner: give it an address "
              "callback, so paths through it don't depend on where it points later");
    } else {
      key.append(KeySegment::member(m.name()));
      if (itemKey) {
        key.append(*itemKey);
      }
    }
    next.owner = owner;
    cur = next;
    return Status();
  }

  /* enter() through an any-block pointer: the target's struct checked, and the key restarted
   * at its block, also the holder's own. Not inlined, so that walkPath's frame doesn't grow. */
  CDCC_RESOLVE_NOINLINE Status enterBlock(const PointerRef &next, const ApiMember &m);

  void touch(const char *member)
  {
    out.touched.append(PathTouch{owner, lsString(member)});
  }

  /* Tells a running exec's drift hash where a step led: the owner and key it is at now
   * (rerun-determinism plan §4.3). */
  void noteStep(ReadKind kind)
  {
    Runtime &rt = ctx.runtime();
    if (!rt.readsNoted()) {
      return;
    }
    uint64_t h = owner.computeHash();
    for (const KeySegment &k : key) {
      h = foldHash(h, uint64_t(k.kind));
      h = foldHash(h,
                   k.kind == KeySegment::Kind::Handle ? k.handle
                                                      : detail::fnv1a64(k.text.c_str()));
    }
    rt.noteRead(kind, h);
  }

  ResolvedPath finish(ResolvedPath::Kind kind, const ApiMember *m)
  {
    out.kind = kind;
    out.ptr = cur;
    out.member = m;
    out.canonical.owner = owner;
    for (const KeySegment &k : key) {
      out.canonical.key.append(k);
    }
    if (m) {
      out.canonical.key.append(KeySegment::member(m->name()));
    } else {
      out.canonical.type = cur.type;
    }
    return std::move(out);
  }
};

StructId pointerTargetType(const ApiMember &m, const PointerRef &target)
{
  if (target.type) {
    return target.type;
  }
  if (m.pointer().target) {
    return m.pointer().target;
  }
  return m.pointer().refine ? m.pointer().refine(target) : StructId();
}

/* What of a def a dynamic hook gave can change what an exec does: not its UI text.
 * Enum items are summed, since a hook may list them in Library order. */
uint64_t defDriftHash(const PropertyDef &def)
{
  uint64_t h = foldHash(uint64_t(def.kind()), uint64_t(def.access()));
  h = foldHash(h, def.defaultValue().computeHash());
  if (const NumericMeta *n = def.numeric()) {
    for (double d : {n->hardMin, n->hardMax, n->step}) {
      uint64_t bits = 0;
      memcpy(&bits, &d, sizeof(bits));
      h = foldHash(h, bits);
    }
  }
  if (const EnumMeta *e = def.enumMeta()) {
    uint64_t items = 0;
    for (const EnumItem &item : e->items) {
      items += foldHash(detail::fnv1a64(item.key.c_str()), uint64_t(item.value));
    }
    h = foldHash(foldHash(h, uint64_t(e->items.size())), items);
  }
  if (const TargetMeta *t = def.target()) {
    h = foldHash(h, t->target.value);
  }
  return h;
}

/* The member's def with both dynamic hooks applied, for the instance `self`. */
PropertyDef effectiveDef(Context &ctx, const ApiMember &m, const PointerRef &self)
{
  PropertyDef def = m.def().isDynamic() ? m.def().resolved(self.data) : m.def();
  if (m.dynamicFn()) {
    m.dynamicFn()(def, self, ctx);
  }
  if ((m.def().isDynamic() || m.dynamicFn()) && ctx.runtime().readsNoted()) {
    ctx.runtime().noteRead(ReadKind::DynamicDef, defDriftHash(def));
  }
  return def;
}
PropertyDef effectiveDef(Context &ctx, const ResolvedPath &rp)
{
  return effectiveDef(ctx, *rp.member, rp.ptr);
}

CDCC_RESOLVE_NOINLINE Status checkAnyBlock(Context &ctx,
                                           const ApiMember &m,
                                           const PointerRef &holder,
                                           StructId type)
{
  /* The def on the heap: a resolve can be deep in nested script commands. */
  const std::unique_ptr<PropertyDef> def(new PropertyDef(effectiveDef(ctx, m, holder)));
  const TargetMeta *t = def->target();
  if (!t || !t->target || !type || !ctx.runtime().ext<ApiRegistry>().isA(type, t->target)) {
    return err(StatusCode::TypeMismatch,
               std::string("pointer '") + m.name() + "': the target is of the wrong struct type");
  }
  return Status();
}

Status Walk::enterBlock(const PointerRef &next, const ApiMember &m)
{
  if (next.owner.kind != OwnerKey::Kind::Block) {
    return err(StatusCode::Internal,
               std::string("pointer '") + m.name() + "' points to any block: its getter " +
                   "must give the block as the target's owner");
  }
  CDCC_TRY(checkAnyBlock(ctx, m, cur, next.type));
  const PointerRef root = ownerRoot(ctx, reg, next.owner);
  if (root.isNull() || root.data != next.data) {
    return err(StatusCode::Unsupported,
               std::string("'") + m.name() +
                   "' returned a struct of another owner that isn't the owner's root; "
                   "return the root, or leave the owner unset");
  }
  owner = next.owner;
  key.clear();
  cur = next;
  cur.type = next.type ? next.type : root.type;
  cur.owner = owner;
  return Status();
}

/* The value of one of an enum's or flags' items. */
std::optional<int64_t> itemValue(const PropertyDef &def, std::string_view key)
{
  const EnumMeta *em = def.enumMeta();
  const EnumItem *item = em ? em->findKey(key) : nullptr;
  return item ? std::optional<int64_t>(item->value) : std::nullopt;
}

/* With `through`, a path that ends at a Pointer member is its target. */
Result<ResolvedPath> walkPath(Walk &w, const Path &path, bool through = false)
{
  const int n = path.size();
  int i = 0;
  while (i < n) {
    const PathSegment &seg = path[i];
    if (seg.kind != SegmentKind::Member) {
      return at(
          seg,
          err(StatusCode::InvalidArgument, "a subscript needs a collection or vector"));
    }
    const ApiMember *m = w.reg.findMember(w.cur.type, seg.text.c_str());
    if (!m) {
      w.miss = ResolveMiss::NoMember;
      return at(seg, w.reg.unknownMember(w.cur.type, seg.text.c_str()));
    }
    w.touch(m->name());
    const bool last = i + 1 == n;
    switch (m->kind()) {
    case MemberKind::Value: {
      if (last) {
        return w.finish(ResolvedPath::Kind::Member, m);
      }
      if (m->def().kind() == PropKind::List || m->def().kind() == PropKind::StructValue) {
        /* Into the value. Item and field defs are fixed, so the static def serves a
         * dynamic member too. */
        int failedAt = i + 1;
        if (Status s = detail::insideSteps(m->def(), path, i + 1, w.out.inside, failedAt);
            !s.ok())
        {
          return at(path[failedAt], s);
        }
        return w.finish(ResolvedPath::Kind::Inside, m);
      }
      const PathSegment &sub = path[i + 1];
      if (i + 2 != n) {
        return at(path[i + 2],
                  err(StatusCode::InvalidArgument,
                      std::string("nothing can follow '") + m->name() + "[...]'"));
      }
      const int comps = componentCount(m->def().kind());
      if (sub.kind == SegmentKind::Index && comps > 1) {
        if (sub.index >= comps) {
          return at(sub,
                    err(StatusCode::OutOfRange,
                        std::string("'") + m->name() + "' has " + std::to_string(comps) +
                            " components"));
        }
        w.out.component = int(sub.index);
        return w.finish(ResolvedPath::Kind::Component, m);
      }
      if (sub.kind == SegmentKind::EnumKey &&
          (m->def().kind() == PropKind::Enum || m->def().kind() == PropKind::Flags))
      {
        const std::optional<int64_t> value =
            m->isDynamic() ? itemValue(effectiveDef(w.ctx, *m, w.cur), sub.text.c_str())
                           : itemValue(m->def(), sub.text.c_str());
        if (!value) {
          return at(sub,
                    err(StatusCode::NotFound,
                        std::string("'") + m->name() + "' has no key '" +
                            sub.text.c_str() + "'"));
        }
        w.out.enumKey = sub.text;
        w.out.enumValue = *value;
        return w.finish(ResolvedPath::Kind::EnumKey, m);
      }
      return at(sub,
                err(StatusCode::InvalidArgument,
                    std::string("'") + m->name() + "' (" + propKindName(m->def().kind()) +
                        ") has no members or components"));
    }
    case MemberKind::Pointer: {
      if (last && !through) {
        return w.finish(ResolvedPath::Kind::Member, m);
      }
      const bool fromRuntime = w.owner.kind == OwnerKey::Kind::Runtime;
      PointerRef target = m->pointer().get(w.cur, w.ctx);
      if (target.isNull()) {
        if (fromRuntime) {
          w.ctx.runtime().noteRead(ReadKind::RuntimeHop, 0);
        }
        w.miss = ResolveMiss::NullPointer;
        return at(path[last ? i : i + 1],
                  err(StatusCode::NotFound,
                      std::string("pointer '") + m->name() + "' is null"));
      }
      if (Status s = w.enter(target, *m, nullptr); !s.ok()) {
        return at(seg, s);
      }
      if (fromRuntime) {
        w.noteStep(ReadKind::RuntimeHop);
      }
      if (!w.cur.type) {
        w.cur.type = pointerTargetType(*m, w.cur);
      }
      i++;
      break;
    }
    case MemberKind::Collection: {
      if (last) {
        return w.finish(ResolvedPath::Kind::Member, m);
      }
      const CollectionAccessor &c = m->collection();
      const PathSegment &sub = path[i + 1];
      const bool fromRuntime = w.owner.kind == OwnerKey::Kind::Runtime;
      PointerRef item;
      if (sub.kind == SegmentKind::Member && strcmp(sub.text.c_str(), "length") == 0) {
        if (i + 2 != n) {
          return at(path[i + 2],
                    err(StatusCode::InvalidArgument, "nothing can follow '.length'"));
        }
        return w.finish(ResolvedPath::Kind::Length, m);
      }
      if (sub.kind == SegmentKind::Member && strcmp(sub.text.c_str(), "active") == 0) {
        if (!c.active) {
          return at(sub,
                    err(StatusCode::Unsupported,
                        std::string("'") + m->name() + "' has no active item"));
        }
        if (c.activeMember.size() > 0) {
          w.touch(
              c.activeMember.c_str()); /* a write to it changes what this path means */
          if (w.forWrite && i + 2 == n) {
            const ApiMember *am = w.reg.findMember(w.cur.type, c.activeMember.c_str());
            if (!am || am->kind() != MemberKind::Pointer) {
              return at(sub,
                        err(StatusCode::Internal,
                            std::string("'") + m->name() + "': its activeMember '" +
                                c.activeMember.c_str() + "' isn't a pointer member"));
            }
            return w.finish(ResolvedPath::Kind::Member, am);
          }
        }
        item = c.active(w.cur, w.ctx);
      } else if (sub.kind == SegmentKind::Index) {
        const int64_t len = c.length(w.cur, w.ctx);
        if (sub.index >= len) {
          return at(sub,
                    err(StatusCode::OutOfRange,
                        std::string("index ") + std::to_string(sub.index) + " past '" +
                            m->name() + "' (length " + std::to_string(len) + ")"));
        }
        item = c.at(w.cur, w.ctx, sub.index);
      } else if (sub.kind == SegmentKind::StringKey || sub.kind == SegmentKind::HandleKey)
      {
        const KeySegment key = sub.kind == SegmentKind::StringKey
                                   ? KeySegment::stringKey(sub.text.c_str())
                                   : KeySegment::ofHandle(sub.index);
        Result<PointerRef> found = findItem(c, w.cur, w.ctx, key);
        if (!found.ok()) {
          return at(sub, found.status());
        }
        item = *found;
      } else if (sub.kind == SegmentKind::Member) {
        Status s = err(StatusCode::NotFound,
                       std::string("collection '") + m->name() + "' has no member '" +
                           sub.text.c_str() + "' (only .active and .length)");
        Suggester sg(sub.text.c_str());
        sg.consider("active");
        sg.consider("length");
        sg.addTo(s);
        return at(sub, s);
      } else {
        return at(sub,
                  err(StatusCode::InvalidArgument,
                      std::string("'") + m->name() +
                          "' takes [index], [\"key\"], [#handle], .active or .length"));
      }
      const bool active =
          sub.kind == SegmentKind::Member && strcmp(sub.text.c_str(), "active") == 0;
      if (item.isNull()) {
        if (active || fromRuntime) {
          w.ctx.runtime().noteRead(active ? ReadKind::Active : ReadKind::RuntimeHop, 0);
        }
        if (active) {
          w.miss = ResolveMiss::NoActive;
          return at(sub,
                    err(StatusCode::NotFound,
                        std::string("'") + m->name() + "' has no active item now"));
        }
        return at(sub,
                  err(StatusCode::NotFound,
                      std::string("no such item in '") + m->name() + "'"));
      }
      const KeySegment k = c.keyOf(w.cur, w.ctx, item);
      if (k.kind == KeySegment::Kind::Member) {
        return at(sub,
                  err(StatusCode::Internal,
                      std::string("collection '") + m->name() +
                          "': keyOf must return a string key or a handle"));
      }
      if (Status s = w.enter(item, *m, &k); !s.ok()) {
        return at(sub, s);
      }
      if (active || fromRuntime) {
        w.noteStep(active ? ReadKind::Active : ReadKind::RuntimeHop);
      }
      if (!w.cur.type) {
        w.cur.type = c.itemStruct;
      }
      i += 2;
      break;
    }
    }
  }
  return w.finish(ResolvedPath::Kind::Struct, nullptr);
}

/* At the root, or where the prefix is, which a path from the root doesn't use. */
Result<Walk *> startAtRoot(Context &ctx, Walk &w, bool fromRoot)
{
  w.cur = ctx.root();
  w.owner = ctx.root().owner;
  if (ctx.hasPrefix() && !fromRoot) {
    Walk pw{ctx, w.reg, ctx.root(), ctx.root().owner, {}, {}};
    Result<ResolvedPath> base = ctx.prefix() ? walkPath(pw, *ctx.prefix(), true)
                                             : resolve(ctx, *ctx.prefixAddress());
    if (!base.ok()) {
      return base.status();
    }
    if (base->kind != ResolvedPath::Kind::Struct) {
      return err(StatusCode::InvalidArgument, "the context prefix must name a struct");
    }
    w.cur = base->ptr;
    w.owner = base->canonical.owner;
    w.key = base->canonical.key;
    w.out.touched = base->touched;
  }
  return &w;
}

PointerRef blockPointer(Context &ctx, const OwnerKey &owner)
{
  Library *lib = ctx.library();
  if (!lib || owner.kind != OwnerKey::Kind::Block) {
    return PointerRef();
  }
  const BlockHandle h = lib->find(owner.block);
  const Datablock *b = lib->get(h);
  if (!b) {
    return PointerRef();
  }
  const BlockTypeRegistry::Entry *e =
      ctx.runtime().ext<BlockTypeRegistry>().find(b->type());
  void *data = lib->data(h); /* null unless Live */
  if (!e || !data) {
    return PointerRef();
  }
  return PointerRef{data, e->info.dataStruct, owner};
}

/* NotFound for a key of a StableRef that names no item: `"name"` or `#handle`. Not
 * inlined, so that its strings aren't in the walk's frame. */
CDCC_RESOLVE_NOINLINE Status noItem(const KeySegment &k, const char *collection)
{
  const std::string key = k.kind == KeySegment::Kind::Handle
                              ? "#" + std::to_string(k.handle)
                              : "\"" + std::string(k.text.c_str()) + "\"";
  return err(StatusCode::NotFound,
             "resolve: no item " + key + " in '" + collection + "'");
}

} // namespace detail::resolver

using namespace detail::resolver;

namespace {

Result<ResolvedPath>
resolvePath(Context &ctx, const Path &path, bool forWrite, ResolveMiss *miss = nullptr)
{
  Walk w{ctx, ctx.runtime().ext<ApiRegistry>(), {}, {}, {}, {}};
  Result<Walk *> started = startAtRoot(ctx, w, path.fromRoot);
  if (!started.ok()) {
    return started.status();
  }
  w.forWrite = forWrite;
  Result<ResolvedPath> out = walkPath(w, path);
  if (miss) {
    *miss = out.ok() ? ResolveMiss::None : w.miss;
  }
  return out;
}

Result<ResolvedPath> resolvePath(Context &ctx, std::string_view path, bool forWrite)
{
  Result<PathPtr> p = ctx.runtime().ext<PathCache>().get(path);
  if (!p.ok()) {
    return p.status();
  }
  return resolvePath(ctx, **p, forWrite);
}

} // namespace

Result<ResolvedPath> resolve(Context &ctx, const Path &path)
{
  return resolvePath(ctx, path, false);
}

Result<ResolvedPath> resolve(Context &ctx, std::string_view path)
{
  return resolvePath(ctx, path, false);
}

Result<ResolvedPath> resolve(Context &ctx, const Path &path, ResolveMiss *miss)
{
  return resolvePath(ctx, path, false, miss);
}

Result<ResolvedPath> resolveForWrite(Context &ctx, const Path &path)
{
  return resolvePath(ctx, path, true);
}

Result<ResolvedPath> resolveForWrite(Context &ctx, std::string_view path)
{
  return resolvePath(ctx, path, true);
}

Result<ResolvedPath> resolve(Context &ctx, const StableRef &ref)
{
  if (ref.isNull()) {
    return err(StatusCode::InvalidArgument, "resolve: a null StableRef");
  }
  ApiRegistry &reg = ctx.runtime().ext<ApiRegistry>();
  PointerRef start = ref.owner.kind == OwnerKey::Kind::Block
                         ? blockPointer(ctx, ref.owner)
                         : reg.runtimeOwner(ref.owner);
  if (start.isNull()) {
    return err(StatusCode::NotFound,
               "resolve: the owner is gone (deleted, detached, or not registered): " +
                   ref.toString());
  }
  Walk w{ctx, reg, start, ref.owner, {}, {}};
  const int n = int(ref.key.size());
  for (int j = 0; j < n; j++) {
    const KeySegment &seg = ref.key[j];
    if (seg.kind != KeySegment::Kind::Member) {
      return err(StatusCode::InvalidArgument,
                 "resolve: a key where a member was expected");
    }
    const ApiMember *m = reg.findMember(w.cur.type, seg.text.c_str());
    if (!m) {
      return reg.unknownMember(w.cur.type, seg.text.c_str());
    }
    w.touch(m->name());
    const bool last = j + 1 == n;
    if (m->kind() == MemberKind::Value || (last && m->kind() == MemberKind::Collection) ||
        (last && m->kind() == MemberKind::Pointer && !ref.type))
    {
      if (!last) {
        return err(StatusCode::InvalidArgument,
                   std::string("resolve: '") + m->name() + "' has no members");
      }
      return w.finish(ResolvedPath::Kind::Member, m);
    }
    if (m->kind() == MemberKind::Pointer) {
      /* A trailing pointer is followed when the ref addresses a struct (has a type). */
      PointerRef target = m->pointer().get(w.cur, ctx);
      if (target.isNull()) {
        return err(StatusCode::NotFound,
                   std::string("resolve: pointer '") + m->name() + "' is null");
      }
      CDCC_TRY(w.enter(target, *m, nullptr));
      if (!w.cur.type) {
        w.cur.type = pointerTargetType(*m, w.cur);
      }
      continue;
    }
    if (j + 1 >= n || ref.key[j + 1].kind == KeySegment::Kind::Member) {
      return err(StatusCode::InvalidArgument,
                 std::string("resolve: collection '") + m->name() +
                     "' needs an item key");
    }
    const KeySegment &k = ref.key[j + 1];
    Result<PointerRef> found = findItem(m->collection(), w.cur, ctx, k);
    if (!found.ok()) {
      return Status::error(
          found.status().code(),
          (std::string("resolve: '") + m->name() + "': " + found.status().message())
              .c_str());
    }
    PointerRef item = *found;
    if (item.isNull()) {
      return noItem(k, m->name());
    }
    CDCC_TRY(w.enter(item, *m, &k));
    if (!w.cur.type) {
      w.cur.type = m->collection().itemStruct;
    }
    j++;
  }
  if (ref.type && !reg.isA(w.cur.type, ref.type)) {
    return err(StatusCode::TypeMismatch, "resolve: the target is of another struct type");
  }
  return w.finish(ResolvedPath::Kind::Struct, nullptr);
}

Result<StableRef> canonicalize(Context &ctx, const Path &path)
{
  Result<ResolvedPath> rp = resolve(ctx, path);
  if (!rp.ok()) {
    return rp.status();
  }
  if (rp->canonical.owner.isNull()) {
    return err(StatusCode::FailedPrecondition,
               "canonicalize: the path has no owner (the context root needs one)");
  }
  return std::move(rp->canonical);
}

} // namespace coredcc
