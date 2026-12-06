import type { LayeredFormat } from '../../model/saveTarget.ts'
import type { Precheck, SameFile, SaveChoice } from '../../model/saveFlow.ts'
import { store } from '../../state/store.ts'

export function answerSavePrecheck(choice: SaveChoice): void {
  const prompt = store.state.savePrecheck
  store.set({ dialog: null, savePrecheck: null })
  prompt?.resolve(choice)
}

export function askSavePrecheck(file: string, format: LayeredFormat, replaces: SameFile, precheck: Precheck): Promise<SaveChoice> {
  answerSavePrecheck('cancel')
  return new Promise((resolve) => {
    store.set({ dialog: 'savePrecheck', savePrecheck: { file, format, replaces, precheck, resolve }, status: '' })
  })
}

export async function sameFile(a: FileSystemFileHandle | null, b: FileSystemFileHandle | null): Promise<SameFile> {
  if (!a || !b) return 'no'
  if (a === b) return 'yes'
  const same = await a.isSameEntry(b).catch(() => false)
  return same ? 'yes' : a.name === b.name ? 'maybe' : 'no'
}
