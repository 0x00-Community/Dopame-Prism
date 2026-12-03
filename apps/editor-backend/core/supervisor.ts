import { Buffer } from 'node:buffer'
import { encodeFrame, FrameDecoder, type Frame } from './frames.ts'
import type { BackendHost, NativeChild } from './host.ts'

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
  readonly #host: BackendHost
  #child: NativeChild | null = null
  #pending = new Map<string, Pending>()
  #decoder = new FrameDecoder()
  #restarts: number[] = []
  #ready: Promise<void> | null = null
  #seq = 0

  constructor(host: BackendHost) {
    this.#host = host
    this.binary = host.worker
    this.dataDir = host.dataDir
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
    if (!child) return Promise.resolve()
    return new Promise((resolve) => {
      const term = setTimeout(() => child.kill('SIGTERM'), graceMs)
      const kill = setTimeout(() => child.kill('SIGKILL'), killMs)
      void child.exited.then(() => {
        clearTimeout(term)
        clearTimeout(kill)
        resolve()
      })
      child.closeStdin()
    })
  }

  #send(json: Record<string, unknown>, bin?: Uint8Array): Promise<WorkerReply> {
    const child = this.#child
    if (!child) return Promise.reject(new Error('worker is not running'))
    return new Promise((resolve, reject) => {
      const id = `b${++this.#seq}`
      this.#pending.set(id, { resolve, reject })
      for (const part of encodeFrame({ ...json, request_id: id }, bin)) child.write(part)
    })
  }

  async #start(): Promise<void> {
    const binary = this.binary
    if (!binary) {
      this.state = 'missing'
      throw new Error(`editor-worker for ${this.#host.platform} is not in the package`)
    }
    const now = Date.now()
    this.#restarts = this.#restarts.filter((at) => now - at < 60_000)
    if (this.#restarts.length >= RESTARTS_PER_MINUTE) {
      this.state = 'crashed'
      throw new Error(`editor-worker crashed ${RESTARTS_PER_MINUTE} times within a minute; not restarting`)
    }
    this.#restarts.push(now)
    this.#decoder = new FrameDecoder()
    const child = await this.#host.spawn(binary, ['--data-dir', this.dataDir], {
      stdout: (chunk) => this.#receive(chunk),
      stderr: (chunk) => {
        for (const line of Buffer.from(chunk.buffer, chunk.byteOffset, chunk.byteLength).toString('utf8').split('\n')) {
          if (line.trim()) console.log(`[editor-worker] ${line}`)
        }
      },
    })
    this.state = 'starting'
    this.#child = child
    void child.exited.then((exit) => this.#exited(child, exit.code, exit.signal))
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

  #receive(chunk: Uint8Array): void {
    let frames: Frame[]
    try {
      frames = this.#decoder.push(Buffer.from(chunk.buffer, chunk.byteOffset, chunk.byteLength))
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

  #abandon(child: NativeChild): void {
    if (this.#child === child) this.#child = null
    this.state = 'crashed'
    const pending = [...this.#pending.values()]
    this.#pending.clear()
    for (const p of pending) p.reject(new Error('worker handshake failed'))
    child.kill('SIGKILL')
  }

  #exited(child: NativeChild, code: number | null, signal: string | null): void {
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
