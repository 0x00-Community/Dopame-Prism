import { spawn, type ChildProcessWithoutNullStreams } from 'node:child_process'
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { CONTOUR_PRESETS } from '../apps/editor-ui/src/model/contours.ts'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')

function contour(name: string): Json {
  const c = CONTOUR_PRESETS.find((p) => p.name === name)
  if (!c) throw new Error(`no contour preset ${name}`)
  return { name: c.name, points: c.points }
}
const MAGIC = 0x31465044

type Json = Record<string, unknown>
type Rgba = readonly [number, number, number, number]

interface Node {
  readonly id: string
  readonly kind: string
  readonly parent_id: string | null
  readonly name: string
  readonly blend_mode: string
  readonly opacity: number
  readonly fill?: number
  readonly blend_if?: Json
  readonly clipped?: boolean
  readonly mask?: Json
  readonly vector_mask?: Json
  readonly style?: Json
  readonly adjustment?: { readonly kind: string }
  readonly artboard?: { readonly background: string }
}

interface Snapshot {
  readonly document_id: string
  readonly revision: number
  readonly width: number
  readonly height: number
  readonly bit_depth?: number
  readonly nodes: readonly Node[]
}

interface Reply {
  readonly result: Json
  readonly bin: Uint8Array
}

class Worker {
  readonly #proc: ChildProcessWithoutNullStreams
  readonly #dir: string
  #buf = new Uint8Array(0)
  #waiters: Array<() => void> = []
  #seq = 0

