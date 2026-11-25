import { spawn } from 'node:child_process'
import { existsSync, mkdtempSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { encodeFrame, FrameDecoder, type Frame } from '../apps/editor-backend/frames.ts'
import { OP_NAMES, protocolDrift } from '../apps/editor-ui/src/model/ops.ts'
import { BLEND_INDEX } from '../apps/editor-ui/src/model/types.ts'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const platform = `${process.platform === 'win32' ? 'windows' : process.platform}-${process.arch === 'x64' ? 'x64' : process.arch}`
const CANDIDATES = [join(ROOT, 'native', 'build', 'editor-worker'), join(ROOT, 'public', 'bin', platform, 'editor-worker')]

const binary = CANDIDATES.find((p) => existsSync(p))
if (!binary) {
  console.error(`op table check: no built worker (looked in ${CANDIDATES.join(', ')}); run tools/build-native.sh`)
  process.exit(1)
}

const dataDir = mkdtempSync(join(tmpdir(), 'dopame-check-ops-'))
const child = spawn(binary, ['--data-dir', dataDir], { stdio: ['pipe', 'pipe', 'inherit'] })
const decoder = new FrameDecoder()
const replies: Frame[] = []
let wake: (() => void) | null = null
child.stdout.on('data', (chunk: Buffer) => {
  replies.push(...decoder.push(chunk))
  wake?.()
})

async function call(method: string, payload: Record<string, unknown>): Promise<Record<string, unknown>> {
  for (const part of encodeFrame({ protocol_version: '1.0', request_id: method, session_id: 'check', method, payload })) child.stdin.write(part)
  const deadline = Date.now() + 10000
  while (replies.length === 0) {
    if (Date.now() > deadline) throw new Error(`${method}: no reply within 10 s`)
    await new Promise<void>((resolve) => {
      wake = resolve
      setTimeout(resolve, 200)
    })
  }
  const json = replies.shift()!.json as Record<string, unknown>
  if (json.ok !== true) throw new Error(`${method} failed: ${JSON.stringify(json.error)}`)
  return json.result as Record<string, unknown>
}

let failed = false
try {
  await call('session.handshake', { client: 'check-ops', protocol_versions: ['1.0'] })
  const caps = (await call('capabilities.list', {})) as { ops?: string[]; blend_modes?: string[] }
  const ops = caps.ops ?? []
  const modes = caps.blend_modes ?? []
  const { missing, unknown } = protocolDrift(ops)
  const blend = Object.entries(BLEND_INDEX)
    .filter(([name, index]) => modes[index] !== name)
    .map(([name, index]) => `${name}@${index}≠${modes[index] ?? '–'}`)
  if (ops.length === 0 || OP_NAMES.length === 0 || modes.length === 0) {
    console.error(`op table check: compared nothing (worker ops ${ops.length}, page ops ${OP_NAMES.length}, worker blend modes ${modes.length})`)
    failed = true
  } else if (missing.length > 0 || unknown.length > 0 || blend.length > 0) {
    console.error('op table check: the page (apps/editor-ui/src/model/ops.ts, model/types.ts) and the worker disagree')
    if (missing.length > 0) console.error(`  page ops the worker lacks: ${missing.join(', ')}`)
    if (unknown.length > 0) console.error(`  worker ops the page lacks: ${unknown.join(', ')}`)
    if (blend.length > 0) console.error(`  blend mode indices: ${blend.join(', ')}`)
    failed = true
  } else {
    console.log(`op table check: ok, ${ops.length} ops and ${Object.keys(BLEND_INDEX).length} blend modes match (${binary.slice(ROOT.length + 1)})`)
  }
} catch (error) {
  console.error(`op table check: ${String(error)}`)
  failed = true
} finally {
  child.stdin.end()
  child.kill()
  rmSync(dataDir, { recursive: true, force: true })
}
process.exit(failed ? 1 : 0)
