import { EFFECTS, SKETCH_COLORED, type Effect } from './filterGallery.ts'
import type { FilterPreview, GalleryValues, Rgb } from './types.ts'

type EffectDef = (typeof EFFECTS)[number]

const BY_ID: ReadonlyMap<string, EffectDef> = new Map(EFFECTS.map((e) => [e.id, e]))
const BLACK: Rgb = [0, 0, 0]
const WHITE: Rgb = [255, 255, 255]

export function isGalleryEffect(kind: unknown): kind is Effect {
  return typeof kind === 'string' && BY_ID.has(kind)
}

function plain(v: unknown): v is Record<string, unknown> {
  return typeof v === 'object' && v !== null && !Array.isArray(v)
}

export function galleryValues(effect: Effect, art: unknown): GalleryValues {
  const def = BY_ID.get(effect)!
  const out: Record<string, number> = {}
  def.rows.forEach((row, i) => {
    const raw = Array.isArray(art) ? (art as unknown[])[i] : plain(art) ? art[row.key] : undefined
    out[row.key] = typeof raw === 'number' && Number.isFinite(raw) ? raw : def.defaults[row.key]!
  })
  return out
}

export function galleryRows(effect: Effect, art: unknown): Array<{ readonly label: string; readonly value: number | string }> {
  const values = galleryValues(effect, art)
  return BY_ID.get(effect)!.rows.map((row) => {
    const value = values[row.key]!
    return { label: row.label, value: row.options?.[value] ?? value }
  })
}

function galleryColors(effect: Effect, f: FilterPreview): Record<string, Rgb> {
  if (SKETCH_COLORED.includes(effect)) return { foreground: f.foreground ?? BLACK, background: f.background ?? WHITE }
  if (effect === 'diffuse_glow' || effect === 'colored_pencil') return { background: f.background ?? WHITE }
  if (effect === 'stained_glass') return { foreground: f.foreground ?? BLACK }
  if (effect === 'neon_glow' && f.foreground) return { color: f.foreground }
  return {}
}

export function galleryArgs(effect: Effect, f: FilterPreview): Readonly<Record<string, string | number | Rgb>> {
  return { kind: effect, ...galleryValues(effect, f.art), ...galleryColors(effect, f) }
}

export function migrateGalleryFilter(filter: FilterPreview): FilterPreview {
  if (!isGalleryEffect(filter.kind) || !Array.isArray(filter.art)) return filter
  return { ...filter, art: galleryValues(filter.kind, filter.art) }
}

function migrateLayer(layer: unknown): unknown {
  if (!plain(layer) || !isGalleryEffect(layer.effect) || !Array.isArray(layer.art)) return layer
  return { ...layer, art: galleryValues(layer.effect, layer.art) }
}

function migrateSlot(slot: unknown): unknown {
  if (Array.isArray(slot)) return slot.map(migrateLayer)
  if (!plain(slot)) return slot
  const entries = Object.entries(slot)
  if (entries.length === 0 || !entries.every(([k]) => isGalleryEffect(k))) return slot
  return Object.fromEntries(entries.map(([k, v]) => [k, Array.isArray(v) ? galleryValues(k as Effect, v) : v]))
}

export function migrateGallerySlots(slots: readonly unknown[]): unknown[] {
  return slots.map(migrateSlot)
}

export interface GalleryLayer {
  readonly effect: Effect
  readonly art: GalleryValues
  readonly visible: boolean
}

export function galleryLayers(raw: unknown): GalleryLayer[] {
  if (!Array.isArray(raw)) return []
  return raw.flatMap((layer: unknown) =>
    plain(layer) && isGalleryEffect(layer.effect)
      ? [{ effect: layer.effect, art: galleryValues(layer.effect, layer.art), visible: layer.visible !== false }]
      : [],
  )
}
