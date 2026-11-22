import { useEffect, useMemo, useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { hsvToRgb, rgbToHex, rgbToHsv, store, useApp, useDoc } from '../core/store.ts'
import type { Thumb } from '../core/session.ts'
import { BLEND_MODES, type BlendMode, type Rgb } from '../core/types.ts'
import { chooseTool } from './chrome.tsx'
import { Dropdown, Icon, ImageCanvas, Panel, Slider } from './widgets.tsx'

const FIELD_W = 216
const FIELD_H = 120
const HUE_W = 16

function fieldPixels(hue: number): Uint8ClampedArray {
  const out = new Uint8ClampedArray(FIELD_W * FIELD_H * 4)
  for (let y = 0; y < FIELD_H; y++) {
    const v = 1 - y / (FIELD_H - 1)
    for (let x = 0; x < FIELD_W; x++) {
      const [r, g, b] = hsvToRgb(hue, x / (FIELD_W - 1), v)
      const i = (y * FIELD_W + x) * 4
      out[i] = r
      out[i + 1] = g
      out[i + 2] = b
      out[i + 3] = 255
    }
  }
  return out
}

function huePixels(): Uint8ClampedArray {
  const out = new Uint8ClampedArray(HUE_W * FIELD_H * 4)
  for (let y = 0; y < FIELD_H; y++) {
    const [r, g, b] = hsvToRgb(360 * (1 - y / FIELD_H), 1, 1)
    for (let x = 0; x < HUE_W; x++) {
      const i = (y * HUE_W + x) * 4
      out[i] = r
      out[i + 1] = g
      out[i + 2] = b
      out[i + 3] = 255
    }
  }
  return out
}

const HUE = huePixels()

function drag(el: HTMLElement | null, first: PointerEvent | React.PointerEvent, apply: (fx: number, fy: number) => void): void {
  if (!el) return
  const box = el.getBoundingClientRect()
  const at = (e: { clientX: number; clientY: number }) =>
    apply(Math.min(1, Math.max(0, (e.clientX - box.left) / box.width)), Math.min(1, Math.max(0, (e.clientY - box.top) / box.height)))
  at(first)
  const move = (e: PointerEvent) => at(e)
  const up = () => {
    window.removeEventListener('pointermove', move)
    window.removeEventListener('pointerup', up)
  }
  window.addEventListener('pointermove', move)
  window.addEventListener('pointerup', up)
}

export function ColorPanel() {
  const fg = useApp((s) => s.fg)
  const [h, s, v] = rgbToHsv(fg)
  const [hue, setHue] = useState(h)
  useEffect(() => {
    if (s > 0 && v > 0) setHue(h)
  }, [h, s, v])
  const field = useMemo(() => fieldPixels(hue), [hue])
  const fieldRef = useRef<HTMLDivElement>(null)
  const hueRef = useRef<HTMLDivElement>(null)
  const setFg = (c: Rgb) => store.set({ fg: c })
  const colorPage = (
    <>
      <div className="color-panel">
        <div
          className="color-field"
          ref={fieldRef}
          onPointerDown={(e) => drag(fieldRef.current, e, (fx, fy) => setFg(hsvToRgb(hue, fx, 1 - fy)))}
        >
          <ImageCanvas width={FIELD_W} height={FIELD_H} data={field} />
          <div className="color-field-mark" style={{ left: s * FIELD_W - 5, top: (1 - v) * FIELD_H - 5 }} />
        </div>
        <div
          className="color-hue"
          ref={hueRef}
          onPointerDown={(e) =>
            drag(hueRef.current, e, (_fx, fy) => {
              const nh = 360 * (1 - fy)
              setHue(nh)
              setFg(hsvToRgb(nh, s || 1, v || 1))
            })
          }
        >
          <ImageCanvas width={HUE_W} height={FIELD_H} data={HUE} />
          <div className="color-hue-mark" style={{ top: (1 - hue / 360) * FIELD_H - 2 }} />
        </div>
      </div>
      <div className="color-readout">
        <span className="swatch-small" style={{ background: rgbToHex(fg) }} />
        <span>#{rgbToHex(fg).slice(1).toUpperCase()}</span>
        <span className="muted">
          R {fg[0]} G {fg[1]} B {fg[2]}
        </span>
      </div>
    </>
  )
  return <Panel id="color" tabs={['Color', 'Swatches']} pages={[colorPage, <SwatchesPage key="swatches" />]} />
}

const SWATCH_GROUPS: ReadonlyArray<{ name: string; colors: readonly Rgb[] }> = [
  {
    name: 'RGB',
    colors: [
      [255, 0, 0],
      [255, 255, 0],
      [0, 255, 0],
      [0, 255, 255],
      [0, 0, 255],
      [255, 0, 255],
    ],
  },
  {
    name: 'CMYK',
    colors: [
      [0, 174, 239],
      [236, 0, 140],
      [255, 242, 0],
      [35, 31, 32],
      [237, 28, 36],
      [0, 166, 81],
    ],
  },
  {
    name: 'Grayscale',
    colors: [
      [255, 255, 255],
      [204, 204, 204],
      [153, 153, 153],
      [102, 102, 102],
      [51, 51, 51],
      [0, 0, 0],
    ],
  },
  {
    name: 'Pastel',
    colors: [
      [246, 150, 121],
      [249, 173, 129],
      [253, 198, 137],
      [196, 223, 155],
      [125, 167, 217],
      [161, 134, 190],
    ],
  },
]

function SwatchesPage() {
  const fg = useApp((s) => s.fg)
  return (
    <div className="swatches">
      {SWATCH_GROUPS.map((group) => (
        <div key={group.name} className="swatch-group">
          <div className="swatch-group-name">
            <Icon name="chevronDown" size={10} /> <Icon name="folder" size={12} /> {group.name}
          </div>
          <div className="swatch-row">
            {group.colors.map((c) => (
              <span
                key={c.join(',')}
                className={c.every((v, i) => v === fg[i]) ? 'swatch selected' : 'swatch'}
                title={rgbToHex(c).toUpperCase()}
                style={{ background: rgbToHex(c) }}
                onPointerUp={(e) => store.set(e.altKey ? { bg: c } : { fg: c })}
              />
            ))}
          </div>
        </div>
      ))}
    </div>
  )
}

export function PropertiesPanel() {
  const doc = useDoc()
  const layer = doc?.activeLayer
  const page = (
    <>
      {!doc ? (
        <div className="empty">No document</div>
      ) : (
        <div className="props">
          <div className="props-title">
            <Icon name={layer?.kind === 'text' ? 'type' : 'image'} size={14} /> {layer ? (layer.kind === 'text' ? 'Type Layer' : 'Pixel Layer') : 'Document'}
          </div>
          <div className="props-grid">
            <span>W</span>
            <span>{layer && layer.bounds.w > 0 ? layer.bounds.w : doc.snapshot.width} px</span>
            <span>H</span>
            <span>{layer && layer.bounds.h > 0 ? layer.bounds.h : doc.snapshot.height} px</span>
            <span>X</span>
            <span>{layer ? layer.bounds.x : 0} px</span>
            <span>Y</span>
            <span>{layer ? layer.bounds.y : 0} px</span>
          </div>
          <div className="props-sub">
            Canvas {doc.snapshot.width} × {doc.snapshot.height} · RGB/8 · {doc.snapshot.working_color_space}
          </div>
        </div>
      )}
    </>
  )
  return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page]} />
}

