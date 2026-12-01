import type { ArtboardBackground, LayerNode, Rect } from './types.ts'

export interface ArtboardPreset {
  readonly name: string
  readonly w: number
  readonly h: number
}

export const ARTBOARD_PRESETS: readonly ArtboardPreset[] = [
  { name: 'iPhone 15', w: 393, h: 852 },
  { name: 'iPhone 15 Pro Max', w: 430, h: 932 },
  { name: 'iPad Pro 11"', w: 834, h: 1194 },
  { name: 'Android 1080p', w: 360, h: 800 },
  { name: 'Web 1920 x 1080', w: 1920, h: 1080 },
  { name: 'Web 1366 x 768', w: 1366, h: 768 },
  { name: 'A4 (300 ppi)', w: 2480, h: 3508 },
  { name: 'Letter (300 ppi)', w: 2550, h: 3300 },
  { name: 'Instagram Post', w: 1080, h: 1080 },
]

export const ARTBOARD_BACKGROUNDS: readonly ArtboardBackground[] = ['white', 'black', 'transparent', 'custom']

export const ARTBOARD_GAP = 100

export type ArtboardHandle = 'n' | 'ne' | 'e' | 'se' | 's' | 'sw' | 'w' | 'nw'
export type ArtboardSide = 'top' | 'right' | 'bottom' | 'left'

export type ArtboardHit =
  | { readonly kind: 'handle'; readonly id: string; readonly handle: ArtboardHandle }
  | { readonly kind: 'add'; readonly id: string; readonly side: ArtboardSide }
  | { readonly kind: 'body'; readonly id: string }
  | { readonly kind: 'label'; readonly id: string }

export const HANDLES: readonly ArtboardHandle[] = ['nw', 'n', 'ne', 'e', 'se', 's', 'sw', 'w']
export const SIDES: readonly ArtboardSide[] = ['top', 'right', 'bottom', 'left']

export function isArtboard(n: LayerNode | undefined): n is LayerNode & { readonly artboard: NonNullable<LayerNode['artboard']> } {
  return !!n?.artboard
}

const rectCache = new WeakMap<readonly LayerNode[], readonly Rect[]>()

export function artboardRects(nodes: readonly LayerNode[]): readonly Rect[] {
  const hit = rectCache.get(nodes)
  if (hit) return hit
  const out = nodes.filter(isArtboard).map((n) => n.artboard.rect)
  rectCache.set(nodes, out)
  return out
}

export function artboardOf(nodes: readonly LayerNode[], id: string | null): (LayerNode & { readonly artboard: NonNullable<LayerNode['artboard']> }) | null {
  let n = id ? nodes.find((x) => x.id === id) : undefined
  for (let guard = 0; n && guard <= nodes.length; guard++) {
    if (isArtboard(n)) return n
    const parent: string | null = n.parent_id
    n = parent ? nodes.find((x) => x.id === parent) : undefined
  }
  return null
}

export function handlePoint(r: Rect, h: ArtboardHandle): readonly [number, number] {
  const x = h.includes('w') ? r.x : h.includes('e') ? r.x + r.w : r.x + r.w / 2
  const y = h.includes('n') ? r.y : h.includes('s') ? r.y + r.h : r.y + r.h / 2
  return [x, y]
}

export function addButtonPoint(r: Rect, side: ArtboardSide, reach: number): readonly [number, number] {
  if (side === 'top') return [r.x + r.w / 2, r.y - reach]
  if (side === 'bottom') return [r.x + r.w / 2, r.y + r.h + reach]
  if (side === 'left') return [r.x - reach, r.y + r.h / 2]
  return [r.x + r.w + reach, r.y + r.h / 2]
}

export function hitArtboard(nodes: readonly LayerNode[], selected: string | null, x: number, y: number, radius: number): ArtboardHit | null {
  const boards = nodes.filter(isArtboard)
  const sel = boards.find((b) => b.id === selected)
  if (sel) {
    const r = sel.artboard.rect
    for (const h of HANDLES) {
      const [hx, hy] = handlePoint(r, h)
      if (Math.abs(hx - x) <= radius && Math.abs(hy - y) <= radius) return { kind: 'handle', id: sel.id, handle: h }
    }
    for (const side of SIDES) {
      const [bx, by] = addButtonPoint(r, side, radius * 3)
      if (Math.hypot(bx - x, by - y) <= radius * 1.4) return { kind: 'add', id: sel.id, side }
    }
  }
  for (let i = boards.length - 1; i >= 0; i--) {
    const b = boards[i]!
    const r = b.artboard.rect
    if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return { kind: 'body', id: b.id }
    if (x >= r.x && x < r.x + r.w && y >= r.y - radius * 2.2 && y < r.y) return { kind: 'label', id: b.id }
  }
  return null
}

