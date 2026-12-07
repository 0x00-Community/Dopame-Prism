import type { FloatMove, LayerDisplayMeta } from '../../model/display.ts'
import type { Adjustment, Rect } from '../../model/types.ts'
import type { PageAtlas } from './atlas.ts'
import type { GpuEngine } from './device.ts'
import type { FilterPass } from './filter.ts'
import { COMPOSITE_PARAMS } from './layout.ts'
import { META_STRIDE, type Metas, type Span } from './prefix.ts'
import type { StrokePipeline } from './stroke.ts'
import type { PassTimer } from './timers.ts'
import { adjustUniform, grayOf, strokeCode, strokeColor } from './uniforms.ts'

const BOARD_CODE = 9

export interface CompositeHost {
  readonly engine: GpuEngine
  readonly width: number
  readonly height: number
  readonly layers: PageAtlas
  readonly masks: PageAtlas
  readonly levels: GPUBuffer
  readonly stroke: StrokePipeline
  readonly filter: FilterPass
  order(): readonly LayerDisplayMeta[]
  activeId(): string | null
  hidden(): string | null
  slot(id: string): number | undefined
  slotOf(id: string): number
  transform(id: string): { readonly inverse: readonly number[]; readonly smooth: boolean } | undefined
  lutBase(id: string): number | undefined
  lut(): GPUBuffer
  selBounds(): Rect | null
  selRect(): [number, number, number, number]
  selection(): GPUTexture
  float(): FloatMove | null
  adjust(): { readonly id: string; readonly adj: Adjustment } | null
  composite(): GPUTexture
  prefix(): GPUTexture | null
  placeholder(): GPUTexture
  timestamps(): ReturnType<PassTimer['writes']>
  retire(buffer: GPUBuffer): void
}

export class CompositeProgram {
  readonly #host: CompositeHost
  #metaBuffer: GPUBuffer

  constructor(host: CompositeHost) {
    this.#host = host
    this.#metaBuffer = host.engine.device.createBuffer({ label: 'metas', size: META_STRIDE * 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
  }

