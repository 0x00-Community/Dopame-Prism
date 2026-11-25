import { spawnSync } from 'node:child_process'
import { existsSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const BUN = process.execPath
const NATIVE_BUILD = join(ROOT, 'native', 'build')
const noNative = process.argv.includes('--no-native')

interface Step {
  readonly name: string
  readonly native?: boolean
  readonly commands: readonly (readonly string[])[]
}

const STEPS: readonly Step[] = [
  { name: 'typecheck (tsc --noEmit)', commands: [[join(ROOT, 'node_modules', '.bin', 'tsc'), '--noEmit', '-p', ROOT]] },
  { name: 'page layers (tools/check-layers.ts)', commands: [[BUN, join(ROOT, 'tools', 'check-layers.ts')]] },
  { name: 'design tokens (tools/check-tokens.ts)', commands: [[BUN, join(ROOT, 'tools', 'check-tokens.ts')]] },
  { name: 'page and backend unit tests (bun test)', commands: [[BUN, 'test', './apps/editor-ui/src', './apps/editor-backend']] },
  {
    name: 'native build and editor_tests',
    native: true,
    commands: [
      ['cmake', '--build', NATIVE_BUILD],
      [join(NATIVE_BUILD, 'editor_tests')],
    ],
  },
  { name: 'docs source paths (tools/check-docs.ts)', commands: [[BUN, join(ROOT, 'tools', 'check-docs.ts')]] },
  { name: 'op table against the worker (tools/check-ops.ts)', native: true, commands: [[BUN, join(ROOT, 'tools', 'check-ops.ts')]] },
]

const env = { ...process.env, PATH: `/opt/homebrew/bin:${process.env.PATH ?? ''}` }
const t0 = performance.now()
let skipped = 0
for (const [i, step] of STEPS.entries()) {
  const label = `[${i + 1}/${STEPS.length}] ${step.name}`
  if (step.native && !existsSync(NATIVE_BUILD)) {
    if (noNative) {
      skipped++
      console.log(`${label}: SKIPPED (--no-native and ${NATIVE_BUILD} does not exist; this run does not count as a full pass)`)
      continue
    }
    console.error(`${label}: FAILED: ${NATIVE_BUILD} does not exist; run tools/build-native.sh first, or pass --no-native to skip the native steps`)
    process.exit(1)
  }
  console.log(`${label}`)
  const started = performance.now()
  for (const [cmd, ...args] of step.commands) {
    const result = spawnSync(cmd!, args, { cwd: ROOT, env, stdio: 'inherit' })
    if (result.error || result.status !== 0) {
      const why = result.error ? String(result.error) : result.signal ? `signal ${result.signal}` : `exit code ${result.status}`
      console.error(`\ncheck FAILED at step ${i + 1}/${STEPS.length} (${step.name}): \`${[cmd, ...args].join(' ')}\` ended with ${why}`)
      process.exit(1)
    }
  }
  console.log(`${label}: ok (${((performance.now() - started) / 1000).toFixed(1)} s)`)
}
const total = ((performance.now() - t0) / 1000).toFixed(1)
if (skipped > 0) console.log(`check: passed with ${skipped} step(s) skipped (${total} s); a skipped step is not a pass, run the full gate before committing`)
else console.log(`check: all ${STEPS.length} steps passed (${total} s)`)
