import { useEffect, useMemo, useRef, useState, type ReactNode } from 'react'
import { ActionsPage } from './actionsPanel.tsx'
import * as actions from '../core/actions.ts'
import { store, useApp, useDoc, type SelectionMode } from '../core/store.ts'
import { hsvToRgb, rgbToHex, rgbToHsv } from '../core/color.ts'
import type { Thumb } from '../core/session.ts'
import { ADJUST_LABELS, adjustmentOf, defaultAdjustment, LAYER_ADJUSTMENTS } from '../core/adjustments.ts'
import { effectiveLocks, NO_LOCKS, planDrop, treeRows, type DropZone, type TreeRow } from '../core/layerTree.ts'
import { hasEffects, STYLE_PAGES } from '../core/styles.ts'
import { AdjustControls } from './adjustControls.tsx'
import { BLEND_MODES, type Adjustment, type BlendMode, type FillLayerWire, type LayerNode, type LockName, type PathInfo, type Rgb, type Rgb3 } from '../core/types.ts'
import { flatten } from '../core/paths.ts'
import { chooseTool } from './chrome.tsx'
import { Dropdown, Icon, ImageCanvas, Panel, Slider } from './widgets.tsx'

const FIELD_W = 216
const FIELD_H = 96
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


// The base of a clipping group: the next sibling up is clipped (Photoshop underlines it).
function isClipBase(nodes: readonly LayerNode[], node: LayerNode): boolean {
  const i = nodes.indexOf(node)
  for (let j = i + 1; j < nodes.length; j++) {
    if (nodes[j]!.parent_id === node.parent_id) return !!nodes[j]!.clipped && nodes[j]!.kind !== 'group'
  }
  return false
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
        <span className="color-channels">
          {(['R', 'G', 'B'] as const).map((c, i) => (
            <span key={c}>
              <span className="muted">{c}</span> {fg[i]}
            </span>
          ))}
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

// Properties of an adjustment layer: the same controls as the Image > Adjustments
// dialogs, applied live through the display and committed when a gesture ends.
// Remounted when the committed settings change (undo, another edit).
function AdjustmentProperties({ layer }: { layer: LayerNode }) {
  const committed = adjustmentOf(layer)!
  const [adj, setAdj] = useState<Adjustment>(committed)
  const doc = useDoc()
  const preview = (next: Adjustment) => {
    setAdj(next)
    doc?.previewAdjustment(layer.id, next)
  }
  return (
    <div className="props adjust-props">
      <div className="props-title">
        <Icon name="adjust" size={14} /> {ADJUST_LABELS[adj.kind]}
      </div>
      <div className="column adjust">
        <AdjustControls adj={adj} onChange={preview} onCommit={(next) => actions.commitAdjustment(layer.id, next)} bins={null} width={170} />
      </div>
      <div className="props-actions">
        <button title="Reset to adjustment defaults" onPointerUp={() => actions.commitAdjustment(layer.id, defaultAdjustment(adj.kind))}>
          Reset
        </button>
        <button title={layer.visible ? 'Hide this adjustment' : 'Show this adjustment'} onPointerUp={() => actions.setVisibility(layer.id, !layer.visible)}>
          <Icon name="eye" size={14} />
        </button>
        <button title="Delete this adjustment layer" onPointerUp={() => actions.deleteLayer(layer.id)}>
          <Icon name="trash" size={14} />
        </button>
      </div>
    </div>
  )
}

// Properties of a shape layer (Photoshop's Live Shape Properties): size, position,
// corner radius and fill, applied with shape.update on Enter or when a field is left.
const hex6 = (c: readonly number[]): string => '#' + c.slice(0, 3).map((v) => v.toString(16).padStart(2, '0')).join('')

function parseHex6(text: string): Rgb3 | null {
  const m = /^#?([0-9a-f]{6})$/i.exec(text.trim())
  if (!m) return null
  const v = parseInt(m[1]!, 16)
  return [(v >> 16) & 255, (v >> 8) & 255, v & 255]
}

// A colour: the swatch takes the foreground colour on click, the field takes hex.
function HexColor({ value, onCommit }: { value: Rgb3; onCommit: (c: Rgb3) => void }) {
  const [text, setText] = useState(hex6(value))
  const commit = () => {
    const c = parseHex6(text)
    if (c && hex6(c) !== hex6(value)) onCommit(c)
    else setText(hex6(value))
  }
  return (
    <span className="style-color">
      <span
        className="style-swatch"
        style={{ background: hex6(value) }}
        title="Click: use the foreground color"
        onPointerUp={() => {
          const fg = store.state.fg
          onCommit([fg[0], fg[1], fg[2]])
        }}
      />
      <input className="props-input" value={text} onChange={(e) => setText(e.target.value)} onBlur={commit} onKeyDown={(e) => { if (e.key === 'Enter') commit(); e.stopPropagation() }} />
    </span>
  )
}

// Properties of a fill layer (protocol §5.17): every change is one history step.
function FillProperties({ layer }: { layer: LayerNode }) {
  const fill = layer.fill_layer!
  const set = (next: FillLayerWire) => {
    if (JSON.stringify(next) !== JSON.stringify(fill)) actions.updateFillLayer(layer.id, next)
  }
  if (fill.kind === 'solid') {
    return (
      <div className="props">
        <div className="props-title">
          <Icon name="image" size={14} /> Solid Color Fill
        </div>
        <div className="props-grid fill-grid">
          <span>Color</span>
          <HexColor value={fill.color} onCommit={(color) => set({ ...fill, color })} />
        </div>
        <div className="props-sub">Fill layer · covers the canvas; paint its mask to shape it</div>
      </div>
    )
  }
  const number = (label: string, value: number, min: number, max: number, apply: (v: number) => FillLayerWire) => (
    <>
      <span>{label}</span>
      <input
        className="props-input"
        defaultValue={String(value)}
        onBlur={(e) => {
          const v = Number(e.target.value)
          if (Number.isFinite(v)) set(apply(Math.min(max, Math.max(min, v))))
        }}
        onKeyDown={(e) => {
          if (e.key === 'Enter') (e.target as HTMLInputElement).blur()
          e.stopPropagation()
        }}
      />
    </>
  )
  return (
    <div className="props">
      <div className="props-title">
        <Icon name="image" size={14} /> Gradient Fill
      </div>
      <div className="props-grid fill-grid">
        <span>Gradient</span>
        <span className="style-gradient" style={{ background: `linear-gradient(to right, ${hex6(fill.from)}, ${hex6(fill.to)})` }} />
        <span>From</span>
        <HexColor value={fill.from} onCommit={(from) => set({ ...fill, from })} />
        <span>To</span>
        <HexColor value={fill.to} onCommit={(to) => set({ ...fill, to })} />
        <span>Style</span>
        <Dropdown<'linear' | 'radial'>
          value={fill.style}
          options={[
            { id: 'linear', label: 'Linear' },
            { id: 'radial', label: 'Radial' },
          ]}
          width={110}
          onChange={(style) => set({ ...fill, style })}
        />
        {number('Angle', fill.angle, -180, 180, (angle) => ({ ...fill, angle }))}
        {number('Scale', fill.scale, 10, 150, (scale) => ({ ...fill, scale }))}
        <span>Reverse</span>
        <input type="checkbox" checked={fill.reverse} onChange={(e) => set({ ...fill, reverse: e.target.checked })} />
      </div>
      <div className="props-sub">Fill layer · the gradient spans the canvas</div>
    </div>
  )
}

function ShapeProperties({ layer }: { layer: LayerNode }) {
  const shape = layer.shape!
  const [text, setText] = useState(() => ({
    w: String(Math.round(shape.w)),
    h: String(Math.round(shape.h)),
    x: String(Math.round(shape.x)),
    y: String(Math.round(shape.y)),
    r: String(Math.round(shape.radius ?? 0)),
    fill: '#' + shape.fill.map((v) => v.toString(16).padStart(2, '0')).join(''),
  }))
  const commit = (next = text) => {
    const num = (v: string, fallback: number, min: number) => {
      const n = Number(v)
      return Number.isFinite(n) && n >= min ? n : fallback
    }
    const m = /^#?([0-9a-f]{6})$/i.exec(next.fill.trim())
    const rgb = m ? parseInt(m[1]!, 16) : null
    const spec = {
      ...shape,
      w: num(next.w, shape.w, 1),
      h: num(next.h, shape.h, 1),
      x: num(next.x, shape.x, -1e6),
      y: num(next.y, shape.y, -1e6),
      ...(shape.kind === 'rounded_rect' ? { radius: num(next.r, shape.radius ?? 0, 0) } : {}),
      fill: rgb === null ? shape.fill : ([(rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255] as const),
    }
    if (JSON.stringify(spec) !== JSON.stringify(shape)) actions.updateShape(layer.id, spec)
  }
  const field = (key: keyof typeof text, label: string) => (
    <>
      <span>{label}</span>
      <input
        className="props-input"
        value={text[key]}
        onChange={(e) => setText({ ...text, [key]: e.target.value })}
        onBlur={() => commit()}
        onKeyDown={(e) => {
          if (e.key === 'Enter') commit()
          e.stopPropagation()
        }}
      />
    </>
  )
  const label = shape.kind === 'ellipse' ? 'Ellipse' : shape.kind === 'rounded_rect' ? 'Rounded Rectangle' : 'Rectangle'
  return (
    <div className="props">
      <div className="props-title">
        <Icon name={shape.kind === 'ellipse' ? 'ellipseShape' : shape.kind === 'rounded_rect' ? 'roundRectShape' : 'rectShape'} size={14} /> {label}
      </div>
      <div className="props-grid shape-grid">
        {field('w', 'W')}
        {field('h', 'H')}
        {field('x', 'X')}
        {field('y', 'Y')}
      </div>
      {shape.kind === 'rounded_rect' ? <div className="props-grid shape-grid">{field('r', 'R')}</div> : null}
      <div className="props-grid shape-grid">
        <span>Fill</span>
        <span className="style-color">
          <span
            className="style-swatch"
            style={{ background: `rgb(${shape.fill[0]},${shape.fill[1]},${shape.fill[2]})` }}
            title="Click: use the foreground color"
            onPointerUp={() => {
              const fg = store.state.fg
              const next = { ...text, fill: '#' + [fg[0], fg[1], fg[2]].map((v) => v.toString(16).padStart(2, '0')).join('') }
              setText(next)
              commit(next)
            }}
          />
          <input className="props-input" value={text.fill} onChange={(e) => setText({ ...text, fill: e.target.value })} onBlur={() => commit()} onKeyDown={(e) => { if (e.key === 'Enter') commit(); e.stopPropagation() }} />
        </span>
      </div>
      <div className="props-sub">Shape layer · Layer ▸ Rasterize Shape turns it into pixels</div>
    </div>
  )
}

// Photoshop's Adjustments panel: add an adjustment layer above the active layer.
function AdjustmentsPage() {
  const doc = useDoc()
  if (!doc) return <div className="empty">No document</div>
  return (
    <div className="adjustments-list">
      <span className="muted">Add an adjustment</span>
      {LAYER_ADJUSTMENTS.map((kind) => (
        <button key={kind} className="adjustment-add" onPointerUp={() => actions.newAdjustmentLayer(kind)}>
          <Icon name="adjust" size={14} /> {ADJUST_LABELS[kind]}
        </button>
      ))}
    </div>
  )
}

export function PropertiesPanel() {
  const doc = useDoc()
  const layer = doc?.activeLayer
  const adjustments = <AdjustmentsPage key="adjustments" />
  if (doc && layer?.kind === 'shape' && layer.shape) {
    const page = <ShapeProperties key={`${layer.id}:${JSON.stringify(layer.shape)}`} layer={layer} />
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  if (doc && layer?.kind === 'fill' && layer.fill_layer) {
    const page = <FillProperties key={`${layer.id}:${JSON.stringify(layer.fill_layer)}`} layer={layer} />
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  if (doc && layer?.kind === 'adjustment') {
    const page = <AdjustmentProperties key={`${layer.id}:${JSON.stringify(layer.adjustment)}`} layer={layer} />
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  const page = (
    <>
      {!doc ? (
        <div className="empty">No document</div>
      ) : (
        <div className="props">
          <div className="props-title">
            <Icon name={layer?.kind === 'text' ? 'type' : layer?.kind === 'group' ? 'folder' : 'image'} size={14} />{' '}
            {layer ? (layer.kind === 'text' ? 'Type Layer' : layer.kind === 'group' ? 'Group' : 'Pixel Layer') : 'Document'}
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
  return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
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

// Photoshop's lock buttons, in its order. A lock that only applies through a containing
// group or through "lock all" shows as on but dimmed.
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
      <span className="lock-btn disabled" title="Prevent auto-nesting in artboards (not available yet)">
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

// The row's lock: solid when everything is locked, faint when some locks are on.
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
  const [dragging, setDragging] = useState<{ id: string; over: string; zone: DropZone } | null>(null)
  const [collapsed, setCollapsed] = useState<ReadonlySet<string>>(new Set())
  const [adding, setAdding] = useState<{ x: number; y: number } | null>(null)
  const [styling, setStyling] = useState<{ x: number; y: number } | null>(null)
  const [opacityDraft, setOpacityDraft] = useState<number | null>(null)
  const [fillDraft, setFillDraft] = useState<number | null>(null)
  const listRef = useRef<HTMLDivElement>(null)
  const layer = doc?.activeLayer
  const rows = useMemo(() => (doc ? treeRows(doc.layers, collapsed) : []), [doc, doc?.version, collapsed])
  const toggle = (id: string) =>
    setCollapsed((c) => {
      const next = new Set(c)
      if (!next.delete(id)) next.add(id)
      return next
    })
  // The row under the pointer and which part of it: groups take a drop into their
  // middle half, other rows split at the midline. Below the last row means below it.
  const dropAt = (x: number, y: number): { row: TreeRow; zone: DropZone } | null => {
    const el = document.elementFromPoint(x, y)?.closest<HTMLElement>('.layer-row[data-id]')
    const row = el ? rows.find((r) => r.node.id === el.dataset.id) : rows[rows.length - 1]
    if (!row) return null
    if (!el) return { row, zone: 'below' }
    const box = el.getBoundingClientRect()
    const t = (y - box.top) / box.height
    if (row.node.kind === 'group') return { row, zone: t < 0.25 ? 'above' : t > 0.75 ? 'below' : 'into' }
    return { row, zone: t < 0.5 ? 'above' : 'below' }
  }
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
        <Dropdown<BlendMode | 'pass-through'>
          value={layer?.blend_mode ?? 'normal'}
          options={layer?.kind === 'group' ? [{ id: 'pass-through', label: 'Pass Through', group: 0 }, ...BLEND_MODES] : BLEND_MODES}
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
        <LockButtons />
        <span className="grow" />
        <span className="muted">Fill:</span>
        <Slider
          width={64}
          value={Math.round((fillDraft ?? layer?.fill ?? 1) * 100)}
          min={0}
          max={100}
          format={(v) => `${v}%`}
          onChange={(v) => setFillDraft(v / 100)}
          onCommit={(v) => {
            setFillDraft(null)
            if (layer) actions.setFill(layer.id, v / 100)
          }}
        />
      </div>
      <div className="layers-list" ref={listRef}>
        {rows.map((row) => {
          const node = row.node
          const group = node.kind === 'group'
          const active = node.id === doc!.activeLayerId
          const drop = dragging && dragging.over === node.id && dragging.id !== node.id ? `drop-${dragging.zone}` : ''
          return (
            <div
              key={node.id}
              data-id={node.id}
              className={['layer-row', group ? 'group' : '', active || doc!.selectedIds.has(node.id) ? 'active' : '', drop].join(' ')}
              onPointerDown={(e) => {
                if ((e.target as HTMLElement).closest('.layer-eye, .layer-disclosure')) return
                if (e.shiftKey) {
                  // Shift: everything between the active row and this one.
                  const ids = rows.map((r) => r.node.id)
                  const a = ids.indexOf(doc!.activeLayerId)
                  const b = ids.indexOf(node.id)
                  doc!.selectLayers(a < 0 ? [node.id] : ids.slice(Math.min(a, b), Math.max(a, b) + 1), node.id)
                  return
                }
                if (e.metaKey) {
                  // Cmd: add or remove this layer.
                  const next = new Set(doc!.selectedIds)
                  if (next.has(node.id) && next.size > 1) {
                    next.delete(node.id)
                    const rest = [...next]
                    doc!.selectLayers(rest, node.id === doc!.activeLayerId ? rest[rest.length - 1]! : doc!.activeLayerId)
                  } else doc!.selectLayers([...next, node.id], node.id)
                  return
                }
                doc!.setActive(node.id)
                const startY = e.clientY
                const move = (ev: PointerEvent) => {
                  if (Math.abs(ev.clientY - startY) < 4) return
                  const at = dropAt(ev.clientX, ev.clientY)
                  setDragging(at ? { id: node.id, over: at.row.node.id, zone: at.zone } : null)
                }
                const up = (ev: PointerEvent) => {
                  window.removeEventListener('pointermove', move)
                  window.removeEventListener('pointerup', up)
                  setDragging(null)
                  if (Math.abs(ev.clientY - startY) < 4) return
                  const at = dropAt(ev.clientX, ev.clientY)
                  const plan = at && planDrop(doc!.layers, node.id, at.row, at.zone, collapsed)
                  if (plan) actions.moveLayer(node.id, plan.parent, plan.index)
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
                  <span className="layer-folder">
                    <Icon name="folder" size={18} />
                  </span>
                </>
              ) : null}
              {group ? null : <span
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
                  <LayerThumb thumb={doc!.thumbs.get(node.id)} target={active && !!node.mask && !doc!.maskTarget} />
                )}
              </span>}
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
                <span className={isClipBase(doc!.layers, node) ? 'layer-name clip-base' : 'layer-name'}>{node.name}</span>
              )}
              {hasEffects(node.style) ? (
                <span className="layer-fx" title="Layer style. Double-click to edit it" onDoubleClick={(e) => {
                  e.stopPropagation()
                  doc!.setActive(node.id)
                  actions.openLayerStyle()
                }}>
                  fx
                </span>
              ) : null}
              <LockBadge node={node} />
              {(node.blend_mode !== 'normal' && node.blend_mode !== 'pass-through') || node.opacity < 1 ? (
                <span className="layer-badge">{node.opacity < 1 ? `${Math.round(node.opacity * 100)}%` : ''}</span>
              ) : null}
            </div>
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
            { label: 'Pattern…', disabled: true },
            'separator',
            ...LAYER_ADJUSTMENTS.map((kind) => ({ label: `${ADJUST_LABELS[kind]}…`, run: () => actions.newAdjustmentLayer(kind) })),
          ]}
          x={adding.x}
          y={adding.y}
          close={() => setAdding(null)}
        />
      ) : null}
      {context ? <LayerMenu id={context.id} x={context.x} y={context.y} close={() => setContext(null)} rename={setEditing} /> : null}
      <footer className="panel-footer">
        <button title="Link layers" aria-label="Link layers" disabled>
          <Icon name="link" size={15} />
        </button>
        <button
          title="Add a layer style"
          aria-label="Add a layer style"
          disabled={!layer}
          onPointerUp={(e) => {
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
          onPointerUp={(e) => actions.addMask(doc?.selection ? (e.altKey ? 'selection_inverse' : 'selection') : e.altKey ? 'hide_all' : 'reveal_all')}
        >
          <Icon name="mask" size={15} />
        </button>
        <button
          title="Create new fill or adjustment layer"
          aria-label="Create new fill or adjustment layer"
          disabled={!doc}
          onPointerUp={(e) => {
            const box = (e.currentTarget as HTMLElement).getBoundingClientRect()
            setAdding({ x: box.left, y: box.top - LAYER_ADJUSTMENTS.length * 24 - 8 })
          }}
        >
          <Icon name="adjust" size={15} />
        </button>
        <button title="Merge down (⌘E)" aria-label="Merge down" onPointerUp={() => actions.mergeDown()}>
          <Icon name="merge" size={15} />
        </button>
        <button title="Create a new group" aria-label="Create a new group" disabled={!doc} onPointerUp={() => actions.groupLayer(true)}>
          <Icon name="folder" size={15} />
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
  return <Panel id="layers" tabs={['Layers', 'Channels', 'Paths']} pages={[page, <ChannelsPage key="channels" />, <PathsPage key="paths" />]} grow />
}

// The Paths panel: one row per path with its outline; the selected one shows on the
// canvas and is what the Pen tool extends and the footer buttons act on.
function PathsPage() {
  const doc = useDoc()
  const active = useApp((s) => s.activePath)
  const [editing, setEditing] = useState<string | null>(null)
  if (!doc) return <div className="empty">No document</div>
  const paths = doc.snapshot.paths ?? []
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
            onDoubleClick={() => setEditing(p.id)}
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
              <span className={p.name === 'Work Path' ? 'channel-name work-path' : 'channel-name'}>{p.name}</span>
            )}
          </div>
        ))}
      </div>
      <footer className="channels-footer">
        <span className={chosen ? '' : 'disabled'} title="Fill path with foreground color" onPointerUp={() => chosen && actions.fillPath(chosen.id)}>
          <span className="path-fill-icon" />
        </span>
        <span className={chosen ? '' : 'disabled'} title="Stroke path with brush" onPointerUp={() => chosen && actions.strokePath(chosen.id)}>
          <span className="path-stroke-icon" />
        </span>
        <span className={chosen ? '' : 'disabled'} title="Load path as a selection" onPointerUp={(e) => chosen && actions.selectionFromPath(chosen.id, mode(e))}>
          <span className="load-channel-icon" />
        </span>
        <span className={doc.selection ? '' : 'disabled'} title="Make work path from selection" onPointerUp={() => doc.selection && actions.pathFromSelection()}>
          <Icon name="pen" size={14} />
        </span>
        <span className="disabled" title="Create new path (not available yet)">
          <Icon name="plus" size={15} />
        </span>
        <span className={chosen ? '' : 'disabled'} title="Delete current path" onPointerUp={() => chosen && actions.deletePath(chosen.id)}>
          <Icon name="trash" size={15} />
        </span>
      </footer>
    </>
  )
}

// A path's outline scaled into a 30 px thumbnail.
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

// The Channels panel: the composite and its red, green and blue, then the alpha channels
// and, in Quick Mask mode, the Quick Mask (protocol §5.15).
function ChannelsPage() {
  const doc = useDoc()
  const [picked, setPicked] = useState<string | null>(null)
  const [editing, setEditing] = useState<string | null>(null)
  // Thumbnails are read only while this page shows (each refresh reads the composite).
  const revision = doc?.snapshot.revision
  useEffect(() => {
    doc?.requestChannelThumbs()
  }, [doc, revision])
  if (!doc) return <div className="empty">No document</div>
  const alphas = doc.channels.filter((c) => !c.quick_mask)
  const quick = doc.quickMask
  const chosen = alphas.find((c) => c.id === picked) ?? null
  const colors = doc.colorThumbs
  const color = (key: string, name: string, keys: string, thumb: Thumb | undefined) => (
    <div key={key} className={['channel-row', !chosen && !quick ? 'active' : ''].join(' ')} onPointerDown={() => setPicked(null)}>
      <span className="layer-eye">
        <Icon name="eye" size={14} />
      </span>
      <span className="channel-thumb">
        <LayerThumb thumb={thumb} />
      </span>
      <span className="channel-name">{name}</span>
      <span className="channel-keys">{keys}</span>
    </div>
  )
  const mode = (e: { shiftKey: boolean; altKey: boolean }): SelectionMode => (e.shiftKey && e.altKey ? 'intersect' : e.shiftKey ? 'add' : e.altKey ? 'subtract' : 'replace')
  return (
    <>
      <div className="channels-list">
        {color('rgb', 'RGB', '⌘2', colors?.rgb)}
        {color('r', 'Red', '⌘3', colors?.r)}
        {color('g', 'Green', '⌘4', colors?.g)}
        {color('b', 'Blue', '⌘5', colors?.b)}
        {alphas.map((ch, i) => (
          <div
            key={ch.id}
            data-channel={ch.id}
            className={['channel-row', chosen?.id === ch.id ? 'active' : ''].join(' ')}
            onPointerDown={(e) => {
              if (e.metaKey) {
                actions.loadSelection(ch.id, mode(e))
                return
              }
              setPicked(ch.id)
            }}
            onDoubleClick={() => setEditing(ch.id)}
          >
            <span className="layer-eye off">
              <Icon name="eye" size={14} />
            </span>
            <span className="channel-thumb" title="Cmd-click: load the channel as a selection">
              <LayerThumb thumb={doc.channelThumbs.get(ch.id)} />
            </span>
            {editing === ch.id ? (
              <input
                className="layer-name-input"
                defaultValue={ch.name}
                autoFocus
                onKeyDown={(e) => {
                  if (e.key === 'Enter') {
                    actions.renameChannel(ch.id, (e.target as HTMLInputElement).value.trim())
                    setEditing(null)
                  }
                  if (e.key === 'Escape') setEditing(null)
                  e.stopPropagation()
                }}
                onBlur={(e) => {
                  actions.renameChannel(ch.id, e.target.value.trim())
                  setEditing(null)
                }}
              />
            ) : (
              <span className="channel-name">{ch.name}</span>
            )}
            <span className="channel-keys">{i < 4 ? `⌘${i + 6}` : ''}</span>
          </div>
        ))}
        {quick ? (
          <div key={quick.id} className="channel-row quick active" data-channel={quick.id}>
            <span className="layer-eye">
              <Icon name="eye" size={14} />
            </span>
            <span className="channel-thumb">
              <LayerThumb thumb={doc.channelThumbs.get(quick.id)} />
            </span>
            <span className="channel-name">Quick Mask</span>
          </div>
        ) : null}
      </div>
      <footer className="channels-footer">
        <span className={chosen ? '' : 'disabled'} title="Load channel as selection" onPointerUp={(e) => chosen && actions.loadSelection(chosen.id, mode(e))}>
          <span className="load-channel-icon" />
        </span>
        <span className={doc.selection && !quick ? '' : 'disabled'} title="Save selection as channel" onPointerUp={() => doc.selection && !quick && actions.saveSelection({ name: '' })}>
          <Icon name="mask" size={15} />
        </span>
        <span className="disabled" title="Create new channel (not available yet)">
          <Icon name="plus" size={15} />
        </span>
        <span
          className={chosen ? '' : 'disabled'}
          title="Delete current channel"
          onPointerUp={() => {
            if (!chosen) return
            actions.deleteChannel(chosen.id)
            setPicked(null)
          }}
        >
          <Icon name="trash" size={15} />
        </span>
      </footer>
    </>
  )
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
  if (!doc) return <Panel id="history" tabs={['History', 'Actions']} pages={[<div key="none" className="empty">No document</div>, <ActionsPage key="actions" />]} grow />
  const step = async (target: number) => {
    while (doc.historyCursor > target) if (!(await doc.undo())) break
    while (doc.historyCursor < target) if (!(await doc.redo())) break
  }
  // The left column sets the History Brush's source, as in Photoshop.
  const source = (i: number) => (
    <span
      className={doc.historySource === i ? 'history-source on' : 'history-source'}
      title="Sets the source for the history brush"
      onPointerUp={(e) => {
        e.stopPropagation()
        doc.historySource = i
        doc.changed()
      }}
    >
      {doc.historySource === i ? <Icon name="brush" size={11} /> : null}
    </span>
  )
  const page = (
    <div className="history-list" ref={listRef}>
        <div className={doc.historyCursor === 0 ? 'history-row snapshot active' : 'history-row snapshot'} onPointerUp={() => void step(0)}>
          {source(0)}
          <Icon name="image" size={13} />
          <span>{doc.snapshot.name}</span>
        </div>
        {doc.history.map((entry, i) => (
          <div
            key={entry.transaction_id + i}
            className={['history-row', i + 1 === doc.historyCursor ? 'active' : '', i + 1 > doc.historyCursor ? 'undone' : ''].join(' ')}
            onPointerUp={() => void step(i + 1)}
          >
            {source(i + 1)}
            <Icon name={entry.origin === 'agent' ? 'sparkles' : 'history'} size={13} />
            <span>{entry.label || 'Edit'}</span>
          </div>
        ))}
    </div>
  )
  return <Panel id="history" tabs={['History', 'Actions']} pages={[page, <ActionsPage key="actions" />]} grow />
}

type MenuEntry = { label: string; run?: () => void; disabled?: boolean } | 'separator'

function LayerMenu({ id, x, y, close, rename }: { id: string; x: number; y: number; close: () => void; rename: (id: string) => void }) {
  const doc = useDoc()
  const layer = doc?.layers.find((l) => l.id === id)
  const index = doc?.layers.findIndex((l) => l.id === id) ?? 0
  const group = layer?.kind === 'group'
  const adjustment = layer?.kind === 'adjustment'
  const noun = group ? 'Group' : 'Layer'
  const items: MenuEntry[] = [
    { label: 'Blending Options…', run: () => actions.openLayerStyle('blending'), disabled: group || adjustment },
    'separator',
    { label: `Duplicate ${noun}…`, run: () => actions.duplicateLayer() },
    { label: `Delete ${noun}`, run: () => actions.deleteLayer(id), disabled: (doc?.layers.length ?? 0) <= 1 },
    'separator',
    { label: `Rename ${noun}…`, run: () => rename(id) },
    { label: layer?.visible ? `Hide ${noun}` : `Show ${noun}`, run: () => layer && actions.setVisibility(id, !layer.visible) },
    'separator',
    { label: 'Group from Layers…', run: () => actions.groupLayer() },
    ...(group ? [{ label: 'Ungroup Layers', run: () => actions.ungroupLayer() }] : []),
    'separator',
    group ? { label: 'Merge Group', run: () => actions.mergeDown() } : { label: 'Merge Down', run: () => actions.mergeDown(), disabled: index <= 0 || adjustment },
    { label: 'Select Pixels', run: () => actions.selectLayerPixels(id), disabled: !layer || group || adjustment || layer.bounds.w <= 0 },
    ...(layer?.kind === 'text' ? [{ label: 'Rasterize Type', run: () => actions.rasterizeType(id) }] : []),
    ...(layer?.kind === 'shape' ? [{ label: 'Rasterize Shape', run: () => actions.rasterizeType(id) }] : []),
    ...(layer?.kind === 'fill' ? [{ label: 'Rasterize Fill Content', run: () => actions.rasterizeType(id) }] : []),
    'separator',
    layer?.mask
      ? { label: layer.mask.enabled ? 'Disable Layer Mask' : 'Enable Layer Mask', run: () => actions.enableMask(id, !layer.mask!.enabled) }
      : { label: 'Add Layer Mask', run: () => actions.addMask() },
    { label: 'Delete Layer Mask', run: () => actions.deleteMask(id), disabled: !layer?.mask },
    { label: 'Apply Layer Mask', run: () => actions.applyMask(id), disabled: !layer?.mask || group },
  ]
  return <PopupMenu items={items} x={x} y={y} close={close} />
}

function PopupMenu({ items, x, y, close }: { items: readonly MenuEntry[]; x: number; y: number; close: () => void }) {
  const height = items.length * 24
  return (
    <div className="context-backdrop" onPointerDown={close}>
      <div className="menu-list context-menu" style={{ left: Math.min(x, window.innerWidth - 210), top: Math.max(4, Math.min(y, window.innerHeight - height - 8)) }} onPointerDown={(e) => e.stopPropagation()}>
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
