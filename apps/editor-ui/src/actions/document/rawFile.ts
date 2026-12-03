import type { RawLayout } from '../../model/rawLayout.ts'
import { store } from '../../state/store.ts'

export function askRawLayout(file: string, size: number): Promise<RawLayout | null> {
  return new Promise((resolve) => store.set({ dialog: 'rawOptions', rawOptions: { file, size, resolve } }))
}