export function resizeArtboard(r: Rect, h: ArtboardHandle, dx: number, dy: number, square = false): Rect {
  let x0 = r.x
  let y0 = r.y
  let x1 = r.x + r.w
  let y1 = r.y + r.h
  if (h.includes('w')) x0 = Math.min(x1 - 1, x0 + dx)
  if (h.includes('e')) x1 = Math.max(x0 + 1, x1 + dx)
  if (h.includes('n')) y0 = Math.min(y1 - 1, y0 + dy)
  if (h.includes('s')) y1 = Math.max(y0 + 1, y1 + dy)
  const out = { x: Math.round(x0), y: Math.round(y0), w: Math.round(x1) - Math.round(x0), h: Math.round(y1) - Math.round(y0) }
  if (!square || h.length !== 2) return out
  const k = Math.max(out.w / r.w, out.h / r.h)
  const w = Math.max(1, Math.round(r.w * k))
  const hh = Math.max(1, Math.round(r.h * k))
  return { x: h.includes('w') ? r.x + r.w - w : r.x, y: h.includes('n') ? r.y + r.h - hh : r.y, w, h: hh }
}

export function dragRect(x0: number, y0: number, x1: number, y1: number): Rect {
  const ax = Math.round(Math.min(x0, x1))
  const ay = Math.round(Math.min(y0, y1))
  return { x: ax, y: ay, w: Math.max(1, Math.round(Math.max(x0, x1)) - ax), h: Math.max(1, Math.round(Math.max(y0, y1)) - ay) }
}

function overlaps(a: Rect, b: Rect): boolean {
  return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h
}

function step(r: Rect, past: Rect, side: ArtboardSide, gap: number): Rect {
  if (side === 'right') return { ...r, x: past.x + past.w + gap }
  if (side === 'left') return { ...r, x: past.x - r.w - gap }
  if (side === 'bottom') return { ...r, y: past.y + past.h + gap }
  return { ...r, y: past.y - r.h - gap }
}

export function besideArtboard(r: Rect, side: ArtboardSide, gap = ARTBOARD_GAP, others: readonly Rect[] = []): Rect {
  let out = step(r, r, side, gap)
  for (let guard = 0; guard <= others.length; guard++) {
    const hit = others.find((o) => overlaps(o, out))
    if (!hit) break
    out = step(out, hit, side, gap)
  }
  return out
}

export function nextArtboardRect(nodes: readonly LayerNode[], w: number, h: number): Rect {
  const boards = artboardRects(nodes)
  if (boards.length === 0) return { x: 0, y: 0, w, h }
  const right = Math.max(...boards.map((r) => r.x + r.w))
  const top = Math.min(...boards.map((r) => r.y))
  return { x: right + ARTBOARD_GAP, y: top, w, h }
}

export function pasteboardRects(
  nodes: readonly LayerNode[],
  moving?: { readonly ids: readonly string[]; readonly dx: number; readonly dy: number } | null,
  draft?: { readonly id: string | null; readonly rect: Rect } | null,
): readonly Rect[] | undefined {
  const boards = nodes.filter(isArtboard)
  if (boards.length === 0) return undefined
  if (!moving && !draft?.id) return artboardRects(nodes)
  return boards.map((b) => {
    if (draft?.id === b.id) return draft.rect
    const r = b.artboard.rect
    return moving?.ids.includes(b.id) ? { ...r, x: r.x + moving.dx, y: r.y + moving.dy } : r
  })
}

export function artboardFill(bg: ArtboardBackground, color: readonly [number, number, number]): readonly [number, number, number, number] {
  if (bg === 'white') return [255, 255, 255, 255]
  if (bg === 'black') return [0, 0, 0, 255]
  if (bg === 'transparent') return [0, 0, 0, 0]
  return [color[0], color[1], color[2], 255]
}

export function insideBoard(r: Rect, level: number, ox: number, oy: number): boolean {
  const n = 2 ** level
  const px = ox * n + Math.floor(n / 2)
  const py = oy * n + Math.floor(n / 2)
  return px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h
}
