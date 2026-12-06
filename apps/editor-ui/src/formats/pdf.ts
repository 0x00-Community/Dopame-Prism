import type { CompatReport } from '../model/types.ts'
import { concatBytes } from './bytes.ts'

const enc = new TextEncoder()

function pdfString(text: string): string {
  return `(${text.replace(/[\\()]/g, (c) => `\\${c}`).replace(/[^\x20-\x7e]/g, '?')})`
}

export function tiffIcc(tiff: Uint8Array): Uint8Array | null {
  if (tiff.length < 8 || tiff[0] !== 0x49 || tiff[1] !== 0x49) return null
  const u16 = (o: number) => tiff[o]! | (tiff[o + 1]! << 8)
  const u32 = (o: number) => (tiff[o]! | (tiff[o + 1]! << 8) | (tiff[o + 2]! << 16) | (tiff[o + 3]! << 24)) >>> 0
  const ifd = u32(4)
  if (ifd + 2 > tiff.length) return null
  const count = u16(ifd)
  for (let k = 0; k < count; k++) {
    const e = ifd + 2 + k * 12
    if (e + 12 > tiff.length) return null
    if (u16(e) === 34675) {
      const n = u32(e + 4)
      const at = u32(e + 8)
      return at + n <= tiff.length ? tiff.slice(at, at + n) : null
    }
  }
  return null
}

export function jpegPdf(jpeg: Uint8Array, width: number, height: number, title: string, icc: Uint8Array | null = null): Uint8Array {
  const parts: Uint8Array[] = []
  const offsets: number[] = []
  let size = 0
  const push = (chunk: Uint8Array | string) => {
    const bytes = typeof chunk === 'string' ? enc.encode(chunk) : chunk
    parts.push(bytes)
    size += bytes.length
  }
  const object = (id: number, body: string, stream?: Uint8Array) => {
    offsets[id] = size
    push(`${id} 0 obj\n${body}\n`)
    if (stream) {
      push('stream\n')
      push(stream)
      push('\nendstream\n')
    }
    push('endobj\n')
  }
  push('%PDF-1.4\n%\xe2\xe3\xcf\xd3\n')
  const content = enc.encode(`q ${width} 0 0 ${height} 0 0 cm /Im0 Do Q`)
  object(1, '<< /Type /Catalog /Pages 2 0 R >>')
  object(2, '<< /Type /Pages /Kids [3 0 R] /Count 1 >>')
  object(3, `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${width} ${height}] /Resources << /XObject << /Im0 4 0 R >> >> /Contents 5 0 R >>`)
  const space = icc ? '[/ICCBased 7 0 R]' : '/DeviceRGB'
  object(4, `<< /Type /XObject /Subtype /Image /Width ${width} /Height ${height} /ColorSpace ${space} /BitsPerComponent 8 /Filter /DCTDecode /Length ${jpeg.length} >>`, jpeg)
  object(5, `<< /Length ${content.length} >>`, content)
  object(6, `<< /Title ${pdfString(title)} /Producer (Dopame) >>`)
  if (icc) object(7, `<< /N 3 /Alternate /DeviceRGB /Length ${icc.length} >>`, icc)
  const count = icc ? 8 : 7
  const xref = size
  push(`xref\n0 ${count}\n0000000000 65535 f \n${offsets.slice(1).map((o) => `${String(o).padStart(10, '0')} 00000 n \n`).join('')}`)
  push(`trailer\n<< /Size ${count} /Root 1 0 R /Info 6 0 R >>\nstartxref\n${xref}\n%%EOF\n`)
  return concatBytes(parts)
}

export function pdfReport(depth: 8 | 16): CompatReport | null {
  if (depth !== 16) return null
  return { preserved: [], degraded: ['16 bits per channel saved as 8 (the PDF embeds the image as JPEG)'], lost: [] }
}
