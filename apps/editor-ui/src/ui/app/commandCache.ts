import * as actions from '../../actions/index.ts'
import { userWorkspaces } from '../../state/presets/workspaces.ts'
import { store } from '../../state/store.ts'

function commandInputs(): readonly unknown[] {
  const doc = store.doc
  const fade = actions.fadeTarget()
  return [
    store.state,
    doc,
    doc?.version,
    doc?.snapshot,
    doc?.activeLayerId,
    doc?.maskTarget,
    doc?.selectedIds,
    doc?.historyCursor,
    doc?.view.flip,
    fade?.step,
    fade?.label,
    fade?.layer,
    actions.canTransformAgain(),
    actions.clipboardFull(),
    actions.styleClipboardFull(),
    actions.generatingFor(store.state.activeDoc),
    userWorkspaces()
      .map((w) => w.name)
      .join('\n'),
  ]
}

let cached: { readonly inputs: readonly unknown[]; readonly value: unknown } | null = null

export function cachedCommands<T>(build: () => T): T {
  const inputs = commandInputs()
  if (cached && cached.inputs.length === inputs.length && cached.inputs.every((v, i) => Object.is(v, inputs[i]))) return cached.value as T
  const value = build()
  cached = { inputs, value }
  return value
}
