import { afterCopy, afterWrite, answer, firstStep, precheck, type Precheck, type SaveChoice, type SaveHistory, type TargetFacts, type WriteKind } from '../../model/saveFlow.ts'
import type { CompatReport } from '../../model/types.ts'

export interface EncodedAsset {
  readonly size: number
  readonly sha256: string
  readonly export_report?: CompatReport
}

export interface SaveFlowInput<H> {
  readonly target: H
  readonly kind: WriteKind
  readonly history: SaveHistory
}

export interface SaveQuestion<H> {
  readonly target: H
  readonly kind: WriteKind
  readonly replaces: boolean
  readonly precheck: Precheck
}

export interface SaveFlowPorts<H, A extends EncodedAsset> {
  readonly encode: () => Promise<A>
  readonly identify: (target: H) => Promise<TargetFacts>
  readonly ask: (question: SaveQuestion<H>) => Promise<SaveChoice>
  readonly pickCopy: (from: H) => Promise<H | null>
  readonly write: (handle: H, asset: A) => Promise<void>
  readonly release: (asset: A) => void
}

export type SaveOutcome<H, A> =
  | { readonly kind: 'saved'; readonly handle: H; readonly asset: A; readonly history: SaveHistory; readonly facts: TargetFacts; readonly asked: boolean }
  | { readonly kind: 'copied'; readonly handle: H; readonly asset: A; readonly history: SaveHistory; readonly facts: TargetFacts; readonly asked: boolean }
  | { readonly kind: 'cancelled'; readonly asset: A }

export async function runSave<H, A extends EncodedAsset>(input: SaveFlowInput<H>, ports: SaveFlowPorts<H, A>): Promise<SaveOutcome<H, A>> {
  const asset = await ports.encode()
  try {
    let target = input.target
    let kind = input.kind
    let asked = false
    for (;;) {
      const facts = await ports.identify(target)
      const checked = precheck({ report: asset.export_report, overwritesOriginal: facts.original, sameTargetAsLastSave: facts.lastSave, history: input.history })
      const first = firstStep(checked, kind, facts.own, asked)
      const step = first.kind === 'ask' ? answer(await ports.ask({ target, kind, replaces: facts.own, precheck: first.precheck })) : first
      asked = asked || first.kind === 'ask'
      if (step.kind === 'write') {
        await ports.write(target, asset)
        if (kind === 'save') return { kind: 'saved', handle: target, asset, history: afterWrite(input.history, asset.export_report, facts.original), facts, asked }
        return { kind: 'copied', handle: target, asset, history: afterCopy(input.history, facts.original), facts, asked }
      }
      if (step.kind !== 'pickCopy') return { kind: 'cancelled', asset }
      const next = await ports.pickCopy(target)
      if (!next) return { kind: 'cancelled', asset }
      target = next
      kind = 'copy'
    }
  } finally {
    ports.release(asset)
  }
}
