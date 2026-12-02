import { useLayoutEffect } from 'react'
import * as actions from '../../../actions/index.ts'
import { store, useApp, useDoc } from '../../../state/store.ts'
import type { ToolOptionsProps } from './common.tsx'

const PATH_HINTS: Readonly<Record<string, string>> = {
  pen: 'Click to add corners, drag for curves; click the first point to close',
  freeformPen: 'Drag to draw a path',
  curvaturePen: 'Click to add smooth points, double-click for a corner, drag a point to move it; click the first point to close',
  addAnchor: 'Click a segment to add an anchor',
  deleteAnchor: 'Click an anchor to delete it',
  convertPoint: 'Click an anchor to toggle smooth / corner',
  pathSelect: 'Click a path to select it, drag to move',
  directSelect: 'Drag anchors or handles; Delete removes the anchor',
}

export function PathOptions({ tool, onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const activePath = useApp((s) => s.activePath)
  const doc = useDoc()
  return (
    <>
      <span className="muted">Make:</span>
      <button className="small" disabled={!activePath} onClick={() => actions.selectionFromPath()}>
        Selection…
      </button>
      <button className="small" disabled={!activePath} onClick={() => actions.fillPath()}>
        Fill Path
      </button>
      <button className="small" disabled={!activePath} title="⌥-click: Stroke Path options" onClick={(e) => (e.altKey ? store.set({ dialog: 'strokePath' }) : actions.strokePath())}>
        Stroke Path
      </button>
      <span className="options-divider" />
      <button className="small" disabled={!doc?.selection} onClick={() => actions.pathFromSelection()}>
        Path from Selection
      </button>
      <button className="small" disabled={!activePath} onClick={() => actions.deletePath()}>
        Delete Path
      </button>
      <span className="options-note muted">{PATH_HINTS[tool] ?? ''}</span>
    </>
  )
}
