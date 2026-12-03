import { IDENTITY_CLONE_XF, store, type CloneSlotState, type CloneXf } from './store.ts'

export type CloneMatrix = readonly [number, number, number, number, number, number]

export function isIdentityXf(xf: CloneXf): boolean {
  return xf.scaleX === 100 && xf.scaleY === 100 && xf.angle % 360 === 0
}

export function cloneMatrix(source: { readonly x: number; readonly y: number }, offset: readonly [number, number], xf: CloneXf): CloneMatrix | undefined {
  if (isIdentityXf(xf)) return undefined
  const sx = xf.scaleX / 100
  const sy = xf.scaleY / 100
  const t = (xf.angle * Math.PI) / 180
  const cos = Math.cos(t)
  const sin = Math.sin(t)
  const a = cos / sx
  const c = -sin / sx
  const b = sin / sy
  const d = cos / sy
  const dx = source.x + offset[0]
  const dy = source.y + offset[1]
  return [a, b, c, d, source.x - (a * dx + c * dy), source.y - (b * dx + d * dy)]
}

export function setCloneXf(patch: Partial<CloneXf>): void {
  store.set((s) => {
    const next = { ...s.cloneXf, ...patch }
    if (next.link && patch.scaleX !== undefined && patch.scaleY === undefined) return { cloneXf: { ...next, scaleY: Math.sign(s.cloneXf.scaleY || 1) * Math.abs(patch.scaleX) } }
    if (next.link && patch.scaleY !== undefined && patch.scaleX === undefined) return { cloneXf: { ...next, scaleX: Math.sign(s.cloneXf.scaleX || 1) * Math.abs(patch.scaleY) } }
    return { cloneXf: next }
  })
}

export function flipClone(axis: 'x' | 'y'): void {
  store.set((s) => ({ cloneXf: axis === 'x' ? { ...s.cloneXf, scaleX: -s.cloneXf.scaleX } : { ...s.cloneXf, scaleY: -s.cloneXf.scaleY } }))
}

export function resetCloneXf(): void {
  store.set((s) => ({ cloneXf: { ...IDENTITY_CLONE_XF, link: s.cloneXf.link } }))
}

export function setCloneOffset(dx: number, dy: number): void {
  store.set({ cloneOffset: [Math.round(dx), Math.round(dy)] })
}

export function selectCloneSlot(index: number): void {
  store.set((s) => {
    if (index === s.cloneSlot) return {}
    const slots = [...s.cloneSlots]
    slots[s.cloneSlot] = s.cloneSource ? { source: s.cloneSource, offset: s.cloneOffset, xf: s.cloneXf } : null
    const next: CloneSlotState | null = slots[index] ?? null
    const status = next?.source ? `Clone source ${index + 1}.` : `Clone source ${index + 1} is empty: ⌥-click to define it.`
    return {
      cloneSlots: slots,
      cloneSlot: index,
      cloneSource: next?.source ?? null,
      cloneOffset: next?.offset ?? null,
      cloneXf: next?.xf ?? IDENTITY_CLONE_XF,
      status,
      docStatus: status,
    }
  })
}

export function slotState(index: number): CloneSlotState | null {
  const s = store.state
  if (index === s.cloneSlot) return s.cloneSource ? { source: s.cloneSource, offset: s.cloneOffset, xf: s.cloneXf } : null
  return s.cloneSlots[index] ?? null
}
