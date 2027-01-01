/**
 * Render geometry from a script (docs/render-geometry.md, bind/geometry_facades.h): what the `fill` and
 * `changes` of an object type's `renderGeometry` write to, and its materials (docs/mesh-materials.md).
 * Exported by index.ts, whose rules hold here too.
 *
 * - A sink is valid during the call it was handed to only: later calls throw a TypeError.
 * - Positions and attributes are Float32Arrays; indices and material numbers are Uint32Arrays. With the N-API
 *   addon they are read where they are; with the WASM module they are copied in, value by value.
 * - Each method throws a ScriptError for what coredcc refuses (a run outside the sizes, values that aren't
 *   whole vertices). The update that asked fails with that error, whether or not the script catches it.
 */
import type {GeometryChangeSink as BoundChangeSink} from 'coredcc-gen/coredcc/GeometryChangeSink'
import type {GeometrySink as BoundSink} from 'coredcc-gen/coredcc/GeometrySink'
import * as cd from 'coredcc-gen/coredcc/functions'

import type {Context} from 'coredcc-gen/coredcc/Context'

import {check, take, type Ref} from './core.ts'

/** A run of vertices, of indices, or of triangles (material numbers). */
export interface GeometryRun {
  first: number
  count: number
}

/** The material number of a triangle that has no material. The object's own is used for it. */
export const kGeometryNoMaterial = 0xffffffff

/** What an object type's `renderGeometry` is: triangles for a renderer, kept in the script's own state. None
 * of the four may change anything: every coredcc call that takes the context is Busy inside them, reads too. */
export interface RenderGeometrySpec {
  /** A whole number above 0, at most 2^53. Equal versions mean equal content, which a counter that
   * only grows guarantees. The host asks for the version each frame, so version() has to be
   * cheap. */
  version(key: number): number
  /** Writes what `sink` asks for: everything, or the runs it lists. */
  fill(key: number, sink: GeometrySink): void
  /** Says what changed since the version `since`. Without it, and when it calls `sink.all()`, a new version is
   * a fill of everything. */
  changes?(key: number, since: number, sink: GeometryChangeSink): void
  /** What the material numbers are called, such as `brick`: the first name is number 0's. What a name refers to
   * is the renderer's matter; an empty one leaves the object's own material.
   *
   * - The names belong to the version, as the triangles do: they are asked for at each new one, before `fill`.
   * - When there are names, every number written has to have one, or be `kGeometryNoMaterial`. No names is the
   *   same as no `materialNames`: the numbers are then kept as they are. */
  materialNames?(key: number): readonly string[]
}

const kPositions = -1
const kIndices = -2
const kMaterials = -3

/* A count or an index that C++ takes as uint32: a wrong one would wrap there. */
function whole(what: string, n: number): number {
  if (!Number.isInteger(n) || n < 0 || n > 0xffffffff) throw new TypeError(`${what} must be a whole number from 0 to 2^32 - 1, not ${n}`)
  return n
}

const closed = () => new TypeError('a geometry sink is valid during the call it was handed to only')

