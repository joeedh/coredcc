/*
 * The child process of spike.test.ts's teardown test (P6a, R7): it opens two documents with
 * script commands, undo records and an evaluated graph of a TS node type, plus a host that
 * no Session owns, and exits without closing any of them. With `finalizers`, it first
 * removes the TS layer's exit listener, so that only Node's finalizers run. An exit listener
 * of its own, after the TS layer's, prints what that one did, for the parent to check.
 *
 *   node teardown.mjs sessions|finalizers [objects]   (SPIKE_MODULE names the module or the addon)
 *
 * With `objects` (object.test.ts), the first document also has three objects of a script's
 * object type, and the line says how many keys were released.
 */
import * as cdcc from 'coredcc-script'
import {type Context, type ScriptCommand} from 'coredcc-script'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as spike from 'coredcc-gen/testapp/functions'

import {writeSync} from 'node:fs'

import {backend, open} from './fixture.ts'

class Add implements ScriptCommand {
  before = 0
  exec(ctx: Context) {
    this.before = cdcc.get(ctx, 'count') as number
    cdcc.write(ctx, 'count', this.before + 1)
  }
  undo(ctx: Context) {
    cdcc.write(ctx, 'count', this.before)
  }
}

function populate(ctx: Context) {
  cdcc.defineCommand(ctx, {id: 'ts.add'}, Add)
  cdcc.invoke(ctx, 'ts.add')
  cdcc.invoke(ctx, 'ts.add')
  cdcc.undo(ctx)
  cdcc.defineNodeType(ctx, {
    id: 'ts.twice',
    inputs: {a: cdcc.float(1)},
    outputs: {value: 'float'},
    evaluate(node) {
      node.setOutput('value', 2 * (node.input('a') as number))
    },
  })
  const path = 'graphs["g"]'
  cdcc.newGraph(ctx, 'g')[Symbol.dispose]()
  const out = cdcc.addGraphInterface(ctx, path, 'output', 'out', 'float')
  const node = cdcc.addGraphNode(ctx, path, 'ts.twice')
  const output = cdcc.addGraphNode(ctx, path, 'graph.output')
  cdcc.addGraphLink(ctx, path, node, 'value', output, `#${out}`)
  const graph = new cdcc.GraphInstance(ctx, path)
  if (graph.evaluate('out') !== 2) throw new Error('the graph evaluated wrongly')
  return graph
}

const mode = process.argv[2]
if (mode !== 'sessions' && mode !== 'finalizers') throw new Error('usage: teardown.mjs sessions|finalizers')
const sessions = [open(), open()]
const graphs = sessions.map((s) => populate(s.ctx))
let released = 0
if (process.argv[3] === 'objects') {
  const ctx = sessions[0].ctx
  cdcc.setScene(ctx, cdcc.newScene(ctx, 'Scene'))
  cdcc.defineTransformType(ctx, {
    id: 'host.ts',
    channels: {x: cdcc.float(0)},
    evaluate: ({channels: [x]}) => ({world: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, 0, 0, 1]}),
    setWorld: (_, target) => [target[12]],
  })
  cdcc.defineObjectType(ctx, {
    id: 'host.object',
    transformType: 'host.ts',
    read: () => [0],
    writeChannels: () => {},
    release: () => void released++,
  })
  for (const key of [1, 2, 3]) cdcc.invoke(ctx, `core.scene.link(object="${cdcc.newForeignObject(ctx, 'host.object', key).text}")`)
}
const loose = spike.create() as Host
const looseCtx = spike.context(loose) as Context
cdcc.defineCommand(looseCtx, {id: 'ts.add'}, Add)
cdcc.invoke(looseCtx, 'ts.add')
if (mode === 'finalizers') process.removeAllListeners('exit')
const foreign = backend.foreignCount()
process.once('exit', () => {
  const closed = sessions.every((s) => s.disposed)
  writeSync(1, `teardown: at exit, sessions closed: ${closed}, foreign ${foreign} -> ${backend.foreignCount()}, objects released: ${released}\n`)
})
/* Kept reachable until the process exits. */
Object.assign(globalThis, {teardownKeep: {sessions, graphs, loose, looseCtx}})
console.log(`teardown: ready (${mode})`)
