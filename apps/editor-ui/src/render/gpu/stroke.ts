import type { Rect, StrokeStyle } from '../../model/types.ts'
import { clipRect, intersect, union } from '../../model/rect.ts'
import { SHAPE_STRIDE } from '../../paint/dabs.ts'
import type { GpuEngine } from './device.ts'
import { COMPOSITE_PARAMS } from './layout.ts'
import { type Smudge, StrokeBuffer } from './strokeBuffer.ts'
import { bakeStroke, cloneSourceRect, cloneTransformRect, focusHalo, type StrokeHost } from './strokeBake.ts'

interface PendingStamp {
  dabs: number[]
  shapes: number[]
  rect: Rect | null
}

export class StrokePipeline {
  readonly #engine: GpuEngine
  readonly #width: number
  readonly #height: number
  readonly #host: StrokeHost
  readonly #strokes: StrokeBuffer
  #dabBuffer: GPUBuffer
  #shapeBuffer: GPUBuffer
  #tipBuffer: GPUBuffer
  #dualTipBuffer: GPUBuffer
  #dualTipDim: readonly [number, number] = [0, 0]
  #dualDabBuffer: GPUBuffer
  #dualShapeBuffer: GPUBuffer
  readonly #dualUniform: GPUBuffer
  readonly #placeholderPlane: GPUBuffer
  readonly #placeholderDual: GPUBuffer
  readonly #placeholderColor: GPUBuffer
  #pendingDual: { dabs: number[]; rect: Rect | null } = { dabs: [], rect: null }
  #smudgeIndex = 0
  #merged: GPUTexture | null = null
  #mergedReady: Promise<void> | null = null
  readonly #mergedPlaceholder: GPUTexture
  #tipDim: readonly [number, number] = [0, 0]
  #texBuffer: GPUBuffer
  #tex: readonly [number, number, number, number, number] = [0, 0, 1, 0, 0]
  readonly #stampUniform: GPUBuffer
  readonly #bakeUniform: GPUBuffer
  #strokeStyle: StrokeStyle | null = null
  #strokeRect: Rect | null = null
  #pending: PendingStamp = { dabs: [], shapes: [], rect: null }

  constructor(engine: GpuEngine, width: number, height: number, host: StrokeHost) {
    const device = engine.device
    this.#engine = engine
    this.#width = width
    this.#height = height
    this.#host = host
    this.#strokes = new StrokeBuffer(device, width, height, host.layers.geometry.tilesX[0]!, host.layers.geometry.tilesY[0]!)
    this.#dabBuffer = device.createBuffer({ label: 'dabs', size: 8 * 1024, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#shapeBuffer = device.createBuffer({ label: 'dab shapes', size: 16 * 1024, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#tipBuffer = device.createBuffer({ label: 'brush tip', size: 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#dualTipBuffer = device.createBuffer({ label: 'dual tip', size: 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#dualDabBuffer = device.createBuffer({ label: 'dual dabs', size: 1024, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#dualShapeBuffer = device.createBuffer({ label: 'dual shapes', size: 4096, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#dualUniform = device.createBuffer({ label: 'dual stamp', size: 112, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#placeholderPlane = device.createBuffer({ label: 'stroke plane placeholder', size: 16, usage: GPUBufferUsage.STORAGE })
    this.#placeholderDual = device.createBuffer({ label: 'dual plane placeholder', size: 16, usage: GPUBufferUsage.STORAGE })
    this.#placeholderColor = device.createBuffer({ label: 'tip colour placeholder', size: 16, usage: GPUBufferUsage.STORAGE })
    this.#mergedPlaceholder = device.createTexture({ label: 'merged placeholder', size: { width: 1, height: 1 }, format: 'rgba8unorm', usage: GPUTextureUsage.TEXTURE_BINDING })
    this.#texBuffer = device.createBuffer({ label: 'brush texture', size: 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#stampUniform = device.createBuffer({ label: 'stamp', size: 112, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#bakeUniform = device.createBuffer({ label: 'bake', size: 96, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
  }

  get strokes(): StrokeBuffer {
    return this.#strokes
  }

  get style(): StrokeStyle | null {
    return this.#strokeStyle
  }

  get colors(): GPUBuffer {
    return this.#strokes.color ?? this.#placeholderColor
  }

