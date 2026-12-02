import { spawn, type ChildProcessWithoutNullStreams } from 'node:child_process'
import { chmodSync, existsSync, mkdirSync, statSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { Buffer } from 'node:buffer'
import { encodeFrame, FrameDecoder, type Frame } from './frames.ts'
import { moveLegacyData } from './legacy.ts'

export interface WorkerReply {
  readonly json: Record<string, unknown>
  readonly bin: Buffer
}

interface Pending {
  readonly resolve: (reply: WorkerReply) => void
  readonly reject: (error: Error) => void
}

export type WorkerState = 'stopped' | 'starting' | 'ready' | 'crashed' | 'missing'

const RESTARTS_PER_MINUTE = 3

export class WorkerSupervisor {
  readonly binary: string | null
  readonly dataDir: string
  state: WorkerState = 'stopped'
  handshake: Record<string, unknown> | null = null
  lastExit: { code: number | null; signal: string | null; at: number } | null = null
  #child: ChildProcessWithoutNullStreams | null = null
  #pending = new Map<string, Pending>()
  #decoder = new FrameDecoder()
  #restarts: number[] = []
  #ready: Promise<void> | null = null
  #seq = 0

  constructor() {
    this.binary = WorkerSupervisor.locate()
    this.dataDir = process.env.ACDE_APP_DATA ?? join(tmpdir(), 'dopame-prism')
    try {
      const moved = moveLegacyData(this.dataDir, process.env.ACDE_APP_ID)
      if (moved) console.log(`[editor-backend] data of the old app id: ${moved}`)
    } catch (error) {
      console.log(`[editor-backend] data of the old app id not moved: ${String(error)}`)
    }
  }

  static locate(): string | null {
    const here = dirname(fileURLToPath(import.meta.url))
    const platform = `${process.platform}-${process.arch}`
    const name = process.platform === 'win32' ? 'editor-worker.exe' : 'editor-worker'
    const candidates = [
      join(here, '../web/bin', platform, name),
      join(here, 'bin', platform, name),
      join(process.cwd(), 'public/bin', platform, name),
      join(here, '../../../public/bin', platform, name),
    ]
    return candidates.find((file) => existsSync(file)) ?? null
  }

  get pid(): number | undefined {
    return this.#child?.pid
  }

  ensure(): Promise<void> {
    if (this.state === 'ready' && this.#child) return Promise.resolve()
    if (this.#ready) return this.#ready
    this.#ready = this.#start().finally(() => {
      this.#ready = null
    })
    return this.#ready
  }

  async call(json: Record<string, unknown>, bin?: Uint8Array): Promise<WorkerReply> {
    await this.ensure()
    return this.#send(json, bin)
  }

  stop(graceMs = 1000, killMs = 2500): Promise<void> {
    const child = this.#child
    if (!child || child.exitCode !== null || child.signalCode !== null) return Promise.resolve()
    return new Promise((resolve) => {
      const term = setTimeout(() => child.kill('SIGTERM'), graceMs)
      const kill = setTimeout(() => child.kill('SIGKILL'), killMs)
      child.once('exit', () => {
        clearTimeout(term)
        clearTimeout(kill)
        resolve()
      })
      child.stdin.end()
    })
  }

  #send(json: Record<string, unknown>, bin?: Uint8Array): Promise<WorkerReply> {
    const child = this.#child
    if (!child) return Promise.reject(new Error('worker is not running'))
    return new Promise((resolve, reject) => {
      const id = `b${++this.#seq}`
      this.#pending.set(id, { resolve, reject })
      for (const part of encodeFrame({ ...json, request_id: id }, bin)) child.stdin.write(part)
    })
  }

  async #start(): Promise<void> {
    const binary = this.binary
    if (!binary) {
      this.state = 'missing'
      throw new Error(`editor-worker for ${process.platform}-${process.arch} is not in the package`)
    }
    const now = Date.now()
    this.#restarts = this.#restarts.filter((at) => now - at < 60_000)
    if (this.#restarts.length >= RESTARTS_PER_MINUTE) {
      this.state = 'crashed'
      throw new Error(`editor-worker crashed ${RESTARTS_PER_MINUTE} times within a minute; not restarting`)
    }
    this.#restarts.push(now)
    if (!(statSync(binary).mode & 0o111)) chmodSync(binary, 0o755)
    mkdirSync(this.dataDir, { recursive: true })
    this.state = 'starting'
    this.#decoder = new FrameDecoder()
    const child = spawn(binary, ['--data-dir', this.dataDir], { stdio: ['pipe', 'pipe', 'pipe'] })
    this.#child = child
    child.stdout.on('data', (chunk: Buffer) => this.#receive(chunk))
    child.stderr.on('data', (chunk: Buffer) => {
      for (const line of chunk.toString('utf8').split('\n')) if (line.trim()) console.log(`[editor-worker] ${line}`)
    })
    child.on('exit', (code, signal) => this.#exited(child, code, signal))
    child.on('error', (error) => this.#exited(child, null, String(error)))
    child.stdin.on('error', (error) => console.log(`[editor-backend] worker stdin: ${String(error)}`))
    try {
      const reply = await this.#send({ protocol_version: '1.0', method: 'session.handshake', payload: { client: 'editor-backend', protocol_versions: ['1.0'] } })
      if (reply.json.ok !== true) throw new Error(`worker handshake failed: ${JSON.stringify(reply.json.error)}`)
      this.handshake = reply.json.result as Record<string, unknown>
    } catch (error) {
      this.#abandon(child)
      throw error
    }
    this.state = 'ready'
    console.log(`[editor-backend] worker ready pid=${child.pid} ${JSON.stringify(this.handshake)}`)
  }

  #receive(chunk: Buffer): void {
    let frames: Frame[]
    try {
      frames = this.#decoder.push(chunk)
    } catch (error) {
      console.log(`[editor-backend] ${String(error)}; killing worker`)
      this.#child?.kill('SIGKILL')
      return
    }
    for (const frame of frames) {
      const json = frame.json as Record<string, unknown>
      const id = typeof json.request_id === 'string' && this.#pending.has(json.request_id) ? json.request_id : this.#pending.keys().next().value
      const pending = id === undefined ? undefined : this.#pending.get(id)
      if (id === undefined || !pending) {
        console.log(`[editor-backend] unsolicited worker frame dropped`)
        continue
      }
      this.#pending.delete(id)
      pending.resolve({ json, bin: frame.bin })
    }
  }

  #abandon(child: ChildProcessWithoutNullStreams): void {
    if (this.#child === child) this.#child = null
    this.state = 'crashed'
    const pending = [...this.#pending.values()]
    this.#pending.clear()
    for (const p of pending) p.reject(new Error('worker handshake failed'))
    child.kill('SIGKILL')
  }

  #exited(child: ChildProcessWithoutNullStreams, code: number | null, signal: string | null): void {
    if (this.#child !== child) return
    this.#child = null
    this.state = code === 0 || signal === 'SIGTERM' ? 'stopped' : 'crashed'
    this.lastExit = { code, signal, at: Date.now() }
    console.log(`[editor-backend] worker exited code=${code} signal=${signal}`)
    const pending = [...this.#pending.values()]
    this.#pending.clear()
    for (const p of pending) p.reject(new Error(`worker exited (code ${code}, signal ${signal})`))
  }
}
