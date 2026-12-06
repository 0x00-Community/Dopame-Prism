import { useLayoutEffect, useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { bitDepth, profileMark } from '../../model/colorProfile.ts'
import { modeLabel } from '../../model/color.ts'
import { store, useApp, type AppState } from '../../state/store.ts'
import { Popover } from '../widgets/popover.tsx'
import { PopupMenu } from '../widgets/popupMenu.tsx'
import { docTabMenuFor } from '../app/canvasMenu.tsx'
import { Icon } from '../widgets/widgets.tsx'

const PROOF_SHORT: Record<string, string> = { internet: '/sRGB', mac: '/Mac RGB', protanopia: '/Protanopia', deuteranopia: '/Deuteranopia' }

const MIN_TAB = 96
const MORE = 28

type Doc = AppState['docs'][number]

function name(d: Doc): string {
  const depth = bitDepth(d.snapshot.color)
  const mode = d.quickMask ? `Quick Mask/${depth}` : d.overlayChannel ? `${d.overlayChannel.name}/${depth}` : d.filterMaskTarget ? `Filter Mask/${depth}` : d.maskTarget ? `Layer Mask/${depth}` : `${modeLabel(d.snapshot.color_mode, depth)}${profileMark(d.snapshot.color?.profile)}`
  const s = store.state
  const proof = s.proofColors ? (s.proofSetup === 'cmyk' ? '/CMYK' : PROOF_SHORT[s.proofSetup]) : ''
  return `${d.binding.source?.name ?? d.snapshot.name} @ ${Math.round(d.view.zoom * 100)}% (${d.activeLayer?.name ?? '—'}, ${mode}${proof})`
}

function title(d: Doc): string {
  return d.modified ? `${name(d)} *` : name(d)
}

function switchTo(id: string): void {
  actions.switchDocument(id)
}

export function DocTabs({ active }: { active: string | undefined }) {
  const docs = useApp((s) => s.docs)
  useApp((s) => (s.proofColors ? s.proofSetup : null))
  const bar = useRef<HTMLDivElement>(null)
  const more = useRef<HTMLButtonElement>(null)
  const [fit, setFit] = useState(Infinity)
  const [open, setOpen] = useState(false)
  const [menu, setMenu] = useState<{ readonly id: string; readonly x: number; readonly y: number } | null>(null)
  useLayoutEffect(() => {
    const el = bar.current
    if (!el) return
    const update = () => setFit(Math.max(1, Math.floor((el.clientWidth - MORE) / MIN_TAB)))
    const watch = new ResizeObserver(update)
    watch.observe(el)
    update()
    return () => watch.disconnect()
  }, [])
  let shown = docs
  if (docs.length * MIN_TAB > (bar.current?.clientWidth ?? Infinity)) {
    shown = docs.slice(0, fit)
    const current = docs.find((d) => d.id === active)
    if (current && !shown.includes(current)) shown = [...shown.slice(0, fit - 1), current]
  }
  const hidden = docs.filter((d) => !shown.includes(d))
  return (
    <div className="doc-tabs" ref={bar} role="tablist" aria-label="Documents">
      {shown.map((d) => (
        <div
          key={d.id}
          role="tab"
          aria-selected={d.id === active}
          aria-label={title(d)}
          data-document-id={d.id}
          className={d.id === active ? 'doc-tab active' : 'doc-tab'}
          title={title(d)}
          onPointerDown={(e) => {
            if (e.button === 2 || (e.button === 0 && e.ctrlKey)) {
              e.preventDefault()
              setMenu({ id: d.id, x: e.clientX, y: e.clientY })
              return
            }
            switchTo(d.id)
          }}
          onContextMenu={(e) => e.preventDefault()}
        >
          <span className="doc-tab-title">{name(d)}</span>
          {d.modified && <span className="doc-tab-dirty">*</span>}
          <span
            role="button"
            aria-label={`Close ${d.snapshot.name}`}
            className="doc-tab-close"
            onPointerDown={(e) => {
              if (e.button !== 0) return
              e.stopPropagation()
              actions.closeDocument(d.id)
            }}
          >
            <Icon name="x" size={12} />
          </span>
        </div>
      ))}
      {hidden.length ? (
        <button ref={more} className="doc-tabs-more" title={`${hidden.length} more documents`} onPointerDown={() => setOpen(!open)}>
          <Icon name="chevronRight" size={12} />
          <Icon name="chevronRight" size={12} />
        </button>
      ) : null}
      {open && hidden.length ? (
        <Popover anchor={more} align="end" onClose={() => setOpen(false)} className="menu-list">
          {hidden.map((d) => (
            <div
              key={d.id}
              className="menu-item"
              onPointerUp={() => {
                setOpen(false)
                switchTo(d.id)
              }}
            >
              <span className="menu-check" />
              <span className="menu-label">{title(d)}</span>
            </div>
          ))}
        </Popover>
      ) : null}
      {menu ? <PopupMenu items={docTabMenuFor(menu.id, docs)} x={menu.x} y={menu.y} close={() => setMenu(null)} /> : null}
    </div>
  )
}
