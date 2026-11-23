import { perf } from '../core/perf.ts'
import type { FilterPreview } from '../core/types.ts'
import { LEVELS, type PageAtlas } from './atlas.ts'
import { FILTER_PARAMS, FILTER_PASS } from './layout.ts'
import { filterShader } from './shaders.ts'

const FILTER_MAX_SIGMA = 8
const FILTER_BOX_SIGMA = 2
const PASS_STRIDE = 256
const MAX_PASSES = 6

export interface FilterPlan {
  readonly level: number
  readonly taps: number
  readonly weights: Float32Array<ArrayBuffer>
  readonly boxes: ReadonlyArray<readonly [number, number]> | null
}

export interface FilterRegion {
  readonly level: number
  readonly x: number
  readonly y: number
  readonly w: number
  readonly h: number
}

export interface FilterSources {
  readonly layers: PageAtlas
  readonly levels: GPUBuffer
  readonly slot: number
}

type FilterFormat = 'rgba32float' | 'rgba16float'
type Pipelines = { load: GPUComputePipeline; convolve: GPUComputePipeline; box: GPUComputePipeline; extreme: GPUComputePipeline; finish: GPUComputePipeline }
export type FilterPipelines = Record<FilterFormat, Pipelines>

function boxPlan(sigma: number): Array<[number, number]> {
  const d = Math.floor((sigma * 3 * Math.sqrt(2 * Math.PI)) / 4 + 0.5)
  if (d % 2 === 1) return [0, 1, 2].map(() => [(d - 1) / 2, (d - 1) / 2])
  return [
    [d / 2, d / 2 - 1],
    [d / 2 - 1, d / 2],
    [d / 2, d / 2],
  ]
}

export function filterPlan(radius: number, level: number): FilterPlan {
  const blurLevel = Math.min(LEVELS - 1, Math.max(level, Math.ceil(Math.log2(radius / FILTER_MAX_SIGMA))))
  const sigma = radius / 2 ** blurLevel
  const taps = Math.max(1, Math.ceil(3 * sigma))
  const raw: number[] = []
  for (let t = -taps; t <= taps; t++) raw.push(Math.exp(-(t * t) / (2 * sigma * sigma)))
  const sum = raw.reduce((a, b) => a + b, 0)
  const weights = new Float32Array(raw.map((v) => v / sum))
  return { level: blurLevel, taps, weights, boxes: sigma >= FILTER_BOX_SIGMA ? boxPlan(sigma) : null }
}

// C++ std::lround: halves away from zero (Math.round rounds -2.5 to -2).
const lround = (v: number): number => Math.sign(v) * Math.round(Math.abs(v))

// Motion Blur's offsets, as the worker's motion_offsets: Bresenham between the rounded ends.
export function motionOffsets(angle: number, distance: number): Array<[number, number]> {
  const a = (angle * Math.PI) / 180
  const ex = lround((distance / 2) * Math.cos(a))
  const ey = lround((-distance / 2) * Math.sin(a))
  const out: Array<[number, number]> = []
  let x = -ex
  let y = -ey
  const dx = Math.abs(2 * ex)
  const dy = -Math.abs(2 * ey)
  const sx = ex > 0 ? 1 : -1
  const sy = ey > 0 ? 1 : -1
  let err = dx + dy
  for (;;) {
    out.push([x, y])
    if (x === ex && y === ey) break
    const e2 = 2 * err
    if (e2 >= dy) {
      err += dy
      x += sx
    }
    if (e2 <= dx) {
      err += dx
      y += sy
    }
  }
  return out
}

// The finish pass's kind codes (filterShader).
const KIND_CODES: Partial<Record<FilterPreview['kind'], number>> = { unsharp_mask: 1, add_noise: 2, motion_blur: 3, high_pass: 4, emboss: 5, find_edges: 6, minimum: 7, maximum: 8, twirl: 9, pinch: 10, spherize: 11, polar: 12, ripple: 13, clouds: 14, difference_clouds: 15, mosaic: 16, solarize: 17, wave: 18, zigzag: 19, crystallize: 20, pointillize: 21, blur: 22, blur_more: 23, sharpen: 24, sharpen_more: 25, median: 26, diffuse: 27, wind: 28, offset: 29, dust_scratches: 30, trace_contour: 31, tiles: 32, custom: 33, fibers: 34, despeckle: 35, hsb_hsl: 36 }

