import type { FontFace, FontFamily } from './types.ts'

export const CLASSIC_STYLES: readonly string[] = ['Regular', 'Bold', 'Italic', 'Bold Italic']

export const FALLBACK_FAMILIES: readonly string[] = ['Helvetica', 'Arial', 'Times New Roman', 'Georgia', 'Courier New', 'Menlo', 'PingFang SC', 'Hiragino Sans GB', 'Songti SC']

const WEIGHT_WORDS: readonly (readonly [RegExp, number])[] = [
  [/thin|hairline/, 100],
  [/(ultra|extra)light/, 200],
  [/light/, 300],
  [/(semi|demi)bold|demi/, 600],
  [/(ultra|extra)bold|heavy/, 800],
  [/black|fat/, 900],
  [/bold/, 700],
  [/medium/, 500],
]

export function styleTraits(style: string): { readonly weight: number; readonly italic: boolean } {
  const s = style.toLowerCase()
  const squeezed = s.replace(/[\s_-]+/g, '')
  const italic = /italic|oblique/.test(s)
  const w = /(?:^|\s)w(\d)(?:\s|$)/.exec(s)
  if (w) return { weight: Math.max(1, Number(w[1])) * 100, italic }
  const hit = WEIGHT_WORDS.find(([re]) => re.test(squeezed))
  return { weight: hit ? hit[1] : 400, italic }
}

export function classicFace(style: string): FontFace {
  const t = styleTraits(style)
  return { style, postscript: '', weight: t.weight, stretch: 100, italic: t.italic }
}

export function fallbackFamilies(): readonly FontFamily[] {
  return FALLBACK_FAMILIES.map((family) => ({ family, styles: CLASSIC_STYLES.map(classicFace) }))
}

export function findFamily(families: readonly FontFamily[], name: string): FontFamily | undefined {
  const want = name.toLowerCase()
  return families.find((f) => f.family.toLowerCase() === want)
}

export function stylesOf(families: readonly FontFamily[], family: string): readonly FontFace[] {
  const found = findFamily(families, family)
  return found && found.styles.length > 0 ? found.styles : CLASSIC_STYLES.map(classicFace)
}

export function pickStyle(faces: readonly FontFace[], current: string): string {
  const want = current.toLowerCase()
  const same = faces.find((f) => f.style.toLowerCase() === want)
  if (same) return same.style
  if (faces.length === 0) return current
  const target = styleTraits(current)
  let best = faces[0]!
  let bestCost = Infinity
  for (const f of faces) {
    const cost = Math.abs(f.weight - target.weight) / 100 + (f.italic !== target.italic ? 10 : 0) + (f.stretch !== 100 ? 5 : 0)
    if (cost < bestCost) {
      best = f
      bestCost = cost
    }
  }
  return best.style
}

function rank(name: string, q: string): number {
  const n = name.toLowerCase()
  if (n.startsWith(q)) return 0
  if (n.split(/[\s-]+/).some((w) => w.startsWith(q))) return 1
  if (n.includes(q)) return 2
  if (n.replace(/[\s-]+/g, '').includes(q.replace(/[\s-]+/g, ''))) return 3
  return -1
}

export function searchFamilies(families: readonly FontFamily[], query: string): readonly FontFamily[] {
  const q = query.trim().toLowerCase()
  if (!q) return families
  const hits: { readonly f: FontFamily; readonly r: number; readonly i: number }[] = []
  families.forEach((f, i) => {
    const r = rank(f.family, q)
    if (r >= 0) hits.push({ f, r, i })
  })
  hits.sort((a, b) => a.r - b.r || a.i - b.i)
  return hits.map((h) => h.f)
}

export interface CssFont {
  readonly fontFamily: string
  readonly fontWeight: number
  readonly fontStyle: 'normal' | 'italic'
  readonly fontStretch: string
}

export function cssFont(family: string, style: string, face?: FontFace): CssFont {
  const t = face ?? styleTraits(style)
  const stretch = face ? face.stretch : 100
  return { fontFamily: JSON.stringify(family), fontWeight: t.weight, fontStyle: t.italic ? 'italic' : 'normal', fontStretch: `${stretch}%` }
}

export type FontMenuAction =
  | { readonly kind: 'move'; readonly to: number }
  | { readonly kind: 'choose'; readonly at: number }
  | { readonly kind: 'close' }
  | { readonly kind: 'none' }

export function fontMenuKey(key: string, count: number, at: number | null, page = 10): FontMenuAction {
  if (key === 'Escape') return { kind: 'close' }
  if (count === 0) return { kind: 'none' }
  const last = count - 1
  const clamp = (v: number) => Math.max(0, Math.min(last, v))
  if (key === 'ArrowDown') return { kind: 'move', to: at === null ? 0 : clamp(at + 1) }
  if (key === 'ArrowUp') return { kind: 'move', to: at === null ? last : clamp(at - 1) }
  if (key === 'PageDown') return { kind: 'move', to: clamp((at ?? -1) + page) }
  if (key === 'PageUp') return { kind: 'move', to: clamp((at ?? count) - page) }
  if (key === 'Enter') return at === null ? { kind: 'none' } : { kind: 'choose', at: clamp(at) }
  return { kind: 'none' }
}

export function visibleRows(scrollTop: number, viewHeight: number, rowHeight: number, count: number, overscan = 6): { readonly start: number; readonly end: number } {
  const start = Math.max(0, Math.floor(scrollTop / rowHeight) - overscan)
  const end = Math.min(count, Math.ceil((scrollTop + viewHeight) / rowHeight) + overscan)
  return { start, end: Math.max(start, end) }
}
