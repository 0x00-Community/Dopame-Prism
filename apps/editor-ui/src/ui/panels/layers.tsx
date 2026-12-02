import { LAYER_COLORS } from '../../model/types.ts'
import { Fragment, useMemo, useRef, useState, type ReactNode } from 'react'
import * as actions from '../../actions/index.ts'
import { store, useApp, useDoc } from '../../state/store.ts'
import { ADJUST_LABELS, LAYER_ADJUSTMENTS } from '../../model/adjustments.ts'
import { effectiveLocks, filterActive, filterRows, NO_LOCKS, planDrop, toggleLayerSelection, treeRows, type DropZone, type TreeRow } from '../../model/layerTree.ts'
import { LayerFilterBar } from './layerFilter.tsx'
import { hasEffects, STYLE_PAGES, type EffectKey } from '../../model/styles.ts'
import { BLEND_MODES, type BlendMode, type LayerNode, type LayerStyleSpec, type LockName } from '../../model/types.ts'
import { chooseTool } from '../app/toolDefs.ts'
import { Dropdown, Icon, Panel, PopSlider } from '../widgets/widgets.tsx'
import { PathsPage } from './paths.tsx'
import { ChannelsPage } from './channels.tsx'
import { LayerMenu, MaskMenu, VectorMaskMenu } from './layerMenus.tsx'
import { PopupMenu } from '../widgets/popupMenu.tsx'
import { LayerThumb, VectorMaskThumb } from './thumb.tsx'
import { dragSession } from '../widgets/drag.ts'

function isClipBase(nodes: readonly LayerNode[], node: LayerNode): boolean {
  const i = nodes.indexOf(node)
  for (let j = i + 1; j < nodes.length; j++) {
    if (nodes[j]!.parent_id === node.parent_id) return !!nodes[j]!.clipped && nodes[j]!.kind !== 'group'
  }
  return false
}

const LOCK_BUTTONS: readonly { name: LockName; title: string; icon: ReactNode }[] = [
  { name: 'transparent', title: 'Lock transparent pixels', icon: <span className="lock-checker" /> },
  { name: 'pixels', title: 'Lock image pixels', icon: <Icon name="brush" size={13} /> },
  { name: 'position', title: 'Lock position', icon: <Icon name="move" size={13} /> },
  { name: 'all', title: 'Lock all', icon: <Icon name="lock" size={13} /> },
]

