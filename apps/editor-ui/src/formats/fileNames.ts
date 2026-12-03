import type { ExportFormat } from '../model/types.ts'

export const EXTENSION: Readonly<Record<ExportFormat | 'svg' | 'pdf', string>> = {
  png: 'png',
  jpeg: 'jpg',
  gif: 'gif',
  tiff: 'tif',
  bmp: 'bmp',
  psd: 'psd',
  psb: 'psb',
  tga: 'tga',
  pbm: 'pbm',
  pgm: 'pgm',
  ppm: 'ppm',
  pam: 'pam',
  raw: 'raw',
  svg: 'svg',
  pdf: 'pdf',
}

const UNSAFE = /[\\/:*?"<>|\u0000-\u001f]+/g

export function stem(name: string): string {
  const dot = name.lastIndexOf('.')
  return dot > 0 ? name.slice(0, dot) : name
}

export function stripImageExtension(name: string): string {
  return name.replace(/\.(png|jpe?g|gif|bmp|tiff?|psd|psb|tga|p[bgpna]m|raw)$/i, '')
}

export type NetpbmFormat = 'pbm' | 'pgm' | 'ppm' | 'pam'

export function netpbmFormat(colorMode: string | undefined, anyMap: boolean): NetpbmFormat {
  if (anyMap) return 'pam'
  if (colorMode === 'bitmap') return 'pbm'
  return colorMode === 'gray' ? 'pgm' : 'ppm'
}

export function fileSafe(name: string, fallback: string): string {
  return name.replace(UNSAFE, '_').trim() || fallback
}

export function safeStem(name: string, fallback = 'Untitled'): string {
  return fileSafe(stem(name), fallback)
}

export function uniqueNamer(): (name: string) => string {
  const used = new Map<string, number>()
  return (name) => {
    const key = name.toLowerCase()
    const n = (used.get(key) ?? 0) + 1
    used.set(key, n)
    return n === 1 ? name : `${name}-${n}`
  }
}