/** What `fill` writes to. `begin` comes first, with the sizes now; then the runs, in any order. */
export class GeometrySink {
  #sink: BoundSink | undefined
  #names: string[] | undefined
  constructor(sink: BoundSink) {
    this.#sink = sink
  }
  private get sink(): BoundSink {
    if (!this.#sink) throw closed()
    return this.#sink
  }
  /** Ends it: later calls throw. */
  close() {
    this.#sink = undefined
  }

  /** How many attributes are wanted. */
  get attributeCount(): number {
    return this.sink.attributeCount()
  }
  /** Their names, in order: a role (`normal`, `uv`, `color`, `tangent`, `face`), a role and a set
   * (`uv:lightmap`), or a name of the type's own. */
  get attributeNames(): string[] {
    return [...this.names]
  }
  /** The index of a wanted attribute, or -1. */
  attributeIndex(name: string): number {
    return this.names.indexOf(name)
  }
  /** Floats per vertex of an attribute: 0 for one that isn't wanted. */
  attributeComponentCount(attribute: number | string): number {
    return this.sink.attributeComponentCount(this.indexOf(attribute))
  }
  /** Whether everything is wanted. When not, the lists of runs say what is. */
  get wantsAll(): boolean {
    return this.sink.wantsAll()
  }
  get positionRuns(): GeometryRun[] {
    return this.runs(kPositions)
  }
  get indexRuns(): GeometryRun[] {
    return this.runs(kIndices)
  }
  /** Runs of triangles whose material numbers are wanted. None if the last fill of everything wrote none. */
  get materialRuns(): GeometryRun[] {
    return this.runs(kMaterials)
  }
  /** None for an attribute that isn't wanted. */
  attributeRuns(attribute: number | string): GeometryRun[] {
    const i = this.indexOf(attribute)
    return i < 0 ? [] : this.runs(i)
  }

  /** The sizes now: vertices, and indices (three per triangle). */
  begin(vertexCount: number, indexCount: number) {
    check(this.sink.begin(whole('vertexCount', vertexCount), whole('indexCount', indexCount)))
  }
  /** Three floats per vertex, from vertex `first`. */
  writePositions(first: number, values: Float32Array) {
    check(cd.geometrySinkWritePositions(this.sink, whole('first', first), floats('writePositions', values)))
  }
  /** From index `first`. A triangle is counter-clockwise seen from the front. */
  writeIndices(first: number, values: Uint32Array) {
    check(cd.geometrySinkWriteIndices(this.sink, whole('first', first), numbers('writeIndices', values)))
  }
  /** (optional) A material number for each triangle, from triangle `first`: an index into what `materialNames`
   * gives, or `kGeometryNoMaterial`. A mesh of one material writes none, and all of its triangles are number 0.
   *
   * A mesh has numbers from a fill of everything that wrote some to the next. A fill of runs can't be the first
   * to write them: `changes` calls `all` for that. */
  writeMaterials(first: number, values: Uint32Array) {
    check(cd.geometrySinkWriteMaterials(this.sink, whole('first', first), numbers('writeMaterials', values)))
  }
  /** An attribute's values, from vertex `first`. One the type doesn't have is left alone: coredcc computes
   * normals and tangents, and fills the others with their defaults.
   *
   * By name, an attribute that isn't wanted is skipped, and the result says so: a script writes all it has,
   * and each renderer takes what it asked for. By index, one that doesn't exist is an error. */
  writeAttribute(attribute: number | string, first: number, values: Float32Array): boolean {
    const i = this.indexOf(attribute)
    floats('writeAttribute', values)
    if (typeof attribute === 'string' && i < 0) {
      this.sink /* still throws once the sink is closed */
      return false
    }
    check(cd.geometrySinkWriteAttribute(this.sink, i, whole('first', first), values))
    return true
  }
  /** (optional) A box around every position: the minimum, then the maximum, 6 numbers. */
  setBounds(box: ArrayLike<number>) {
    if (typeof box !== 'object' || box === null || box.length !== 6) throw new TypeError('setBounds takes 6 numbers')
    cd.geometrySinkSetBounds(this.sink, box[0], box[1], box[2], box[3], box[4], box[5])
  }
  /** (optional) How many parts of the geometry were left out. */
  setSkipped(count: number) {
    this.sink.setSkipped(whole('count', count))
  }
  /** (optional) How many parts were given as stand-ins. */
  setApproximated(count: number) {
    this.sink.setApproximated(whole('count', count))
  }

  private get names(): string[] {
    const sink = this.sink
    return (this.#names ??= Array.from({length: sink.attributeCount()}, (_, i) => cd.geometrySinkAttributeName(sink, i)))
  }
  private indexOf(attribute: number | string): number {
    return typeof attribute === 'string' ? this.attributeIndex(attribute) : attribute
  }
  private runs(array: number): GeometryRun[] {
    const sink = this.sink
    const pairs = new Uint32Array(cd.geometrySinkRunCount(sink, array) * 2)
    check(cd.geometrySinkReadRuns(sink, array, pairs))
    return Array.from({length: pairs.length / 2}, (_, i) => ({first: pairs[i * 2], count: pairs[i * 2 + 1]}))
  }
}

/* By its tag and not `instanceof`: an array made in another realm (NW.js's Node side and its page) is one too. */
const tagOf = (v: unknown) => Object.prototype.toString.call(v)

function floats(what: string, values: Float32Array): Float32Array {
  if (tagOf(values) !== '[object Float32Array]') throw new TypeError(`${what} takes a Float32Array`)
  return values
}

function numbers(what: string, values: Uint32Array): Uint32Array {
  if (tagOf(values) !== '[object Uint32Array]') throw new TypeError(`${what} takes a Uint32Array`)
  return values
}

/** What `changes` tells. Every run is in the numbering the geometry has now. Telling nothing means the
 * version changed and the geometry didn't. */
export class GeometryChangeSink {
  #sink: BoundChangeSink | undefined
  constructor(sink: BoundChangeSink) {
    this.#sink = sink
  }
  private get sink(): BoundChangeSink {
    if (!this.#sink) throw closed()
    return this.#sink
  }
  /** Ends it: later calls throw. */
  close() {
    this.#sink = undefined
  }

  /** Everything changed, or the script can't say what did. */
  all() {
    this.sink.all()
  }
  /** The sizes now, before any run, when a size changed. What is past the old sizes counts as changed. */
  resize(vertexCount: number, indexCount: number) {
    check(this.sink.resize(whole('vertexCount', vertexCount), whole('indexCount', indexCount)))
  }
  /** The positions and every attribute of these vertices. */
  vertices(first: number, count: number) {
    check(this.sink.vertices(whole('first', first), whole('count', count)))
  }
  /** One attribute of these vertices. A name that isn't wanted is ignored. */
  attribute(name: string, first: number, count: number) {
    check(cd.geometryChangesAttribute(this.sink, name, whole('first', first), whole('count', count)))
  }
  indices(first: number, count: number) {
    check(this.sink.indices(whole('first', first), whole('count', count)))
  }
  /** The material numbers of these triangles. Ignored if the last fill of everything wrote none. */
  materials(firstTriangle: number, count: number) {
    check(this.sink.materials(whole('firstTriangle', firstTriangle), whole('count', count)))
  }
}

/* ---- active attributes ---- */

/** What an attribute is for. A `tangent` has no active set of its own: it reads the UV one's. */
export type AttributeRole = 'uv' | 'color' | 'normal'

/**
 * The active set of `role` on `block`: which named set a bare `uv`, `color` or `normal` means for it
 * (docs/render-geometry.md, "Active attributes"). Empty for none.
 *
 * For a data block the same is at `<data block>.activeAttributes.uvSet` (and `colorSet`, `normalSet`), which
 * `get` reads and `set` writes with undo. This is for a block that has no such path: a script's own object.
 */
export function activeAttribute(ctx: Context, block: Ref, role: AttributeRole | 'tangent'): string {
  return take(cd.activeAttribute(ctx, block.text, role), (s) => s)
}

/**
 * Writes the active set of `role` on `block`, with no undo; an empty `set` clears it.
 *
 * For a host that saves its own objects: it reads the names with `activeAttribute` when it saves, and puts
 * them back with this when it makes or restores the object, before anything else is done to it. To change a
 * name as an edit, run `core.attribute.setActive`, or `set` the path: those can be undone.
 *
 * Refused for a block of a type that coredcc saves, such as a C++ host's data block: its names are saved
 * with it.
 */
export function setActiveAttribute(ctx: Context, block: Ref, role: AttributeRole, set: string) {
  check(cd.setActiveAttribute(ctx, block.text, role, set))
}

export type {BoundChangeSink, BoundSink}
