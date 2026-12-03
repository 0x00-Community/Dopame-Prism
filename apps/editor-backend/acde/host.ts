import { info, spawnWorker } from 'acde:backend'
import type { BackendHost } from '../core/host.ts'
import { childOf, logFailure, workerUrl } from './child.ts'

export function acdeHost(): BackendHost {
  return {
    runtime: 'acde',
    pid: info.pid,
    platform: `${info.os}-${info.arch}`,
    dataDir: info.dataDir,
    worker: workerUrl(import.meta.url, info.os, info.arch),
    spawn: async (binary, args, output) => childOf(spawnWorker(binary, args, { stdout: output.stdout, stderr: output.stderr, error: logFailure('error') })),
  }
}
