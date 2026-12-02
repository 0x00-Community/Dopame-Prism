import type { ViewState } from '../../model/display.ts'
import type { Rect } from '../../model/types.ts'
import { sharpSampling } from '../../model/viewXf.ts'
import type { GpuEngine } from './device.ts'
import type { Region } from './region.ts'
import { MAX_BOARDS } from './shaders/display.ts'
import { DisplayTimer } from './timers.ts'

const BACKGROUND: readonly [number, number, number] = [0x28 / 255, 0x28 / 255, 0x28 / 255]

export interface DisplayHost {
  readonly engine: GpuEngine
  readonly width: number
  readonly height: number
  region(): Region | null
  selBounds(): Rect | null
  composite(): GPUTexture
  selection(): GPUTexture
  colorUniform(): GPUBuffer
  colorLut(): GPUBuffer
}

export class DisplayPass {
  readonly #host: DisplayHost
  readonly #timer: DisplayTimer
  readonly #uniform: GPUBuffer

  constructor(host: DisplayHost) {
    const device = host.engine.device
    this.#host = host
    this.#timer = new DisplayTimer(device)
    this.#uniform = device.createBuffer({ label: 'view', size: 512, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
  }

  encode(encoder: GPUCommandEncoder, view: ViewState, canvas: HTMLCanvasElement, context: GPUCanvasContext): void {
    const host = this.#host
    const engine = host.engine
    const device = engine.device
    const data = new ArrayBuffer(512)
    const f = new Float32Array(data)
    const u = new Uint32Array(data)
    const sel = host.selBounds()
    const boards = view.artboards ?? []
    boards.slice(0, MAX_BOARDS).forEach((r, i) => f.set([r.x, r.y, r.w, r.h], 64 + i * 4))
    const ov = view.cloneOverlay
    if (ov) {
      f.set(ov.m.slice(0, 6), 52)
      f[58] = ov.opacity
      u[59] = 1 | (ov.clip ? 2 : 0) | (ov.invert ? 4 : 0)
      if (ov.clip) f.set(ov.clip, 60)
    }
    f.set([view.checker.cell, view.checker.light, view.checker.dark, boards.length], 48)
    f.set([canvas.width, canvas.height, host.width, host.height, view.panX, view.panY, view.zoom, view.dpr], 0)
    if (sel) f.set([sel.x, sel.y, sel.x + sel.w, sel.y + sel.h], 8)
    if (view.cursor) f.set([view.cursor.x, view.cursor.y, view.cursor.radius], 12)
    if (view.cursor?.roundness !== undefined && view.cursor.roundness < 1) {
      const a = ((view.cursor.angle ?? 0) * Math.PI) / 180
      f.set([Math.cos(a), Math.sin(a), view.cursor.roundness], 37)
    }
    f[15] = view.time
    const bg = view.background ? view.background.map((c) => c / 255) : BACKGROUND
    f.set([bg[0]!, bg[1]!, bg[2]!, 1], 16)
    u[20] = sel && !view.hideSelection ? 1 : 0
    u[21] = view.cursor ? 1 : 0
    u[22] = view.line ? 1 : 0
    u[23] = view.selectionView ?? 0
    if (view.line) f.set([view.line.x0, view.line.y0, view.line.x1, view.line.y1], 24)
    f.set(view.selectionOffset, 28)
    const turn = ((view.rotation ?? 0) * Math.PI) / 180
    f.set([Math.cos(turn), Math.sin(turn)], 30)
    u[47] = (view.flip ? 1 : 0) | (view.zoom * view.dpr >= 1 && !sharpSampling(view, view.dpr) ? 2 : 0)
    if (view.selectionInverse) {
      f.set(view.selectionInverse.slice(0, 6), 40)
      u[46] = 1
    }
    const region = host.region()
    if (region) f.set([region.x, region.y, region.w, region.h, 2 ** region.level], 32)
    device.queue.writeBuffer(this.#uniform, 0, data)
    const pass = encoder.beginRenderPass({
      label: 'display',
      colorAttachments: [{ view: context.getCurrentTexture().createView(), loadOp: 'clear', storeOp: 'store', clearValue: { r: 0, g: 0, b: 0, a: 1 } }],
      ...this.#timer.writes(),
    })
    pass.setPipeline(engine.displayPipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: engine.displayPipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: host.composite().createView() },
          { binding: 1, resource: engine.sampler },
          { binding: 2, resource: { buffer: this.#uniform } },
          { binding: 3, resource: host.selection().createView() },
          { binding: 4, resource: { buffer: host.colorUniform() } },
          { binding: 5, resource: { buffer: host.colorLut() } },
        ],
      }),
    )
    pass.draw(3)
    pass.end()
    this.#timer.resolve(encoder)
  }

  report(stats: Parameters<DisplayTimer['report']>[0]): void {
    this.#timer.report(stats)
  }

  destroy(): void {
    this.#timer.destroy()
    this.#uniform.destroy()
  }
}
