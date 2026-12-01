import type { AdjustKind } from '../../model/types.ts'

type Scalar = 'u32' | 'i32' | 'f32'
type FieldType = Scalar | `vec2<${Scalar}>` | `vec4<${Scalar}>`

interface Field {
  readonly scalar: Scalar
  readonly offset: number
  readonly lanes: number
}

function shape(type: FieldType): { scalar: Scalar; lanes: number } {
  const m = /^vec([24])<(u32|i32|f32)>$/.exec(type)
  return m ? { scalar: m[2] as Scalar, lanes: Number(m[1]) } : { scalar: type as Scalar, lanes: 1 }
}

export class UniformLayout<K extends string> {
  readonly size: number
  readonly wgsl: string
  readonly #fields: Record<K, Field>

  constructor(name: string, fields: ReadonlyArray<readonly [K, FieldType]>) {
    const out = {} as Record<K, Field>
    let offset = 0
    let align = 4
    for (const [key, type] of fields) {
      const { scalar, lanes } = shape(type)
      const a = lanes === 1 ? 4 : lanes * 4
      offset = Math.ceil(offset / a) * a
      out[key] = { scalar, offset, lanes }
      offset += lanes * 4
      align = Math.max(align, a)
    }
    this.size = Math.ceil(Math.ceil(offset / align) * align / 16) * 16
    this.#fields = out
    this.wgsl = `struct ${name} {\n${fields.map(([key, type]) => `  ${key}: ${type},`).join('\n')}\n}\n`
  }

  writer(): UniformWriter<K> {
    return new UniformWriter(this.#fields, this.size)
  }
}

export class UniformWriter<K extends string> {
  readonly data: ArrayBuffer
  readonly #views: Record<Scalar, Uint32Array | Int32Array | Float32Array>
  readonly #fields: Record<K, Field>

  constructor(fields: Record<K, Field>, size: number) {
    this.data = new ArrayBuffer(size)
    this.#views = { u32: new Uint32Array(this.data), i32: new Int32Array(this.data), f32: new Float32Array(this.data) }
    this.#fields = fields
  }

  set(key: K, value: number | readonly number[]): this {
    const field = this.#fields[key]
    const values = typeof value === 'number' ? [value] : value
    if (values.length !== field.lanes) throw new Error(`uniform ${key}: expected ${field.lanes} values, got ${values.length}`)
    this.#views[field.scalar].set(values, field.offset / 4)
    return this
  }
}

export const ADJUST_CODES = {
  invert: 1,
  desaturate: 2,
  threshold: 3,
  levels: 4,
  hue_saturation: 5,
  curves: 6,
  brightness_contrast: 7,
  posterize: 8,
  exposure: 9,
  vibrance: 10,
  color_balance: 11,
  black_white: 12,
  gradient_map: 13,
  photo_filter: 14,
  channel_mixer: 15,
  selective_color: 16,
  replace_color: 17,
} as const satisfies Record<AdjustKind, number>

export const ADJUST_CONSTS = Object.entries(ADJUST_CODES)
  .map(([name, code]) => `const ADJ_${name.toUpperCase()}: u32 = ${code}u;`)
  .join('\n')

export const COMPOSITE_PARAMS = new UniformLayout('Params', [
  ['origin', 'vec2<u32>'],
  ['size', 'vec2<u32>'],
  ['canvas', 'vec2<u32>'],
  ['count', 'u32'],
  ['activeIndex', 'u32'],
  ['tool', 'u32'],
  ['strokeOpacity', 'f32'],
  ['selOn', 'u32'],
  ['color', 'vec4<f32>'],
  ['adjKind', 'u32'],
  ['adjA', 'vec4<f32>'],
  ['adjB', 'vec4<f32>'],
  ['editMask', 'u32'],
  ['gray', 'f32'],
  ['floatOn', 'u32'],
  ['fillOn', 'u32'],
  ['floatD', 'vec2<i32>'],
  ['filterO', 'vec2<i32>'],
  ['fill', 'vec4<f32>'],
  ['selRect', 'vec4<i32>'],
  ['region', 'vec2<i32>'],
  ['level', 'u32'],
  ['filterOn', 'u32'],
  ['floatM', 'vec4<f32>'],
  ['floatT', 'vec2<f32>'],
  ['cloneD', 'vec2<i32>'],
  ['cloneSlot', 'u32'],
  ['cloneOwn', 'u32'],
  ['cloneM', 'vec4<f32>'],
  ['cloneT', 'vec2<f32>'],
  ['cloneXf', 'u32'],
  ['tipColors', 'u32'],
  ['strokeMode', 'u32'],
  ['strokeWet', 'u32'],
  ['sampleAll', 'u32'],
  ['start', 'u32'],
  ['prefixO', 'vec2<i32>'],
] as const)

export const FILTER_PARAMS = new UniformLayout('Filt', [
  ['src', 'vec4<i32>'],
  ['dst', 'vec4<i32>'],
  ['slot', 'u32'],
  ['level', 'u32'],
  ['outLevel', 'u32'],
  ['taps', 'i32'],
  ['kind', 'u32'],
  ['scale', 'f32'],
  ['amount', 'f32'],
  ['threshold', 'f32'],
  ['seed', 'u32'],
  ['flags', 'u32'],
] as const)

export const FILTER_PASS = new UniformLayout('Pass', [
  ['axis', 'u32'],
  ['left', 'i32'],
  ['right', 'i32'],
] as const)
