import * as actions from '../../actions/index.ts'
import { store, useApp, useDoc, type SelectionMode } from '../../state/store.ts'
import { Icon, type IconName } from '../widgets/widgets.tsx'

const MODES: ReadonlyArray<readonly [SelectionMode, IconName, string]> = [
  ['replace', 'selNew', 'New selection'],
  ['add', 'selAdd', 'Add to selection (Shift)'],
  ['subtract', 'selSubtract', 'Subtract from selection (Option)'],
  ['intersect', 'selIntersect', 'Intersect with selection (Shift+Option)'],
]

export function SelectionModes() {
  const mode = useApp((s) => s.select.mode)
  return (
    <span className="selection-modes">
      {MODES.map(([m, icon, title]) => (
        <span key={m} className={mode === m ? 'active' : ''} title={title} onPointerUp={() => store.set((s) => ({ select: { ...s.select, mode: m } }))}>
          <Icon name={icon} size={13} />
        </span>
      ))}
    </span>
  )
}

export function SelectSubjectButton() {
  const doc = useDoc()
  return (
    <button className="small" disabled={!doc} title="Select the main subject of the image (classic GrabCut; no model backend installed)" onClick={() => void actions.selectSubject()}>
      Select Subject
    </button>
  )
}
