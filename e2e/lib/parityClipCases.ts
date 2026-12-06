import type { Doc, Node, Snapshot } from './parityDoc.ts'

export interface Case {
  readonly name: string
  readonly width: number
  readonly height: number
  readonly build: (d: Doc) => Promise<void>
  readonly expect: (s: Snapshot) => string[]
}

export const count = (s: Snapshot, pred: (n: Node) => boolean): number => s.nodes.filter(pred).length

export async function backdrop(d: Doc): Promise<void> {
  const { width: w, height: h } = d.snap
  await d.gradient(d.bg, 0, 0, w, h, [20, 40, 90, 255], [250, 210, 120, 255])
  await d.op('filter.apply', d.bg, { kind: 'add_noise', amount: 0.1, seed: 3 })
}

export function drawnCurve(shift: number): number[] {
  return Array.from({ length: 256 }, (_, i) => Math.round(40 + 0.6 * i + 4 * Math.sin(i / 10 + shift)))
}

export const CLIP_CASES: readonly Case[] = [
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
    name: 'clipped-groups',
    width: 1024,
    height: 768,
    build: async (d) => {
      await backdrop(d)
      const base = await d.layer('base')
      await d.op('selection.set', null, { mode: 'replace', shape: { kind: 'ellipse', x: 60, y: 80, w: 420, h: 600 }, antialias: true, feather: 0 })
      await d.op('fill.apply', base, { color: [40, 160, 90, 200] })
      await d.op('selection.clear', null, {})
      const inner = await d.layer('in clipped group')
      await d.gradient(inner, 0, 0, 512, 768, [255, 60, 0, 255], [0, 80, 255, 90])
      const group = await d.added('layer.group', inner, { name: 'clipped group' })
      await d.commit([
        { op: 'layer.clip.set', target_id: group, args: { clipped: true } },
        { op: 'layer.opacity.set', target_id: group, args: { opacity: 0.8 } },
      ])
      const dodge = await d.layer('linear dodge in pass-through base')
      await d.op('selection.set', null, { mode: 'replace', shape: { kind: 'ellipse', x: 540, y: 100, w: 420, h: 560 }, antialias: true, feather: 0 })
      await d.op('fill.apply', dodge, { color: [90, 40, 20, 230] })
      await d.op('selection.clear', null, {})
      await d.op('layer.blend.set', dodge, { mode: 'linear-dodge' })
      const pass = await d.added('layer.group', dodge, { name: 'pass-through base' })
      const multiply = await d.added('layer.create', null, { name: 'multiply in pass-through base', index: d.snap.nodes.findIndex((n) => n.id === pass) })
      await d.rect(multiply, 600, 300, 300, 200, [200, 120, 250, 255])
      await d.commit([
        { op: 'layer.blend.set', target_id: multiply, args: { mode: 'multiply' } },
        { op: 'layer.opacity.set', target_id: pass, args: { opacity: 0.9 } },
      ])
      await d.ellipseMask(pass, 520, 60, 520, 660, 40)
      const clipped = await d.layer('clipped over pass-through')
      await d.gradient(clipped, 512, 0, 1024, 768, [0, 220, 255, 255], [255, 255, 0, 120])
      await d.commit([
        { op: 'layer.opacity.set', target_id: clipped, args: { opacity: 0.7 } },
        { op: 'layer.blend.set', target_id: clipped, args: { mode: 'overlay' } },
        { op: 'layer.clip.set', target_id: clipped, args: { clipped: true } },
      ])
    },
    expect: (s) => {
      const groups = count(s, (n) => n.kind === 'group' && n.clipped === true)
      const pass = count(s, (n) => n.kind === 'group' && n.blend_mode === 'pass-through' && n.clipped !== true)
      return [...(groups === 1 ? [] : [`expected 1 clipped group, found ${groups}`]), ...(pass === 1 ? [] : [`expected 1 pass-through base, found ${pass}`])]
    },
  },
  {
    name: 'clip-to-adjustment',
    width: 1024,
    height: 768,
    build: async (d) => {
      await backdrop(d)
      const base = await d.added('adjustment.create', null, { kind: 'hue_saturation', hue: 90, saturation: 30, lightness: 0, name: 'base hue' })
      await d.op('fill.apply', base, { color: [0, 0, 0, 255], rect: { x: 0, y: 0, w: 300, h: 768 }, channel: 'mask' })
      await d.op('fill.apply', base, { color: [128, 128, 128, 255], rect: { x: 300, y: 0, w: 200, h: 768 }, channel: 'mask' })
      await d.commit([{ op: 'layer.opacity.set', target_id: base, args: { opacity: 0.8 } }])
      const curve = await d.added('adjustment.create', null, { kind: 'curves', lut: drawnCurve(1), name: 'clipped curve' })
      const paint = await d.layer('clipped paint')
      await d.gradient(paint, 0, 0, 1024, 768, [255, 60, 0, 200], [0, 80, 255, 40])
      const clip = (id: string) => ({ op: 'layer.clip.set', target_id: id, args: { clipped: true } })
      await d.commit([clip(curve), clip(paint), { op: 'layer.blend.set', target_id: paint, args: { mode: 'multiply' } }])
      const second = await d.added('adjustment.create', null, { kind: 'invert', name: 'base invert' })
      await d.commit([{ op: 'layer.blend.set', target_id: second, args: { mode: 'luminosity' } }, { op: 'layer.opacity.set', target_id: second, args: { opacity: 0.6 } }])
      await d.op('fill.apply', second, { color: [0, 0, 0, 255], rect: { x: 0, y: 500, w: 1024, h: 268 }, channel: 'mask' })
      const poster = await d.added('adjustment.create', null, { kind: 'posterize', levels: 4, name: 'clipped posterize' })
      await d.commit([clip(poster)])
    },
    expect: (s) => (count(s, (n) => n.clipped === true) === 3 ? [] : [`expected 3 clipped layers, found ${count(s, (n) => n.clipped === true)}`]),
  },
]
