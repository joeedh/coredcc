#pragma once

/** \file
 * Facades of kits for scripts (coredcc/base/kit.h): building a manifest, loading a kit
 * whose body is a script, opening a loaded kit's scope again, and what a host that is
 * only a script needs (host features, strict mode). TS wraps them as `defineKit`,
 * `withKit`, `kits`, `addHostFeature` and `setStrictKits` (ts/kit.ts).
 */

#include "coredcc/base/kit.h"
#include "coredcc/bind/facades.h"

#include "litestl/util/string.h"

#include <cstdint>

namespace litestl::binding {
struct BindingManager;
}

namespace coredcc {

class JsonWriter;

/** The loaded kits as a JSON array, for apiCatalog's `kits` and for `kitList`. Each has
 * `id`, `version`, `uiName`, `description` if any, `dependencies` (`id`, `minVersion`),
 * `needs`, `state` (a KitState's name), and `error` when it failed. */
void writeKits(JsonWriter &out, const KitRegistry &kits);

} // namespace coredcc

namespace coredcc::script {

using litestl::util::string;

/* ---- the manifest ---- */

/** A new def for kit `id` (dotted, lower case). Owned by the caller; beginKit copies
 * it. */
KitDef *newKitDef(const string &id);
Status kitDefVersion(KitDef &def, int32_t version);
Status kitDefUiName(KitDef &def, const string &s);
Status kitDefDescription(KitDef &def, const string &s);
Status kitDefDependency(KitDef &def, const string &id, int32_t minVersion);
Status kitDefNeeds(KitDef &def, const string &feature);

/* ---- loading ---- */

/**
 * KitRegistry::begin with a copy of `def`: the kit is loading, and what the script
 * registers until `endKit` is the kit's. The errors are `begin`'s.
 */
Status beginKit(Context &ctx, const KitDef &def);
/**
 * Ends the kit that `beginKit` began: loaded, or failed with `error` when that isn't
 * empty. It has no gate, so that a kit that began can always be ended. An error only
 * when it could not end: `id` isn't the loading kit, or a scope opened inside it is
 * still open.
 */
Status endKit(Context &ctx, const string &id, const string &error);
/** Opens the scope of the loaded kit `id`: what the script registers until `leaveKit`
 * is the kit's. NotFound for a kit that isn't loaded. */
Status enterKit(Context &ctx, const string &id);
/** Closes the scope `enterKit` opened, which must be the innermost one. No gate. */
Status leaveKit(Context &ctx, const string &id);

/* ---- for a host ---- */

/** KitRegistry::addHostFeature. */
Status addHostFeature(Context &ctx, const string &name);
/** KitRegistry::setStrict: from now on, what is registered outside a kit is refused. */
Status setStrictKits(Context &ctx);
/**
 * The kits, as a JSON object: `kits` (writeKits), `refused` (each with `id`, `version`
 * and `reason`), `hostFeatures` (names) and `strict`.
 */
StringResult kitList(Context &ctx);

/** Binds KitDef and the facades above. Called by addBindings. */
void addKitBindings(litestl::binding::BindingManager *mgr);

} // namespace coredcc::script
