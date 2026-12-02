import { clipRect } from '../../model/rect.ts'
import type { Rect } from '../../model/types.ts'

export class SelectionTexture {
  #texture: GPUTexture
  #bounds: Rect | null = null
  readonly #device: GPUDevice
  readonly #width: number
  readonly #height: number

  constructor(device: GPUDevice, width: number, height: number) {
    this.#device = device
    this.#width = width
    this.#height = height
    this.#texture = this.#create(1, 1)
  }

  get texture(): GPUTexture {
    return this.#texture
  }

  get bounds(): Rect | null {
    return this.#bounds
  }

  get bytes(): number {
    return this.#texture.width * this.#texture.height
  }

  rect(): [number, number, number, number] {
    const b = this.#bounds
    return b ? [b.x, b.y, b.w, b.h] : [0, 0, 0, 0]
  }

  #create(width: number, height: number): GPUTexture {
    return this.#device.createTexture({ label: 'selection', size: { width, height }, format: 'r8unorm', usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST })
  }

  set(rect: Rect | null, bytes?: Uint8Array): void {
    const b = rect && bytes ? clipRect(rect, this.#width, this.#height) : null
    this.#bounds = b
    const w = b ? b.w : 1
    const h = b ? b.h : 1
    if (this.#texture.width !== w || this.#texture.height !== h) {
      this.#texture.destroy()
      this.#texture = this.#create(w, h)
    }
    if (b && bytes) {
      this.#device.queue.writeTexture({ texture: this.#texture }, bytes as Uint8Array<ArrayBuffer>, { bytesPerRow: b.w, rowsPerImage: b.h }, { width: b.w, height: b.h })
    }
  }

  destroy(): void {
    this.#texture.destroy()
  }
}
