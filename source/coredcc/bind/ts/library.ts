/**
 * Saving and loading a document's blocks. None of it works in a slot, but `appendLibrary` in a
 * command's exec.
 */
import type {Context} from 'coredcc-gen/coredcc/Context'
import * as cd from 'coredcc-gen/coredcc/functions'

import {check, ScriptError, Session, take, toJs, type Value} from './core.ts'

/**
 * A new document of coredcc's own (bind/document.h), for a host with only scripts: a Runtime with the scene
 * types, commands and tools, a Library and a history. The context's root has `scene`, `commandDefaults`,
 * `toolSettings`, `evaluated` and `driverGraphs`, and there is no scene yet (`newScene`, `setScene`).
 * Closing the session frees it.
 */
export function openDocument(): Session {
  const doc = cd.newScriptDocument()
  if (!doc) throw new Error('openDocument: no document was made')
  return new Session(doc as unknown as Disposable, cd.scriptDocumentContext(doc) as Context)
}

/** A block's id as text (`blockIdText` gives the same for a Ref), and its name. */
export interface BlockEntry {
  block: string
  name: string
}
/** The first 10,000 of a list. */
export interface ReportList<T> {
  total: number
  first: T[]
}
/** Something a save or a load went on without. `block` is left out if it is about the file. */
export interface IoIssue extends Partial<BlockEntry> {
  /** A StatusCode's name. */
  code: string
  message: string
  suggestions: string[]
}

/** What a save did: lib/io/library_io.h's SaveReport. */
export interface SaveReport {
  blocks: number
  /** A number past 2^53 is a string. */
  loadBytes: number | string
  loadBlocks: number
  transient: ReportList<BlockEntry>
  throughTransient: ReportList<BlockEntry>
  hostPinned: ReportList<BlockEntry>
  detached: ReportList<BlockEntry>
  issues: ReportList<IoIssue>
}
/** What a load did: LoadReport. */
export interface LoadReport {
  records: number
  missingType: number
  missingBlock: number
  blocks: ReportList<BlockEntry>
  issues: ReportList<IoIssue>
}
export interface AppendReport extends LoadReport {
  /** The new ids, by those in the file. */
  ids: ReportList<{from: string; to: string}>
}

export interface LoadOptions {
  /** What placeholders are said to come from, such as the file's name. */
  sourceName?: string
  /** Bounds on what the file may take; without one, the default. */
  maxBytes?: number
  maxBlocks?: number
}

const limit = (what: string, n: number | undefined): bigint => {
  if (n === undefined) return 0n
  if (!Number.isSafeInteger(n) || n <= 0) throw new TypeError(`${what}: a positive integer, not ${n}`)
  return BigInt(n)
}

function withOptions<R>(opts: LoadOptions, fn: (name: string, bytes: bigint, blocks: bigint) => R): R {
  return fn(opts.sourceName ?? '', limit('maxBytes', opts.maxBytes), limit('maxBlocks', opts.maxBlocks))
}

/* Calls copy their spans, so large ones are read in parts. */
const CHUNK = 1 << 16

export interface SaveOptions {
  /** Another save follows soon, as when a host keeps a copy in memory after each change. It is several times
   * faster, and gives somewhat more bytes. */
  repeated?: boolean
}

/** The document's blocks as bytes, and what the save did. */
export function saveLibrary(ctx: Context, opts: SaveOptions = {}): {bytes: Uint8Array; report: SaveReport} {
  const r = cd.saveLibrary(ctx, opts.repeated ?? false)
  try {
    if (!r.status.ok()) throw ScriptError.from(r.status)
    const bytes = new Uint8Array(Number(cd.bytesByteSize(r.value)))
    for (let at = 0; at < bytes.length; at += CHUNK) {
      check(cd.bytesRead(r.value, BigInt(at), bytes.subarray(at, at + CHUNK)))
    }
    return {bytes, report: JSON.parse(r.report) as SaveReport}
  } finally {
    r[Symbol.dispose]()
  }
}
/** Loads into a document without blocks. Not undoable. */
export function loadLibrary(ctx: Context, bytes: Uint8Array, opts: LoadOptions = {}): LoadReport {
  return withOptions(opts, (name, maxBytes, maxBlocks) =>
    JSON.parse(take(cd.loadLibrary(ctx, bytes, name, maxBytes, maxBlocks), (json) => json))
  )
}
/** Adds a file's blocks to the document, under new ids, as one undo step. */
export function appendLibrary(ctx: Context, bytes: Uint8Array, opts: LoadOptions = {}): AppendReport {
  return withOptions(opts, (name, maxBytes, maxBlocks) =>
    JSON.parse(take(cd.appendLibrary(ctx, bytes, name, maxBytes, maxBlocks), (json) => json))
  )
}
/** Reads the blocks that were loaded before their types were registered. The history must be
 * empty (`clearHistory`). */
