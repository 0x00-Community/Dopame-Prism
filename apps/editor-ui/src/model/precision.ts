import type { PrecisionNote } from './types.ts'

export function precisionSummary(notes: readonly PrecisionNote[] | undefined): string | null {
  if (!notes || notes.length === 0) return null
  const losses = [...new Set(notes.map((n) => n.loss))]
  return `8-bit precision in a 16-bit document: ${losses.join('; ')}`
}
