import { store } from '../core/store.ts'
import type { Rgb } from '../core/types.ts'

export function openColorPicker(title: string, color: Rgb, pick: (c: Rgb) => void, live = false): void {
  store.set({
    picker: { title, color: [color[0], color[1], color[2]], pick, live },
  })
}
