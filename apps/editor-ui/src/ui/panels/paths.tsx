import { useEffect, useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { store, useApp, useDoc, type SelectionMode } from '../../state/store.ts'
import type { PathInfo } from '../../model/types.ts'
import { flatten, pathOwner } from '../../model/paths.ts'
import { Icon } from '../widgets/widgets.tsx'

export function PathsPage() {
  const doc = useDoc()
  const active = useApp((s) => s.activePath)
  const [editing, setEditing] = useState<string | null>(null)
  if (!doc) return <div className="empty">No document</div>
  const paths = (doc.snapshot.paths ?? []).filter((p) => !pathOwner(p) || pathOwner(p) === doc.activeLayerId)
  const chosen = paths.find((p) => p.id === active) ?? null
  const mode = (e: { shiftKey: boolean; altKey: boolean }): SelectionMode => (e.shiftKey && e.altKey ? 'intersect' : e.shiftKey ? 'add' : e.altKey ? 'subtract' : 'replace')
  return (
    <>
      <div className="channels-list">
        {paths.length === 0 ? <div className="empty">Draw with the Pen tool (P) to make a Work Path.</div> : null}
        {paths.map((p) => (
          <div
            key={p.id}
            data-path={p.id}
            className={['channel-row', p.id === active ? 'active' : ''].join(' ')}
            onPointerDown={(e) => {
              if (e.metaKey) {
                actions.selectionFromPath(p.id, mode(e))
                return
              }
              actions.selectPath(p.id)
            }}
            onDoubleClick={() => !pathOwner(p) && setEditing(p.id)}
          >
            <span className="channel-thumb">
              <PathThumb path={p} width={doc.snapshot.width} height={doc.snapshot.height} />
            </span>
            {editing === p.id ? (
              <input
                className="layer-name-input"
                defaultValue={p.name}
                autoFocus
                onKeyDown={(e) => {
                  if (e.key === 'Enter') {
                    actions.renamePath(p.id, (e.target as HTMLInputElement).value.trim())
                    setEditing(null)
                  }
                  if (e.key === 'Escape') setEditing(null)
                  e.stopPropagation()
                }}
                onBlur={(e) => {
                  actions.renamePath(p.id, e.target.value.trim())
                  setEditing(null)
                }}
              />
            ) : (
              <span className={p.name === 'Work Path' || pathOwner(p) ? 'channel-name work-path' : 'channel-name'}>{p.name}</span>
            )}
          </div>
        ))}
      </div>
      <footer className="channels-footer">
        <span className={chosen ? '' : 'disabled'} title="Fill path with foreground color" onClick={() => chosen && actions.fillPath(chosen.id)}>
          <span className="path-fill-icon" />
        </span>
        <span className={chosen ? '' : 'disabled'} title="Stroke path with brush (⌥-click for options)" onClick={(e) => chosen && (e.altKey ? store.set({ activePath: chosen.id, dialog: 'strokePath' }) : actions.strokePath(chosen.id))}>
          <span className="path-stroke-icon" />
        </span>
        <span className={chosen ? '' : 'disabled'} title="Load path as a selection" onClick={(e) => chosen && actions.selectionFromPath(chosen.id, mode(e))}>
          <span className="load-channel-icon" />
        </span>
        <span className={doc.selection ? '' : 'disabled'} title="Make work path from selection" onClick={() => doc.selection && actions.pathFromSelection()}>
          <Icon name="pen" size={14} />
        </span>
        <span className="disabled" title="Create new path (not available yet)">
          <Icon name="plus" size={15} />
        </span>
        <span className={chosen && !chosen.type_path ? '' : 'disabled'} title="Delete current path" onClick={() => chosen && !chosen.type_path && actions.deletePath(chosen.id)}>
          <Icon name="trash" size={15} />
        </span>
      </footer>
    </>
  )
}

function PathThumb({ path, width, height }: { path: PathInfo; width: number; height: number }) {
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    const ctx = canvas?.getContext('2d')
    if (!canvas || !ctx) return
    const s = 30 / Math.max(width, height)
    canvas.width = Math.max(1, Math.round(width * s * 2))
    canvas.height = Math.max(1, Math.round(height * s * 2))
    ctx.scale(2 * s, 2 * s)
    ctx.fillStyle = '#ffffff'
    ctx.fillRect(0, 0, width, height)
    ctx.fillStyle = '#9a9a9a'
    ctx.beginPath()
    for (const line of flatten(path.subpaths)) {
      for (let i = 0; i + 1 < line.length; i += 2) {
        if (i === 0) ctx.moveTo(line[i]!, line[i + 1]!)
        else ctx.lineTo(line[i]!, line[i + 1]!)
      }
      ctx.closePath()
    }
    ctx.fill()
  }, [path, width, height])
  return <canvas ref={ref} className="path-thumb" />
}
