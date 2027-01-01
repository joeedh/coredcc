#pragma once

/* A DriveDoc with block and attachment types of the test's own: any number of cells of
 * any kind, hooks that log the weak targets they are told were lost, and providers that
 * count their enumerations and can be told to fail one. */

#include "drive_doc.h"

#include <functional>
#include <string>
#include <vector>

namespace relations_test {

using namespace drive_test;

/** What the types' hooks saw. */
struct Hooks {
  Runtime *rt = nullptr;
  /** "p:user>lost;" from the provider's hook, "a:user>lost;" from the attachment's. */
  std::string log;
  /** Calls of the providers' and attachments' forEachRef. */
  int enumerations = 0;
  /** The next `failures` enumerations of the block with this name fail (a sticky error).
   */
  std::string failing;
  int failures = 0;
  /** Called from each enumeration, and from the provider's onWeakTargetLost. */
  std::function<void()> onEnumerate;
  std::function<void()> onLost;
};

/** The data of a block or an attachment: any number of cells, of any kind. */
struct Cells {
  std::vector<RefCell> cells;
};

inline void enumerate(Hooks *hooks, const Datablock &b, Cells *c, RefVisitor &v)
{
  hooks->enumerations++;
  if (hooks->onEnumerate) {
    hooks->onEnumerate();
  }
  if (hooks->failures > 0 && hooks->failing == b.name().c_str()) {
    hooks->failures--;
    hooks->rt->setStickyError(Status::error(StatusCode::Internal, "forEachRef threw"));
    return;
  }
  for (RefCell &cell : c->cells) {
    v.visit(cell);
  }
}

/* "test.Item" tells of weak targets lost; "test.Mute" doesn't. */
template <bool Hook> struct ItemProvider {
  Hooks *hooks = nullptr;

  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    enumerate(hooks, b, static_cast<Cells *>(b.clientData()), v);
  }
  void destroy(const Datablock &b)
  {
    delete static_cast<Cells *>(b.clientData());
  }
  void onWeakTargetLost(const Datablock &user, const Datablock &lost)
  {
    hooks->log +=
        std::string("p:") + user.name().c_str() + ">" + lost.name().c_str() + ";";
    if (hooks->onLost) {
      hooks->onLost();
    }
  }
  static lbt::Struct<ItemProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<ItemProvider>(
        Hook ? "test::ItemProvider" : "test::MuteProvider", sizeof(ItemProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    if constexpr (Hook) {
      BIND_STRUCT_METHOD(st, onWeakTargetLost, MARGS("user", "lost"));
    }
    return st;
  }
};

/* "test.Tag" tells of weak targets lost; "test.Quiet" doesn't. */
template <bool Hook> struct TagProvider {
  Hooks *hooks = nullptr;

  void destroy(void *data)
  {
    delete static_cast<Cells *>(data);
  }
  void forEachRef(const Datablock &block, const void *data, RefVisitor &v) const
  {
    enumerate(hooks, block, static_cast<Cells *>(const_cast<void *>(data)), v);
  }
  void onWeakTargetLost(const Datablock &block, void *, const Datablock &lost)
  {
    hooks->log +=
        std::string("a:") + block.name().c_str() + ">" + lost.name().c_str() + ";";
  }
  static lbt::Struct<TagProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<TagProvider>(
        Hook ? "test::TagProvider" : "test::QuietProvider", sizeof(TagProvider));
    BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "data", "visitor"));
    if constexpr (Hook) {
      BIND_STRUCT_METHOD(st, onWeakTargetLost, MARGS("block", "data", "lost"));
    }
    return st;
  }
};

inline const TypeId kItem = TypeId::of("test.Item");
inline const TypeId kMute = TypeId::of("test.Mute");
inline const TypeId kTag = TypeId::of("test.Tag");
inline const TypeId kQuiet = TypeId::of("test.Quiet");

template <class P> void addItemType(Runtime &rt, Hooks &hooks, const char *name)
{
  const std::string impl = std::string(name) + "#provider";
  must(registerImpl<BlockProvider, P>(rt, impl));
  P *p = litestl::alloc::New<P>("provider");
  p->hooks = &hooks;
  Result<Owned<BlockProvider>> owned = own<BlockProvider>(rt, impl, p);
  must(owned.status());
  BlockTypeInfo info;
  info.name = name;
  info.client = ClientId::of(kCoredccClient);
  info.storage = BlockStorage::Transient;
  must(rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).status());
}

template <class P> void addTagType(Runtime &rt, Hooks &hooks, const char *name)
{
  const std::string impl = std::string(name) + "#provider";
  must(registerImpl<AttachmentProvider, P>(rt, impl));
  P *p = litestl::alloc::New<P>("provider");
  p->hooks = &hooks;
  Result<Owned<AttachmentProvider>> owned = own<AttachmentProvider>(rt, impl, p);
  must(owned.status());
  AttachmentTypeInfo info;
  info.name = name;
  info.storage = BlockStorage::Transient;
  must(rt.ext<AttachmentTypeRegistry>().add(info, std::move(owned).value()).status());
}

/** Returns whether `got` equals `want`, and prints the difference if not. */
inline bool sameText(const std::string &got, const std::string &want, const char *what)
{
  if (got == want) {
    return true;
  }
  fprintf(stderr, "%s: got '%s', want '%s'\n", what, got.c_str(), want.c_str());
  return false;
}

/* Before DriveDoc, so the hooks outlive the Library. */
struct HooksHolder {
  Hooks hooks;
};

struct World : HooksHolder, DriveDoc {
  World() : DriveDoc(false)
  {
    hooks.rt = &rt;
    addItemType<ItemProvider<true>>(rt, hooks, "test.Item");
    addItemType<ItemProvider<false>>(rt, hooks, "test.Mute");
    addTagType<TagProvider<true>>(rt, hooks, "test.Tag");
    addTagType<TagProvider<false>>(rt, hooks, "test.Quiet");
  }
  BlockHandle item(const char *name, TypeId type = kItem)
  {
    Result<BlockHandle> h = lib->create(type, name, new Cells());
    must(h.status());
    return *h;
  }
  Cells &cellsOf(BlockHandle h)
  {
    return *static_cast<Cells *>(lib->get(h)->clientData());
  }
  /** Appends a cell, reported. */
  void addCell(BlockHandle owner, std::vector<RefCell> &cells, RefKind kind, BlockId to)
  {
    RefCell cell(kind);
    must(lib->initRef(cell, to));
    cells.push_back(cell);
    lib->noteRefAdded(owner, cells.back());
  }
  std::string name(BlockHandle h)
  {
    return lib->get(h)->name().c_str();
  }
};

} // namespace relations_test
