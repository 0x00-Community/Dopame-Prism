export function concatBytes(parts: readonly (Uint8Array | undefined)[]): Uint8Array {
  const out = new Uint8Array(parts.reduce((n, p) => n + (p?.length ?? 0), 0))
  let at = 0
  for (const p of parts) {
    if (!p) continue
    out.set(p, at)
    at += p.length
  }
  return out
}