function thumbPixels(thumb: Thumb | undefined): { w: number; h: number; data: Uint8ClampedArray } | null {
  if (!thumb || thumb.width === 0) return null
  const { width: w, height: h, data } = thumb
  const out = new Uint8ClampedArray(w * h * 4)
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const i = (y * w + x) * 4
      const check = ((x >> 2) + (y >> 2)) & 1 ? 204 : 255
      const a = data[i + 3]! / 255
      out[i] = data[i]! * a + check * (1 - a)
      out[i + 1] = data[i + 1]! * a + check * (1 - a)
      out[i + 2] = data[i + 2]! * a + check * (1 - a)
      out[i + 3] = 255
    }
  }
  return { w, h, data: out }
}

function LayerThumb({ thumb, target }: { thumb: Thumb | undefined; target?: boolean }) {
  const px = useMemo(() => thumbPixels(thumb), [thumb])
  return <div className={target ? 'layer-thumb target' : 'layer-thumb'}>{px ? <ImageCanvas width={px.w} height={px.h} data={px.data} /> : null}</div>
}

export function LayersPanel() {
  const doc = useDoc()
  const [editing, setEditing] = useState<string | null>(null)
  const [context, setContext] = useState<{ id: string; x: number; y: number } | null>(null)
  const [dragging, setDragging] = useState<{ id: string; over: number } | null>(null)
  const [opacityDraft, setOpacityDraft] = useState<number | null>(null)
  const listRef = useRef<HTMLDivElement>(null)
  const layer = doc?.activeLayer
  const rows = doc ? [...doc.layers].reverse() : []
  const page = (
    <>
      <div className="layers-filter" title="Filter by kind (not available yet)">
        <span className="layers-kind">
          <Icon name="search" size={12} /> Kind <Icon name="chevronDown" size={10} />
        </span>
        <Icon name="image" size={14} />
        <Icon name="adjust" size={14} />
        <Icon name="type" size={14} />
        <Icon name="pen" size={14} />
        <Icon name="copy" size={14} />
      </div>
      <div className="layers-controls">
        <Dropdown<BlendMode>
          value={layer?.blend_mode ?? 'normal'}
          options={BLEND_MODES}
          width={124}
          onChange={(mode) => layer && actions.setBlend(layer.id, mode)}
        />
        <span className="muted">Opacity:</span>
        <Slider
          width={88}
          value={Math.round((opacityDraft ?? layer?.opacity ?? 1) * 100)}
          min={0}
          max={100}
          format={(v) => `${v}%`}
          onChange={(v) => setOpacityDraft(v / 100)}
          onCommit={(v) => {
            setOpacityDraft(null)
            if (layer) actions.setOpacity(layer.id, v / 100)
          }}
        />
      </div>
      <div className="layers-locks">
        <span className="muted">Lock:</span>
        <span className="lock-icons" title="Layer locks (not available yet)">
          <span className="lock-checker" />
          <Icon name="brush" size={13} />
          <Icon name="move" size={13} />
          <Icon name="crop" size={13} />
          <Icon name="lock" size={13} />
        </span>
        <span className="grow" />
        <span className="muted">Fill:</span>
        <span className="field-static disabled" title="Fill opacity equals layer opacity until layer styles exist">
          100%
        </span>
      </div>
      <div className="layers-list" ref={listRef}>
        {rows.map((node, row) => {
          const active = node.id === doc!.activeLayerId
          const dropHere = dragging && dragging.over === row && dragging.id !== node.id
          return (
            <div
              key={node.id}
              className={['layer-row', active ? 'active' : '', dropHere ? 'drop' : ''].join(' ')}
              onPointerDown={(e) => {
                if ((e.target as HTMLElement).closest('.layer-eye')) return
                doc!.setActive(node.id)
                const startY = e.clientY
                const move = (ev: PointerEvent) => {
                  if (Math.abs(ev.clientY - startY) < 4) return
                  const box = listRef.current!.getBoundingClientRect()
                  const over = Math.max(0, Math.min(rows.length - 1, Math.floor((ev.clientY - box.top) / 44)))
                  setDragging({ id: node.id, over })
                }
                const up = (ev: PointerEvent) => {
                  window.removeEventListener('pointermove', move)
                  window.removeEventListener('pointerup', up)
                  setDragging((d) => {
                    if (d && Math.abs(ev.clientY - startY) >= 4) actions.reorderLayer(d.id, rows.length - 1 - d.over)
                    return null
                  })
                }
                window.addEventListener('pointermove', move)
                window.addEventListener('pointerup', up)
              }}
              onDoubleClick={() => setEditing(node.id)}
              onContextMenu={(e) => {
                e.preventDefault()
                doc!.setActive(node.id)
                setContext({ id: node.id, x: e.clientX, y: e.clientY })
              }}
            >
              <span className="layer-eye" onPointerDown={() => actions.setVisibility(node.id, !node.visible)}>
                {node.visible ? <Icon name="eye" size={14} /> : <span className="eye-off" />}
              </span>
              <span
                onPointerDown={(e) => {
                  if (!e.metaKey || node.bounds.w <= 0) return
                  e.stopPropagation()
                  actions.selectLayerPixels(node.id, e.shiftKey && e.altKey ? 'intersect' : e.shiftKey ? 'add' : e.altKey ? 'subtract' : 'replace')
                }}
                title="Cmd-click: load the layer's pixels as a selection"
              >
                {node.kind === 'text' ? (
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
                  <LayerThumb thumb={doc!.thumbs.get(node.id)} target={active && !!node.mask && !doc!.maskTarget} />
                )}
              </span>
              {node.mask ? (
                <span
                  className={node.mask.enabled ? 'mask-thumb' : 'mask-thumb disabled'}
                  title="Layer mask. Click: edit the mask · Shift-click: disable or enable"
                  onPointerDown={(e) => {
                    e.stopPropagation()
                    if (e.shiftKey) {
                      actions.enableMask(node.id, !node.mask!.enabled)
                      return
                    }
                    doc!.setActive(node.id, true)
                  }}
                >
                  <LayerThumb thumb={doc!.maskThumbs.get(node.id)} target={active && doc!.maskTarget} />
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
                <span className="layer-name">{node.name}</span>
              )}
              {node.blend_mode !== 'normal' || node.opacity < 1 ? (
                <span className="layer-badge">{node.opacity < 1 ? `${Math.round(node.opacity * 100)}%` : ''}</span>
              ) : null}
            </div>
          )
        })}
      </div>
      {context ? <LayerMenu id={context.id} x={context.x} y={context.y} close={() => setContext(null)} rename={setEditing} /> : null}
      <footer className="panel-footer">
        <button title="Link layers" aria-label="Link layers" disabled>
          <Icon name="link" size={15} />
        </button>
        <button title="Add a layer style" aria-label="Add a layer style" disabled>
          <Icon name="fx" size={15} />
        </button>
        <button
          title="Add layer mask (Option: hide)"
          aria-label="Add layer mask"
          disabled={!layer || !!layer.mask}
          onPointerUp={(e) => actions.addMask(doc?.selection ? (e.altKey ? 'selection_inverse' : 'selection') : e.altKey ? 'hide_all' : 'reveal_all')}
        >
          <Icon name="mask" size={15} />
        </button>
        <button title="Create new fill or adjustment layer" aria-label="Create new fill or adjustment layer" disabled>
          <Icon name="adjust" size={15} />
        </button>
        <button title="Merge down (⌘E)" aria-label="Merge down" onPointerUp={() => actions.mergeDown()}>
          <Icon name="merge" size={15} />
        </button>
        <button title="Create a new layer (⇧⌘N)" aria-label="Create a new layer" onPointerUp={() => actions.newLayer()}>
          <Icon name="plus" size={15} />
        </button>
        <button title="Delete layer" aria-label="Delete layer" onPointerUp={() => actions.deleteLayer()}>
          <Icon name="trash" size={15} />
        </button>
      </footer>
    </>
  )
  return <Panel id="layers" tabs={['Layers', 'Channels', 'Paths']} pages={[page]} grow />
}