function LockButtons() {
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

function LockBadge({ node }: { node: LayerNode }) {
  const l = node.locks
  if (!l || !(l.all || l.transparent || l.pixels || l.position)) return null
  return (
    <span className={l.all ? 'layer-lock' : 'layer-lock partial'} title={l.all ? 'Locked' : 'Partially locked'}>
      <Icon name="lock" size={12} />
    </span>
  )
}

export function LayersPanel() {
  const doc = useDoc()
  const [editing, setEditing] = useState<string | null>(null)
  const [context, setContext] = useState<{ id: string; x: number; y: number } | null>(null)
  const [maskMenu, setMaskMenu] = useState<{ id: string; x: number; y: number } | null>(null)
  const [vectorMenu, setVectorMenu] = useState<{ id: string; x: number; y: number } | null>(null)
  const activePath = useApp((s) => s.activePath)
  const tab = useApp((s) => s.tabs.layers ?? 0)
  const [expandedFx, setExpandedFx] = useState<ReadonlySet<string>>(new Set())
  const [filterMenu, setFilterMenu] = useState<{ id: string; index: number; enabled: boolean; x: number; y: number } | null>(null)
  const [dragging, setDragging] = useState<{ id: string; over: string; zone: DropZone } | null>(null)
  const [collapsed, setCollapsed] = useState<ReadonlySet<string>>(new Set())
  const [adding, setAdding] = useState<{ x: number; y: number } | null>(null)
  const [styling, setStyling] = useState<{ x: number; y: number } | null>(null)
  const [opacityDraft, setOpacityDraft] = useState<number | null>(null)
  const [fillDraft, setFillDraft] = useState<number | null>(null)
  const listRef = useRef<HTMLDivElement>(null)
  const layer = doc?.activeLayer
  const filter = useApp((s) => s.layerFilter)
  const filtering = filterActive(filter)
  const rows = useMemo(
    () => (doc ? (filtering ? filterRows(doc.layers, filter, doc.selectedIds) : treeRows(doc.layers, collapsed)) : []),
    [doc, doc?.version, collapsed, filtering, filter],
  )
  const toggle = (id: string) =>
    setCollapsed((c) => {
      const next = new Set(c)
      if (!next.delete(id)) next.add(id)
      return next
    })
  const dropAt = (x: number, y: number): { row: TreeRow; zone: DropZone } | null => {
    if (filtering) return null
    const hit = document.elementFromPoint(x, y)
    if (!hit || !listRef.current?.contains(hit)) return null
    let el = hit.closest<HTMLElement>('.layer-row')
    if (el && !el.dataset.id) {
      let prev = el.previousElementSibling as HTMLElement | null
      while (prev && !prev.dataset.id) prev = prev.previousElementSibling as HTMLElement | null
      if (!prev) return null
      const owner = rows.find((r) => r.node.id === prev!.dataset.id)
      return owner ? { row: owner, zone: 'below' } : null
    }
    const row = el ? rows.find((r) => r.node.id === el!.dataset.id) : rows[rows.length - 1]
    if (!row) return null
    if (!el) return { row, zone: 'below' }
    const box = el.getBoundingClientRect()
    const t = (y - box.top) / box.height
    if (row.node.kind === 'group') return { row, zone: t < 0.25 ? 'above' : t > 0.75 ? 'below' : 'into' }
    return { row, zone: t < 0.5 ? 'above' : 'below' }
  }
  const page = (
    <>
      <LayerFilterBar />
      <div className="layers-controls">
        <Dropdown<BlendMode | 'pass-through'>
          value={layer?.blend_mode ?? 'normal'}
          options={layer?.kind === 'group' ? [{ id: 'pass-through', label: 'Pass Through', group: 0 }, ...BLEND_MODES] : BLEND_MODES}
          width={124}
          onChange={(mode) => layer && actions.setBlend(layer.id, mode)}
        />
        <PopSlider
          label="Opacity:"
          value={Math.round((opacityDraft ?? layer?.opacity ?? 1) * 100)}
          min={0}
          max={100}
          onChange={(v) => {
            setOpacityDraft(v / 100)
            if (layer) actions.previewLayerValue(layer.id, 'opacity', v / 100)
          }}
          onCommit={(v) => {
            setOpacityDraft(null)
            if (layer) actions.commitLayerValue(layer.id, 'opacity', v / 100)
          }}
        />
      </div>
      <div className="layers-locks">
        <span className="muted">Lock:</span>
        <LockButtons />
        <span className="grow" />
        <PopSlider
          label="Fill:"
          value={Math.round((fillDraft ?? layer?.fill ?? 1) * 100)}
          min={0}
          max={100}
          onChange={(v) => {
            setFillDraft(v / 100)
            if (layer) actions.previewLayerValue(layer.id, 'fill', v / 100)
          }}
          onCommit={(v) => {
            setFillDraft(null)
            if (layer) actions.commitLayerValue(layer.id, 'fill', v / 100)
          }}
        />
      </div>
      <div
        className="layers-list"
        ref={listRef}
        role="listbox"
        aria-label="Layers"
        aria-multiselectable="true"
        tabIndex={0}
        onKeyDown={(e) => {
          const ids = rows.map((r) => r.node.id)
          const at = ids.indexOf(doc!.activeLayerId)
          const next = e.key === 'ArrowUp' ? at - 1 : e.key === 'ArrowDown' ? at + 1 : e.key === 'Home' ? 0 : e.key === 'End' ? ids.length - 1 : null
          if (next === null) return
          e.preventDefault()
          e.stopPropagation()
          const id = ids[Math.max(0, Math.min(ids.length - 1, next))]
          if (id) doc!.setActive(id)
        }}
      >
        {rows.map((row) => {
          const node = row.node
          const group = node.kind === 'group'
          const active = node.id === doc!.activeLayerId
          const drop = dragging && dragging.over === node.id && dragging.id !== node.id ? `drop-${dragging.zone}` : ''
          const filters = node.smart?.filters ?? []
          return (
            <Fragment key={node.id}>
              <div
                data-id={node.id}
                data-layer-id={node.id}
                role="option"
                aria-label={node.name}
                aria-selected={active || doc!.selectedIds.has(node.id)}
                aria-level={row.depth + 1}
                aria-expanded={group ? !collapsed.has(node.id) : undefined}
                className={['layer-row', group ? 'group' : '', active || doc!.selectedIds.has(node.id) ? 'active' : '', drop].join(' ')}
                onPointerDown={(e) => {
                  if ((e.target as HTMLElement).closest('.layer-eye, .layer-disclosure')) return
                  if (e.button === 2 || (e.button === 0 && e.ctrlKey && !e.metaKey)) {
                    e.preventDefault()
                    if (!doc!.selectedIds.has(node.id)) doc!.setActive(node.id)
                    setContext({ id: node.id, x: e.clientX, y: e.clientY })
                    return
                  }
                  if (e.button !== 0) return
                  if (doc!.maskView) doc!.toggleMaskView(null)
                  if (e.shiftKey) {
                    const ids = rows.map((r) => r.node.id)
                    const a = ids.indexOf(doc!.activeLayerId)
                    const b = ids.indexOf(node.id)
                    doc!.selectLayers(a < 0 ? [node.id] : ids.slice(Math.min(a, b), Math.max(a, b) + 1), node.id)
                    return
                  }
                  if (e.metaKey) {
                    const next = toggleLayerSelection([...doc!.selectedIds], doc!.activeLayerId, node.id)
                    if (next) doc!.selectLayers(next.ids, next.active)
                    return
                  }
                  if (activePath?.startsWith('vm:')) store.set({ activePath: null, penSubpath: null, pathAnchor: null })
                  const onThumb = !!(e.target as HTMLElement).closest('.layer-thumb-slot')
                  if (node.id !== doc!.activeLayerId || onThumb || doc!.selectedIds.size > 1 || !doc!.maskTarget) doc!.setActive(node.id)
                  const startX = e.clientX
                  const startY = e.clientY
                  let started = false
                  const move = (ev: PointerEvent) => {
                    if (!started && Math.hypot(ev.clientX - startX, ev.clientY - startY) < 5) return
                    started = true
                    const at = dropAt(ev.clientX, ev.clientY)
                    setDragging(at ? { id: node.id, over: at.row.node.id, zone: at.zone } : null)
                  }
                  const up = (ev: PointerEvent) => {
                    setDragging(null)
                    if (ev.type === 'pointercancel' || !started) return
                    const at = dropAt(ev.clientX, ev.clientY)
                    const plan = at && planDrop(doc!.layers, node.id, at.row, at.zone, collapsed)
                    if (plan) actions.moveLayer(node.id, plan.parent, plan.index)
                  }
                  dragSession(move, up)
                }}
                onDoubleClick={(e) => {
                  const target = e.target as HTMLElement
                  if (target.closest('.layer-eye, .layer-disclosure, .mask-thumb')) return
                  if (target.closest('.layer-name') || group || node.kind === 'adjustment') setEditing(node.id)
                  else actions.openLayerStyle('blending')
                }}
                onContextMenu={(e) => e.preventDefault()}
              >
                <span
                  className="layer-eye"
                  style={node.color_label && node.color_label !== 'none' ? { background: LAYER_COLORS.find((c) => c.id === node.color_label)?.css } : undefined}
                  role="checkbox"
                  aria-checked={node.visible}
                  aria-label="Visible"
                  onPointerDown={() => actions.setVisibility(node.id, !node.visible)}
                >
                  {node.visible ? <Icon name="eye" size={14} /> : <span className="eye-off" />}
                </span>
                {row.depth > 0 ? <span className="layer-indent" style={{ width: row.depth * 18 }} /> : null}
                {node.clipped ? (
                  <span className="clip-arrow" title="Clipped to the layer below (Layer > Release Clipping Mask)">
                    ↳
                  </span>
                ) : null}
                {group ? (
                  <>
                    <span className="layer-disclosure" title={collapsed.has(node.id) ? 'Expand group' : 'Collapse group'} onPointerDown={() => toggle(node.id)}>
                      <Icon name={collapsed.has(node.id) ? 'chevronRight' : 'chevronDown'} size={12} />
                    </span>
                    <span className="layer-folder" title={node.artboard ? 'Artboard' : undefined}>
                      <Icon name={node.artboard ? 'artboard' : 'folder'} size={18} />
                    </span>
                  </>
                ) : null}
                {group ? null : <span
                  className="layer-thumb-slot"
                  onPointerDown={(e) => {
                    if (!e.metaKey || node.bounds.w <= 0) return
                    e.stopPropagation()
                    actions.selectLayerPixels(node.id, e.shiftKey && e.altKey ? 'intersect' : e.shiftKey ? 'add' : e.altKey ? 'subtract' : 'replace')
                  }}
                  title="Cmd-click: load the layer's pixels as a selection"
                >
                  {node.kind === 'adjustment' ? (
                    <div
                      className="layer-thumb type-thumb"
                      title="Adjustment layer. Double-click to edit its settings in the Properties panel"
                      onDoubleClick={(e) => {
                        e.stopPropagation()
                        store.set((s) => ({ panels: { ...s.panels, properties: true }, tabs: { ...s.tabs, properties: 0 } }))
                      }}
                    >
                      <Icon name="adjust" size={20} />
                    </div>
                  ) : node.kind === 'text' ? (
                    <div
                      className={active && !!node.mask && !doc!.maskTarget ? 'layer-thumb type-thumb target' : 'layer-thumb type-thumb'}
                      title="Type layer. Double-click to edit the text"
                      onDoubleClick={(e) => {
                        e.stopPropagation()
                        chooseTool('type')
                        actions.editTextLayer(node.id)
                      }}
                    >
                      <Icon name="type" size={20} />
                    </div>
                  ) : (
                    <span className="smart-wrap">
                      <LayerThumb thumb={doc!.thumbs.get(node.id)} target={active && !!node.mask && !doc!.maskTarget} />
                      {node.kind === 'smart' ? (
                        <span className="smart-badge" title="Smart Object">
                          <Icon name="copy" size={10} />
                        </span>
                      ) : null}
                    </span>
                  )}
                </span>}
                {node.mask ? (
                  <span
                    className={node.mask.linked === false ? 'mask-link off' : 'mask-link'}
                    role="button"
                    aria-label="Link layer mask"
                    aria-pressed={node.mask.linked !== false}
                    title={node.mask.linked === false ? 'Link the layer mask to the layer' : 'Unlink the layer mask from the layer'}
                    onPointerDown={(e) => {
                      e.stopPropagation()
                      actions.linkMask(node.id, 'mask', node.mask!.linked === false)
                    }}
                  >
                    <Icon name="link" size={10} />
                  </span>
                ) : null}
                {node.mask ? (
                  <span
                    className={node.mask.enabled ? 'mask-thumb' : 'mask-thumb disabled'}
                    title="Layer mask. Click: edit · Shift-click: disable · Option-click: view · Cmd-click: load as selection"
                    onPointerDown={(e) => {
                      e.stopPropagation()
                      if (e.button === 2 || (e.button === 0 && e.ctrlKey && !e.metaKey)) {
                        e.preventDefault()
                        doc!.setActive(node.id, true)
                        setMaskMenu({ id: node.id, x: e.clientX, y: e.clientY })
                        return
                      }
                      if (e.button !== 0) return
                      if (e.metaKey) {
                        actions.selectionFromMask(node.id, e.shiftKey && e.altKey ? 'intersect' : e.shiftKey ? 'add' : e.altKey ? 'subtract' : 'replace')
                        return
                      }
                      if (e.shiftKey) {
                        actions.enableMask(node.id, !node.mask!.enabled)
                        return
                      }
                      doc!.setActive(node.id, true)
                      if (activePath?.startsWith('vm:')) store.set({ activePath: null, penSubpath: null, pathAnchor: null })
                      if (e.altKey) doc!.toggleMaskView(node.id)
                      else if (doc!.maskView) doc!.toggleMaskView(null)
                    }}
                  >
                    <LayerThumb thumb={doc!.maskThumbs.get(node.id)} target={active && doc!.maskTarget} />
                  </span>
                ) : null}
                {node.vector_mask ? (
                  <span
                    className={node.vector_mask.linked === false ? 'mask-link off' : 'mask-link'}
                    role="button"
                    aria-label="Link vector mask"
                    aria-pressed={node.vector_mask.linked !== false}
                    title={node.vector_mask.linked === false ? 'Link the vector mask to the layer' : 'Unlink the vector mask from the layer'}
                    onPointerDown={(e) => {
                      e.stopPropagation()
                      actions.linkMask(node.id, 'vector_mask', node.vector_mask!.linked === false)
                    }}
                  >
                    <Icon name="link" size={10} />
                  </span>
                ) : null}
                {node.vector_mask ? (
                  <span
                    className={node.vector_mask.enabled ? 'mask-thumb' : 'mask-thumb disabled'}
                    role="button"
                    aria-label="Vector mask"
                    aria-pressed={activePath === actions.vectorMaskPathId(node.id)}
                    title="Vector mask. Click: edit the path · Shift-click: disable · Cmd-click: load as selection"
                    onPointerDown={(e) => {
                      e.stopPropagation()
                      if (e.button === 2 || (e.button === 0 && e.ctrlKey && !e.metaKey)) {
                        e.preventDefault()
                        actions.selectVectorMask(node.id)
                        setVectorMenu({ id: node.id, x: e.clientX, y: e.clientY })
                        return
                      }
                      if (e.button !== 0) return
                      const pathId = actions.vectorMaskPathId(node.id)
                      if (e.metaKey) {
                        actions.selectionFromPath(pathId, e.shiftKey && e.altKey ? 'intersect' : e.shiftKey ? 'add' : e.altKey ? 'subtract' : 'replace')
                        return
                      }
                      if (e.shiftKey) {
                        actions.enableVectorMask(node.id, !node.vector_mask!.enabled)
                        return
                      }
                      if (activePath === pathId && active) store.set({ activePath: null, penSubpath: null, pathAnchor: null })
                      else actions.selectVectorMask(node.id)
                    }}
                  >
                    <VectorMaskThumb
                      mask={node.vector_mask}
                      width={doc!.snapshot.width}
                      height={doc!.snapshot.height}
                      target={active && actions.vectorMaskTargeted(doc!, activePath)}
                    />
                  </span>
                ) : null}
                {editing === node.id ? (
                  <input
                    className="layer-name-input"
                    defaultValue={node.name}
                    autoFocus
                    onKeyDown={(e) => {
                      if (e.key === 'Enter') {
                        actions.renameLayer(node.id, (e.target as HTMLInputElement).value)
                        setEditing(null)
                      }
                      if (e.key === 'Escape') setEditing(null)
                      e.stopPropagation()
                    }}
                    onBlur={(e) => {
                      actions.renameLayer(node.id, e.target.value)
                      setEditing(null)
                    }}
                  />
                ) : (
                  <span
                    className={isClipBase(doc!.layers, node) ? 'layer-name clip-base' : 'layer-name'}
                    title="Cmd-click: add to or remove from the selected layers · Cmd-click the thumbnail: load its pixels as a selection"
                  >
                    {node.name}
                  </span>
                )}
                {hasEffects(node.style) ? (
                  <span
                    className={node.effects_hidden ? 'layer-fx off' : 'layer-fx'}
                    role="button"
                    aria-label="Layer effects"
                    aria-expanded={expandedFx.has(node.id)}
                    title="Layer style. Click: show or hide the effects list · Double-click: edit"
                    onPointerDown={(e) => {
                      e.stopPropagation()
                      setExpandedFx((s) => {
                        const next = new Set(s)
                        if (next.has(node.id)) next.delete(node.id)
                        else next.add(node.id)
                        return next
                      })
                    }}
                    onDoubleClick={(e) => {
                      e.stopPropagation()
                      doc!.setActive(node.id)
                      actions.openLayerStyle()
                    }}
                  >
                    fx
                    <Icon name={expandedFx.has(node.id) ? 'chevronDown' : 'chevronRight'} size={9} />
                  </span>
                ) : null}
                {node.link && layer?.link === node.link ? (
                  <span className="layer-link-badge" title="Linked layer" aria-label="Linked">
                    <Icon name="link" size={12} />
                  </span>
                ) : null}
                <LockBadge node={node} />
                {(node.blend_mode !== 'normal' && node.blend_mode !== 'pass-through') || node.opacity < 1 ? (
                  <span className="layer-badge">{node.opacity < 1 ? `${Math.round(node.opacity * 100)}%` : ''}</span>
                ) : null}
              </div>
              {hasEffects(node.style) && expandedFx.has(node.id) ? <EffectRows node={node} depth={row.depth} /> : null}
              {filters.length > 0 ? (
                <SmartFilterRows
                  node={node}
                  depth={row.depth}
                  open={(index, enabled, x, y) => setFilterMenu({ id: node.id, index, enabled, x, y })}
                />
              ) : null}
            </Fragment>
          )
        })}
      </div>
      {styling ? (
        <PopupMenu items={STYLE_PAGES.map((p) => ({ label: `${p.label}…`, run: () => actions.openLayerStyle(p.id) }))} x={styling.x} y={styling.y} close={() => setStyling(null)} />
      ) : null}
      {adding ? (
        <PopupMenu
          items={[
            { label: 'Solid Color…', run: () => actions.newFillLayer('solid') },
            { label: 'Gradient…', run: () => actions.newFillLayer('gradient') },
            { label: 'Pattern…', run: () => actions.newFillLayer('pattern') },
            'separator',
            ...LAYER_ADJUSTMENTS.map((kind) => ({ label: `${ADJUST_LABELS[kind]}…`, run: () => actions.newAdjustmentLayer(kind) })),
          ]}
          x={adding.x}
          y={adding.y}
          close={() => setAdding(null)}
        />
      ) : null}
      {filterMenu ? (
        <PopupMenu
          items={
            filterMenu.index < 0
              ? [
                  { label: filterMenu.enabled ? 'Disable Smart Filters' : 'Enable Smart Filters', run: () => actions.setSmartFilter(filterMenu.id, -1, !filterMenu.enabled) },
                  { label: 'Clear Smart Filters', run: () => actions.deleteSmartFilter(filterMenu.id, -1) },
                ]
              : [
                  { label: filterMenu.enabled ? 'Disable Smart Filter' : 'Enable Smart Filter', run: () => actions.setSmartFilter(filterMenu.id, filterMenu.index, !filterMenu.enabled) },
                  { label: 'Delete Smart Filter', run: () => actions.deleteSmartFilter(filterMenu.id, filterMenu.index) },
                ]
          }
          x={filterMenu.x}
          y={filterMenu.y}
          close={() => setFilterMenu(null)}
        />
      ) : null}
      {context ? <LayerMenu id={context.id} x={context.x} y={context.y} close={() => setContext(null)} rename={setEditing} /> : null}
      {maskMenu ? <MaskMenu id={maskMenu.id} x={maskMenu.x} y={maskMenu.y} close={() => setMaskMenu(null)} /> : null}
      {vectorMenu ? <VectorMaskMenu id={vectorMenu.id} x={vectorMenu.x} y={vectorMenu.y} close={() => setVectorMenu(null)} /> : null}
      <footer className="panel-footer">
        <button
          title={layer?.link && doc!.selectedTop.length <= 1 ? 'Unlink layers' : 'Link layers'}
          aria-label="Link layers"
          disabled={!layer || (doc!.selectedTop.length < 2 && !layer.link)}
          onClick={() => actions.linkLayers()}
        >
          <Icon name="link" size={15} />
        </button>
        <button
          title="Add a layer style"
          aria-label="Add a layer style"
          disabled={!layer}
          onClick={(e) => {
            const box = (e.currentTarget as HTMLElement).getBoundingClientRect()
            setStyling({ x: box.left, y: box.top - STYLE_PAGES.length * 24 - 8 })
          }}
        >
          <Icon name="fx" size={15} />
        </button>
        <button
          title="Add layer mask (Option: hide)"
          aria-label="Add layer mask"
          disabled={!layer || !!layer.mask}
          onClick={(e) => actions.addMask(doc?.selection ? (e.altKey ? 'selection_inverse' : 'selection') : e.altKey ? 'hide_all' : 'reveal_all')}
        >
          <Icon name="mask" size={15} />
        </button>
        <button
          title="Create new fill or adjustment layer"
          aria-label="Create new fill or adjustment layer"
          disabled={!doc}
          onClick={(e) => {
            const box = (e.currentTarget as HTMLElement).getBoundingClientRect()
            setAdding({ x: box.left, y: box.top - LAYER_ADJUSTMENTS.length * 24 - 8 })
          }}
        >
          <Icon name="adjust" size={15} />
        </button>
        <button title="Merge down (⌘E)" aria-label="Merge down" onClick={() => actions.mergeDown()}>
          <Icon name="merge" size={15} />
        </button>
        <button title="Create a new group" aria-label="Create a new group" disabled={!doc} onClick={() => actions.groupLayer(true)}>
          <Icon name="folder" size={15} />
        </button>
        <button title="Create a new layer (⇧⌘N)" aria-label="Create a new layer" onClick={() => actions.newLayer()}>
          <Icon name="plus" size={15} />
        </button>
        <button title="Delete layer" aria-label="Delete layer" onClick={() => actions.deleteLayer()}>
          <Icon name="trash" size={15} />
        </button>
      </footer>
    </>
  )
  const menu = [
    { label: 'New Layer…', run: actions.newLayer },
    { label: 'Duplicate Layer…', run: actions.duplicateLayer },
    { label: 'Delete Layer', run: () => actions.deleteLayer() },
    'separator' as const,
    { label: 'New Group…', run: () => actions.groupLayer(true) },
    { label: 'Group Layers', run: () => actions.groupLayer() },
    'separator' as const,
    { label: 'Merge Down', run: actions.mergeDown },
    { label: 'Merge Visible', run: actions.mergeVisible },
    { label: 'Flatten Image', run: actions.flattenImage },
  ]
  const channelTarget = doc ? (doc.quickMask?.id ?? doc.channelTarget) : null
  const channelMenu = !doc ? [] : [
    { label: 'New Channel…', run: actions.newChannel, disabled: !!doc.quickMask },
    { label: 'Duplicate Channel…', run: () => doc.channelTarget && actions.duplicateChannel(doc.channelTarget), disabled: !doc.channelTarget || !!doc.quickMask },
    { label: 'Delete Channel', run: () => doc.channelTarget && (actions.deleteChannel(doc.channelTarget), doc.setChannelTarget(null)), disabled: !doc.channelTarget || !!doc.quickMask },
    'separator' as const,
    { label: doc.quickMask ? 'Quick Mask Options…' : 'Channel Options…', run: () => channelTarget && actions.openChannelOptions(channelTarget), disabled: !channelTarget },
  ]
  const pages = [page, <ChannelsPage key="channels" />, <PathsPage key="paths" />]
  return <Panel id="layers" tabs={['Layers', 'Channels', 'Paths']} pages={pages} grow menu={tab === 1 ? channelMenu : menu} />
}

function EffectRows({ node, depth }: { node: LayerNode; depth: number }) {
  const style = node.style
  const indent = <span className="layer-indent" style={{ width: depth * 18 + 30 }} />
  const pages = STYLE_PAGES.filter((p) => p.id !== 'blending' && style?.[p.id as EffectKey]?.enabled)
  const shown = !node.effects_hidden
  return (
    <>
      <div className="layer-row effect-row header">
        <span className="layer-eye" role="checkbox" aria-checked={shown} aria-label="Show effects" title="Show or hide all effects of this layer" onPointerDown={() => actions.setEffectsVisible(node.id, !shown)}>
          {shown ? <Icon name="eye" size={14} /> : <span className="eye-off" />}
        </span>
        {indent}
        <span className="layer-name">Effects</span>
      </div>
      {pages.map((p) => (
        <div
          key={p.id}
          className={shown ? 'layer-row effect-row' : 'layer-row effect-row off'}
          onDoubleClick={() => {
            store.doc?.setActive(node.id)
            actions.openLayerStyle(p.id)
          }}
        >
          <span className="layer-eye" />
          {indent}
          <span className="smart-filter-indent" />
          <span className="layer-name">{p.label}</span>
        </div>
      ))}
    </>
  )
}

function SmartFilterRows({ node, depth, open }: { node: LayerNode; depth: number; open: (index: number, enabled: boolean, x: number, y: number) => void }) {
  const filters = node.smart?.filters ?? []
  const anyOn = filters.some((f) => f.enabled)
  const indent = <span className="layer-indent" style={{ width: depth * 18 + 30 }} />
  return (
    <>
      <div
        className="layer-row smart-filter-row header"
        onContextMenu={(e) => {
          e.preventDefault()
          open(-1, anyOn, e.clientX, e.clientY)
        }}
      >
        <span className="layer-eye" title="Show or hide all smart filters" onPointerDown={() => actions.setSmartFilter(node.id, -1, !anyOn)}>
          {anyOn ? <Icon name="eye" size={14} /> : <span className="eye-off" />}
        </span>
        {indent}
        <span className="smart-filter-mask" />
        <span className="layer-name">Smart Filters</span>
      </div>
      {filters
        .map((f, index) => ({ f, index }))
        .reverse()
        .map(({ f, index }) => (
          <div
            key={index}
            className={f.enabled ? 'layer-row smart-filter-row' : 'layer-row smart-filter-row off'}
            onDoubleClick={() => actions.editSmartFilter(node.id, index)}
            onContextMenu={(e) => {
              e.preventDefault()
              open(index, f.enabled, e.clientX, e.clientY)
            }}
          >
            <span className="layer-eye" title="Show or hide this smart filter" onPointerDown={() => actions.setSmartFilter(node.id, index, !f.enabled)}>
              {f.enabled ? <Icon name="eye" size={14} /> : <span className="eye-off" />}
            </span>
            {indent}
            <span className="smart-filter-indent" />
            <span className="layer-name">{actions.filterLabel(f.args.kind)}</span>
          </div>
        ))}
    </>
  )
}
