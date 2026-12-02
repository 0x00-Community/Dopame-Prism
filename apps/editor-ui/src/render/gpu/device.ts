import { GpuMemory } from './budget.ts'
import { createFilterPipelines, type FilterPipelines } from './filter.ts'
import { ADJUST, BAKE, CLONE_RESAMPLE, COMPOSITE, COMPOSITE_PREFIX, DISPLAY, DOWNSAMPLE, MASK_BAKE, SMUDGE, STAMP } from './shaders.ts'
import { type GpuDebugFlags, NO_GPU_DEBUG } from '../../platform/flags.ts'

export interface GpuInfo {
  readonly adapter: string
  readonly features: readonly string[]
  readonly maxTexture: number
  readonly maxStorageBinding: number
  readonly maxBuffer: number
}

function probeColorSpace(device: GPUDevice, format: GPUTextureFormat): boolean {
  const context = document.createElement('canvas').getContext('webgpu')
  if (!context) return false
  try {
    context.configure({ device, format, colorSpace: 'x-unknown' as PredefinedColorSpace })
  } catch (error) {
    return error instanceof TypeError
  } finally {
    context.unconfigure()
  }
  return false
}

const STAMP_STORAGE_BUFFERS = 9

export class GpuEngine {
  readonly device: GPUDevice
  readonly format: GPUTextureFormat
  readonly wideOutput: boolean
  readonly info: GpuInfo
  readonly stampPipeline: GPUComputePipeline
  readonly compositePipeline: GPUComputePipeline
  readonly prefixPipeline: GPUComputePipeline
  readonly bakePipeline: GPUComputePipeline
  readonly cloneResamplePipeline: GPUComputePipeline
  readonly smudgePipeline: GPUComputePipeline
  readonly adjustPipeline: GPUComputePipeline
  readonly downsamplePipeline: GPUComputePipeline
  readonly filterPipelines: FilterPipelines
  readonly maskBakePipeline: GPURenderPipeline
  readonly displayPipeline: GPURenderPipeline
  readonly sampler: GPUSampler
  readonly emptyStorage: GPUBuffer
  readonly memory = new GpuMemory()
  readonly probe: { readonly x: number; readonly y: number } | null
  readonly prefixCache: boolean
  readonly pageDelay: readonly [number, number] | null
  readonly prefixVerify: boolean
  lost: string | null = null

  private constructor(device: GPUDevice, info: GpuInfo, debug: GpuDebugFlags) {
    this.device = device
    this.info = info
    this.probe = debug.probe
    this.prefixCache = debug.prefixCache
    this.pageDelay = debug.pageDelay
    this.prefixVerify = debug.prefixVerify
    this.format = navigator.gpu.getPreferredCanvasFormat()
    this.wideOutput = probeColorSpace(device, this.format)
    const compute = (code: string, label: string) =>
      device.createComputePipeline({ label, layout: 'auto', compute: { module: device.createShaderModule({ label, code }), entryPoint: 'main' } })
    this.stampPipeline = compute(STAMP, 'stamp')
    this.compositePipeline = compute(COMPOSITE, 'composite')
    this.prefixPipeline = compute(COMPOSITE_PREFIX, 'composite prefix')
    this.bakePipeline = compute(BAKE, 'bake')
    this.cloneResamplePipeline = compute(CLONE_RESAMPLE, 'clone resample')
    this.smudgePipeline = compute(SMUDGE, 'smudge')
    this.adjustPipeline = compute(ADJUST, 'adjust')
    this.downsamplePipeline = compute(DOWNSAMPLE, 'downsample')
    this.filterPipelines = createFilterPipelines(device)
    this.emptyStorage = device.createBuffer({ label: 'empty storage', size: 16, usage: GPUBufferUsage.STORAGE })
    const display = device.createShaderModule({ label: 'display', code: DISPLAY })
    this.displayPipeline = device.createRenderPipeline({
      label: 'display',
      layout: 'auto',
      vertex: { module: display, entryPoint: 'vs' },
      fragment: { module: display, entryPoint: 'fs', targets: [{ format: this.format }] },
      primitive: { topology: 'triangle-list' },
    })
    const maskBake = device.createShaderModule({ label: 'mask bake', code: MASK_BAKE })
    this.maskBakePipeline = device.createRenderPipeline({
      label: 'mask bake',
      layout: 'auto',
      vertex: { module: maskBake, entryPoint: 'vs' },
      fragment: { module: maskBake, entryPoint: 'fs', targets: [{ format: 'r8unorm' }] },
      primitive: { topology: 'triangle-list' },
    })
    this.sampler = device.createSampler({ magFilter: 'linear', minFilter: 'linear' })
    device.lost.then((info) => {
      this.lost = `${info.reason}: ${info.message}`
      console.log(`[gpu] device lost ${this.lost}`)
    })
    device.addEventListener('uncapturederror', (event) => console.log(`[gpu] error ${(event as GPUUncapturedErrorEvent).error.message}`))
  }

  static async create(debug: GpuDebugFlags = NO_GPU_DEBUG): Promise<GpuEngine | string> {
    if (!('gpu' in navigator) || !navigator.gpu) return 'navigator.gpu is not available'
    const adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' })
    if (!adapter) return 'no WebGPU adapter'
    const limits = adapter.limits
    if (limits.maxStorageBuffersPerShaderStage < STAMP_STORAGE_BUFFERS) return `the adapter allows ${limits.maxStorageBuffersPerShaderStage} storage buffers per stage; the brush stamp needs ${STAMP_STORAGE_BUFFERS}`
    const device = await adapter.requestDevice({
      requiredFeatures: adapter.features.has('timestamp-query') ? ['timestamp-query'] : [],
      requiredLimits: {
        maxStorageBuffersPerShaderStage: Math.min(limits.maxStorageBuffersPerShaderStage, 12),
        maxStorageBufferBindingSize: limits.maxStorageBufferBindingSize,
        maxBufferSize: limits.maxBufferSize,
        maxTextureDimension2D: limits.maxTextureDimension2D,
        maxTextureArrayLayers: limits.maxTextureArrayLayers,
      },
    })
    const adapterInfo = (adapter as GPUAdapter & { info?: GPUAdapterInfo }).info
    const info: GpuInfo = {
      adapter: [adapterInfo?.vendor, adapterInfo?.architecture, adapterInfo?.description].map((v) => v?.replace(/\(\s*\)/g, '').trim()).filter(Boolean).join(' ') || 'unknown',
      features: [...adapter.features].sort(),
      maxTexture: device.limits.maxTextureDimension2D,
      maxStorageBinding: device.limits.maxStorageBufferBindingSize,
      maxBuffer: device.limits.maxBufferSize,
    }
    return new GpuEngine(device, info, debug)
  }
}
