import { intersect } from '../../model/rect.ts'
import { store } from '../../state/store.ts'
import { recordStep } from '../../state/presets/macroStore.ts'
import { op } from '../../model/ops.ts'
import { lockBlocks, guarded, channelArg } from '../core/internal.ts'
import { notify } from '../../state/notify.ts'
import type { DocumentSession } from '../../session/session.ts'

export function fillWith(contents: 'fg' | 'bg' | 'black' | 'gray' | 'white' | 'pattern' | 'content', opacity: number, patternId?: string, doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  if (lockBlocks(doc, ['pixels'], 'complete the Fill command')) return
  if (contents === 'content') {
    if (!doc.selection) {
      notify('refusal', 'Content-Aware fill needs a selection around what to replace.')
      return
    }
    if (doc.maskTarget || doc.channelTarget) {
      notify('refusal', 'Content-Aware fills work on layer pixels only.')
      return
    }
    recordStep('Fill', { kind: 'fill', contents, opacity })
    const seed = Math.floor(Math.random() * 0x7fffffff)
    store.set({ status: 'Content-Aware Fill…' })
    void guarded(async () => {
      await doc.commit('Content-Aware Fill', [op('fill.content_aware', doc.activeLayerId, { seed })])
      store.set({ status: '' })
    })
    return
  }
  if (contents === 'pattern') {
    const p = store.state.patterns.find((q) => q.id === patternId) ?? store.state.patterns[0]
    if (!p) return
    if (doc.maskTarget || doc.channelTarget) {
      notify('refusal', 'Pattern fills work on layer pixels only.')
      return
    }
    recordStep('Fill', { kind: 'fill', contents, opacity, patternId: p.id })
    void guarded(() => doc.commit('Fill', [op('fill.pattern', doc.activeLayerId, { w: p.w, h: p.h, opacity, binary_index: 0 })], { bin: p.rgba }))
    return
  }
  const colors = { fg: store.state.fg, bg: store.state.bg, black: [0, 0, 0], gray: [128, 128, 128], white: [255, 255, 255] } as const
  const c = colors[contents]
  const alpha = Math.round(Math.min(1, Math.max(0, opacity)) * 255)
  if (alpha === 0) return
  recordStep('Fill', { kind: 'fill', contents, opacity })
  void guarded(() => doc.commit('Fill', [op('fill.apply', doc.activeLayerId, { color: [c[0], c[1], c[2], alpha], ...channelArg(doc) })]))
}

export async function definePattern(): Promise<void> {
  const doc = store.doc
  if (!doc) return
  const sel = doc.selection
  const rect = sel ? intersect(sel, { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height }) : { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height }
  if (rect.w <= 0 || rect.h <= 0 || rect.w > 4096 || rect.h > 4096) {
    notify('refusal', 'Could not define the pattern: use a rectangular selection up to 4096 pixels on a side.')
    return
  }
  const rgba = await doc.readComposite(rect, 0)
  const n = store.state.patterns.length + 1
  const pattern = { id: `pattern-${Date.now()}`, name: `Pattern ${n}`, w: rect.w, h: rect.h, rgba }
  store.set((s) => ({ patterns: [...s.patterns, pattern], status: `Defined "${pattern.name}" (${rect.w} × ${rect.h} px).` }))
}

export function fillSelection(which: 'fg' | 'bg' = 'fg'): void {
  const doc = store.doc
  if (!doc) return
  const color = which === 'fg' ? store.state.fg : store.state.bg
  if (lockBlocks(doc, ['pixels'], 'complete the Fill command')) return
  void guarded(() => doc.commit('Fill', [op('fill.apply', doc.activeLayerId, { color: [...color, 255], ...channelArg(doc) })]))
}
