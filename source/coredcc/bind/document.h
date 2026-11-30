#pragma once

/** \file
 * A document for a host that has only scripts (P6b): what a native host builds for itself,
 * made by one facade. coredcc.node binds it, so a script host needs no addon of its own to
 * have a Runtime, a Library and a history.
 */

#include "coredcc/api/context.h"

#include "litestl/binding/binding.h"

namespace coredcc::script {

class ScriptDocumentParts;

/**
 * One document, owning in destruction order everything it needs (foreign_command.h,
 * "Teardown"):
 * - a Runtime with coredcc's scene types and commands, graph commands, drivers and the
 *   built-in tools;
 * - a Library, a LinearHistory, a CommandExecutor and a ToolManager;
 * - a Context whose root is the runtime owner `document` of the struct
 *   `coredcc.Document`, with the members `scene` (the Context's scene),
 *   `commandDefaults`, `toolSettings`, `evaluated` and `driverGraphs`.
 * The Context has no scene: make one with newScene and setScene.
 */
class ScriptDocument {
public:
  ScriptDocument();
  ~ScriptDocument();
  ScriptDocument(const ScriptDocument &) = delete;
  ScriptDocument &operator=(const ScriptDocument &) = delete;

  Context &context();

  static const litestl::binding::types::Struct<ScriptDocument> *defineBindings();

private:
  ScriptDocumentParts *parts_;
};

/** A new document. Scripts own it: closing its Session (TS `openDocument`) frees it. */
ScriptDocument *newScriptDocument();
/** The document's Context. It lives as long as the document. */
Context *scriptDocumentContext(ScriptDocument &doc);

} // namespace coredcc::script