export function resolvePlaceholders(ctx: Context): LoadReport {
  return JSON.parse(take(cd.resolvePlaceholders(ctx), (json) => json))
}
/** Forgets what could be undone and redone. */
export function clearHistory(ctx: Context) {
  check(cd.clearHistory(ctx))
}

/** A block whose type, or one of whose attachments' types, isn't registered: `listPlaceholders`. */
export interface PlaceholderEntry extends BlockEntry {
  /** The block's type: a placeholder's as the file named it. */
  type: string
  /** Whether the block itself is a placeholder; else only attachments are unread. */
  placeholder: boolean
  /** The kit the file said the type comes from (the KITS chunk), or null when it said none. */
  kit: string | null
  kitVersion: number | null
  /** The block's attachments whose type isn't registered. */
  attachments: {type: string; kit: string | null; kitVersion: number | null}[]
}
/** What `listPlaceholders` gives. */
export interface PlaceholderList {
  entries: PlaceholderEntry[]
  /** More blocks than the 10,000 listed matched: the rest are left out. */
  truncated: boolean
}
/** The blocks a kit that isn't loaded would read, and the kit each needs: the first 10,000. */
export function listPlaceholders(ctx: Context): PlaceholderList {
  return JSON.parse(take(cd.listPlaceholders(ctx), (json) => json))
}
/** What `readFields` gives. */
export interface FieldValues {
  /** The fields with a value, by name. */
  fields: Record<string, unknown>
  /**
   * Per name in `fields`: true when the value is what its def takes it as, false when it is
   * the value as stored, because the field has no def or its def would change it. A stored
   * value is an Int, Float, String (an enum's key), array or object, never a def's type.
   */
  typed: Record<string, boolean>
  /**
   * One per field of the payload's schema, in its order and of its length, so that `fieldDefs`'
   * array joins it by position: `byField[i]` is the field `fieldDefs(...)[i]` describes. `value`
   * is absent where `fields` leaves the field out. A name stored twice has an entry at each place,
   * where `fields` has only the last.
   */
  byField: {value?: unknown; typed: boolean}[]
}
/**
 * A block's payload's fields, read without its provider (lib/read_fields.h), each typed by the
 * def the file carries where it can be. `attachment`: of the block's attachment of that type.
 * Fails with Unsupported for a payload of named entries.
 *
 * An Enum or Flags arrives as script values of a def do: a static enum (one whose items the def
 * lists) as its number, and a dynamic one (items a kit's hook adds at run time, which a file
 * can't carry) as its key, a string, also when typed.
 */
export function readFields(ctx: Context, block: string, attachment = ''): FieldValues {
  return take(cd.readFields(ctx, block, attachment), (v) => toJs(ctx, v)) as unknown as FieldValues
}
/**
 * A field's def as the file carries it: `def` is a property's meta (`propertyMeta`), null with
 * `why`. A pointer's `target` is named even when no kit here registers the struct.
 */
export interface FieldDef {
  name: string
  def: Record<string, unknown> | null
  why: {code: string; message: string} | null
  /** The def had parts this build doesn't know. */
  ignored: boolean
  /** Of a type a later build wrote: readFields leaves its value out. */
  isLaterType: boolean
  /** A named entry kept whole (one the writer couldn't type): readFields leaves its value out. */
  isNamedEntry: boolean
}
/** The defs of a block's payload's fields, as its file carries them. */
export function fieldDefs(ctx: Context, block: string, attachment = ''): FieldDef[] {
  return JSON.parse(take(cd.fieldDefs(ctx, block, attachment), (json) => json))
}
