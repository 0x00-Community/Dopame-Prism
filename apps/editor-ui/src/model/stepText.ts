import { filterArgs } from './filterArgs.ts'
import { galleryRows, isGalleryEffect } from './galleryArt.ts'
import type { FilterPreview } from './types.ts'

export function words(key: string): string {
  const s = key.replace(/_/g, ' ').replace(/([a-z])([A-Z])/g, '$1 $2').toLowerCase()
  return s.charAt(0).toUpperCase() + s.slice(1)
}

export function shown(v: unknown): string {
  if (typeof v === 'number') return String(Math.round(v * 1000) / 1000)
  if (typeof v === 'boolean') return v ? 'On' : 'Off'
  if (Array.isArray(v)) return v.join(', ')
  return String(v)
}

const LIST_LIMIT = 25

function detail(v: unknown): string | null {
  if (Array.isArray(v)) return v.length > LIST_LIMIT || v.some((x) => typeof x === 'object') ? `${v.length} values` : shown(v)
  if (typeof v === 'object' && v !== null) return null
  return shown(v)
}

export function filterDetails(f: FilterPreview): string[] {
  if (isGalleryEffect(f.kind)) return galleryRows(f.kind, f.art).map((r) => `${r.label}: ${shown(r.value)}`)
  if (f.kind === 'warp' || f.kind === 'field') return []
  return Object.entries(filterArgs(f))
    .filter(([k, v]) => k !== 'kind' && v !== undefined)
    .flatMap(([k, v]) => {
      const text = detail(v)
      return text === null ? [] : [`${words(k)}: ${text}`]
    })
}
