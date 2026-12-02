import type { DisplayBackend } from '../model/display.ts'
import { displayProgram, effectLayers, parseEffectId, QUICK_MASK_LAYER } from '../model/layerTree.ts'
import { pageBytes } from '../model/tileReply.ts'
import type { Adjustment, Rect, Snapshot } from '../model/types.ts'
import type { ChannelView } from './channels.ts'
import { GHOST, MASK_VIEW, type TileRead } from './sessionUtil.ts'

export interface ProgramHost {
  readonly snapshot: Snapshot
  readonly display: DisplayBackend
  readonly activeLayerId: string
  readonly closed: boolean
  maskView: string | null
  changed(): void
}

export interface ProgramParts {
  readonly channels: ChannelView
  readPixels(id: string, rect: Rect, level: number): Promise<TileRead>
}

export class SessionProgram {
  #ghosts = new Map<string, { dx: number; dy: number }>()
  #ghostKeys = new Map<string, string>()
  #effects = new Set<string>()
  readonly #adjusting = new Map<string, Adjustment>()
  readonly #host: ProgramHost
  readonly #parts: ProgramParts

  constructor(host: ProgramHost, parts: ProgramParts) {
    this.#host = host
    this.#parts = parts
  }

  #fullCanvas(): Rect {
    return { x: 0, y: 0, w: this.#host.snapshot.width, h: this.#host.snapshot.height }
  }

  toggleMaskView(id: string | null): void {
    const host = this.#host
    const next = id && host.maskView !== id ? id : null
    if (host.maskView) host.display.release(`${host.maskView}${MASK_VIEW}`)
    host.maskView = next
    this.push()
    if (next) host.display.invalidate(`${next}${MASK_VIEW}`, this.#fullCanvas(), this.#fullCanvas())
    host.changed()
  }

  #ghostKey(layerId: string): string | null {
    const node = this.#host.snapshot.nodes.find((n) => n.id === layerId)
    const f = node?.outside
    return node && f ? `${node.generation}:${f.x},${f.y},${f.w},${f.h}:${this.#host.display.displayLevel}` : null
  }

  prepareGhost(layerId: string): void {
    const host = this.#host
    const key = this.#ghostKey(layerId)
    if (!key || this.#ghostKeys.get(layerId) === key) return
    this.#ghostKeys.set(layerId, key)
    const id = `${layerId}${GHOST}`
    const level = host.display.displayLevel
    const n = 2 ** level
    const rect = { x: 0, y: 0, w: Math.ceil(host.snapshot.width / n), h: Math.ceil(host.snapshot.height / n) }
    void this.#parts
      .readPixels(id, rect, level)
      .then((reply) => {
        if (this.#ghostKeys.get(layerId) !== key || host.closed) return
        host.display.invalidate(id, this.#fullCanvas(), this.#fullCanvas())
        const got = reply.rect
        if (got.w > 0 && got.h > 0) host.display.uploadAt(id, 'pixels', level, got, pageBytes(reply.data, got.w, got.h))
        host.changed()
      })
      .catch(() => this.#ghostKeys.delete(layerId))
  }

  setGhost(layerId: string, dx: number, dy: number): void {
    const host = this.#host
    const node = host.snapshot.nodes.find((n) => n.id === layerId)
    const f = node?.outside
    if (!f) return
    const id = `${layerId}${GHOST}`
    if (!this.#ghosts.has(layerId)) {
      this.#ghosts.set(layerId, { dx, dy })
      this.prepareGhost(layerId)
      this.push()
    }
    const s = Math.min(1, host.snapshot.width / f.w, host.snapshot.height / f.h)
    host.display.setTransform(id, [s, 0, 0, s, -s * (f.x + dx), -s * (f.y + dy)], s < 1)
  }

  clearGhosts(): void {
    if (this.#ghosts.size === 0) return
    for (const id of this.#ghosts.keys()) this.#host.display.setTransform(`${id}${GHOST}`, null)
    this.#ghosts.clear()
    this.push()
  }

  invalidateEffects(): void {
    const snapshot = this.#host.snapshot
    for (const e of effectLayers(snapshot.nodes, snapshot.width, snapshot.height)) this.#host.display.invalidate(e.id, this.#fullCanvas(), e.bounds)
  }

  previewAdjustment(id: string, adj: Adjustment | null): void {
    if (adj) this.#adjusting.set(id, adj)
    else this.#adjusting.delete(id)
    this.push()
  }

  forgetDisplay(): void {
    this.#ghosts.clear()
    this.#effects = new Set()
  }

  push(): void {
    const host = this.#host
    const program = displayProgram(host.snapshot.nodes, this.#adjusting)
    if (host.maskView && host.snapshot.nodes.some((n) => n.id === host.maskView && n.mask)) {
      program.push({ id: `${host.maskView}${MASK_VIEW}`, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255 })
    } else host.maskView = null
    for (const layer of this.#ghosts.keys()) {
      const at = program.findIndex((m) => m.id === layer)
      if (at >= 0) program.splice(at + 1, 0, { ...program[at]!, id: `${layer}${GHOST}`, mask: 0, overlay: undefined, gradient: undefined })
    }
    const effects = new Set(program.filter((m) => parseEffectId(m.id)).map((m) => m.id))
    for (const id of this.#effects) if (!effects.has(id)) host.display.release(id)
    this.#effects = effects
    const quick = this.#parts.channels.appendTo(program)
    host.display.setLayers(program, quick ? QUICK_MASK_LAYER : host.activeLayerId)
    host.display.setColor(host.snapshot.color?.profile ?? null)
  }
}
