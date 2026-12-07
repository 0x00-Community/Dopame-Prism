import { readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { matrixProblems, renderExportMatrix, replaceExportMatrix, runExportMatrix } from './lib/exportMatrix.ts'
import { builtWorker, ROOT, workerCandidates, WorkerClient } from './lib/worker.ts'

const args = process.argv.slice(2)
const at = args.indexOf('--worker')
const binary = at >= 0 ? args[at + 1] : builtWorker()
const write = !args.includes('--print')
if (!binary) {
  console.error(`export matrix: no built worker (looked in ${workerCandidates().join(', ')}); run tools/build-native.sh`)
  process.exit(1)
}
const DOC = join(ROOT, 'docs', 'precision.md')
const worker = new WorkerClient(binary, { tempPrefix: 'dopame-export-matrix-', sessionId: 'export-matrix', stderr: 'inherit', timeoutMs: 30000 })
try {
  await worker.call('session.handshake', { client: 'export-matrix', protocol_versions: ['1.0'] })
  const result = await runExportMatrix(worker)
  const table = renderExportMatrix(result)
  for (const p of matrixProblems(result)) console.error(`export matrix: ${p}`)
  if (!write) {
    console.log(table)
  } else {
    const next = replaceExportMatrix(readFileSync(DOC, 'utf8'), table)
    if (next === null) {
      console.error('export matrix: docs/precision.md has no export-matrix markers')
      process.exitCode = 1
    } else {
      writeFileSync(DOC, next)
      console.log(`export matrix: wrote ${result.cells.length} exports and ${result.details.length} read-backs into docs/precision.md`)
    }
  }
} finally {
  worker.close(true)
}
