import { type ColorProfileInfo, DISPLAY_XF_BYTES, type DisplaySpace, displaySpaceFor, displayTransformData, PROOF_BYTES, proofData, type ProofSetup, profileKey } from '../../model/colorProfile.ts'
import type { ProofLut } from '../../model/proofLut.ts'
import type { GpuEngine } from './device.ts'

const CONFIGURED = new WeakMap<GPUCanvasContext, DisplaySpace>()

export class ColorPipeline {
  readonly #engine: GpuEngine
  readonly #uniform: GPUBuffer
  #key = ''
  #space: DisplaySpace = 'srgb'
  #proof: ProofSetup | null = null
  #proofLut: ProofLut | null = null
  #gamutWarn = false
  #lutBuffer: GPUBuffer | null = null

  constructor(engine: GpuEngine) {
    const device = engine.device
    this.#engine = engine
    this.#uniform = device.createBuffer({ label: 'display color', size: DISPLAY_XF_BYTES + PROOF_BYTES, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    device.queue.writeBuffer(this.#uniform, 0, displayTransformData(null))
  }

  get uniform(): GPUBuffer {
    return this.#uniform
  }

  get lut(): GPUBuffer {
    return this.#lutBuffer ?? this.#engine.emptyStorage
  }

  get space(): DisplaySpace {
    return this.#space
  }

  get report(): { proof: number; mode: ProofSetup | 'off'; warn: boolean } {
    return { proof: this.#proofLut && this.#lutBuffer ? this.#proofLut.size : 0, mode: this.#proof ?? 'off', warn: this.#gamutWarn }
  }

  setColor(profile: ColorProfileInfo | null): boolean {
    const space = displaySpaceFor(profile, this.#engine.wideOutput)
    const key = profileKey(profile, space)
    if (key === this.#key) return false
    this.#key = key
    this.#space = space
    this.#engine.device.queue.writeBuffer(this.#uniform, 0, displayTransformData(profile, space))
    return true
  }

  setProof(setup: ProofSetup | null): boolean {
    if (setup === this.#proof) return false
    this.#proof = setup
    this.#writeProof()
    return true
  }

  setProofLut(lut: ProofLut | null, warn: boolean): boolean {
    if (lut === this.#proofLut && warn === this.#gamutWarn) return false
    if (lut !== this.#proofLut && lut) {
      const bytes = lut.nodes.byteLength
      if (!this.#lutBuffer || this.#lutBuffer.size !== bytes) {
        this.#lutBuffer?.destroy()
        this.#lutBuffer = this.#engine.device.createBuffer({ label: 'proof lut', size: bytes, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
      }
      this.#engine.device.queue.writeBuffer(this.#lutBuffer, 0, lut.nodes)
    }
    this.#proofLut = lut
    this.#gamutWarn = warn
    this.#writeProof()
    return true
  }

  #writeProof(): void {
    const size = this.#proofLut && this.#lutBuffer ? this.#proofLut.size : 0
    this.#engine.device.queue.writeBuffer(this.#uniform, DISPLAY_XF_BYTES, proofData(this.#proof, size, this.#gamutWarn))
  }

  configure(context: GPUCanvasContext, fresh = false): void {
    if (fresh) CONFIGURED.delete(context)
    if (CONFIGURED.get(context) === this.#space) return
    context.configure({ device: this.#engine.device, format: this.#engine.format, alphaMode: 'opaque', colorSpace: this.#space })
    CONFIGURED.set(context, this.#space)
  }

  destroy(): void {
    this.#uniform.destroy()
    this.#lutBuffer?.destroy()
  }
}
