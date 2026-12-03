import { spawn } from 'node:child_process'
import { chmodSync, existsSync, mkdirSync, statSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'
import type { BackendHost, ChildExit, ChildOutput, NativeChild } from './core/host.ts'
import { workerCandidates } from './locate.ts'

function spawnChild(binary: string, args: readonly string[], dataDir: string, output: ChildOutput): NativeChild {
  if (!(statSync(binary).mode & 0o111)) chmodSync(binary, 0o755)
  mkdirSync(dataDir, { recursive: true })
  const child = spawn(binary, [...args], { stdio: ['pipe', 'pipe', 'pipe'] })
  const exited = new Promise<ChildExit>((resolve) => {
    child.on('exit', (code, signal) => resolve({ code, signal }))
    child.on('error', (error) => resolve({ code: null, signal: String(error) }))
  })
  child.stdout.on('data', (chunk: Uint8Array) => output.stdout(chunk))
  child.stderr.on('data', (chunk: Uint8Array) => output.stderr(chunk))
  child.stdin.on('error', (error) => console.log(`[editor-backend] worker stdin: ${String(error)}`))
  return {
    get pid() {
      return child.pid
    },
    exited,
    write: (bytes) => void child.stdin.write(bytes),
    closeStdin: () => void child.stdin.end(),
    kill: (signal) => void child.kill(signal),
  }
}

export function bunHost(): BackendHost {
  const here = dirname(fileURLToPath(import.meta.url))
  const platform = `${process.platform}-${process.arch}`
  const name = process.platform === 'win32' ? 'editor-worker.exe' : 'editor-worker'
  const bun = (globalThis as { Bun?: { version: string } }).Bun
  const dataDir = process.env.ACDE_APP_DATA ?? join(tmpdir(), 'dopame-prism')
  return {
    runtime: bun ? `bun ${bun.version}` : `node ${process.version}`,
    pid: process.pid,
    platform,
    dataDir,
    worker: workerCandidates(here, process.cwd(), platform, name).find((file) => existsSync(file)) ?? null,
    spawn: async (binary, args, output) => spawnChild(binary, args, dataDir, output),
  }
}