  get merged(): GPUTexture | null {
    return this.#merged
  }

  get mergedView(): GPUTexture {
    return this.#merged ?? this.#mergedPlaceholder
  }

  destroy(): void {
    this.#stampUniform.destroy()
    this.#bakeUniform.destroy()
    this.#strokes.dispose()
    this.#dabBuffer.destroy()
    this.#shapeBuffer.destroy()
    this.#tipBuffer.destroy()
    this.#texBuffer.destroy()
    this.#dualTipBuffer.destroy()
    this.#dualDabBuffer.destroy()
    this.#dualShapeBuffer.destroy()
    this.#dualUniform.destroy()
    this.#placeholderPlane.destroy()
    this.#placeholderDual.destroy()
    this.#placeholderColor.destroy()
    this.#mergedPlaceholder.destroy()
    this.#merged?.destroy()
  }

  get stroking(): boolean {
    return this.#strokeStyle !== null
  }

  beginStroke(style: StrokeStyle): void {
    this.#pendingBake?.run()
    this.#pendingBake = null
    this.#strokes.dropSmudge()
    if (style.tool === 'smudge') {
      const r = Math.max(style.size / 2, 0.5)
      const d = 2 * (Math.ceil(r) + 1) + 1
      this.#strokes.startSmudge(d)
    }
    this.#strokeStyle = style
    this.#strokeRect = null
    this.#pending = { dabs: [], shapes: [], rect: null }
    this.#tipDim = style.tip ? [style.tip.w, style.tip.h] : [0, 0]
    if (style.tip) {
      const values = Float32Array.from(style.tip.data, (v) => v / 255)
      if (this.#tipBuffer.size < values.byteLength) {
        this.#host.retire(this.#tipBuffer)
        this.#tipBuffer = this.#engine.device.createBuffer({ label: 'brush tip', size: values.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
      }
      this.#engine.device.queue.writeBuffer(this.#tipBuffer, 0, values)
    }
    this.#pendingDual = { dabs: [], rect: null }
    this.#smudgeIndex = 0
    if (this.#merged) this.#host.retireTexture(this.#merged)
    this.#merged = null
    this.#mergedReady = style.sampleAll ? this.#snapshotMerged() : null
    const dual = style.dual
    this.#dualTipDim = dual?.tip ? [dual.tip.w, dual.tip.h] : [0, 0]
    if (dual || (style.texture && !style.texture.eachTip)) this.#strokes.useDual()
    if (style.tipColors) this.#strokes.useColors()
    if (dual?.tip) {
      const values = Float32Array.from(dual.tip.data, (v) => v / 255)
      if (this.#dualTipBuffer.size < values.byteLength) {
        this.#host.retire(this.#dualTipBuffer)
        this.#dualTipBuffer = this.#engine.device.createBuffer({ label: 'dual tip', size: values.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
      }
      this.#engine.device.queue.writeBuffer(this.#dualTipBuffer, 0, values)
    }
    const tex = style.texture
    this.#tex = tex ? [tex.w, tex.h, tex.scale, tex.depth, tex.subtract ? 1 : 0] : [0, 0, 1, 0, 0]
    if (tex) {
      const values = Float32Array.from(tex.data, (v) => v / 255)
      if (this.#texBuffer.size < values.byteLength) {
        this.#host.retire(this.#texBuffer)
        this.#texBuffer = this.#engine.device.createBuffer({ label: 'brush texture', size: values.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
      }
      this.#engine.device.queue.writeBuffer(this.#texBuffer, 0, values)
    }
  }

  recolorStroke(color: readonly [number, number, number]): void {
    if (this.#strokeStyle) this.#strokeStyle = { ...this.#strokeStyle, color }
  }

  addDualDabs(dabs: readonly number[]): void {
    const dual = this.#strokeStyle?.dual
    if (!dual || dabs.length === 0) return
    const r = Math.max(dual.size / 2, 0.5) * (dual.tip ? 1.4143 : 1)
    let x0 = Infinity
    let y0 = Infinity
    let x1 = -Infinity
    let y1 = -Infinity
    for (let i = 0; i + 1 < dabs.length; i += 2) {
      const x = dabs[i]!
      const y = dabs[i + 1]!
      this.#pendingDual.dabs.push(x, y)
      x0 = Math.min(x0, x - r)
      y0 = Math.min(y0, y - r)
      x1 = Math.max(x1, x + r)
      y1 = Math.max(y1, y + r)
    }
    let rect = clipRect({ x: x0, y: y0, w: x1 - x0, h: y1 - y0 }, this.#width, this.#height)
    const clip = this.#strokeStyle?.clip
    if (rect && clip) rect = clipRect(intersect(rect, clip), this.#width, this.#height)
    const sel = this.#host.selBounds()
    if (rect && sel) rect = clipRect(intersect(rect, sel), this.#width, this.#height)
    this.#pendingDual.rect = union(this.#pendingDual.rect, rect)
  }

  #encodeDual(encoder: GPUCommandEncoder, stroke: StrokeStyle): void {
    const pending = this.#pendingDual
    this.#pendingDual = { dabs: [], rect: null }
    const dual = stroke.dual
    if (!dual || pending.dabs.length === 0 || !pending.rect) return
    const device = this.#engine.device
    const rect = pending.rect
    this.#strokes.ensure(encoder, rect, (b) => this.#host.retire(b))
    const acc = this.#strokes.acc
    const plane = this.#strokes.dual
    if (!acc || !plane) return
    const count = pending.dabs.length / 2
    const bytes = pending.dabs.length * 4
    if (this.#dualDabBuffer.size < bytes) {
      this.#host.retire(this.#dualDabBuffer)
      this.#dualDabBuffer = device.createBuffer({ label: 'dual dabs', size: Math.max(bytes, this.#dualDabBuffer.size * 2), usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    }
    device.queue.writeBuffer(this.#dualDabBuffer, 0, new Float32Array(pending.dabs))
    const shapeBytes = count * 32
    if (this.#dualShapeBuffer.size < shapeBytes) {
      this.#host.retire(this.#dualShapeBuffer)
      this.#dualShapeBuffer = device.createBuffer({ label: 'dual shapes', size: Math.max(shapeBytes, this.#dualShapeBuffer.size * 2), usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    }
    const shapes = new Float32Array(count * 8)
    for (let k = 0; k < count; k++) shapes.set([1, 1, 0, 1], k * 8)
    device.queue.writeBuffer(this.#dualShapeBuffer, 0, shapes)
    const r = Math.max(dual.size / 2, 0.5)
    const inner = Math.min(dual.hardness, Math.max(0, 1 - 1 / r))
    const clip = stroke.clip ?? { x: 0, y: 0, w: this.#width, h: this.#height }
    const data = new ArrayBuffer(112)
    const u = new Uint32Array(data)
    const f = new Float32Array(data)
    const i = new Int32Array(data)
    u.set([rect.x, rect.y, rect.w, rect.h, this.#width, this.#height, count], 0)
    f[7] = r
    f[8] = inner
    f[9] = 1
    i.set([Math.floor(clip.x), Math.floor(clip.y), Math.ceil(clip.x + clip.w), Math.ceil(clip.y + clip.h)], 10)
    f[14] = dual.hardness
    f.set([1, 0, 1, 1], 16)
    u.set(this.#dualTipDim, 20)
    const whole = stroke.texture && !stroke.texture.eachTip
    u.set(whole ? [this.#tex[0], this.#tex[1]] : [0, 0], 22)
    f[24] = whole ? this.#tex[2] : 1
    f[25] = whole ? this.#tex[3] : 0
    u[26] = whole ? this.#tex[4] : 0
    u[27] = 4 | 8 | (dual.mode << 8) | (whole ? 64 : 0)
    device.queue.writeBuffer(this.#dualUniform, 0, data)
    const pass = encoder.beginComputePass({ label: 'dual stamp' })
    pass.setPipeline(this.#engine.stampPipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.#engine.stampPipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: { buffer: this.#strokes.buffer } },
          { binding: 1, resource: { buffer: this.#dualDabBuffer, size: bytes } },
          { binding: 2, resource: { buffer: this.#dualUniform } },
          { binding: 3, resource: { buffer: this.#strokes.table } },
          { binding: 4, resource: { buffer: this.#dualShapeBuffer, size: shapeBytes } },
          { binding: 5, resource: { buffer: this.#dualTipBuffer } },
          { binding: 6, resource: { buffer: this.#texBuffer } },
          { binding: 7, resource: { buffer: acc } },
          { binding: 8, resource: { buffer: plane } },
          { binding: 9, resource: { buffer: this.#strokes.color ?? this.#placeholderColor } },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(rect.w / 8), Math.ceil(rect.h / 8))
    pass.end()
    this.#strokeRect = union(this.#strokeRect, rect)
    this.#host.markLayer(rect, this.#host.activeId())
  }

  addDabs(dabs: readonly number[], shapes?: readonly number[], colors?: readonly number[]): void {
    const stroke = this.#strokeStyle
    if (!stroke || dabs.length === 0) return
    const r = Math.max(stroke.size / 2, 0.5) * (stroke.tip ? 1.4143 : 1)
    let x0 = Infinity
    let y0 = Infinity
    let x1 = -Infinity
    let y1 = -Infinity
    for (let i = 0; i < dabs.length; i += 2) {
      const x = dabs[i]!
      const y = dabs[i + 1]!
      this.#pending.dabs.push(x, y)
      const k = (i / 2) * SHAPE_STRIDE
      const c = (i / 2) * 3
      const tr = colors ? colors[c]! : 0
      const tg = colors ? colors[c + 1]! : 0
      const tb = colors ? colors[c + 2]! : 0
      if (shapes) this.#pending.shapes.push(shapes[k]!, shapes[k + 1]!, shapes[k + 2]!, shapes[k + 3]!, 1 - shapes[k + 4]!, tr, tg, tb)
      else this.#pending.shapes.push(1, 1, 0, 1, 0, tr, tg, tb)
      x0 = Math.min(x0, x - r)
      y0 = Math.min(y0, y - r)
      x1 = Math.max(x1, x + r)
      y1 = Math.max(y1, y + r)
    }
    let rect = clipRect({ x: x0, y: y0, w: x1 - x0, h: y1 - y0 }, this.#width, this.#height)
    if (rect && stroke.clip) rect = clipRect(intersect(rect, stroke.clip), this.#width, this.#height)
    const sel = this.#host.selBounds()
    if (rect && sel) rect = clipRect(intersect(rect, sel), this.#width, this.#height)
    this.#pending.rect = union(this.#pending.rect, rect)
  }

  #pendingBake: { done: boolean; rect: Rect | null; run: () => Rect | null } | null = null

  async endStroke(): Promise<Rect | null> {
    const stroke = this.#strokeStyle
    if (!stroke) return null
    if (this.#mergedReady) await this.#mergedReady
    const flush = this.#engine.device.createCommandEncoder({ label: 'stroke flush' })
    this.encode(flush)
    this.#host.submit(flush)
    if (this.#strokes.smudge) {
      for (let guard = 0; guard < 64 && this.#strokes.smudge.wait && this.#pending.dabs.length > 0; guard++) {
        await this.#strokes.smudge.wait
        const more = this.#engine.device.createCommandEncoder({ label: 'smudge flush' })
        this.encode(more)
        this.#host.submit(more)
      }
      const done = this.#strokeRect
      this.#strokes.dropSmudge()
      this.#strokes.reset()
      this.#strokeStyle = null
      this.#strokeRect = null
      return done
    }
    const rect = this.#strokeRect
    const id = this.#host.activeId()
    const job = {
      done: false,
      rect: null as Rect | null,
      run: (): Rect | null => {
        if (!job.done) {
          job.done = true
          job.rect = this.#bakeStroke(stroke, rect, id)
        }
        return job.rect
      },
    }
    this.#pendingBake = job
    if (rect && id) await this.#host.pages().resident(stroke.target === 'mask' ? 'mask' : 'pixels', id, rect)
    const source =
      rect && id
        ? (focusHalo(stroke, rect, this.#width, this.#height) ??
          (stroke.cloneTransform ? cloneTransformRect(rect, stroke.cloneTransform, this.#width, this.#height) : stroke.cloneOffset ? cloneSourceRect(rect, stroke.cloneOffset, this.#width, this.#height) : null))
        : null
    if (source && id) await this.#host.pages().resident('pixels', stroke.cloneId ?? id, source)
    const out = job.run()
    if (this.#pendingBake === job) this.#pendingBake = null
    return out
  }

  #bakeStroke(stroke: StrokeStyle, rect: Rect | null, id: string | null): Rect | null {
    bakeStroke({ engine: this.#engine, width: this.#width, height: this.#height, host: this.#host, strokes: this.#strokes, bakeUniform: this.#bakeUniform, colors: this.colors, merged: this.#merged }, stroke, rect, id)
    this.#strokes.reset()
    this.#strokeStyle = null
    this.#strokeRect = null
    return rect
  }

  async #snapshotMerged(): Promise<void> {
    const rect = { x: 0, y: 0, w: this.#width, h: this.#height }
    const loads: Promise<void>[] = []
    for (const meta of this.#host.order()) {
      const slot = this.#host.slot(meta.id)
      if (slot === undefined || !meta.visible) continue
      if (meta.op !== 'end') for (const t of this.#host.layers.touch(slot, 0, rect)) loads.push(this.#host.pages().request(meta.id, 'pixels', 0, t.tx, t.ty))
      if (meta.mask) for (const t of this.#host.masks.touch(slot, 0, rect)) loads.push(this.#host.pages().request(meta.id, 'mask', 0, t.tx, t.ty))
    }
    await Promise.all(loads)
    this.#host.sync()
    const device = this.#engine.device
    const target = this.#host.createComposite(rect.w, rect.h)
    const uniform = device.createBuffer({ label: 'merged snapshot', size: COMPOSITE_PARAMS.size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    const encoder = device.createCommandEncoder({ label: 'merged snapshot' })
    const stroke = this.#strokeStyle
    this.#strokeStyle = null
    this.#host.compositePass(encoder, target, uniform, rect, rect, 0)
    this.#strokeStyle = stroke
    this.#host.submit(encoder)
    this.#host.retire(uniform)
    this.#merged = target
    if (this.#strokeRect) this.#host.markLayer(this.#strokeRect, this.#host.activeId())
  }

  #encodeSmudge(encoder: GPUCommandEncoder, stroke: StrokeStyle, smudge: Smudge): void {
    if (stroke.sampleAll && !this.#merged) return
    const pending = this.#pending
    this.#pending = { dabs: [], shapes: [], rect: null }
    const active = this.#host.activeId()
    const slot = active ? this.#host.slot(active) : undefined
    if (slot === undefined || pending.dabs.length === 0) return
    const device = this.#engine.device
    const r = Math.max(stroke.size / 2, 0.5)
    const inner = Math.min(stroke.hardness, Math.max(0, 1 - 1 / r))
    const R = Math.ceil(r) + 1
    let region: Rect = { x: 0, y: 0, w: this.#width, h: this.#height }
    if (stroke.clip) region = intersect(region, { x: Math.floor(stroke.clip.x), y: Math.floor(stroke.clip.y), w: Math.ceil(stroke.clip.x + stroke.clip.w) - Math.floor(stroke.clip.x), h: Math.ceil(stroke.clip.y + stroke.clip.h) - Math.floor(stroke.clip.y) })
    const bounds = this.#host.selBounds()
    if (bounds) region = intersect(region, bounds)
    const count = pending.dabs.length / 2
    const uniform = device.createBuffer({ label: 'smudge uniforms', size: (count + 1) * 256, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#host.retire(uniform)
    const data = new ArrayBuffer((count + 1) * 256)
    const sel = this.#host.selRect()
    const write = (k: number, box: Rect, ox: number, oy: number, mode: number, cx: number, cy: number) => {
      const i32 = new Int32Array(data, k * 256, 28)
      const u32 = new Uint32Array(data, k * 256, 28)
      const f32 = new Float32Array(data, k * 256, 28)
      i32.set([box.x, box.y, box.w, box.h, ox, oy], 0)
      u32.set([smudge.d, mode], 6)
      f32.set([cx, cy, r, inner, dabFlow, stroke.opacity], 8)
      u32.set([this.#host.selBounds() ? 1 : 0, slot], 14)
      f32.set([stroke.color[0] / 255, stroke.color[1] / 255, stroke.color[2] / 255, 1], 16)
      i32.set(sel, 20)
      u32[24] = stroke.finger ? 1 : 0
    }
    let rect: Rect | null = null
    let k = 0
    let dabFlow = stroke.flow
    const load = stroke.mixerLoad
    for (let i = 0; i < count; i++) {
      const cx = pending.dabs[i * 2]!
      const cy = pending.dabs[i * 2 + 1]!
      const ox = Math.floor(cx) - R
      const oy = Math.floor(cy) - R
      const box = intersect({ x: ox, y: oy, w: smudge.d, h: smudge.d }, region)
      const empty = box.w <= 0 || box.h <= 0
      if (empty && smudge.started) {
        this.#smudgeIndex++
        continue
      }
      if (!empty && this.#host.layers.ensure(slot, box, this.#width, this.#height).length > 0) {
        this.#pending = { dabs: pending.dabs.slice(i * 2), shapes: pending.shapes.slice(i * 8), rect: pending.rect }
        const owner = this.#host.activeId()
        if (!smudge.wait && owner) {
          let need = box
          for (let j = i + 1; j < count; j++) {
            const b = { x: Math.floor(pending.dabs[j * 2]!) - R, y: Math.floor(pending.dabs[j * 2 + 1]!) - R, w: smudge.d, h: smudge.d }
            const part = intersect(b, region)
            if (part.w > 0 && part.h > 0) need = union(need, part) ?? need
          }
          smudge.wait = this.#host.pages().resident('pixels', owner, need).finally(() => {
            smudge.wait = null
            this.#host.markLayer(need, this.#host.activeId())
          })
        }
        break
      }
      if (!empty) this.#host.layers.assertPrivate(slot, box)
      dabFlow = load !== undefined && load < 1 ? Math.fround(stroke.flow * Math.exp((-(1 - load) * this.#smudgeIndex) / 80)) : stroke.flow
      this.#smudgeIndex++
      const scratch = this.#host.scratch(empty ? { x: 0, y: 0, w: 1, h: 1 } : box, 'rgba8unorm')
      this.#host.retireTexture(scratch)
      if (!empty) {
        if (stroke.sampleAll && this.#merged) {
          encoder.copyTextureToTexture({ texture: this.#merged, origin: { x: box.x, y: box.y } }, { texture: scratch }, { width: box.w, height: box.h })
        } else {
          this.#host.copyRegion(encoder, this.#host.layers, slot, box, scratch)
        }
      }
      if (!smudge.started) {
        write(k, empty ? { x: 0, y: 0, w: 0, h: 0 } : box, ox, oy, 0, cx, cy)
        this.#runSmudge(encoder, uniform, k++, scratch, Math.ceil(smudge.d / 8), Math.ceil(smudge.d / 8), smudge.accum)
        smudge.started = true
        if (empty) continue
      }
      write(k, box, ox, oy, 1, cx, cy)
      this.#runSmudge(encoder, uniform, k++, scratch, Math.ceil(box.w / 8), Math.ceil(box.h / 8), smudge.accum)
      rect = union(rect, box)
    }
    device.queue.writeBuffer(uniform, 0, data)
    if (!rect) return
    this.#host.downsample(encoder, 'pixels', slot, rect)
    this.#strokeRect = union(this.#strokeRect, rect)
    this.#host.markLayer(rect, this.#host.activeId())
  }

  #runSmudge(encoder: GPUCommandEncoder, uniform: GPUBuffer, k: number, scratch: GPUTexture, gx: number, gy: number, accum: GPUBuffer): void {
    const device = this.#engine.device
    const pass = encoder.beginComputePass({ label: 'smudge' })
    pass.setPipeline(this.#engine.smudgePipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.#engine.smudgePipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: scratch.createView() },
          { binding: 1, resource: { buffer: accum } },
          { binding: 2, resource: this.#host.layers.texture.createView({ dimension: '2d-array' }) },
          { binding: 3, resource: { buffer: uniform, offset: k * 256, size: 112 } },
          { binding: 4, resource: this.#host.selection().createView() },
          { binding: 5, resource: { buffer: this.#host.layers.table } },
          { binding: 6, resource: { buffer: this.#host.levels } },
        ],
      }),
    )
    pass.dispatchWorkgroups(gx, gy)
    pass.end()
  }

  encode(encoder: GPUCommandEncoder): void {
    const stroke = this.#strokeStyle
    const smudge = this.#strokes.smudge
    if (stroke && smudge) {
      this.#encodeSmudge(encoder, stroke, smudge)
      return
    }
    if (stroke) this.#encodeDual(encoder, stroke)
    const pending = this.#pending
    if (!stroke || pending.dabs.length === 0 || !pending.rect) {
      this.#pending = { dabs: [], shapes: [], rect: null }
      return
    }
    const device = this.#engine.device
    const rect = pending.rect
    this.#strokes.ensure(encoder, rect, (b) => this.#host.retire(b))
    const count = pending.dabs.length / 2
    const bytes = pending.dabs.length * 4
    if (this.#dabBuffer.size < bytes) {
      this.#host.retire(this.#dabBuffer)
      this.#dabBuffer = device.createBuffer({ label: 'dabs', size: Math.max(bytes, this.#dabBuffer.size * 2), usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    }
    device.queue.writeBuffer(this.#dabBuffer, 0, new Float32Array(pending.dabs))
    const shapeBytes = count * 32
    if (this.#shapeBuffer.size < shapeBytes) {
      this.#host.retire(this.#shapeBuffer)
      const size = Math.max(shapeBytes, this.#shapeBuffer.size * 2)
      this.#shapeBuffer = device.createBuffer({ label: 'dab shapes', size, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    }
    device.queue.writeBuffer(this.#shapeBuffer, 0, new Float32Array(pending.shapes))
    const r = Math.max(stroke.size / 2, 0.5)
    const inner = Math.min(stroke.hardness, Math.max(0, 1 - 1 / r))
    const clip = stroke.clip ?? { x: 0, y: 0, w: this.#width, h: this.#height }
    const data = new ArrayBuffer(112)
    const u = new Uint32Array(data)
    const f = new Float32Array(data)
    const i = new Int32Array(data)
    u.set([rect.x, rect.y, rect.w, rect.h, this.#width, this.#height, count], 0)
    f[7] = r
    f[8] = inner
    f[9] = stroke.flow
    i.set([Math.floor(clip.x), Math.floor(clip.y), Math.ceil(clip.x + clip.w), Math.ceil(clip.y + clip.h)], 10)
    f[14] = stroke.hardness
    const roundness = stroke.roundness ?? 1
    const angle = ((stroke.angle ?? 0) * Math.PI) / 180
    f.set([Math.fround(Math.cos(Math.fround(angle))), Math.fround(Math.sin(Math.fround(angle))), 1 / roundness, roundness < 1 ? 0 : 1], 16)
    u.set(this.#tipDim, 20)
    u.set([this.#tex[0], this.#tex[1]], 22)
    f[24] = this.#tex[2]
    f[25] = this.#tex[3]
    u[26] = this.#tex[4]
    u[27] = (stroke.noise ? 2 : 0) | (stroke.dual ? 4 | (stroke.dual.mode << 8) : 0) | (stroke.tipColors ? 32 : 0) | (stroke.texture && !stroke.texture.eachTip ? 64 : 0)
    device.queue.writeBuffer(this.#stampUniform, 0, data)
    const pass = encoder.beginComputePass({ label: 'stamp' })
    pass.setPipeline(this.#engine.stampPipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.#engine.stampPipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: { buffer: this.#strokes.buffer } },
          { binding: 1, resource: { buffer: this.#dabBuffer, size: bytes } },
          { binding: 2, resource: { buffer: this.#stampUniform } },
          { binding: 3, resource: { buffer: this.#strokes.table } },
          { binding: 4, resource: { buffer: this.#shapeBuffer, size: shapeBytes } },
          { binding: 5, resource: { buffer: this.#tipBuffer } },
          { binding: 6, resource: { buffer: this.#texBuffer } },
          { binding: 7, resource: { buffer: this.#strokes.acc ?? this.#placeholderPlane } },
          { binding: 8, resource: { buffer: this.#strokes.dual ?? this.#placeholderDual } },
          { binding: 9, resource: { buffer: this.#strokes.color ?? this.#placeholderColor } },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(rect.w / 8), Math.ceil(rect.h / 8))
    pass.end()
    this.#strokeRect = union(this.#strokeRect, rect)
    this.#host.markLayer(rect, this.#host.activeId())
    this.#pending = { dabs: [], shapes: [], rect: null }
  }
}