// Box and Motion Blur run at the display level (no blur pyramid); offsets and radius scale with it.
// The plan for a filter that does not use filterPlan's blur levels (null: it does).
export function kindPlan(params: FilterPreview, level: number): FilterPlan | null {
  const s = 2 ** level
  if (params.kind === 'box_blur') {
    const r = Math.max(1, Math.round(Math.round(params.radius) / s))
    return { level, taps: r, weights: new Float32Array([1]), boxes: [[r, r]] }
  }
  if (params.kind === 'minimum' || params.kind === 'maximum') {
    const r = Math.max(1, Math.round(Math.round(params.radius) / s))
    return { level, taps: r, weights: new Float32Array([1]), boxes: null }
  }
  if (params.kind === 'emboss') {
    // Emboss's offset, as the worker's emboss_offset, at the display level.
    const a = ((params.angle ?? 135) * Math.PI) / 180
    const h = params.height ?? 3
    const ox = Math.round(lround(h * Math.cos(a)) / s)
    const oy = Math.round(lround(-h * Math.sin(a)) / s)
    return { level, taps: Math.max(1, Math.abs(ox), Math.abs(oy)), weights: new Float32Array([ox, oy]), boxes: null }
  }
  if (params.kind === 'find_edges') return { level, taps: 1, weights: new Float32Array([1]), boxes: null }
  if (params.kind === 'mosaic') {
    // Each cell averaged from the coarsest pyramid level with at most 16 texels across
    // it (exact at level 0, so cells up to 16 px are checked by the golden).
    const cell = Math.max(2, Math.round(params.cell ?? 8))
    let l = 0
    while (l < 4 && cell / 2 ** l > 16) l++
    const at = Math.max(l, level)
    return { level: at, taps: Math.ceil(cell / 2 ** at) + 1, weights: new Float32Array([cell, params.canvas?.w ?? 1, params.canvas?.h ?? 1]), boxes: null }
  }
  if (params.kind === 'crystallize' || params.kind === 'pointillize') {
    // [cell, background r, g, b, canvas w, h]; seeds can be two cells away.
    const cell = Math.max(3, Math.round(params.cell ?? 10))
    const bg = params.background ?? [255, 255, 255]
    return { level, taps: Math.ceil((2 * cell) / 2 ** level) + 1, weights: new Float32Array([cell, bg[0], bg[1], bg[2], params.canvas?.w ?? 1, params.canvas?.h ?? 1]), boxes: null }
  }
  if (params.kind === 'offset') {
    // [dx, dy, undefined (0 transparent, 1 repeat, 2 wrap), canvas w, h]; wrapping can
    // bring pixels from anywhere, so it asks for the whole level.
    const dx = Math.round(params.offsetX ?? 0)
    const dy = Math.round(params.offsetY ?? 0)
    const mode = ['transparent', 'repeat', 'wrap'].indexOf(params.undefinedAreas ?? 'wrap')
    const cw = params.canvas?.w ?? 1
    const ch = params.canvas?.h ?? 1
    const reach = mode === 2 ? Math.max(cw, ch) : Math.max(Math.abs(dx), Math.abs(dy))
    return { level, taps: Math.ceil(reach / 2 ** level) + 1, weights: new Float32Array([dx, dy, mode, cw, ch]), boxes: null }
  }
  if (params.kind === 'custom') {
    // [25 kernel values, scale, offset, canvas w, h]
    const k = Array.from({ length: 25 }, (_, i) => Math.round(params.kernel?.[i] ?? (i === 12 ? 1 : 0)))
    return { level, taps: 3, weights: new Float32Array([...k, Math.round(params.scale ?? 1), Math.round(params.offset ?? 0), params.canvas?.w ?? 1, params.canvas?.h ?? 1]), boxes: null }
  }
  if (params.kind === 'tiles') {
    // [tile size, max offset px, background r, g, b, canvas w, h], as the worker sizes
    // tiles from the count across the shorter side.
    const cw = params.canvas?.w ?? 1
    const ch = params.canvas?.h ?? 1
    const size = Math.max(1, Math.floor(Math.min(cw, ch) / Math.round(params.tileCount ?? 10)))
    const reach = Math.fround(Math.fround(Math.round(params.maxOffset ?? 10) / 100) * size)
    const bg = params.background ?? [255, 255, 255]
    return { level, taps: Math.ceil((reach + 1) / 2 ** level) + 1, weights: new Float32Array([size, reach, bg[0], bg[1], bg[2], cw, ch]), boxes: null }
  }
  if (params.kind === 'trace_contour') {
    return { level, taps: 2, weights: new Float32Array([Math.round(params.threshold ?? 128), params.edge === 'upper' ? 1 : 0, params.canvas?.w ?? 1, params.canvas?.h ?? 1]), boxes: null }
  }
  if (params.kind === 'diffuse') return { level, taps: 2, weights: new Float32Array([params.canvas?.w ?? 1, params.canvas?.h ?? 1]), boxes: null }
  if (params.kind === 'wind') {
    // [longest streak, direction (+1 from the left), canvas w, h]
    const l = params.windMethod === 'blast' ? 24 : 8
    return { level, taps: Math.ceil(l / 2 ** level) + 1, weights: new Float32Array([l, params.windFrom === 'left' ? 1 : -1, params.canvas?.w ?? 1, params.canvas?.h ?? 1]), boxes: null }
  }
  if (params.kind === 'median' || params.kind === 'dust_scratches') {
    // The window radius on the coarsest level where it is at most 5 texels (exact at
    // level 0, so radii up to 5 are checked by the golden): [radius there, canvas w, h].
    const r = Math.max(1, Math.round(params.radius))
    let l = 0
    while (l < 4 && r / 2 ** l > 5) l++
    const at = Math.max(l, level)
    const rl = Math.max(1, Math.round(r / 2 ** at))
    // weights[3]: Dust & Scratches' threshold (the median only where it differs more)
    return { level: at, taps: rl + 1, weights: new Float32Array([rl, params.canvas?.w ?? 1, params.canvas?.h ?? 1, params.kind === 'dust_scratches' ? Math.round(params.threshold ?? 0) : -1]), boxes: null }
  }
  if (params.kind === 'blur' || params.kind === 'blur_more' || params.kind === 'sharpen' || params.kind === 'sharpen_more' || params.kind === 'despeckle') {
    return { level, taps: 3, weights: new Float32Array([params.canvas?.w ?? 1, params.canvas?.h ?? 1]), boxes: null }
  }
  if (params.kind === 'hsb_hsl') return { level, taps: 1, weights: new Float32Array([params.hsMode === 'hsl' ? 1 : 0]), boxes: null }
  if (params.kind === 'solarize') return { level, taps: 1, weights: new Float32Array([1]), boxes: null }
  if (params.kind === 'clouds' || params.kind === 'difference_clouds' || params.kind === 'fibers') {
    // [seed (bits), fg r, g, b, bg r, g, b, variance, strength] for the finish pass.
    const w = new Float32Array(9)
    w[7] = Math.round(params.variance ?? 16)
    w[8] = Math.round(params.strength ?? 4)
    new Uint32Array(w.buffer)[0] = (params.seed ?? 0) >>> 0
    const fg = params.foreground ?? [0, 0, 0]
    const bg = params.background ?? [255, 255, 255]
    w.set([fg[0], fg[1], fg[2], bg[0], bg[1], bg[2]], 1)
    return { level, taps: 1, weights: w, boxes: null }
  }
  if (params.kind === 'twirl' || params.kind === 'pinch' || params.kind === 'spherize' || params.kind === 'polar' || params.kind === 'ripple' || params.kind === 'wave' || params.kind === 'zigzag') {
    // Distort: [box x, y, w, h, value, mode / wavelength / ridges, canvas w, h, type /
    // style] for the finish pass.
    const b = params.box ?? { x: 0, y: 0, w: 1, h: 1 }
    const value = params.kind === 'twirl' ? (params.angle ?? 50) : params.kind === 'wave' ? Math.round(params.amplitude ?? 10) : (params.amount ?? 0)
    const second =
      params.kind === 'polar' ? (params.mode === 'polar_to_rect' ? 1 : 0)
      : params.kind === 'zigzag' ? Math.round(params.ridges ?? 5)
      : params.kind === 'wave' ? Math.round(params.wavelength ?? 40)
      : (params.wavelength ?? 16)
    const third = params.kind === 'wave' ? ['sine', 'triangle', 'square'].indexOf(params.waveType ?? 'sine') : ['around_center', 'out_from_center', 'pond_ripples'].indexOf(params.zigStyle ?? 'pond_ripples')
    return { level, taps: 1, weights: new Float32Array([b.x, b.y, b.w, b.h, value, second, params.canvas?.w ?? 1, params.canvas?.h ?? 1, third]), boxes: null }
  }
  if (params.kind === 'motion_blur') {
    const offs = motionOffsets(params.angle ?? 0, params.distance ?? 10).map(([x, y]) => [Math.round(x / s), Math.round(y / s)])
    const taps = Math.max(1, ...offs.map(([x, y]) => Math.max(Math.abs(x!), Math.abs(y!))))
    return { level, taps, weights: new Float32Array(offs.flat()), boxes: null }
  }
  return null
}

