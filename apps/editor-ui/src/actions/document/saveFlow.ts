import { afterWrite, answer, firstStep, precheck, type Precheck, type SameFile, type SaveChoice, type SaveHistory } from '../../model/saveFlow.ts'
import type { CompatReport } from '../../model/types.ts'

export interface EncodedAsset {
  readonly size: number
  readonly sha256: string
  readonly export_report?: CompatReport
}

export interface SaveFlowInput<H> {
  readonly target: H
  readonly overwritesOriginal: SameFile
  readonly sameTargetAsLastSave: boolean
  readonly history: SaveHistory
}

export interface SaveFlowPorts<H, A extends EncodedAsset> {
  readonly encode: () => Promise<A>
  readonly ask: (precheck: Precheck) => Promise<SaveChoice>
  readonly pickCopy: () => Promise<H | null>
  readonly write: (handle: H, asset: A) => Promise<void>
  readonly release: (asset: A) => void
}

export type SaveOutcome<H, A> =
  | { readonly kind: 'saved'; readonly handle: H; readonly asset: A; readonly history: SaveHistory; readonly asked: boolean }
  | { readonly kind: 'copied'; readonly handle: H; readonly asset: A }
  | { readonly kind: 'cancelled'; readonly asset: A }

export async function runSave<H, A extends EncodedAsset>(input: SaveFlowInput<H>, ports: SaveFlowPorts<H, A>): Promise<SaveOutcome<H, A>> {
  const asset = await ports.encode()
  try {
    const checked = precheck({ report: asset.export_report, overwritesOriginal: input.overwritesOriginal, sameTargetAsLastSave: input.sameTargetAsLastSave, history: input.history })
    const first = firstStep(checked)
    const step = first.kind === 'ask' ? answer(await ports.ask(first.precheck)) : first
    if (step.kind === 'write') {
      await ports.write(input.target, asset)
      return { kind: 'saved', handle: input.target, asset, history: afterWrite(input.history, asset.export_report, input.overwritesOriginal), asked: first.kind === 'ask' }
    }
    if (step.kind === 'pickCopy') {
      const copy = await ports.pickCopy()
      if (!copy) return { kind: 'cancelled', asset }
      await ports.write(copy, asset)
      return { kind: 'copied', handle: copy, asset }
    }
    return { kind: 'cancelled', asset }
  } finally {
    ports.release(asset)
  }
}
