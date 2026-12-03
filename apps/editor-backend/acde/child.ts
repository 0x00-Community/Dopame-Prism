import type { Worker, WorkerExit } from 'acde:backend'
import type { ChildExit, NativeChild } from '../core/host.ts'

const SIGNALS: Readonly<Record<number, string>> = { 1: 'SIGHUP', 2: 'SIGINT', 6: 'SIGABRT', 9: 'SIGKILL', 11: 'SIGSEGV', 15: 'SIGTERM' }

function signalName(signal: number | null): string | null {
  return signal === null ? null : (SIGNALS[signal] ?? `signal ${signal}`)
}

export function workerUrl(module: string, os: string, arch: string): string {
  const name = os === 'win32' ? 'editor-worker.exe' : 'editor-worker'
  return new URL(`../../../workers/${os}-${arch}/${name}`, module).href
}

export function logFailure(what: string): (error: unknown) => void {
  return (error) => console.log(`[editor-backend] worker ${what}: ${String(error)}`)
}

export function childOf(worker: Worker): NativeChild {
  return {
    pid: worker.pid,
    exited: worker.exited.then((exit: WorkerExit): ChildExit => ({ code: exit.code, signal: signalName(exit.signal) })),
    write: (bytes) => void worker.write(bytes).catch(logFailure('stdin')),
    closeStdin: () => void worker.closeStdin().catch(logFailure('stdin')),
    kill: () => worker.terminate(),
  }
}
