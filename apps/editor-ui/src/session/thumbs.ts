import { isGroup, ownsPixels } from '../model/layerTree.ts'
import type { ChannelInfo, Rect, Snapshot } from '../model/types.ts'
import { call } from '../platform/rpc.ts'
import { boxThumb, type Thumb } from './sessionUtil.ts'

export interface ThumbsHost {
  readonly id: string
  readonly snapshot: Snapshot
  readonly channels: readonly ChannelInfo[]
  readonly closed: boolean
  changed(): void
}

export class SessionThumbs {
  readonly thumbs = new Map<string, Thumb>()
  readonly maskThumbs = new Map<string, Thumb>()
  readonly filterMaskThumbs = new Map<string, Thumb>()
  readonly channelThumbs = new Map<string, Thumb>()
  colorThumbs: { rgb: Thumb; r: Thumb; g: Thumb; b: Thumb } | null = null
  #thumbTimer: ReturnType<typeof setTimeout> | null = null
  #thumbWanted = new Set<string>()
  #channelsTimer: ReturnType<typeof setTimeout> | null = null
  readonly #host: ThumbsHost

  constructor(host: ThumbsHost) {
    this.#host = host
  }

  requestChannels(): void {
    if (this.#channelsTimer || this.#host.closed) return
    this.#channelsTimer = setTimeout(() => {
      this.#channelsTimer = null
      if (this.#host.closed) return
      void this.#channelThumbs().then(() => this.#host.changed())
    }, 200)
  }

  async #channelThumbs(): Promise<void> {
    const { width, height } = this.#host.snapshot
    let level = 0
    while (level < 4 && Math.max(width, height) >> level > 256) level++
    const rect = { x: 0, y: 0, w: Math.ceil(width / 2 ** level), h: Math.ceil(height / 2 ** level) }
    try {
      const comp = await call<{ rect: Rect }>('composite.read', { document_id: this.#host.id, rect, level })
      const got = comp.result.rect
      const rgba = boxThumb(comp.bin, got.w, got.h, 4, 64)
      const grey = (c: number): Thumb => {
        const out = new Uint8ClampedArray(rgba.data.length)
        for (let i = 0; i < out.length; i += 4) {
          const v = rgba.data[i + c]!
          out.set([v, v, v, 255], i)
        }
        return { ...rgba, data: out }
      }
      this.colorThumbs = { rgb: rgba, r: grey(0), g: grey(1), b: grey(2) }
      const keep = new Set<string>()
      for (const ch of this.#host.channels) {
        keep.add(ch.id)
        if (this.channelThumbs.get(ch.id)?.generation === ch.generation) continue
        const reply = await call<{ rect: Rect }>('channel.read', { document_id: this.#host.id, channel_id: ch.id, rect, level })
        const r = reply.result.rect
        this.channelThumbs.set(ch.id, { ...boxThumb(reply.bin, r.w, r.h, 1, 64), generation: ch.generation })
      }
      for (const id of [...this.channelThumbs.keys()]) if (!keep.has(id)) this.channelThumbs.delete(id)
    } catch (error) {
      console.log(`[editor] channel thumbnails: ${String(error)}`)
    }
  }

  request(ids: readonly string[]): void {
    if (this.#host.closed) return
    for (const id of ids) this.#thumbWanted.add(id)
    if (this.#thumbTimer) return
    this.#thumbTimer = setTimeout(() => {
      this.#thumbTimer = null
      if (this.#host.closed) return
      const wanted = [...this.#thumbWanted]
      this.#thumbWanted.clear()
      void Promise.all(wanted.map((id) => this.#thumb(id))).then(() => this.#host.changed())
    }, 120)
  }

  async #thumb(id: string): Promise<void> {
    const node = this.#host.snapshot.nodes.find((n) => n.id === id)
    if (!node || (isGroup(node) && !node.mask)) return
    try {
      if (ownsPixels(node) && this.thumbs.get(id)?.generation !== node.generation) {
        const reply = await call<{ width: number; height: number }>('layer.thumbnail', { document_id: this.#host.id, layer_id: id, max: 64 })
        this.thumbs.set(id, { width: reply.result.width, height: reply.result.height, data: new Uint8ClampedArray(reply.bin), generation: node.generation })
      }
      await this.#maskThumb(id, 'mask', node.mask?.generation, this.maskThumbs)
      await this.#maskThumb(id, 'filter_mask', node.smart?.mask?.generation, this.filterMaskThumbs)
    } catch (error) {
      console.log(`[editor] thumbnail ${id}: ${String(error)}`)
    }
  }

  async #maskThumb(id: string, channel: 'mask' | 'filter_mask', generation: number | undefined, into: Map<string, Thumb>): Promise<void> {
    if (generation === undefined) {
      into.delete(id)
      return
    }
    if (into.get(id)?.generation === generation) return
    const m = await call<{ width: number; height: number }>('layer.thumbnail', { document_id: this.#host.id, layer_id: id, max: 64, channel })
    const { width, height } = m.result
    let data = new Uint8ClampedArray(m.bin)
    if (data.length === width * height) {
      const rgba = new Uint8ClampedArray(width * height * 4)
      for (let i = 0; i < width * height; i++) rgba.set([data[i]!, data[i]!, data[i]!, 255], i * 4)
      data = rgba
    }
    into.set(id, { width, height, data, generation })
  }

  stop(): void {
    if (this.#thumbTimer) clearTimeout(this.#thumbTimer)
    if (this.#channelsTimer) clearTimeout(this.#channelsTimer)
    this.#thumbTimer = null
    this.#channelsTimer = null
    this.#thumbWanted.clear()
  }
}
