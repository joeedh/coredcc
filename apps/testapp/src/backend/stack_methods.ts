/**
 * The testbus methods of the stack guard's tests (docs/plans/2026-12-20-script-call-stack-guard.md,
 * section 5.4): the native stack address, and a scene whose one object has a script's own transform
 * type, so that evaluating the scene calls into script from C++ and not through a command.
 */
import * as cdcc from 'coredcc-script'
import type {Context} from 'coredcc-script'
import * as ta from 'coredcc-gen/testapp/functions'
import type {DefineMethod} from './tool_methods.ts'

export function installStackMethods(method: DefineMethod, ctx: () => Context) {
  /* The native frame address of this call; what the sweeps place their padding by. */
  method('stackAddress', () => ta.stackAddress())
  /* Bytes of stack between this call and where V8 stops running JS (litestl's floor): the sweeps put a
   * script call at a chosen gap by recursing until it is that small. NaN where there is no floor. */
  method('stackGap', () => ta.stackGap())
  /* The same, synchronously: the testbus answers with a promise, which the padding can't wait for. */
  const page = globalThis as {coredccStackGap?: () => number}
  page.coredccStackGap = () => ta.stackGap()
  /* A scene with one object of the transform type 'ta1.stack.ts', not yet evaluated. */
  method('scriptTransformScene', () => {
    const c = ctx()
    cdcc.defineTransformType(c, {
      id: 'ta1.stack.ts',
      channels: {x: cdcc.float(0)},
      distances: ['x'],
      evaluate({channels: [x]}, parent) {
        const local = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, 0, 0, 1]
        return {world: local, rotation: parent.rotation, localScale: [1, 1, 1]}
      },
      setWorld(_, target) {
        return [target[12]]
      },
    })
    cdcc.defineObjectType(c, {id: 'ta1.stack.object', transformType: 'ta1.stack.ts', read: () => [0], writeChannels() {}})
    cdcc.setScene(c, cdcc.newScene(c, 'Stack'))
    const o = cdcc.newForeignObject(c, 'ta1.stack.object', 1, 'h')
    cdcc.invoke(c, `core.scene.link(object="${o.text}")`)
    return true
  })
  /* Evaluates the scene: the script's transform is called for each object. */
  method('evaluateScene', () => {
    cdcc.evaluateScene(ctx())
    return true
  })
}
