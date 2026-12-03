/**
 * Render geometry from a script (docs/render-geometry.md, bind/geometry_facades.h): what the `fill` and
 * `changes` of an object type's `renderGeometry` write to. Exported by index.ts, whose rules hold here too.
 *
 * - A sink is valid during the call it was handed to only: later calls throw a TypeError.
 * - Positions and attributes are Float32Arrays, and indices a Uint32Array. With the N-API addon they are read
 *   where they are; with the WASM module they are copied in, value by value.
 * - Each method throws a ScriptError for what coredcc refuses (a run outside the sizes, values that aren't
 *   whole vertices). The update that asked fails with that error, whether or not the script catches it.
 */
import type {GeometryChangeSink as BoundChangeSink} from 'coredcc-gen/coredcc/GeometryChangeSink'
import type {GeometrySink as BoundSink} from 'coredcc-gen/coredcc/GeometrySink'
import * as cd from 'coredcc-gen/coredcc/functions'

import {check} from './core.ts'

/** A run of vertices, or of indices. */
export interface GeometryRun {
  first: number
  count: number
}

/** What an object type's `renderGeometry` is: triangles for a renderer, kept in the script's own state. None
 * of the three may change anything: every coredcc call that takes the context is Busy inside them, reads too. */
export interface RenderGeometrySpec {
  /** A whole number above 0, at most 2^53. Equal versions mean equal content: a counter that only grows does
   * that. It is asked each frame, so it has to be cheap. */
  version(key: number): number
  /** Writes what `sink` asks for: everything, or the runs it lists. */
  fill(key: number, sink: GeometrySink): void
  /** Says what changed since the version `since`. Without it, and when it calls `sink.all()`, a new version is
   * a fill of everything. */
  changes?(key: number, since: number, sink: GeometryChangeSink): void
}

const kPositions = -1
const kIndices = -2

/* A count or an index that C++ takes as uint32: a wrong one would wrap there. */
function whole(what: string, n: number): number {
  if (!Number.isInteger(n) || n < 0 || n > 0xffffffff) throw new TypeError(`${what} must be a whole number from 0 to 2^32 - 1, not ${n}`)
  return n
}

const closed = () => new TypeError('a geometry sink is valid during the call it was handed to only')

/** What `fill` writes to. `begin` comes first, with the sizes now; then the runs, in any order. */
export class GeometrySink {
  #sink: BoundSink | undefined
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
  /** Their names, in order: a role (`normal`, `uv`, `color`, `tangent`), a role and a set (`uv:lightmap`), or a
   * name of the type's own. */
  get attributeNames(): string[] {
    const sink = this.sink
    return Array.from({length: sink.attributeCount()}, (_, i) => cd.geometrySinkAttributeName(sink, i))
  }
  /** The index of a wanted attribute, or -1. */
  attributeIndex(name: string): number {
    return this.attributeNames.indexOf(name)
  }
  /** Floats per vertex of an attribute: 0 for one that isn't wanted. */
  attributeComponentCount(attribute: number | string): number {
    return this.sink.attributeComponentCount(this.indexOf(attribute))
  }
  /** Whether everything is wanted. When not, the three lists of runs say what is. */
  get wantsAll(): boolean {
    return this.sink.wantsAll()
  }
  get positionRuns(): GeometryRun[] {
    return this.runs(kPositions)
  }
  get indexRuns(): GeometryRun[] {
    return this.runs(kIndices)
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
    if (!(values instanceof Uint32Array)) throw new TypeError('writeIndices takes a Uint32Array')
    check(cd.geometrySinkWriteIndices(this.sink, whole('first', first), values))
  }
  /** An attribute's values, from vertex `first`. One the type doesn't have is left alone: coredcc computes
   * normals, and fills the others with their defaults. Throws for a name that isn't wanted. */
  writeAttribute(attribute: number | string, first: number, values: Float32Array) {
    const i = this.indexOf(attribute)
    if (i < 0) throw new TypeError(`writeAttribute: '${attribute}' isn't a wanted attribute`)
    check(cd.geometrySinkWriteAttribute(this.sink, i, whole('first', first), floats('writeAttribute', values)))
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

function floats(what: string, values: Float32Array): Float32Array {
  if (!(values instanceof Float32Array)) throw new TypeError(`${what} takes a Float32Array`)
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
}

export type {BoundChangeSink, BoundSink}