export function HistoryPanel() {
  const doc = useDoc()
  const listRef = useRef<HTMLDivElement>(null)
  useEffect(() => {
    const list = listRef.current
    const row = list?.querySelector('.history-row.active')
    if (!list || !row) return
    const outer = list.getBoundingClientRect()
    const inner = row.getBoundingClientRect()
    if (inner.bottom > outer.bottom) list.scrollTop += inner.bottom - outer.bottom
    else if (inner.top < outer.top) list.scrollTop -= outer.top - inner.top
  }, [doc?.version, doc?.historyCursor])
  if (!doc) return <Panel id="history" tabs={['History', 'Actions']} pages={[<div key="none" className="empty">No document</div>]} />
  const step = async (target: number) => {
    while (doc.historyCursor > target) if (!(await doc.undo())) break
    while (doc.historyCursor < target) if (!(await doc.redo())) break
  }
  const page = (
    <div className="history-list" ref={listRef}>
        <div className={doc.historyCursor === 0 ? 'history-row snapshot active' : 'history-row snapshot'} onPointerUp={() => void step(0)}>
          <Icon name="image" size={13} />
          <span>{doc.snapshot.name}</span>
        </div>
        {doc.history.map((entry, i) => (
          <div
            key={entry.transaction_id + i}
            className={['history-row', i + 1 === doc.historyCursor ? 'active' : '', i + 1 > doc.historyCursor ? 'undone' : ''].join(' ')}
            onPointerUp={() => void step(i + 1)}
          >
            <Icon name={entry.origin === 'agent' ? 'sparkles' : 'history'} size={13} />
            <span>{entry.label || 'Edit'}</span>
          </div>
        ))}
    </div>
  )
  return <Panel id="history" tabs={['History', 'Actions']} pages={[page]} grow />
}

