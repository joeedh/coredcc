#include "coredcc/bind/document.h"

#include "coredcc/api/struct.h"
#include "coredcc/base/kit.h"
#include "coredcc/command/executor.h"
#include "coredcc/command/last_used.h"
#include "coredcc/drive/drive.h"
#include "coredcc/drive/driver_list.h"
#include "coredcc/graph/commands.h"
#include "coredcc/lib/library.h"
#include "coredcc/scene/commands.h"
#include "coredcc/scene/evaluated.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/scene.h"
#include "coredcc/tool/builtins.h"
#include "coredcc/tool/manager.h"
#include "coredcc/tool/settings.h"

#include "litestl/util/alloc.h"

namespace coredcc::script {

namespace {

constexpr const char *kDocumentStruct = "coredcc.Document";
constexpr const char *kDocumentOwner = "document";

/* The root's members reach everything through the Context; the owner needs an instance. */
struct Root {
  int unused = 0;
};

Context makeContext(Runtime &rt, Library &lib, Root &root)
{
  CoreKitScope scope(rt); /* a script may open its document inside a kit's body */
  CDCC_CHECK(registerSceneCommands(rt).ok(), "Document: registering scenes");
  CDCC_CHECK(registerGraphCommands(rt).ok(), "Document: registering graphs");
  CDCC_CHECK(registerDriveTypes(rt).ok(), "Document: registering drivers");
  CDCC_CHECK(registerToolBuiltins(rt).ok(), "Document: registering tools");
  ApiRegistry &reg = rt.ext<ApiRegistry>();
  ApiStruct s(kDocumentStruct);
  PointerAccessor scene;
  scene.target = StructId::of(kSceneType);
  scene.get = [](const PointerRef &, Context &ctx) {
    return coredcc::detail::blockRoot(ctx, ctx.scene());
  };
  s.addPointer(
      PropertyDef::pointerProp("scene", scene.target).access(PropAccess::Optional),
      std::move(scene));
  rt.ext<LastUsedStore>().addCollectionTo(s);
  rt.ext<ToolSettingsStore>().addCollectionTo(s);
  addEvaluated(s);
  addDriverGraphsMember(s);
  CDCC_CHECK(reg.add(std::move(s)).ok(), "Document: registering the root struct");
  Root *data = &root;
  CDCC_CHECK(reg.addRuntimeOwner(kDocumentOwner,
                                 StructId::of(kDocumentStruct),
                                 [data]() { return static_cast<void *>(data); })
                 .ok(),
             "Document: registering the root owner");
  return Context(&rt, &lib, reg.runtimeOwner(kDocumentOwner));
}

} // namespace

/* Members in construction order; they go in the reverse one. */
class ScriptDocumentParts {
public:
  ScriptDocumentParts() : lib(&rt), ctx(makeContext(rt, lib, root))
  {
    ctx.setExecutor(&ex);
    ctx.setTools(&tools);
  }
  ~ScriptDocumentParts()
  {
    tools.shutdown(ctx);
    ctx.setTools(nullptr);
    history.clear();
    rt.takeStickyError().ignore(); /* a script discard that threw during clear() */
  }

  Runtime rt;
  Library lib;
  Root root;
  LinearHistory history;
  CommandExecutor ex{&rt, &history};
  Context ctx;
  ToolManager tools{rt};
};

ScriptDocument::ScriptDocument()
    : parts_(litestl::alloc::New<ScriptDocumentParts>("coredcc::ScriptDocumentParts"))
{
}

ScriptDocument::~ScriptDocument()
{
  litestl::alloc::Delete(parts_);
}

Context &ScriptDocument::context()
{
  return parts_->ctx;
}

const litestl::binding::types::Struct<ScriptDocument> *ScriptDocument::defineBindings()
{
  static litestl::binding::types::Struct<ScriptDocument> *st = nullptr;
  if (!st) {
    litestl::alloc::PermanentGuard guard;
    st = new litestl::binding::types::Struct<ScriptDocument>("coredcc::ScriptDocument",
                                                             sizeof(ScriptDocument));
  }
  return st;
}

ScriptDocument *newScriptDocument()
{
  return litestl::alloc::New<ScriptDocument>("coredcc::ScriptDocument");
}

Context *scriptDocumentContext(ScriptDocument &doc)
{
  return &doc.context();
}

} // namespace coredcc::script
