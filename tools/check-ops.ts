import { OP_NAMES, protocolDrift } from '../apps/editor-ui/src/model/ops.ts'
import { BLEND_INDEX } from '../apps/editor-ui/src/model/types.ts'
import { readFileSync } from 'node:fs'
import { join } from 'node:path'
import { BEGIN as EXPORT_BEGIN, END as EXPORT_END, matrixProblems, renderExportMatrix, runExportMatrix } from './lib/exportMatrix.ts'
import { BEGIN, END, type OpPrecisionDecl, renderPrecisionMatrix } from './lib/precisionMatrix.ts'
import { builtWorker, ROOT, workerCandidates, WorkerClient } from './lib/worker.ts'

const binary = builtWorker()
if (!binary) {
  console.error(`op table check: no built worker (looked in ${workerCandidates().join(', ')}); run tools/build-native.sh`)
  process.exit(1)
}

const worker = new WorkerClient(binary, { tempPrefix: 'dopame-check-ops-', sessionId: 'check', stderr: 'inherit', timeoutMs: 30000 })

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
  const exported = await runExportMatrix(worker)
  const problems = matrixProblems(exported)
  const exportBegin = doc.indexOf(EXPORT_BEGIN)
  const exportEnd = doc.indexOf(EXPORT_END)
  const exportTable = exportBegin >= 0 && exportEnd > exportBegin ? doc.slice(exportBegin, exportEnd + EXPORT_END.length) : null
  if (exported.cells.length === 0 || exported.details.length === 0) {
    console.error('export matrix check: compared nothing')
    failed = true
  } else if (problems.length > 0) {
    console.error(`export matrix check: ${problems.length} exports do not match what was requested or reported`)
    for (const p of problems) console.error(`  ${p}`)
    failed = true
  } else if (exportTable !== renderExportMatrix(exported)) {
    console.error('export matrix check: docs/precision.md is not what the written files say; run bun tools/export-matrix.ts')
    failed = true
  } else {
    const counts = `${exported.cells.length} exports and ${exported.details.length} read-backs`
    console.log(`export matrix check: ok, ${counts} match their requests, receipts and docs/precision.md`)
  }
} catch (error) {
  console.error(`op table check: ${String(error)}`)
  failed = true
} finally {
  worker.close(true)
}
process.exit(failed ? 1 : 0)