type MenuEntry = { label: string; run?: () => void; disabled?: boolean } | 'separator'

function LayerMenu({ id, x, y, close, rename }: { id: string; x: number; y: number; close: () => void; rename: (id: string) => void }) {
  const doc = useDoc()
  const layer = doc?.layers.find((l) => l.id === id)
  const index = doc?.layers.findIndex((l) => l.id === id) ?? 0
  const items: MenuEntry[] = [
    { label: 'Blending Options…', disabled: true },
    'separator',
    { label: 'Duplicate Layer…', run: () => actions.duplicateLayer() },
    { label: 'Delete Layer', run: () => actions.deleteLayer(id), disabled: (doc?.layers.length ?? 0) <= 1 },
    'separator',
    { label: 'Rename Layer…', run: () => rename(id) },
    { label: layer?.visible ? 'Hide Layer' : 'Show Layer', run: () => layer && actions.setVisibility(id, !layer.visible) },
    'separator',
    { label: 'Merge Down', run: () => actions.mergeDown(), disabled: index <= 0 },
    { label: 'Select Pixels', run: () => actions.selectLayerPixels(id), disabled: !layer || layer.bounds.w <= 0 },
    ...(layer?.kind === 'text' ? [{ label: 'Rasterize Type', run: () => actions.rasterizeType(id) }] : []),
    'separator',
    layer?.mask
      ? { label: layer.mask.enabled ? 'Disable Layer Mask' : 'Enable Layer Mask', run: () => actions.enableMask(id, !layer.mask!.enabled) }
      : { label: 'Add Layer Mask', run: () => actions.addMask() },
    { label: 'Delete Layer Mask', run: () => actions.deleteMask(id), disabled: !layer?.mask },
    { label: 'Apply Layer Mask', run: () => actions.applyMask(id), disabled: !layer?.mask },
  ]
  return (
    <div className="context-backdrop" onPointerDown={close}>
      <div className="menu-list context-menu" style={{ left: Math.min(x, window.innerWidth - 210), top: Math.min(y, window.innerHeight - 280) }} onPointerDown={(e) => e.stopPropagation()}>
        {items.map((item, i) =>
          item === 'separator' ? (
            <div key={i} className="menu-separator" />
          ) : (
            <div
              key={item.label}
              className={item.disabled ? 'menu-item disabled' : 'menu-item'}
              onPointerUp={() => {
                if (item.disabled) return
                close()
                item.run?.()
              }}
            >
              <span className="menu-check" />
              <span className="menu-label">{item.label}</span>
            </div>
          ),
        )}
      </div>
    </div>
  )
}
