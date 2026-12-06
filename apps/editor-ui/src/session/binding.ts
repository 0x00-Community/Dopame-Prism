import type { DocSource } from '../model/saveTarget.ts'
import { freshSaveState, type SaveState } from '../model/saveFlow.ts'

type BoundSource = DocSource & { readonly handle: FileSystemFileHandle }

interface SmartLink {
  readonly parent: string
  readonly layer: string
}

export class DocumentBinding {
  source: BoundSource | null = null
  saving: SaveState<FileSystemFileHandle> = freshSaveState()
  smartLink: SmartLink | null = null
}