export function createFilterPipelines(device: GPUDevice): FilterPipelines {
  const make = (format: FilterFormat): Pipelines => {
    const module = device.createShaderModule({ label: `filter ${format}`, code: filterShader(format) })
    const pass = (entryPoint: string) => device.createComputePipeline({ label: `filter ${entryPoint}`, layout: 'auto', compute: { module, entryPoint } })
    return { load: pass('load'), convolve: pass('convolve'), box: pass('box'), extreme: pass('extreme'), finish: pass('finish') }
  }
  return { rgba32float: make('rgba32float'), rgba16float: make('rgba16float') }
}

function overrideTexture(device: GPUDevice, width: number, height: number): GPUTexture {
  return device.createTexture({
    label: 'filter override',
    size: { width, height },
    format: 'rgba8unorm',
    usage: GPUTextureUsage.STORAGE_BINDING | GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_SRC,
  })
}

export class FilterPass {
  readonly #device: GPUDevice
  readonly #pipelines: FilterPipelines
  readonly #uniform: GPUBuffer
  readonly #passUniform: GPUBuffer
  #target: { id: string; params: FilterPreview } | null = null
  #texture: GPUTexture
  #origin: [number, number] = [0, 0]
  #on = false
  #exact = false
  #temps: { format: FilterFormat; w: number; h: number; a: GPUTexture; b: GPUTexture } | null = null

