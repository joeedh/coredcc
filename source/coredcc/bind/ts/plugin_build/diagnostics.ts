/** What the compiler and the linker print, as a list. */

export interface Diagnostic {
  /** Absolute. Without one for the linker's, and for what is about the whole plugin. */
  file?: string
  /** From 1. */
  line?: number
  column?: number
  severity: 'error' | 'warning' | 'note'
  text: string
}

/** clang-cl's lines are `file(line,column): severity: text`, or without a place `clang-cl:
 * severity: text`. The linker's have its name in front, and lines with `>>>` after them that
 * say more. */
export function readDiagnostics(output: string): Diagnostic[] {
  const list: Diagnostic[] = []
  let last: Diagnostic | undefined
  for (const line of output.split(/\r?\n/)) {
    const at = /^(.+?)\((\d+)(?:,(\d+))?\): *(?:fatal )?(error|warning|note): (.*)$/.exec(line)
    const program = at ? null : /^(?:(?:clang-cl|clang|lld-link)(?:\.exe)?: *)?(?:fatal )?(error|warning|note): (.*)$/.exec(line)
    if (at) {
      last = {file: at[1], line: Number(at[2]), severity: at[4] as Diagnostic['severity'], text: at[5]}
      if (at[3]) last.column = Number(at[3])
      list.push(last)
    } else if (program) {
      last = {severity: program[1] as Diagnostic['severity'], text: program[2]}
      list.push(last)
    } else if (last && line.startsWith('>>>')) {
      last.text += '\n' + line
    } else {
      last = undefined
    }
  }
  return list
}
