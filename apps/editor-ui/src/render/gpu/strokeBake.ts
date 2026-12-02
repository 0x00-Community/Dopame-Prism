import type { LayerDisplayMeta, PageKind } from '../../model/display.ts'
import { TILE } from '../../model/display.ts'
import { intersect } from '../../model/rect.ts'
import type { Rect, StrokeStyle } from '../../model/types.ts'
import type { PageAtlas } from './atlas.ts'
import { cellOf, tilesOf } from './atlasGeometry.ts'
import type { GpuEngine } from './device.ts'
import type { PageStreamer } from './pageStreamer.ts'
import type { StrokeBuffer } from './strokeBuffer.ts'
import { grayOf, strokeCode, strokeColor } from './uniforms.ts'

export interface StrokeHost {
  readonly layers: PageAtlas
  readonly masks: PageAtlas
  readonly levels: GPUBuffer
  pages(): PageStreamer
  selection(): GPUTexture
  selBounds(): Rect | null
  selRect(): [number, number, number, number]
  activeId(): string | null
  order(): readonly LayerDisplayMeta[]
  slot(id: string): number | undefined
  slotOf(id: string): number
  scratch(rect: Rect, format: 'rgba8unorm' | 'r8unorm'): GPUTexture
  copyRegion(encoder: GPUCommandEncoder, atlas: PageAtlas, slot: number, rect: Rect, dst: GPUTexture): void
  createComposite(width: number, height: number): GPUTexture
  compositePass(encoder: GPUCommandEncoder, target: GPUTexture, uniform: GPUBuffer, dirty: Rect, origin: { x: number; y: number }, level: number): void
  downsample(encoder: GPUCommandEncoder, kind: PageKind, slot: number, rect: Rect): void
  markLayer(rect: Rect, id: string | null): void
  sync(): void
  submit(encoder: GPUCommandEncoder): void
  retire(buffer: GPUBuffer): void
  retireTexture(texture: GPUTexture): void
}

export interface BakeContext {
  readonly engine: GpuEngine
  readonly width: number
  readonly height: number
  readonly host: StrokeHost
  readonly strokes: StrokeBuffer
  readonly bakeUniform: GPUBuffer
  readonly colors: GPUBuffer
  readonly merged: GPUTexture | null
}

