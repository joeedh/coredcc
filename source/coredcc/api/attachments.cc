#include "coredcc/api/attachments.h"

#include "coredcc/lib/attachment.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/type_names.h"

#include <cstring>
#include <string>

namespace coredcc {

namespace {

struct Item {
  const AttachmentTypeRegistry::Entry *type = nullptr;
  void *data = nullptr;
};

/* Calls fn(Item) for each attachment with a data struct, until it returns true. */
template <class Fn> void eachAttachment(const PointerRef &self, Context &ctx, Fn &&fn)
{
  Library *lib = ctx.library();
  if (!lib || self.owner.kind != OwnerKey::Kind::Block) {
    return;
  }
  const AttachmentTypeRegistry &types = ctx.runtime().ext<AttachmentTypeRegistry>();
  bool done = false;
  lib->forEachAttachment(lib->find(self.owner.block), [&](TypeId type, void *data) {
    const AttachmentTypeRegistry::Entry *e = types.find(type);
    if (!done && e && e->info.dataStruct) {
      done = fn(Item{e, data});
    }
  });
}

PointerRef pointerTo(const Item &item)
{
  return item.type ? PointerRef{item.data, item.type->info.dataStruct, OwnerKey()}
                   : PointerRef();
}

/* A registered type of that name, or null. */
const AttachmentTypeRegistry::Entry *typeOf(Runtime &rt, const char *name)
{
  const TypeId type = detail::typeNamed(name);
  return type ? rt.ext<AttachmentTypeRegistry>().find(type) : nullptr;
}

Status noDataStruct(const char *name)
{
  return Status::error(StatusCode::NotFound,
                       (std::string("'") + name + "' isn't listed in '" +
                        kAttachmentsMember + "': its type has no data struct")
                           .c_str());
}

/* Why `name` isn't an item: NotFound with the reason, or an ok null for no reason the
 * collection knows. NotFound in both, so that MemberMayBeMissing passes either. */
Result<PointerRef> whyMissing(const PointerRef &self, Context &ctx, const char *name)
{
  const AttachmentTypeRegistry::Entry *e = typeOf(ctx.runtime(), name);
  if (e && !e->info.dataStruct) {
    return noDataStruct(name);
  }
  const TypeId type = detail::typeNamed(name);
  const Library *lib = ctx.library();
  const BlockHandle h = lib && self.owner.kind == OwnerKey::Kind::Block
                            ? lib->find(self.owner.block)
                            : BlockHandle();
  if (h && type && lib->hasAttachment(h, type) && !lib->attachment(h, type)) {
    return Status::error(
        StatusCode::NotFound,
        (std::string("the block's '") + name + "' isn't loaded").c_str());
  }
  return PointerRef();
}

} // namespace

void addAttachments(ApiStruct &st, Runtime &rt)
{
  CollectionAccessor a;
  a.length = [](const PointerRef &self, Context &ctx) {
    int64_t n = 0;
    eachAttachment(self, ctx, [&](const Item &) {
      n++;
      return false;
    });
    return n;
  };
  a.at = [](const PointerRef &self, Context &ctx, int64_t index) {
    Item found;
    eachAttachment(self, ctx, [&](const Item &item) {
      found = item;
      return index-- == 0;
    });
    return index < 0 ? pointerTo(found) : PointerRef();
  };
  a.find = [](const PointerRef &self,
              Context &ctx,
              const KeySegment &key) -> Result<PointerRef> {
    if (key.kind != KeySegment::Kind::StringKey) {
      return PointerRef();
    }
    Item found;
    eachAttachment(self, ctx, [&](const Item &item) {
      if (strcmp(item.type->info.name.c_str(), key.text.c_str()) == 0) {
        found = item;
      }
      return found.type != nullptr;
    });
    if (found.type) {
      return pointerTo(found);
    }
    return whyMissing(self, ctx, key.text.c_str());
  };
  a.keyOf = [](const PointerRef &self, Context &ctx, const PointerRef &item) {
    KeySegment key = KeySegment::stringKey("");
    eachAttachment(self, ctx, [&](const Item &i) {
      if (i.data == item.data && i.type->info.dataStruct == item.type) {
        key = KeySegment::stringKey(i.type->info.name.c_str());
        return true;
      }
      return false;
    });
    return key;
  };
  /* At check time, by the registry as it is then: a kit may register its type later. The
   * struct holding this lives in `rt`'s ApiRegistry, so the pointer outlives it. */
  a.staticItem = [runtime = &rt](const KeySegment &key) -> Result<StructId> {
    const AttachmentTypeRegistry::Entry *e =
        key.kind == KeySegment::Kind::StringKey ? typeOf(*runtime, key.text.c_str())
                                                : nullptr;
    if (e && !e->info.dataStruct) {
      return noDataStruct(key.text.c_str());
    }
    return e ? e->info.dataStruct : StructId(); /* null: "can't tell" */
  };
  st.addCollection(
      PropertyDef::collectionProp(kAttachmentsMember, StructId::of(kAttachmentStruct)),
      std::move(a));
}

} // namespace coredcc
