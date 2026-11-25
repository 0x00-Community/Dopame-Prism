const memory = new Map<string, unknown[]>()

export function stickySlots(dialog: string): unknown[] {
  return [...(memory.get(dialog) ?? [])]
}

export function loadSticky(dialog: string, slots: readonly unknown[]): void {
  memory.set(dialog, [...slots])
}

export function liveSlots(dialog: string): unknown[] {
  const slots = memory.get(dialog) ?? []
  memory.set(dialog, slots)
  return slots
}
