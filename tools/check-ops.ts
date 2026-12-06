import { OP_NAMES, protocolDrift } from '../apps/editor-ui/src/model/ops.ts'
import { BLEND_INDEX } from '../apps/editor-ui/src/model/types.ts'
import { readFileSync } from 'node:fs'
import { join } from 'node:path'
import { BEGIN, END, type OpPrecisionDecl, renderPrecisionMatrix } from './lib/precisionMatrix.ts'
import { builtWorker, ROOT, workerCandidates, WorkerClient } from './lib/worker.ts'

const binary = builtWorker()
if (!binary) {
  console.error(`op table check: no built worker (looked in ${workerCandidates().join(', ')}); run tools/build-native.sh`)
  process.exit(1)
}

const worker = new WorkerClient(binary, { tempPrefix: 'dopame-check-ops-', sessionId: 'check', stderr: 'inherit', timeoutMs: 10000 })

async function call(method: string, payload: Record<string, unknown>): Promise<Record<string, unknown>> {
  return (await worker.call(method, payload)).result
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
  const declared = ((await call('capabilities.precision', {})) as { ops?: OpPrecisionDecl[] }).ops ?? []
  const doc = readFileSync(join(ROOT, 'docs', 'precision.md'), 'utf8')
  const begin = doc.indexOf(BEGIN)
  const end = doc.indexOf(END)
  const current = begin >= 0 && end > begin ? doc.slice(begin, end + END.length) : null
  if (declared.length !== ops.length) {
    console.error(`precision matrix check: the worker declares ${declared.length} ops but registers ${ops.length}`)
    failed = true
  } else if (current !== renderPrecisionMatrix(declared)) {
    console.error('precision matrix check: docs/precision.md is not what the op table declares; run bun tools/precision-matrix.ts')
    failed = true
  } else {
    console.log(`precision matrix check: ok, docs/precision.md matches the declarations of ${declared.length} ops`)
  }
} catch (error) {
  console.error(`op table check: ${String(error)}`)
  failed = true
} finally {
  worker.close(true)
}
process.exit(failed ? 1 : 0)
