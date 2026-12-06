import { readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { type OpPrecisionDecl, renderPrecisionMatrix, replaceMatrix } from './lib/precisionMatrix.ts'
import { builtWorker, ROOT, workerCandidates, WorkerClient } from './lib/worker.ts'

const DOC = join(ROOT, 'docs', 'precision.md')
const binary = builtWorker()
if (!binary) {
  console.error(`precision matrix: no built worker (looked in ${workerCandidates().join(', ')}); run tools/build-native.sh`)
  process.exit(1)
}
const worker = new WorkerClient(binary, { tempPrefix: 'dopame-precision-', sessionId: 'precision', stderr: 'inherit', timeoutMs: 10000 })
try {
  await worker.call('session.handshake', { client: 'precision-matrix', protocol_versions: ['1.0'] })
  const ops = ((await worker.call('capabilities.precision', {})).result as { ops: OpPrecisionDecl[] }).ops
  const next = replaceMatrix(readFileSync(DOC, 'utf8'), renderPrecisionMatrix(ops))
  if (next === null) {
    console.error('precision matrix: docs/precision.md has no precision-matrix markers')
    process.exitCode = 1
  } else {
    writeFileSync(DOC, next)
    console.log(`precision matrix: wrote ${ops.length} ops into docs/precision.md`)
  }
} finally {
  worker.close(true)
}
