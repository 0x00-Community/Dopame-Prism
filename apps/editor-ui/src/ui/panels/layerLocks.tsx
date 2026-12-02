import type { ReactNode } from 'react'
import * as actions from '../../actions/index.ts'
import { useDoc } from '../../state/store.ts'
import { effectiveLocks, NO_LOCKS } from '../../model/layerTree.ts'
import type { LayerNode, LockName } from '../../model/types.ts'
import { Icon } from '../widgets/widgets.tsx'

const LOCK_BUTTONS: readonly { name: LockName; title: string; icon: ReactNode }[] = [
  { name: 'transparent', title: 'Lock transparent pixels', icon: <span className="lock-checker" /> },
  { name: 'pixels', title: 'Lock image pixels', icon: <Icon name="brush" size={13} /> },
  { name: 'position', title: 'Lock position', icon: <Icon name="move" size={13} /> },
  { name: 'all', title: 'Lock all', icon: <Icon name="lock" size={13} /> },
]

export function LockButtons() {
  const doc = useDoc()
  const layer = doc?.activeLayer
  const own = layer?.locks ?? NO_LOCKS
  const effective = doc && layer ? effectiveLocks(doc.layers, layer.id) : NO_LOCKS
  return (
    <span className="lock-icons">
      {LOCK_BUTTONS.slice(0, 3).map((b) => (
        <LockButton key={b.name} button={b} own={own[b.name]} effective={effective[b.name]} layer={layer} />
      ))}
      <span className="lock-btn disabled" role="button" aria-label="Prevent auto-nesting in artboards" aria-disabled="true" title="Prevent auto-nesting in artboards (not available yet)">
        <Icon name="crop" size={13} />
      </span>
      <LockButton button={LOCK_BUTTONS[3]!} own={own.all} effective={effective.all} layer={layer} />
    </span>
  )
}

function LockButton({ button, own, effective, layer }: { button: (typeof LOCK_BUTTONS)[number]; own: boolean; effective: boolean; layer: LayerNode | undefined }) {
  const state = own ? 'on' : effective ? 'on inherited' : ''
  return (
    <span
      className={['lock-btn', state, layer ? '' : 'disabled'].join(' ')}
      role="button"
      aria-label={button.title}
      aria-pressed={own}
      aria-disabled={!layer || undefined}
      title={button.title}
      data-lock={button.name}
      onPointerDown={(e) => {
        e.preventDefault()
        if (layer) actions.toggleLock(layer.id, button.name)
      }}
    >
      {button.icon}
    </span>
  )
}

export function LockBadge({ node }: { node: LayerNode }) {
  const l = node.locks
  if (!l || !(l.all || l.transparent || l.pixels || l.position)) return null
  return (
    <span className={l.all ? 'layer-lock' : 'layer-lock partial'} title={l.all ? 'Locked' : 'Partially locked'}>
      <Icon name="lock" size={12} />
    </span>
  )
}