  writeMetas(): Metas {
    const host = this.#host
    const device = host.engine.device
    const order = host.order()
    const count = order.length
    const metaBytes = Math.max(1, count) * META_STRIDE
    if (this.#metaBuffer.size < metaBytes) {
      host.retire(this.#metaBuffer)
      this.#metaBuffer = device.createBuffer({ label: 'metas', size: metaBytes * 2, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    }
    const metas = new ArrayBuffer(metaBytes)
    const mf = new Float32Array(metas)
    const mu = new Uint32Array(metas)
    let activeIndex = 0xffffffff
    const hidden = host.hidden()
    const activeId = host.activeId()
    order.forEach((meta, index) => {
      const base = (index * META_STRIDE) / 4
      const transform = host.transform(meta.id)
      const inv = transform?.inverse ?? [1, 0, 0, 1, 0, 0]
      mf[base] = meta.opacity
      mf[base + 48] = meta.fill ?? 1
      if (meta.blendIf) {
        mu[base + 49] = 1
        mu.set(meta.blendIf, base + 52)
      }
      mu[base + 1] = meta.mode
      mu[base + 2] = meta.visible && meta.id !== hidden ? 1 : 0
      mu[base + 3] = host.slot(meta.id) ?? 0
      mf.set([inv[0]!, inv[1]!, inv[2]!, inv[3]!, inv[4]!, inv[5]!], base + 4)
      const projective = !!transform && transform.inverse.length >= 9
      mu[base + 10] = transform?.smooth ? (projective && transform.inverse[8]! < 0 ? 3 : 1) : 0
      mf.set(projective ? [transform.inverse[6]!, transform.inverse[7]!] : [0, 0], base + 46)
      mu[base + 11] = meta.mask
      mf[base + 12] = meta.maskValue / 255
      mu[base + 13] = meta.op === 'begin' ? 1 : meta.op === 'end' ? 2 : meta.op === 'adjust' ? 3 : meta.op === 'quickmask' ? 4 : meta.op === 'mark' ? 5 : 0
      mu[base + 14] = meta.knockout ? 5 : meta.uncomposite ? 4 : meta.atop ? 2 : meta.isolated ? 1 : meta.keepAlpha ? 3 : 0
      if (meta.op === 'quickmask') mu[base + 15] = meta.solo ? 1 : 0
      // A mark writes slot adjKind; a knockout end reads slot adjKind - 1 (0 is transparent).
      if (meta.op === 'mark') mu[base + 15] = meta.mark ?? 0
      if (meta.knockout) mu[base + 15] = (meta.mark ?? -1) + 1
      if (meta.board && (meta.op === 'begin' || meta.op === 'end')) {
        const owner = meta.op === 'begin' ? meta.id.slice(0, -'#begin'.length) : meta.id
        const moved = host.transform(owner)?.inverse
        const r = meta.board.rect
        const f = meta.board.fill
        mu[base + 15] = BOARD_CODE
        mf.set([r.x - (moved ? moved[4]! : 0), r.y - (moved ? moved[5]! : 0), r.w, r.h], base + 16)
        mf.set([f[0] / 255, f[1] / 255, f[2] / 255, f[3] / 255], base + 20)
      }
      if (meta.op === 'adjust' && meta.adjust) {
        const au = adjustUniform(meta.adjust, host.lutBase(meta.id) ?? 0)
        mu[base + 15] = au.code
        mf.set(au.a, base + 16)
        mf.set(au.b, base + 20)
      }
      if (meta.overlay) {
        const c = meta.overlay.color
        mf.set([c[0] / 255, c[1] / 255, c[2] / 255, meta.overlay.opacity], base + 24)
        mu[base + 28] = meta.overlay.mode
        mu[base + 29] = 1
      }
      if (meta.gradient) {
        const g = meta.gradient
        const lut = g.table ? host.lutBase(`${meta.id}#gradient`) : undefined
        mu[base + 30] = lut === undefined ? 1 : 2 + lut
        mu[base + 31] = g.mode
        mf.set([g.from[0] / 255, g.from[1] / 255, g.from[2] / 255, g.opacity], base + 32)
        mf.set([g.to[0] / 255, g.to[1] / 255, g.to[2] / 255, g.toAlpha], base + 36)
        mf.set([g.line[0], g.line[1], g.line[2], g.fromAlpha], base + 40)
        mu[base + 44] = g.style
        mu[base + 45] = g.reverse ? 1 : 0
        mf.set(g.dir, base + 50)
      }
      if (meta.id === activeId && !meta.shadow) activeIndex = index
    })
    device.queue.writeBuffer(this.#metaBuffer, 0, metas)
    return { words: mu, active: activeIndex }
  }

  pass(encoder: GPUCommandEncoder, target: GPUTexture, uniform: GPUBuffer, dirty: Rect, origin: { x: number; y: number }, level: number, span: Span = {}): void {
    const host = this.#host
    const device = host.engine.device
    const metas = span.metas ?? this.writeMetas()
    const count = span.end ?? host.order().length
    const start = span.start ?? 0
    const activeIndex = span.prefix ? 0xffffffff : metas.active
    const strokes = host.stroke
    const stroke = strokes.style
    const onMask = stroke?.target === 'mask'
    const selBounds = host.selBounds()
    const p = COMPOSITE_PARAMS.writer()
      .set('origin', [dirty.x, dirty.y])
      .set('size', [dirty.w, dirty.h])
      .set('canvas', [host.width, host.height])
      .set('count', count)
      .set('start', start)
      .set('prefixO', span.prefixAt ? [span.prefixAt.x, span.prefixAt.y] : [0, 0])
      .set('activeIndex', activeIndex)
      .set('tool', stroke ? (onMask ? 1 : strokeCode(stroke)) : 0)
      .set('strokeOpacity', stroke?.opacity ?? 0)
      .set('selOn', selBounds ? 1 : 0)
      .set('editMask', onMask ? 1 : 0)
      .set('selRect', host.selRect())
      .set('region', [origin.x, origin.y])
      .set('level', level)
    if (stroke) p.set('color', strokeColor(stroke))
    if (stroke?.tipColors && strokes.strokes.color) p.set('tipColors', 1)
    if (stroke?.paintMode) p.set('strokeMode', stroke.paintMode)
    if (stroke?.wet) p.set('strokeWet', 1)
    if (stroke?.sampleAll && strokes.merged) p.set('sampleAll', 1)
    if (stroke && onMask) p.set('gray', grayOf(stroke.color))
    if (stroke?.cloneOffset) p.set('cloneD', [stroke.cloneOffset[0], stroke.cloneOffset[1]])
    if (stroke?.cloneId) p.set('cloneSlot', host.slotOf(stroke.cloneId)).set('cloneOwn', 1)
    if (stroke?.cloneTransform) p.set('cloneXf', 1).set('cloneM', stroke.cloneTransform.slice(0, 4)).set('cloneT', stroke.cloneTransform.slice(4, 6))
    const float = host.float()
    if (float) {
      p.set('floatOn', float.inverse ? 2 : 1).set('fillOn', float.fill ? 1 : 0).set('floatD', [float.dx, float.dy])
      if (float.inverse) p.set('floatM', float.inverse.slice(0, 4)).set('floatT', float.inverse.slice(4, 6))
      if (float.fill) p.set('fill', float.fill.map((v) => v / 255))
    }
    const adjust = host.adjust()
    if (adjust && adjust.id === host.activeId()) {
      const au = adjustUniform(adjust.adj)
      p.set('adjKind', au.code).set('adjA', au.a).set('adjB', au.b)
    }
    const filter = host.filter
    const composite = host.composite()
    if (filter.on && target === composite) p.set('filterOn', filter.target?.params.whole ? 2 : 1).set('filterO', filter.origin)
    device.queue.writeBuffer(uniform, 0, p.data)
    const prefix = host.prefix()
    const pass = encoder.beginComputePass({ label: 'composite', ...(target === composite || target === prefix ? host.timestamps() : {}) })
    const pipeline = span.prefix ? host.engine.prefixPipeline : host.engine.compositePipeline
    pass.setPipeline(pipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: pipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: host.layers.texture.createView({ dimension: '2d-array' }) },
          { binding: 1, resource: { buffer: this.#metaBuffer } },
          { binding: 2, resource: { buffer: strokes.strokes.buffer } },
          { binding: 3, resource: target.createView() },
          { binding: 4, resource: { buffer: uniform } },
          { binding: 5, resource: host.selection().createView() },
          { binding: 6, resource: host.masks.texture.createView({ dimension: '2d-array' }) },
          { binding: 7, resource: { buffer: host.lut() } },
          { binding: 8, resource: { buffer: host.layers.table } },
          { binding: 9, resource: { buffer: host.masks.table } },
          { binding: 10, resource: { buffer: strokes.strokes.table } },
          { binding: 12, resource: host.layers.levelTexture.createView({ dimension: '2d-array' }) },
          { binding: 13, resource: host.masks.levelTexture.createView({ dimension: '2d-array' }) },
          { binding: 14, resource: { buffer: host.levels } },
          { binding: 15, resource: filter.texture.createView() },
          { binding: 16, resource: { buffer: strokes.colors } },
          { binding: 17, resource: strokes.mergedView.createView() },
          { binding: 18, resource: (span.start && prefix ? prefix : host.placeholder()).createView() },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(dirty.w / 8), Math.ceil(dirty.h / 8))
    pass.end()
  }

  destroy(): void {
    this.#metaBuffer.destroy()
  }
}
