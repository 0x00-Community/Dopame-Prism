import { spawn, type ChildProcess } from 'node:child_process'
import { existsSync, mkdtempSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { encodeFrame, FrameDecoder, type Frame } from '../../apps/editor-backend/core/frames.ts'

export const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..', '..')

type Json = Record<string, unknown>

export interface Reply {
  readonly result: Json
  readonly bin: Uint8Array
}

export interface WorkerOptions {
  readonly tempPrefix: string
  readonly requestPrefix?: string
  readonly sessionId?: string
  readonly stderr?: 'pipe' | 'inherit' | 'ignore'
  readonly timeoutMs?: number
  readonly args?: readonly string[]
}

export function workerCandidates(): string[] {
  const platform = `${process.platform === 'win32' ? 'windows' : process.platform}-${process.arch === 'x64' ? 'x64' : process.arch}`
  return [join(ROOT, 'native', 'build', 'editor-worker'), join(ROOT, 'public', 'bin', platform, 'editor-worker')]
}

export function builtWorker(): string | null {
  return workerCandidates().find((p) => existsSync(p)) ?? null
}

export class WorkerClient {
  readonly #proc: ChildProcess
  readonly #dir: string
  readonly #decoder = new FrameDecoder()
  readonly #frames: Frame[] = []
  readonly #options: WorkerOptions
  #wake: (() => void) | null = null
  #seq = 0

  constructor(binary: string, options: WorkerOptions) {
    this.#options = options
    this.#dir = mkdtempSync(join(tmpdir(), options.tempPrefix))
    this.#proc = spawn(binary, ['--data-dir', this.#dir, ...(options.args ?? [])], { stdio: ['pipe', 'pipe', options.stderr ?? 'pipe'] })
    this.#proc.stdout!.on('data', (chunk: Buffer) => {
      this.#frames.push(...this.#decoder.push(chunk))
      const wake = this.#wake
      this.#wake = null
      wake?.()
    })
  }

  async #next(method: string): Promise<Frame> {
    const limit = this.#options.timeoutMs
    const deadline = limit === undefined ? Infinity : Date.now() + limit
    while (this.#frames.length === 0) {
      if (Date.now() > deadline) throw new Error(`${method}: no reply within ${limit! / 1000} s`)
      await new Promise<void>((resolve) => {
        this.#wake = resolve
        if (limit !== undefined) setTimeout(resolve, 200)
      })
    }
    return this.#frames.shift()!
  }

  async call(method: string, payload: Json, binary?: Uint8Array): Promise<Reply> {
    const request = {
      protocol_version: '1.0',
      request_id: `${this.#options.requestPrefix ?? 'r'}${++this.#seq}`,
      ...(this.#options.sessionId ? { session_id: this.#options.sessionId } : {}),
      method,
      payload,
    }
    for (const part of encodeFrame(request, binary)) this.#proc.stdin!.write(part)
    const frame = await this.#next(method)
    const reply = frame.json as { ok: boolean; result: Json; error?: unknown }
    if (!reply.ok) throw new Error(`${method} failed: ${JSON.stringify(reply.error)}`)
    return { result: reply.result, bin: frame.bin }
  }

  close(kill = false): void {
    this.#proc.stdin!.end()
    if (kill) this.#proc.kill()
    rmSync(this.#dir, { recursive: true, force: true })
  }
}
