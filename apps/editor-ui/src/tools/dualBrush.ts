export const DUAL_MODES = [
  { id: 'multiply', label: 'Multiply' },
  { id: 'darken', label: 'Darken' },
  { id: 'overlay', label: 'Overlay' },
  { id: 'color_dodge', label: 'Color Dodge' },
  { id: 'color_burn', label: 'Color Burn' },
  { id: 'linear_burn', label: 'Linear Burn' },
] as const

export type DualModeId = (typeof DUAL_MODES)[number]['id']

export function dualModeIndex(id: DualModeId): number {
  const index = DUAL_MODES.findIndex((m) => m.id === id)
  return index < 0 ? 0 : index
}