  constructor(path: string) {
    this.#dir = mkdtempSync(join(tmpdir(), 'parity-cases-'))
    this.#proc = spawn(path, ['--data-dir', this.#dir])
    this.#proc.stdout.on('data', (chunk: Uint8Array) => {
      const next = new Uint8Array(this.#buf.length + chunk.length)
      next.set(this.#buf)
      next.set(chunk, this.#buf.length)
      this.#buf = next
      for (const w of this.#waiters.splice(0)) w()
    })
  }

  async #read(n: number): Promise<Uint8Array> {
    while (this.#buf.length < n) await new Promise<void>((resolve) => this.#waiters.push(resolve))
    const out = this.#buf.slice(0, n)
    this.#buf = this.#buf.slice(n)
    return out
  }

  async call(method: string, payload: Json, binary: Uint8Array = new Uint8Array(0)): Promise<Reply> {
    const body = new TextEncoder().encode(JSON.stringify({ protocol_version: '1.0', request_id: `p${++this.#seq}`, method, payload }))
    const head = new Uint8Array(12)
    const view = new DataView(head.buffer)
    view.setUint32(0, MAGIC, true)
    view.setUint32(4, body.length, true)
    view.setUint32(8, binary.length, true)
    this.#proc.stdin.write(head)
    this.#proc.stdin.write(body)
    if (binary.length > 0) this.#proc.stdin.write(binary)
    const h = new DataView((await this.#read(12)).buffer)
    if (h.getUint32(0, true) !== MAGIC) throw new Error('bad frame magic')
    const reply = JSON.parse(new TextDecoder().decode(await this.#read(h.getUint32(4, true)))) as { ok: boolean; result: Json; error?: unknown }
    const bin = h.getUint32(8, true) > 0 ? await this.#read(h.getUint32(8, true)) : new Uint8Array(0)
    if (!reply.ok) throw new Error(`${method} failed: ${JSON.stringify(reply.error)}`)
    return { result: reply.result, bin }
  }

  close(): void {
    this.#proc.stdin.end()
    rmSync(this.#dir, { recursive: true, force: true })
  }
}

function storedIn8Bits(op: Json): Json {
  const args = op.args as Json
  if (op.op === 'layer.opacity.set') return { ...op, args: { opacity: Math.round((args.opacity as number) * 255) / 255 } }
  if (op.op === 'layer.fill.set') return { ...op, args: { fill: Math.round((args.fill as number) * 255) / 255 } }
  return op
}

class Doc {
  snap: Snapshot

  constructor(
    readonly worker: Worker,
    snap: Snapshot,
  ) {
    this.snap = snap
  }

  static async create(worker: Worker, name: string, width: number, height: number): Promise<Doc> {
    const r = await worker.call('document.create', { name, width, height, background: 'white' })
    return new Doc(worker, r.result as unknown as Snapshot)
  }

  get bg(): string {
    return this.snap.nodes[0]!.id
  }

  async commit(ops: readonly Json[]): Promise<void> {
    ops = ops.map(storedIn8Bits)
    const tx = {
      transaction_id: `tx${this.snap.revision}`,
      expected_revision: this.snap.revision,
      origin: 'human',
      label: 'parity case',
      policy: { principal: 'user', scopes: ['document:write'], approved: true },
      operations: ops,
    }
    const r = await this.worker.call('edit.commit', { document_id: this.snap.document_id, transaction: tx })
    this.snap = r.result.snapshot as Snapshot
  }

  async op(op: string, target: string | null, args: Json): Promise<void> {
    await this.commit([{ op, ...(target ? { target_id: target } : {}), args }])
  }

  async added(op: string, target: string | null, args: Json): Promise<string> {
    const before = new Set(this.snap.nodes.map((n) => n.id))
    await this.op(op, target, args)
    const fresh = this.snap.nodes.filter((n) => !before.has(n.id))
    const id = fresh[fresh.length - 1]?.id
    if (!id) throw new Error(`${op} created no node`)
    return id
  }

  layer(name: string, fill?: Rgba): Promise<string> {
    return this.added('layer.create', null, { name, ...(fill ? { fill } : {}) })
  }

  gradient(layer: string, x0: number, y0: number, x1: number, y1: number, from: Rgba, to: Rgba): Promise<void> {
    return this.op('gradient.apply', layer, { kind: 'linear', x0, y0, x1, y1, from, to, opacity: 1 })
  }

  rect(layer: string, x: number, y: number, w: number, h: number, color: Rgba): Promise<void> {
    return this.op('fill.apply', layer, { color, rect: { x, y, w, h } })
  }

  async ellipseMask(layer: string, x: number, y: number, w: number, h: number, feather: number): Promise<void> {
    await this.op('selection.set', null, { mode: 'replace', shape: { kind: 'ellipse', x, y, w, h }, antialias: true, feather })
    await this.op('mask.add', layer, { from: 'selection' })
    await this.op('selection.clear', null, {})
  }

  async exportPsd(): Promise<Uint8Array> {
    const r = await this.worker.call('document.export', { document_id: this.snap.document_id, format: 'psd' })
    const size = r.result.size as number
    const out = new Uint8Array(size)
    for (let at = 0; at < size; at += 8 << 20) {
      const part = await this.worker.call('asset.read', { asset_id: r.result.asset_id, offset: at, length: 8 << 20 })
      out.set(part.bin, at)
    }
    await this.worker.call('asset.release', { asset_id: r.result.asset_id })
    return out
  }

  async composite(): Promise<Uint8Array> {
    const r = await this.worker.call('composite.read', { document_id: this.snap.document_id, rect: { x: 0, y: 0, w: this.snap.width, h: this.snap.height } })
    return r.bin
  }
}

async function openPsd(worker: Worker, file: Uint8Array, name: string): Promise<Doc> {
  const begun = await worker.call('asset.begin', { name, size: file.length })
  const chunk = begun.result.chunk_bytes as number
  for (let at = 0; at < file.length; at += chunk) {
    await worker.call('asset.chunk', { asset_id: begun.result.asset_id, offset: at }, file.subarray(at, Math.min(file.length, at + chunk)))
  }
  await worker.call('asset.commit', { asset_id: begun.result.asset_id })
  const r = await worker.call('document.open', { asset_id: begun.result.asset_id })
  await worker.call('asset.release', { asset_id: begun.result.asset_id })
  return new Doc(worker, r.result as unknown as Snapshot)
}

const MODES = [
  'multiply', 'screen', 'overlay', 'darken', 'lighten', 'color-dodge', 'color-burn', 'hard-light', 'soft-light', 'difference', 'exclusion',
  'linear-dodge', 'dissolve', 'linear-burn', 'darker-color', 'lighter-color', 'vivid-light', 'linear-light', 'pin-light', 'hard-mix', 'subtract',
  'divide', 'hue', 'saturation', 'color', 'luminosity',
] as const
const SPECIAL_EIGHT = ['color-burn', 'linear-burn', 'color-dodge', 'linear-dodge', 'vivid-light', 'linear-light', 'hard-mix', 'difference'] as const

async function backdrop(d: Doc): Promise<void> {
  const { width: w, height: h } = d.snap
  await d.gradient(d.bg, 0, 0, w, h, [20, 40, 90, 255], [250, 210, 120, 255])
  await d.op('filter.apply', d.bg, { kind: 'add_noise', amount: 0.1, seed: 3 })
}

async function stripes(d: Doc, modes: readonly string[], fill: number, opacity: (i: number) => number): Promise<void> {
  const { width: w, height: h } = d.snap
  const band = Math.floor(h / modes.length)
  for (const [i, mode] of modes.entries()) {
    const id = await d.layer(`${mode} ${i}`)
    await d.op('selection.set', null, { mode: 'replace', shape: { kind: 'rect', x: 0, y: i * band, w, h: band }, antialias: true, feather: 0 })
    await d.gradient(id, 0, 0, w, h / 3, [230, 30 + i * 7, 60, 255], [40, 200, 255 - i * 6, 90])
    await d.op('selection.clear', null, {})
    await d.commit([
      { op: 'layer.blend.set', target_id: id, args: { mode } },
      { op: 'layer.opacity.set', target_id: id, args: { opacity: opacity(i) } },
      { op: 'layer.fill.set', target_id: id, args: { fill } },
    ])
  }
}

interface Case {
  readonly name: string
  readonly width: number
  readonly height: number
  readonly build: (d: Doc) => Promise<void>
  readonly expect: (s: Snapshot) => string[]
}

const count = (s: Snapshot, pred: (n: Node) => boolean): number => s.nodes.filter(pred).length

function square(x0: number, y0: number, x1: number, y1: number): Json[] {
  const a = (x: number, y: number): number[] => [x, y, x, y, x, y]
  return [{ closed: true, anchors: [a(x0, y0), a(x1, y0), a(x1, y1), a(x0, y1)] }]
}

function drawnCurve(shift: number): number[] {
  return Array.from({ length: 256 }, (_, i) => Math.round(40 + 0.6 * i + 4 * Math.sin(i / 10 + shift)))
}

function depthOf(s: Snapshot): number {
  const byId = new Map(s.nodes.map((n) => [n.id, n]))
  let best = 0
  for (const n of s.nodes) {
    let d = 0
    for (let p = n.parent_id; p; p = byId.get(p)?.parent_id ?? null) d++
    best = Math.max(best, d)
  }
  return best
}

const CASES: readonly Case[] = [
  {
    name: 'blend-modes',
    width: 1024,
    height: 1040,
    build: (d) => backdrop(d).then(() => stripes(d, MODES, 1, (i) => (i % 2 ? 0.7 : 1))),
    expect: (s) => MODES.filter((m) => count(s, (n) => n.blend_mode === m) === 0).map((m) => `blend mode ${m} missing`),
  },
  {
    name: 'special-eight-fill',
    width: 1024,
    height: 800,
    build: (d) => backdrop(d).then(() => stripes(d, SPECIAL_EIGHT, 0.45, (i) => (i % 2 ? 0.8 : 1))),
    expect: (s) => SPECIAL_EIGHT.filter((m) => count(s, (n) => n.blend_mode === m && Math.abs((n.fill ?? 1) - 0.45) < 0.01) === 0).map((m) => `${m} with fill 0.45 missing`),
  },
  {
    name: 'blend-if',
    width: 1024,
    height: 768,
    build: async (d) => {
      await backdrop(d)
      const bi = (id: string, blend_if: Json) => d.op('layer.blend_if.set', id, { blend_if })
      const a = await d.layer('this gray split')
      await d.gradient(a, 0, 0, 1024, 300, [10, 30, 60, 255], [250, 240, 200, 255])
      await bi(a, { gray: { this: [30, 80, 170, 230] } })
      await d.op('layer.opacity.set', a, { opacity: 0.9 })
      const b = await d.layer('under gray and red, multiply')
      await d.gradient(b, 0, 768, 1024, 0, [200, 40, 160, 255], [30, 220, 90, 200])
      await bi(b, { gray: { under: [0, 0, 120, 200] }, red: { under: [20, 60, 255, 255] } })
      await d.op('layer.blend.set', b, { mode: 'multiply' })
      const c = await d.layer('this green and blue, color dodge fill')
      await d.gradient(c, 1024, 0, 0, 768, [90, 250, 30, 255], [10, 20, 240, 160])
      await bi(c, { green: { this: [0, 0, 100, 180] }, blue: { this: [40, 40, 255, 255] } })
      await d.commit([
        { op: 'layer.blend.set', target_id: c, args: { mode: 'color-dodge' } },
        { op: 'layer.fill.set', target_id: c, args: { fill: 0.45 } },
      ])
      const inner = await d.layer('in isolated group', [240, 200, 40, 230])
      const g = await d.added('layer.group', inner, { name: 'isolated group' })
      await d.op('layer.blend.set', g, { mode: 'normal' })
      await bi(g, { blue: { under: [0, 50, 200, 255] } })
      const pass = await d.layer('in pass-through group')
      await d.gradient(pass, 0, 0, 0, 768, [255, 255, 255, 255], [0, 0, 0, 255])
      const p = await d.added('layer.group', pass, { name: 'pass-through group' })
      await bi(p, { gray: { this: [0, 0, 60, 140] } })
      const adj = await d.added('adjustment.create', null, { kind: 'hue_saturation', hue: 120, saturation: 40, lightness: 0, name: 'hue under' })
      await bi(adj, { gray: { under: [0, 0, 100, 160] } })
      const base = await d.layer('clip base')
      await d.op('selection.set', null, { mode: 'replace', shape: { kind: 'ellipse', x: 200, y: 120, w: 600, h: 500 }, antialias: true, feather: 0 })
      await d.op('fill.apply', base, { color: [40, 160, 90, 220] })
      await d.op('selection.clear', null, {})
      await bi(base, { gray: { under: [60, 110, 255, 255] } })
      const clipped = await d.layer('clipped screen')
      await d.gradient(clipped, 0, 0, 1024, 768, [255, 120, 0, 255], [0, 80, 255, 120])
      await d.commit([
        { op: 'layer.blend.set', target_id: clipped, args: { mode: 'screen' } },
        { op: 'layer.clip.set', target_id: clipped, args: { clipped: true } },
      ])
      await bi(clipped, { red: { this: [0, 0, 180, 250] } })
      const dis = await d.layer('dissolve')
      await d.gradient(dis, 0, 0, 1024, 768, [255, 0, 80, 255], [0, 255, 80, 255])
      await d.commit([
        { op: 'layer.blend.set', target_id: dis, args: { mode: 'dissolve' } },
        { op: 'layer.opacity.set', target_id: dis, args: { opacity: 0.6 } },
      ])
      await bi(dis, { gray: { under: [0, 0, 90, 140] } })
    },
    expect: (s) => {
      const n = count(s, (x) => x.blend_if !== undefined)
      return n === 9 ? [] : [`expected 9 layers with Blend If, found ${n}`]
    },
  },
  {
    name: 'clipping',
    width: 1024,
    height: 768,
    build: async (d) => {
      await backdrop(d)
      const base = await d.layer('base')
      await d.op('selection.set', null, { mode: 'replace', shape: { kind: 'ellipse', x: 200, y: 120, w: 600, h: 500 }, antialias: true, feather: 0 })
      await d.op('fill.apply', base, { color: [40, 160, 90, 200] })
      await d.op('selection.clear', null, {})
      const modes = ['normal', 'multiply', 'screen', 'overlay']
      for (const [i, mode] of modes.entries()) {
        const id = await d.layer(`clipped ${mode}`)
        await d.gradient(id, i * 100, 0, 1024 - i * 80, 768, [255, 40 * i, 0, 255], [0, 80, 255, 60])
        await d.commit([
          { op: 'layer.blend.set', target_id: id, args: { mode } },
          { op: 'layer.opacity.set', target_id: id, args: { opacity: 0.85 } },
          { op: 'layer.clip.set', target_id: id, args: { clipped: true } },
        ])
      }
      const top = await d.layer('unclipped top')
      await d.rect(top, 600, 400, 300, 250, [250, 250, 40, 160])
    },
    expect: (s) => (count(s, (n) => n.clipped === true) === 4 ? [] : [`expected 4 clipped layers, found ${count(s, (n) => n.clipped === true)}`]),
  },
  {
    name: 'groups-nested-12',
    width: 1024,
    height: 768,
    build: async (d) => {
      await backdrop(d)
      const modes = ['pass-through', 'normal', 'multiply', 'pass-through', 'screen', 'overlay', 'pass-through', 'difference', 'normal', 'pass-through', 'soft-light', 'color']
      const first = await d.layer('innermost')
      await d.gradient(first, 0, 0, 1024, 768, [255, 0, 0, 220], [0, 0, 255, 120])
      let inner = first
      for (let level = 0; level < 12; level++) {
        const group = await d.added('layer.group', inner, { name: `group ${12 - level}` })
        const sibling = await d.added('layer.create', null, { name: `in group ${12 - level}`, index: d.snap.nodes.findIndex((n) => n.id === group) })
        await d.rect(sibling, 40 + level * 30, 30 + level * 25, 300, 200, [(level * 40) % 256, 200 - level * 10, 80 + level * 12, 180])
        await d.commit([
          { op: 'layer.blend.set', target_id: group, args: { mode: modes[level]! } },
          { op: 'layer.opacity.set', target_id: group, args: { opacity: level % 3 === 0 ? 0.9 : 1 } },
        ])
        inner = group
      }
    },
    expect: (s) => {
      const groups = count(s, (n) => n.kind === 'group')
      const depth = depthOf(s)
      return groups === 12 && depth >= 12 ? [] : [`expected 12 nested groups, found ${groups} groups, depth ${depth}`]
    },
  },
  {
    name: 'masks',
    width: 1024,
    height: 768,
    build: async (d) => {
      await backdrop(d)
      const a = await d.layer('feathered ellipse mask', [200, 40, 40, 255])
      await d.ellipseMask(a, 100, 100, 400, 300, 40)
      const b = await d.layer('gradient mask', [40, 200, 80, 255])
      await d.op('mask.add', b, { from: 'reveal_all' })
      await d.op('gradient.apply', b, { kind: 'linear', x0: 0, y0: 0, x1: 1024, y1: 0, from: [0, 0, 0, 255], to: [255, 255, 255, 255], opacity: 1, channel: 'mask' })
      await d.op('layer.blend.set', b, { mode: 'multiply' })
      const c = await d.layer('density feather', [40, 80, 220, 255])
      await d.ellipseMask(c, 500, 300, 400, 400, 0)
      await d.op('mask.properties', c, { density: 0.6, feather: 12 })
      const e = await d.layer('disabled mask', [250, 200, 20, 120])
      await d.op('mask.add', e, { from: 'hide_all' })
      await d.op('mask.enable', e, { enabled: false })
      const inGroup = await d.layer('in masked group', [255, 255, 255, 200])
      const group = await d.added('layer.group', inGroup, { name: 'masked group' })
      await d.op('layer.blend.set', group, { mode: 'normal' })
      await d.ellipseMask(group, 300, 200, 500, 400, 25)
      await d.op('mask.properties', group, { density: 0.75, feather: 6 })
      const v = await d.layer('vector density feather', [220, 120, 30, 255])
      await d.op('vector_mask.add', v, { from: 'path', subpaths: square(60, 420, 420, 740) })
      await d.op('vector_mask.properties', v, { density: 0.45, feather: 9.5 })
      const both = await d.layer('pixel and vector feathers', [120, 30, 200, 230])
      await d.ellipseMask(both, 560, 40, 420, 300, 0)
      await d.op('mask.properties', both, { density: 0.8, feather: 5 })
      await d.op('vector_mask.add', both, { from: 'path', subpaths: square(600, 20, 1000, 360) })
      await d.op('vector_mask.properties', both, { density: 0.65, feather: 3.25 })
    },
    expect: (s) => {
      const masked = count(s, (n) => n.mask !== undefined)
      const soft = count(s, (n) => n.mask !== undefined && (n.mask.density as number) < 1 && (n.mask.feather as number) > 0)
      const vector = count(s, (n) => n.vector_mask !== undefined && (n.vector_mask.density as number) < 1 && (n.vector_mask.feather as number) > 0)
      return [
        ...(masked >= 6 ? [] : [`expected 6 masks, found ${masked}`]),
        ...(soft >= 3 ? [] : [`expected 3 masks with density < 1 and feather > 0, found ${soft}`]),
        ...(vector >= 2 ? [] : [`expected 2 vector masks with density < 1 and feather > 0, found ${vector}`]),
      ]
    },
  },
  {
    name: 'adjustment-layers',
    width: 1024,
    height: 768,
    build: async (d) => {
      await backdrop(d)
      const paint = await d.layer('paint')
      await d.gradient(paint, 0, 0, 1024, 0, [255, 0, 0, 255], [0, 0, 255, 255])
      await d.ellipseMask(paint, 0, 0, 1024, 600, 60)
      const adjustments: Json[] = [
        { kind: 'levels', in_black: 20, in_white: 230, gamma: 1.4, out_black: 0, out_white: 255 },
        { kind: 'hue_saturation', hue: 40, saturation: 30, lightness: -10 },
        { kind: 'brightness_contrast', brightness: 20, contrast: 30 },
        { kind: 'color_balance' },
        { kind: 'invert' },
        { kind: 'posterize', levels: 6 },
        { kind: 'threshold', level: 128 },
        { kind: 'black_white' },
        { kind: 'vibrance', vibrance: 40, saturation: 10 },
        { kind: 'exposure', exposure: 0.5, offset: 0, gamma: 1 },
        { kind: 'curves', lut: drawnCurve(0), lut_red: drawnCurve(2) },
      ]
      for (const [i, a] of adjustments.entries()) {
        const id = await d.added('adjustment.create', null, { ...a, name: `adj ${a.kind as string}` })
        const ops: Json[] = [{ op: 'layer.opacity.set', target_id: id, args: { opacity: 0.25 + (i % 4) * 0.2 } }]
        if (i % 3 === 1) ops.push({ op: 'layer.blend.set', target_id: id, args: { mode: i % 2 ? 'multiply' : 'overlay' } })
        await d.commit(ops)
        if (i % 2 === 0) await d.op('fill.apply', id, { color: [0, 0, 0, 255], rect: { x: i * 90, y: 0, w: 90, h: 768 }, channel: 'mask' })
      }
    },
    expect: (s) => {
      const n = count(s, (x) => x.kind === 'adjustment')
      const drawn = count(s, (x) => x.adjustment?.kind === 'curves' && !('points' in x.adjustment))
      return [...(n === 11 ? [] : [`expected 11 adjustment layers, found ${n}`]), ...(drawn === 1 ? [] : [`expected 1 drawn Curves layer, found ${drawn}`])]
    },
  },
  {
    name: 'layer-styles',
    width: 1024,
    height: 768,
    build: async (d) => {
      await backdrop(d)
      const styles: Json[] = [
        { drop_shadow: { size: 18, distance: 14, opacity: 0.8 } },
        { stroke: { size: 6, color: [250, 250, 0] } },
        { outer_glow: { size: 20, color: [255, 255, 180] } },
        { inner_shadow: { size: 14, distance: 8 } },
        { inner_glow: { size: 16, color: [255, 220, 120] } },
        { bevel_emboss: { size: 12, depth: 100 } },
        { satin: { size: 14, distance: 11 } },
        { color_overlay: { color: [200, 30, 120], opacity: 0.6, mode: 'multiply' } },
        { gradient_overlay: { opacity: 0.8 } },
        { drop_shadow: { size: 10 }, stroke: { size: 3 }, inner_glow: { size: 8 }, bevel_emboss: { size: 6 } },
      ]
      for (const [i, style] of styles.entries()) {
        const id = await d.layer(`styled ${i}`)
        const x = 40 + (i % 5) * 195
        const y = 60 + Math.floor(i / 5) * 360
        await d.op('selection.set', null, { mode: 'replace', shape: { kind: 'ellipse', x, y, w: 150, h: 260 }, antialias: true, feather: 0 })
        await d.op('fill.apply', id, { color: [60 + i * 18, 120, 220 - i * 15, 255] })
        await d.op('selection.clear', null, {})
        await d.op('layer.style.set', id, { style })
        if (i === 9) await d.op('layer.fill.set', id, { fill: 0.4 })
      }
    },
    expect: (s) => {
      const n = count(s, (x) => x.style !== undefined && x.style !== null)
      return n === 10 ? [] : [`expected 10 styled layers, found ${n}`]
    },
  },
  {
    name: 'merge-down-styled',
    width: 640,
    height: 480,
    build: async (d) => {
      await backdrop(d)
      const lower = await d.layer('styled lower')
      await d.op('selection.set', null, { mode: 'replace', shape: { kind: 'ellipse', x: 80, y: 80, w: 260, h: 220 }, antialias: true, feather: 0 })
      await d.op('fill.apply', lower, { color: [40, 120, 220, 255] })
      await d.op('selection.clear', null, {})
      await d.op('layer.style.set', lower, { style: { drop_shadow: { size: 16, distance: 12, opacity: 0.8 }, stroke: { size: 6, color: [250, 200, 0] }, color_overlay: { color: [200, 30, 120], opacity: 0.4 } } })
      await d.op('layer.fill.set', lower, { fill: 0.7 })
      const upper = await d.layer('upper')
      await d.op('selection.set', null, { mode: 'replace', shape: { kind: 'rect', x: 240, y: 180, w: 220, h: 180 }, antialias: false, feather: 0 })
      await d.op('fill.apply', upper, { color: [230, 60, 40, 200] })
      await d.op('selection.clear', null, {})
      await d.op('layer.merge_down', upper, {})
    },
    expect: (s) => {
      const merged = s.nodes.find((n) => n.name === 'styled lower')
      const problems: string[] = []
      if (!merged) problems.push('the merged layer is missing')
      if (s.nodes.some((n) => n.name === 'upper')) problems.push('the upper layer was not merged')
      if (merged?.style) problems.push('the merged layer still has a style')
      return problems
    },
  },
  {
    name: 'layer-style-depth',
    width: 1024,
    height: 768,
    build: async (d) => {
      await backdrop(d)
      const cone = contour('Cone')
      const ring = contour('Ring - Double')
      const half = contour('Half Round')
      const saw = contour('Sawtooth 1')
      const styles: Json[] = [
        { drop_shadow: { size: 22, distance: 12, opacity: 0.9, contour: cone, noise: 0.35 } },
        { outer_glow: { size: 26, color: [255, 210, 90], contour: ring, anti_aliased: true, noise: 0.2 } },
        { inner_shadow: { size: 18, distance: 6, contour: half, noise: 0.5 }, inner_glow: { size: 14, contour: saw } },
        { satin: { size: 16, distance: 14, contour: ring }, bevel_emboss: { size: 14, gloss_contour: ring, gloss_anti_aliased: true } },
        { bevel_emboss: { size: 18, contour_enabled: true, contour: cone, contour_anti_aliased: true } },
        { stroke: { size: 9, fill_type: 'gradient', gradient: { from: [255, 40, 0], to: [0, 120, 255], style: 'diamond', angle: 30 } } },
        { gradient_overlay: { style: 'angle', angle: 33, from: [255, 255, 0], to: [120, 0, 200], opacity: 0.85 } },
        { gradient_overlay: { style: 'reflected', angle: 60, from: [0, 0, 0], to: [255, 255, 255] } },
        { gradient_overlay: { style: 'diamond', angle: 15, scale: 80, from: [20, 200, 120], to: [250, 20, 80], reverse: true } },
        {
          gradient_overlay: { style: 'radial', scale: 120, from: [255, 0, 0], to: [0, 0, 255] },
          stroke: { size: 5, fill_type: 'gradient', gradient: { from: [0, 0, 0], to: [255, 255, 255], style: 'angle', angle: 77 } },
          drop_shadow: { size: 12, contour: saw, anti_aliased: true },
          drop_shadow_more: [{ size: 6, distance: 20, angle: 45, color: [200, 0, 0], mode: 'normal', opacity: 0.9 }],
          stroke_more: [{ size: 12, color: [255, 220, 0], opacity: 0.8 }],
          inner_shadow_more: [{ size: 10, distance: 8, angle: -60, color: [0, 0, 120] }],
          color_overlay_more: [{ color: [0, 160, 255], opacity: 0.35, mode: 'multiply' }],
          gradient_overlay_more: [{ style: 'reflected', angle: 0, from: [255, 255, 255], to: [0, 0, 0], opacity: 0.4, mode: 'overlay' }],
        },
      ]
      for (const [i, style] of styles.entries()) {
        const id = await d.layer(`depth ${i}`)
        const x = 40 + (i % 5) * 195
        const y = 60 + Math.floor(i / 5) * 360
        await d.op('selection.set', null, { mode: 'replace', shape: { kind: 'ellipse', x, y, w: 150, h: 260 }, antialias: true, feather: 0 })
        await d.op('fill.apply', id, { color: [60 + i * 18, 120, 220 - i * 15, 255] })
        await d.op('selection.clear', null, {})
        await d.op('layer.style.set', id, { style })
      }
    },
    expect: (s) => {
      const n = count(s, (x) => x.style !== undefined && x.style !== null)
      return n === 10 ? [] : [`expected 10 styled layers, found ${n}`]
    },
  },
  {
    name: 'glow-range-bevel-technique',
    width: 1024,
    height: 768,
    build: async (d) => {
      await backdrop(d)
      const cone = contour('Cone')
      const styles: Json[] = [
        { outer_glow: { size: 30, range: 20, color: [255, 200, 60] } },
        { outer_glow: { size: 34, range: 90, contour: cone, fill_type: 'gradient', gradient: { from: [255, 40, 0], to: [0, 120, 255], to_opacity: 0 } } },
        { outer_glow: { size: 30, jitter: 0.6, fill_type: 'gradient', gradient: { from: [255, 255, 0], to: [200, 0, 255] }, mode: 'normal', opacity: 1 } },
        { inner_glow: { size: 24, range: 35, fill_type: 'gradient', gradient: { from: [255, 255, 255], to: [255, 0, 120], to_opacity: 0.4 }, jitter: 0.3 } },
        { inner_glow: { size: 20, source: 'center', range: 75, color: [120, 255, 160] } },
        { bevel_emboss: { size: 24, technique: 'chisel_hard' } },
        { bevel_emboss: { size: 24, technique: 'chisel_soft', soften: 2 } },
        { bevel_emboss: { size: 24, technique: 'chisel_hard', style: 'outer_bevel', depth: 300 } },
        { bevel_emboss: { size: 20, technique: 'chisel_soft', style: 'pillow_emboss' } },
        { outer_glow: { size: 24, range: 40, fill_type: 'gradient', gradient: { from: [0, 255, 200], to: [0, 0, 0], to_opacity: 0 } }, bevel_emboss: { size: 16, technique: 'chisel_hard', contour_enabled: true, contour: cone } },
      ]
      for (const [i, style] of styles.entries()) {
        const id = await d.layer(`glow bevel ${i}`)
        const x = 40 + (i % 5) * 195
        const y = 60 + Math.floor(i / 5) * 360
        await d.op('selection.set', null, { mode: 'replace', shape: { kind: 'ellipse', x, y, w: 150, h: 260 }, antialias: true, feather: 0 })
        await d.op('fill.apply', id, { color: [60 + i * 18, 120, 220 - i * 15, 255] })
        await d.op('selection.clear', null, {})
        await d.op('layer.style.set', id, { style })
      }
    },
    expect: (s) => {
      const styled = s.nodes.filter((x) => x.style !== undefined && x.style !== null)
      const chisel = styled.filter((x) => (x.style as { bevel_emboss?: { technique?: string; enabled?: boolean } }).bevel_emboss?.enabled && (x.style as { bevel_emboss?: { technique?: string } }).bevel_emboss?.technique !== 'smooth').length
      const gradientGlows = styled.filter((x) => {
        const st = x.style as { outer_glow?: { enabled?: boolean; fill_type?: string }; inner_glow?: { enabled?: boolean; fill_type?: string } }
        return (st.outer_glow?.enabled && st.outer_glow.fill_type === 'gradient') || (st.inner_glow?.enabled && st.inner_glow.fill_type === 'gradient')
      }).length
      return [
        ...(styled.length === 10 ? [] : [`expected 10 styled layers, found ${styled.length}`]),
        ...(chisel === 5 ? [] : [`expected 5 chisel bevels, found ${chisel}`]),
        ...(gradientGlows === 4 ? [] : [`expected 4 gradient glows, found ${gradientGlows}`]),
      ]
    },
  },
  {
    name: 'deep-16bit',
    width: 1024,
    height: 768,
    build: async (d) => {
      await backdrop(d)
      const a = await d.layer('soft light')
      await d.gradient(a, 0, 0, 1024, 768, [255, 120, 0, 255], [0, 60, 255, 120])
      await d.op('layer.blend.set', a, { mode: 'soft-light' })
      const b = await d.layer('color dodge fill', [90, 40, 200, 200])
      await d.commit([
        { op: 'layer.blend.set', target_id: b, args: { mode: 'color-dodge' } },
        { op: 'layer.fill.set', target_id: b, args: { fill: 0.5 } },
      ])
      await d.ellipseMask(b, 200, 150, 600, 450, 30)
      await d.added('adjustment.create', null, { kind: 'curves', lut: Array.from({ length: 256 }, (_, i) => Math.round(255 * Math.sqrt(i / 255))) })
      await d.op('image.mode', null, { depth: 16 })
      await d.op('adjust.apply', d.bg, { kind: 'levels', out_white: 64 })
      await d.op('adjust.apply', d.bg, { kind: 'levels', in_white: 64 })
    },
    expect: (s) => [
      ...(s.bit_depth === 16 ? [] : [`expected bit depth 16, snapshot says ${String(s.bit_depth)}`]),
      ...(count(s, (x) => x.adjustment?.kind === 'curves' && !('points' in x.adjustment)) === 1 ? [] : ['expected 1 drawn Curves layer']),
    ],
  },
  {
    name: 'artboards',
    width: 1400,
    height: 800,
    build: async (d) => {
      await backdrop(d)
      const boards: Array<[string, Json]> = [
        ['white board', { rect: { x: 40, y: 60, w: 380, h: 300 }, background: 'white' }],
        ['black board', { rect: { x: 480, y: 60, w: 380, h: 300 }, background: 'black' }],
        ['custom board', { rect: { x: 920, y: 60, w: 380, h: 300 }, background: 'custom', color: [18, 108, 200] }],
        ['clear board', { rect: { x: 300, y: 420, w: 600, h: 300 }, background: 'transparent' }],
      ]
      const modes = ['multiply', 'screen', 'overlay', 'difference']
      for (const [i, [name, args]] of boards.entries()) {
        const board = await d.added('artboard.create', null, { ...(args as object), name })
        const r = (args as { rect: { x: number; y: number; w: number; h: number } }).rect
        const big = await d.layer(`${name} overflow`)
        await d.gradient(big, r.x - 80, r.y - 60, r.x + r.w + 80, r.y + r.h + 60, [240, 60 + i * 40, 30, 255], [30, 90, 250 - i * 30, 120])
        await d.op('selection.set', null, { mode: 'replace', shape: { kind: 'ellipse', x: r.x - 60, y: r.y - 50, w: r.w + 120, h: r.h + 100 }, antialias: true, feather: 0 })
        await d.op('selection.invert', null, {})
        await d.op('pixels.clear', big, {})
        await d.op('selection.clear', null, {})
        await d.op('layer.move', big, { parent: board, index: 0 })
        const blend = await d.layer(`${name} ${modes[i]}`)
        await d.rect(blend, r.x + r.w / 2 - 40, r.y - 40, r.w / 2 + 120, r.h / 2 + 40, [250, 200, 40, 200])
        await d.commit([
          { op: 'layer.move', target_id: blend, args: { parent: board, index: 1 } },
          { op: 'layer.blend.set', target_id: blend, args: { mode: modes[i] } },
          { op: 'layer.opacity.set', target_id: blend, args: { opacity: 0.8 } },
        ])
      }
      const loose = await d.layer('loose on top')
      await d.rect(loose, 0, 740, 1400, 40, [255, 255, 255, 180])
    },
    expect: (s) => {
      const kinds = s.nodes.filter((n) => n.artboard).map((n) => n.artboard!.background).sort().join(',')
      return kinds === 'black,custom,transparent,white' ? [] : [`expected 4 artboards (white, black, custom, transparent), found ${kinds || 'none'}`]
    },
  },
  {
    name: 'large-2048',
    width: 2048,
    height: 2048,
    build: async (d) => {
      await backdrop(d)
      const modes = ['multiply', 'screen', 'overlay', 'hard-light', 'difference', 'luminosity']
      for (const [i, mode] of modes.entries()) {
        const id = await d.layer(`photo ${mode}`)
        await d.gradient(id, i * 200, 0, 2048 - i * 150, 2048, [255 - i * 30, 40 + i * 30, 90, 255], [20, 200 - i * 20, 255, 150])
        await d.op('filter.apply', id, { kind: 'add_noise', amount: 0.15, seed: 10 + i })
        await d.commit([
          { op: 'layer.blend.set', target_id: id, args: { mode } },
          { op: 'layer.opacity.set', target_id: id, args: { opacity: 0.6 + i * 0.07 } },
        ])
      }
    },
    expect: (s) => (count(s, (n) => n.kind === 'raster') === 7 ? [] : ['expected 7 raster layers']),
  },
]

const KEPT = ['blend_if', 'kind', 'blend_mode', 'opacity', 'fill', 'clipped', 'visible', 'mask', 'vector_mask', 'style', 'adjustment', 'artboard'] as const

function roundTripChanges(a: Snapshot, b: Snapshot): string[] {
  const out: string[] = []
  const byName = new Map(b.nodes.map((n) => [n.name, n as unknown as Json]))
  for (const n of a.nodes as unknown as Json[]) {
    const m = byName.get(n.name as string)
    if (!m) {
      out.push(`${String(n.name)}: missing`)
      continue
    }
    for (const k of KEPT) {
      const strip = (v: unknown): string => JSON.stringify(v, (key, val: unknown) => (key === 'generation' || key === 'stored' ? undefined : val))
      if (strip(n[k]) !== strip(m[k])) out.push(`${String(n.name)}.${k}: ${strip(n[k])} -> ${strip(m[k])}`)
    }
  }
  return out
}

function maxDiff(a: Uint8Array, b: Uint8Array): number {
  if (a.length !== b.length) return 256
  let m = 0
  for (let i = 0; i < a.length; i++) m = Math.max(m, Math.abs(a[i]! - b[i]!))
  return m
}

async function main(): Promise<void> {
  const [outDir = join(tmpdir(), 'parity-cases'), worker = join(ROOT, 'native', 'build', 'editor-worker')] = process.argv.slice(2)
  mkdirSync(outDir, { recursive: true })
  const w = new Worker(worker)
  await w.call('session.handshake', { client: 'parity-cases', protocol_versions: ['1.0'] })
  const manifest: Json[] = []
  let failed = 0
  try {
    for (const c of CASES) {
      const d = await Doc.create(w, `parity ${c.name}`, c.width, c.height)
      await c.build(d)
      const built = c.expect(d.snap)
      const file = await d.exportPsd()
      const path = join(outDir, `parity-${c.name}.psd`)
      writeFileSync(path, file)
      const reopened = await openPsd(w, file, `parity-${c.name}.psd`)
      const lost = c.expect(reopened.snap)
      const roundTrip = maxDiff(await d.composite(), await reopened.composite())
      await w.call('document.close', { document_id: d.snap.document_id })
      await w.call('document.close', { document_id: reopened.snap.document_id })
      const problems = [
        ...built.map((p) => `built: ${p}`),
        ...lost.map((p) => `after PSD round trip: ${p}`),
        ...(roundTrip > 1 ? [`worker PSD round trip maxDiff ${roundTrip} > 1`] : []),
      ]
      if (problems.length > 0) failed++
      console.log(`${c.name}: ${c.width}x${c.height}, ${d.snap.nodes.length} nodes, ${(file.length / 2 ** 20).toFixed(1)} MiB PSD, worker round-trip maxDiff ${roundTrip}${problems.length ? `, FAIL: ${problems.join('; ')}` : ''}`)
      const changes = roundTripChanges(d.snap, reopened.snap)
      for (const change of changes) console.log(`  round trip changed ${change}`)
      manifest.push({ name: c.name, file: path, width: c.width, height: c.height, nodes: d.snap.nodes.length, roundTripMaxDiff: roundTrip, roundTripChanges: changes, problems })
    }
  } finally {
    w.close()
  }
  writeFileSync(join(outDir, 'manifest.json'), `${JSON.stringify(manifest, null, 2)}\n`)
  if (failed > 0) {
    console.log(`parity cases: ${failed} case(s) do not carry their feature`)
    process.exit(1)
  }
  console.log(`parity cases: ${CASES.length} PSDs in ${outDir}`)
}

await main()