export function bakeStroke(ctx: BakeContext, stroke: StrokeStyle, rect: Rect | null, id: string | null): void {
  const device = ctx.engine.device
  const encoder = device.createCommandEncoder({ label: 'end stroke' })
  const slot = id ? ctx.host.slot(id) : undefined
  const scratches: GPUTexture[] = []
  const uniforms: GPUBuffer[] = []
  if (rect && slot !== undefined && stroke.target === 'mask') {
    ctx.host.masks.ensure(slot, rect, ctx.width, ctx.height)
    ctx.host.masks.assertPrivate(slot, rect)
    const scratch = ctx.host.scratch(rect, 'r8unorm')
    scratches.push(scratch)
    ctx.host.copyRegion(encoder, ctx.host.masks, slot, rect, scratch)
    const tiles = tilesOf(rect, ctx.width, ctx.height)
    const uniform = device.createBuffer({ label: 'mask bake', size: tiles.length * 256, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    uniforms.push(uniform)
    const data = new ArrayBuffer(tiles.length * 256)
    const sel = ctx.host.selRect()
    tiles.forEach((t, i) => {
      const c = cellOf(ctx.host.masks.page(slot, t.tx, t.ty) - 1)
      const base = (i * 256) / 4
      const i32 = new Int32Array(data)
      const u32 = new Uint32Array(data)
      const f32 = new Float32Array(data)
      i32.set([rect.x, rect.y], base)
      u32.set([ctx.width, ctx.host.selBounds() ? 1 : 0], base + 2)
      f32.set([stroke.opacity, grayOf(stroke.color)], base + 4)
      i32.set(sel, base + 8)
      i32.set([c.x, c.y, t.tx * TILE, t.ty * TILE], base + 12)
    })
    device.queue.writeBuffer(uniform, 0, data)
    const bySheet = new Map<number, number[]>()
    tiles.forEach((t, i) => {
      const sheet = cellOf(ctx.host.masks.page(slot, t.tx, t.ty) - 1).sheet
      bySheet.set(sheet, [...(bySheet.get(sheet) ?? []), i])
    })
    for (const [sheet, indices] of bySheet) {
      const pass = encoder.beginRenderPass({
        label: 'mask bake',
        colorAttachments: [{ view: ctx.host.masks.texture.createView({ dimension: '2d', baseArrayLayer: sheet, arrayLayerCount: 1 }), loadOp: 'load', storeOp: 'store' }],
      })
      pass.setPipeline(ctx.engine.maskBakePipeline)
      for (const i of indices) {
        const t = tiles[i]!
        const c = cellOf(ctx.host.masks.page(slot, t.tx, t.ty) - 1)
        pass.setBindGroup(
          0,
          device.createBindGroup({
            layout: ctx.engine.maskBakePipeline.getBindGroupLayout(0),
            entries: [
              { binding: 0, resource: scratch.createView() },
              { binding: 1, resource: { buffer: ctx.strokes.buffer } },
              { binding: 2, resource: { buffer: uniform, offset: i * 256, size: 64 } },
              { binding: 3, resource: ctx.host.selection().createView() },
              { binding: 4, resource: { buffer: ctx.strokes.table } },
            ],
          }),
        )
        pass.setScissorRect(c.x + (t.rect.x - t.tx * TILE), c.y + (t.rect.y - t.ty * TILE), t.rect.w, t.rect.h)
        pass.draw(3)
      }
      pass.end()
    }
    ctx.host.downsample(encoder, 'mask', slot, rect)
    ctx.host.markLayer(rect, id)
  } else if (rect && slot !== undefined) {
    ctx.host.layers.ensure(slot, rect, ctx.width, ctx.height)
    ctx.host.layers.assertPrivate(slot, rect)
    const scratch = ctx.host.scratch(rect, 'rgba8unorm')
    scratches.push(scratch)
    ctx.host.copyRegion(encoder, ctx.host.layers, slot, rect, scratch)
    let clone = scratch
    let color = strokeColor(stroke)
    const halo = focusHalo(stroke, rect, ctx.width, ctx.height)
    if (halo) {
      ctx.host.layers.ensure(slot, halo, ctx.width, ctx.height)
      clone = ctx.host.scratch(halo, 'rgba8unorm')
      scratches.push(clone)
      if (stroke.sampleAll && ctx.merged) {
        encoder.copyTextureToTexture({ texture: ctx.merged, origin: { x: halo.x, y: halo.y } }, { texture: clone }, { width: halo.w, height: halo.h })
      } else {
        ctx.host.copyRegion(encoder, ctx.host.layers, slot, halo, clone)
      }
      color = [rect.x - halo.x, rect.y - halo.y, halo.w, halo.h]
    } else if (stroke.cloneTransform) {
      const from = stroke.cloneId ? ctx.host.slotOf(stroke.cloneId) : slot
      clone = resampleClone(ctx, encoder, from, rect, stroke.cloneTransform, scratches, uniforms)
    } else if (stroke.cloneOffset) {
      clone = ctx.host.scratch(rect, 'rgba8unorm')
      scratches.push(clone)
      const [dx, dy] = stroke.cloneOffset
      const from = stroke.cloneId ? ctx.host.slotOf(stroke.cloneId) : slot
      ctx.host.copyRegion(encoder, ctx.host.layers, from, { x: rect.x - dx, y: rect.y - dy, w: rect.w, h: rect.h }, clone)
    }
    const data = new ArrayBuffer(96)
    const u = new Uint32Array(data)
    const f = new Float32Array(data)
    const i32 = new Int32Array(data)
    u.set([rect.x, rect.y, rect.w, rect.h, ctx.width, ctx.height, strokeCode(stroke)], 0)
    f[7] = stroke.opacity
    f.set(color, 8)
    u.set([ctx.host.selBounds() ? 1 : 0, slot, stroke.tipColors ? 1 : 0, stroke.paintMode ?? 0], 12)
    i32.set(ctx.host.selRect(), 16)
    u[20] = stroke.wet ? 1 : 0
    device.queue.writeBuffer(ctx.bakeUniform, 0, data)
    const pass = encoder.beginComputePass({ label: 'bake' })
    pass.setPipeline(ctx.engine.bakePipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: ctx.engine.bakePipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: scratch.createView() },
          { binding: 1, resource: { buffer: ctx.strokes.buffer } },
          { binding: 2, resource: ctx.host.layers.texture.createView({ dimension: '2d-array' }) },
          { binding: 3, resource: { buffer: ctx.bakeUniform } },
          { binding: 4, resource: ctx.host.selection().createView() },
          { binding: 5, resource: { buffer: ctx.host.layers.table } },
          { binding: 6, resource: { buffer: ctx.strokes.table } },
          { binding: 7, resource: { buffer: ctx.host.levels } },
          { binding: 8, resource: clone.createView() },
          { binding: 9, resource: { buffer: ctx.colors } },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(rect.w / 8), Math.ceil(rect.h / 8))
    pass.end()
    ctx.host.downsample(encoder, 'pixels', slot, rect)
    ctx.host.markLayer(rect, id)
  }
  ctx.host.submit(encoder)
  for (const t of scratches) t.destroy()
  for (const b of uniforms) b.destroy()
}

function resampleClone(ctx: BakeContext, encoder: GPUCommandEncoder, from: number, rect: Rect, m: readonly number[], scratches: GPUTexture[], uniforms: GPUBuffer[]): GPUTexture {
  const device = ctx.engine.device
  const out = device.createTexture({ label: 'clone resample', size: { width: rect.w, height: rect.h }, format: 'rgba8unorm', usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.STORAGE_BINDING })
  scratches.push(out)
  const src = cloneTransformRect(rect, m, ctx.width, ctx.height)
  const box = src ?? { x: 0, y: 0, w: 1, h: 1 }
  const tmp = ctx.host.scratch(box, 'rgba8unorm')
  scratches.push(tmp)
  if (src) ctx.host.copyRegion(encoder, ctx.host.layers, from, src, tmp)
  const data = new ArrayBuffer(64)
  new Int32Array(data).set([rect.x, rect.y, rect.w, rect.h, box.x, box.y, src ? box.w : 0, src ? box.h : 0], 0)
  new Float32Array(data).set([m[0]!, m[1]!, m[2]!, m[3]!, m[4]!, m[5]!], 8)
  const uniform = device.createBuffer({ label: 'clone resample', size: 64, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
  uniforms.push(uniform)
  device.queue.writeBuffer(uniform, 0, data)
  const pass = encoder.beginComputePass({ label: 'clone resample' })
  pass.setPipeline(ctx.engine.cloneResamplePipeline)
  pass.setBindGroup(
    0,
    device.createBindGroup({
      layout: ctx.engine.cloneResamplePipeline.getBindGroupLayout(0),
      entries: [
        { binding: 0, resource: tmp.createView() },
        { binding: 1, resource: out.createView() },
        { binding: 2, resource: { buffer: uniform } },
      ],
    }),
  )
  pass.dispatchWorkgroups(Math.ceil(rect.w / 8), Math.ceil(rect.h / 8))
  pass.end()
  return out
}

export function focusHalo(stroke: StrokeStyle, rect: Rect, width: number, height: number): Rect | null {
  if (stroke.tool !== 'blur' && stroke.tool !== 'sharpen') return null
  return intersect({ x: rect.x - 2, y: rect.y - 2, w: rect.w + 4, h: rect.h + 4 }, { x: 0, y: 0, w: width, h: height })
}

export function cloneTransformRect(rect: Rect, m: readonly number[], width: number, height: number): Rect | null {
  const xs: number[] = []
  const ys: number[] = []
  for (const [cx, cy] of [
    [rect.x, rect.y],
    [rect.x + rect.w, rect.y],
    [rect.x, rect.y + rect.h],
    [rect.x + rect.w, rect.y + rect.h],
  ] as const) {
    xs.push(m[0]! * cx + m[2]! * cy + m[4]!)
    ys.push(m[1]! * cx + m[3]! * cy + m[5]!)
  }
  const x0 = Math.floor(Math.min(...xs)) - 2
  const y0 = Math.floor(Math.min(...ys)) - 2
  const r = intersect({ x: x0, y: y0, w: Math.ceil(Math.max(...xs)) + 2 - x0, h: Math.ceil(Math.max(...ys)) + 2 - y0 }, { x: 0, y: 0, w: width, h: height })
  return r.w > 0 && r.h > 0 ? r : null
}

export function cloneSourceRect(rect: Rect, offset: readonly [number, number], width: number, height: number): Rect | null {
  const r = intersect({ x: rect.x - offset[0], y: rect.y - offset[1], w: rect.w, h: rect.h }, { x: 0, y: 0, w: width, h: height })
  return r.w > 0 && r.h > 0 ? r : null
}
