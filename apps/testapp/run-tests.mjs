#!/usr/bin/env node
/**
 * Runs the test app's test files under `node --test`: four at a time (two on CI, whose
 * machines are small), then each file in `alone` by itself, with no other NW.js running. `pnpm test` runs this, and so do the
 * ctests (ctest.mjs), so a file in `alone` never shares the machine with another file's
 * NW.js. Build the page first (`pnpm run build`).
 *
 *   node run-tests.mjs
 */
import {spawnSync} from 'node:child_process'
import {readdirSync} from 'node:fs'
import {dirname, join, resolve} from 'node:path'
import {fileURLToPath} from 'node:url'

const here = dirname(fileURLToPath(import.meta.url))

/* ta3's page didn't come up within CDP's 20 s connect timeout on CI's wasm-st-debug, with
 * three other files' NW.js starting beside it. */
export const alone = ['ta3.test.ts']

/** Runs every test file, with `env` added to this process's environment; returns the
 * exit status: the first failing run's, else 0. */
export function runTests(env = {}) {
  const files = readdirSync(join(here, 'tests')).filter((f) => f.endsWith('.test.ts'))
  /* With no files, `node --test` would run its default pattern: every file, together. */
  const run = (names, jobs) => {
    if (names.length === 0) return 0
    const args = ['--test', `--test-concurrency=${jobs}`, '--test-reporter=spec', ...names.map((f) => `tests/${f}`)]
    return spawnSync(process.execPath, args, {cwd: here, stdio: 'inherit', env: {...process.env, ...env}}).status ?? 1
  }
  /* Four NW.js starting at once on a CI runner have taken more than CDP's connect timeout
   * to show their pages, in three files of one run (docs/debugging.md). */
  const statuses = [run(files.filter((f) => !alone.includes(f)), process.env.CI ? 2 : 4)]
  for (const f of alone.filter((f) => files.includes(f))) statuses.push(run([f], 1))
  return statuses.find((s) => s !== 0) ?? 0
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  process.exit(runTests())
}
