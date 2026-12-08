/**
 * What is registered, for generators (gen_paths.ts).
 */
import type {Context} from 'coredcc-gen/coredcc/Context'
import * as cd from 'coredcc-gen/coredcc/functions'

import {take} from './core.ts'
import type {KitInfo} from './kit.ts'

/** A member, an input or an output: bind/catalog.h, with the fields of `meta` (PathMeta). */
export interface CatalogMember {
  kind: string
  name: string
  uiName: string
  description?: string
  readOnly?: boolean
  /** PropAccess names. */
  access?: string[]
  /** A hook may change its range, items and access per instance. */
  dynamic?: boolean
  /** Of a Pointer or a Collection. */
  target?: string
  targets?: string[]
  active?: boolean
  /** A collection whose `.active` may name nothing: its activeMember is Optional, or it has none. */
  activeOptional?: boolean
  items?: {key: string; value: number | string; uiName: string}[]
  /** An input that must be given: not Optional, and without an explicit default. */
  required?: boolean
  /** An input captured from the context at this path when a run doesn't give it. */
  fromContext?: string
  /** As scripts write it. An input has one only when its default is explicit. */
  default?: unknown
}
export interface CatalogStruct {
  name: string
  /** The id of the kit that registered it; absent when none did. */
  kit?: string
  uiName: string
  description?: string
  parent?: string
  /** Its own. */
  members: CatalogMember[]
}
export interface CatalogCommand {
  id: string
  /** The id of the kit that registered it; absent when none did. */
  kit?: string
  uiName: string
  description?: string
  icon?: string
  flags: string[]
  inputs: CatalogMember[]
  outputs: CatalogMember[]
}
export interface Catalog {
  /** The struct of the context's root. */
  root?: string
  /** The kits; the first is coredcc's own, `core`. */
  kits: KitInfo[]
  structs: CatalogStruct[]
  commands: CatalogCommand[]
}

/** The kits, structs and commands that are registered. */
export function apiCatalog(ctx: Context): Catalog {
  return JSON.parse(take(cd.apiCatalog(ctx), (json) => json)) as Catalog
}