  constructor(device: GPUDevice, pipelines: FilterPipelines) {
    this.#device = device
    this.#pipelines = pipelines
    const uniform = (label: string, size: number) => device.createBuffer({ label, size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#uniform = uniform('filter', FILTER_PARAMS.size)
    this.#passUniform = uniform('filter passes', PASS_STRIDE * MAX_PASSES)
    this.#texture = overrideTexture(device, 1, 1)
  }

  get target(): { readonly id: string; readonly params: FilterPreview } | null {
    return this.#target
  }

  get on(): boolean {
    return this.#on
  }

  get exact(): boolean {
    return this.#exact
  }

  get texture(): GPUTexture {
    return this.#texture
  }

  get origin(): readonly [number, number] {
    return this.#origin
  }

  set(id: string | null, params: FilterPreview | null): void {
    this.#target = id && params ? { id, params } : null
    if (!this.#target) this.#dropTemps()
  }

  update(encoder: GPUCommandEncoder, region: FilterRegion, sources: FilterSources | null, retire: (buffer: GPUBuffer) => void): boolean {
    this.#on = sources !== null && this.#encode(encoder, region, sources, retire)
    return this.#on
  }

  destroy(): void {
    this.#texture.destroy()
    this.#uniform.destroy()
    this.#passUniform.destroy()
    this.#dropTemps()
  }

  #dropTemps(): void {
    this.#temps?.a.destroy()
    this.#temps?.b.destroy()
    this.#temps = null
  }

  #tempsFor(format: FilterFormat, w: number, h: number): { a: GPUTexture; b: GPUTexture } {
    const t = this.#temps
    if (t && t.format === format && t.w === w && t.h === h) return t
    this.#dropTemps()
    const usage = GPUTextureUsage.STORAGE_BINDING | GPUTextureUsage.TEXTURE_BINDING
    const make = (label: string) => this.#device.createTexture({ label, size: { width: w, height: h }, format, usage })
    const next = { format, w, h, a: make('filter a'), b: make('filter b') }
    this.#temps = next
    return next
  }

  #encode(encoder: GPUCommandEncoder, region: FilterRegion, sources: FilterSources, retire: (buffer: GPUBuffer) => void): boolean {
    const target = this.#target
    if (!target) return false
    const device = this.#device
    const g = sources.layers.geometry
    const plan = kindPlan(target.params, region.level) ?? filterPlan(target.params.radius, region.level)
    const scale = 2 ** (plan.level - region.level)
    const cw = g.width[plan.level]!
    const ch = g.height[plan.level]!
    const pad = plan.taps + 1
    const sx = Math.max(0, Math.floor(region.x / scale) - pad)
    const sy = Math.max(0, Math.floor(region.y / scale) - pad)
    const ex = Math.min(cw, Math.ceil((region.x + region.w) / scale) + pad)
    const ey = Math.min(ch, Math.ceil((region.y + region.h) / scale) + pad)
    const src = { x: sx, y: sy, w: ex - sx, h: ey - sy }
    if (src.w <= 0 || src.h <= 0) return false
    if (this.#texture.width !== region.w || this.#texture.height !== region.h) {
      this.#texture.destroy()
      this.#texture = overrideTexture(device, region.w, region.h)
    }
    this.#origin = [region.x, region.y]
    this.#exact = plan.level === 0 && region.level === 0
    const params = FILTER_PARAMS.writer()
      .set('src', [src.x, src.y, src.w, src.h])
      .set('dst', [region.x, region.y, region.w, region.h])
      .set('slot', sources.slot)
      .set('level', plan.level)
      .set('outLevel', region.level)
      .set('taps', plan.taps)
      .set('kind', KIND_CODES[target.params.kind] ?? 0)
      .set('seed', target.params.seed ?? 0)
      .set('flags', (target.params.distribution === 'gaussian' ? 1 : 0) | (target.params.monochromatic ? 2 : 0))
      .set('scale', scale)
      .set('amount', target.params.amount ?? 1)
      .set('threshold', target.params.threshold ?? 0)
    device.queue.writeBuffer(this.#uniform, 0, params.data)
    // Add Noise, Motion Blur, Emboss and Find Edges need no blur passes: the finish pass
    // reads the loaded layer; Minimum / Maximum run the extreme pass each way.
    const kind = target.params.kind
    const passes: Array<{ box: boolean; axis: number; left: number; right: number; extreme?: boolean }> =
      kind === 'add_noise' || kind === 'motion_blur' || kind === 'emboss' || kind === 'find_edges' || (KIND_CODES[kind] ?? 0) >= 9
        ? []
        : kind === 'minimum' || kind === 'maximum'
          ? [0, 1].map((axis) => ({ box: false, axis, left: plan.taps, right: plan.taps, extreme: true }))
        : plan.boxes
          ? [0, 1].flatMap((axis) => plan.boxes!.map(([left, right]) => ({ box: true, axis, left, right })))
          : [0, 1].map((axis) => ({ box: false, axis, left: 0, right: 0 }))
    passes.forEach((p, i) => {
      const w = FILTER_PASS.writer().set('axis', p.axis).set('left', p.left).set('right', p.right)
      device.queue.writeBuffer(this.#passUniform, i * PASS_STRIDE, w.data)
    })
    const weights = device.createBuffer({ label: 'filter weights', size: plan.weights.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    device.queue.writeBuffer(weights, 0, plan.weights)
    retire(weights)
    const format: FilterFormat = this.#exact ? 'rgba32float' : 'rgba16float'
    const temps = this.#tempsFor(format, src.w, src.h)
    const pipes = this.#pipelines[format]
    const pages = [
      { binding: 0, resource: sources.layers.texture.createView({ dimension: '2d-array' }) },
      { binding: 1, resource: sources.layers.levelTexture.createView({ dimension: '2d-array' }) },
      { binding: 2, resource: { buffer: sources.layers.table } },
      { binding: 3, resource: { buffer: sources.levels } },
    ]
    const uniformEntry = { binding: 4, resource: { buffer: this.#uniform } }
    const run = (pipeline: GPUComputePipeline, entries: GPUBindGroupEntry[], w: number, h: number) => {
      const pass = encoder.beginComputePass({ label: pipeline.label })
      pass.setPipeline(pipeline)
      pass.setBindGroup(0, device.createBindGroup({ layout: pipeline.getBindGroupLayout(0), entries }))
      pass.dispatchWorkgroups(Math.ceil(w / 8), Math.ceil(h / 8))
      pass.end()
    }
    run(pipes.load, [...pages, uniformEntry, { binding: 7, resource: temps.a.createView() }], src.w, src.h)
    let from = temps.a
    let to = temps.b
    passes.forEach((p, i) => {
      const entries: GPUBindGroupEntry[] = [
        uniformEntry,
        { binding: 6, resource: from.createView() },
        { binding: 7, resource: to.createView() },
        { binding: 9, resource: { buffer: this.#passUniform, offset: i * PASS_STRIDE, size: FILTER_PASS.size } },
      ]
      if (!p.box && !p.extreme) entries.push({ binding: 5, resource: { buffer: weights } })
      run(p.extreme ? pipes.extreme : p.box ? pipes.box : pipes.convolve, entries, src.w, src.h)
      ;[from, to] = [to, from]
    })
    const finish = [...pages, uniformEntry, { binding: 5, resource: { buffer: weights } }, { binding: 6, resource: from.createView() }, { binding: 8, resource: this.#texture.createView() }]
    run(pipes.finish, finish, region.w, region.h)
    perf.span('gpu', 'filter', 0, { level: plan.level, taps: plan.taps, boxes: plan.boxes ? 3 : 0, w: src.w, h: src.h, format })
    return true
  }
}
