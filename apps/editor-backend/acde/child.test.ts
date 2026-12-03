import assert from 'node:assert/strict'
import { test } from 'node:test'
import type { Worker, WorkerExit } from 'acde:backend'
import { childOf, workerUrl } from './child.ts'

const MODULE = 'http://acde.local/app/dopame-prism/backend/apps/editor-backend/acde/server.mjs'

test('the worker URL points into the package backend workers folder', () => {
  assert.equal(workerUrl(MODULE, 'darwin', 'arm64'), 'http://acde.local/app/dopame-prism/backend/workers/darwin-arm64/editor-worker')
  assert.equal(workerUrl(MODULE, 'win32', 'x64'), 'http://acde.local/app/dopame-prism/backend/workers/win32-x64/editor-worker.exe')
})

test('signal numbers become the names the supervisor compares', async () => {
  const exits: (number | null)[] = [null, 15, 9, 31]
  const names = await Promise.all(
    exits.map((signal) =>
      childOf({ pid: 1, exited: Promise.resolve({ code: null, signal }), write: async () => undefined, closeStdin: async () => undefined, terminate: () => undefined })
        .exited.then((exit) => exit.signal),
    ),
  )
  assert.deepEqual(names, [null, 'SIGTERM', 'SIGKILL', 'signal 31'])
})

test('the child forwards writes, EOF, kill and the exit', async () => {
  const calls: string[] = []
  let exit!: (value: WorkerExit) => void
  const worker: Worker = {
    pid: 42,
    exited: new Promise((resolve) => (exit = resolve)),
    write: async (bytes) => void calls.push(`write ${bytes.byteLength}`),
    closeStdin: async () => void calls.push('close'),
    terminate: () => void calls.push('terminate'),
  }
  const child = childOf(worker)
  assert.equal(child.pid, 42)
  child.write(new Uint8Array(12))
  child.closeStdin()
  child.kill('SIGTERM')
  child.kill('SIGKILL')
  exit({ code: null, signal: 9 })
  assert.deepEqual(await child.exited, { code: null, signal: 'SIGKILL' })
  assert.deepEqual(calls, ['write 12', 'close', 'terminate', 'terminate'])
})

test('a rejected write is logged instead of becoming an unhandled rejection', async () => {
  const logged: string[] = []
  const log = console.log
  console.log = (line: string) => void logged.push(line)
  try {
    const worker: Worker = {
      pid: 1,
      exited: new Promise(() => undefined),
      write: () => Promise.reject(new Error('worker stdin is closed')),
      closeStdin: async () => undefined,
      terminate: () => undefined,
    }
    childOf(worker).write(new Uint8Array(1))
    await new Promise((resolve) => setTimeout(resolve, 0))
  } finally {
    console.log = log
  }
  assert.deepEqual(logged, ['[editor-backend] worker stdin: Error: worker stdin is closed'])
})
