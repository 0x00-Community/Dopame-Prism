import { perf } from '../../platform/perf.ts'
import type { CompositeStat } from './prefix.ts'

const TIMED_PASSES = 4

export class DisplayTimer {
  readonly #set: GPUQuerySet | null
  readonly #resolve: GPUBuffer | null
  readonly #read: GPUBuffer | null
  #armed = false
  #busy = false

  constructor(device: GPUDevice) {
    const on = device.features.has('timestamp-query')
    this.#set = on ? device.createQuerySet({ type: 'timestamp', count: 2 }) : null
    this.#resolve = on ? device.createBuffer({ label: 'display time', size: 16, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC }) : null
    this.#read = on ? device.createBuffer({ label: 'display time read', size: 16, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST }) : null
  }

  writes(): { timestampWrites?: GPURenderPassTimestampWrites } {
    this.#armed = perf.logging && this.#set !== null && !this.#busy
    return this.#armed && this.#set ? { timestampWrites: { querySet: this.#set, beginningOfPassWriteIndex: 0, endOfPassWriteIndex: 1 } } : {}
  }

  resolve(encoder: GPUCommandEncoder): void {
    if (!this.#armed || !this.#set || !this.#resolve || !this.#read) return
    encoder.resolveQuerySet(this.#set, 0, 2, this.#resolve, 0)
    encoder.copyBufferToBuffer(this.#resolve, 0, this.#read, 0, 16)
  }

  report(detail: Record<string, unknown>): void {
    const read = this.#read
    if (!this.#armed || !read) return
    this.#armed = false
    this.#busy = true
    void read
      .mapAsync(GPUMapMode.READ, 0, 16)
      .then(() => {
        const t = new BigUint64Array(read.getMappedRange(0, 16).slice(0))
        read.unmap()
        perf.span('gpu', 'display', Number(t[1]! - t[0]!) / 1e6, { ...detail, clock: 'timestamp' })
      })
      .catch(() => undefined)
      .finally(() => {
        this.#busy = false
      })
  }

  destroy(): void {
    this.#set?.destroy()
    this.#resolve?.destroy()
    this.#read?.destroy()
  }
}

export class PassTimer {
  readonly #device: GPUDevice
  readonly #set: GPUQuerySet | null
  readonly #resolve: GPUBuffer | null
  readonly #read: GPUBuffer | null
  #busy = false
  #armed = false
  #next = 0

  constructor(device: GPUDevice) {
    this.#device = device
    const on = device.features.has('timestamp-query')
    this.#set = on ? device.createQuerySet({ type: 'timestamp', count: TIMED_PASSES * 2 }) : null
    this.#resolve = on ? device.createBuffer({ label: 'pass times', size: TIMED_PASSES * 16, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC }) : null
    this.#read = on ? device.createBuffer({ label: 'pass times read', size: TIMED_PASSES * 16, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST }) : null
  }

  begin(): boolean {
    this.#armed = !this.#busy
    this.#next = 0
    return true
  }

  writes(): { timestampWrites?: GPUComputePassTimestampWrites } {
    if (!this.#armed || !this.#set || this.#next >= TIMED_PASSES) return {}
    const at = this.#next++
    return { timestampWrites: { querySet: this.#set, beginningOfPassWriteIndex: at * 2, endOfPassWriteIndex: at * 2 + 1 } }
  }

  resolve(encoder: GPUCommandEncoder): void {
    if (!this.#armed || !this.#set || !this.#resolve || !this.#read || this.#next === 0) return
    encoder.resolveQuerySet(this.#set, 0, this.#next * 2, this.#resolve, 0)
    encoder.copyBufferToBuffer(this.#resolve, 0, this.#read, 0, this.#next * 16)
  }

  cancel(): void {
    this.#armed = false
  }

  report(stat: CompositeStat, level: number): void {
    const passes = this.#next
    const t0 = performance.now()
    const detail = { ...stat, level, passes }
    if (!this.#armed || !this.#read || passes === 0) {
      void this.#device.queue.onSubmittedWorkDone().then(() => perf.span('gpu', 'composite', performance.now() - t0, { ...detail, clock: 'queue' }))
      return
    }
    this.#armed = false
    this.#busy = true
    const read = this.#read
    void read
      .mapAsync(GPUMapMode.READ, 0, passes * 16)
      .then(() => {
        const t = new BigUint64Array(read.getMappedRange(0, passes * 16).slice(0))
        read.unmap()
        const ms: number[] = []
        for (let i = 0; i < passes; i++) ms.push(Number(t[i * 2 + 1]! - t[i * 2]!) / 1e6)
        perf.span('gpu', 'composite', ms.reduce((a, b) => a + b, 0), { ...detail, clock: 'timestamp', pass: ms.map((v) => +v.toFixed(3)) })
      })
      .catch(() => undefined)
      .finally(() => {
        this.#busy = false
      })
  }

  destroy(): void {
    this.#set?.destroy()
    this.#resolve?.destroy()
    this.#read?.destroy()
  }
}
