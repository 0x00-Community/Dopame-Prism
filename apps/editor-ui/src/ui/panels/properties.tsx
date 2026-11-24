import { useEffect, useState } from 'react'
import * as actions from '../../core/actions.ts'
import { store, useDoc } from '../../core/store.ts'
import { ADJUST_LABELS, adjustmentOf, defaultAdjustment, LAYER_ADJUSTMENTS } from '../../core/adjustments.ts'
import { AdjustControls } from '../adjustControls.tsx'
import type { Adjustment, FillLayerWire, LayerNode, Rect, Rgb3 } from '../../core/types.ts'
import { patternThumb } from '../../core/patterns.ts'
import { Check, Dropdown, Field, Icon, ImageCanvas, NumberInput, Panel, Section, Slider } from '../widgets.tsx'
import { GradientField } from '../gradientField.tsx'
import { CharacterPage, ParagraphPage } from '../TypePanel.tsx'
import { ShapeStyleControls, useShapeTarget } from '../shapeStyle.tsx'
import { contentBounds, effectiveLocks, ownsPixels } from '../../core/layerTree.ts'


const SHAPE_ICONS = { ellipse: 'ellipseShape', rounded_rect: 'roundRectShape', rect: 'rectShape', polygon: 'polygonShape', line: 'lineShape' } as const

function AdjustmentProperties({ layer }: { layer: LayerNode }) {
  const committed = adjustmentOf(layer)!
  const [adj, setAdj] = useState<Adjustment>(committed)
  const [bins, setBins] = useState<Uint32Array | null>(null)
  const doc = useDoc()
  const committedKey = JSON.stringify(committed)
  useEffect(() => setAdj(committed), [committedKey])
  useEffect(() => {
    if (!doc) return
    let live = true
    void doc.histogram().then((h) => live && setBins(Uint32Array.from(h.l)))
    return () => {
      live = false
    }
  }, [doc, layer.id])
  const preview = (next: Adjustment) => {
    setAdj(next)
    doc?.previewAdjustment(layer.id, next)
  }
  return (
    <div className="props adjust-props">
      <div className="props-title">
        <Icon name="adjust" size={14} /> {ADJUST_LABELS[adj.kind]}
      </div>
      <div className="column adjust rows">
        <AdjustControls adj={adj} onChange={preview} onCommit={(next) => actions.commitAdjustment(layer.id, next)} bins={bins} width={170} />
      </div>
      <div className="props-actions">
        <button title="Reset to adjustment defaults" onPointerUp={() => actions.commitAdjustment(layer.id, defaultAdjustment(adj.kind))}>
          <Icon name="undo" size={14} />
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

const hex6 = (c: readonly number[]): string => '#' + c.slice(0, 3).map((v) => v.toString(16).padStart(2, '0')).join('')

function parseHex6(text: string): Rgb3 | null {
  const m = /^#?([0-9a-f]{6})$/i.exec(text.trim())
  if (!m) return null
  const v = parseInt(m[1]!, 16)
  return [(v >> 16) & 255, (v >> 8) & 255, v & 255]
}

export function HexColor({ value, onCommit }: { value: Rgb3; onCommit: (c: Rgb3) => void }) {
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
  if (fill.kind === 'pattern') return <PatternFillProperties layer={layer} fill={fill} />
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
        <GradientField value={fill} width={140} onChange={(g) => set({ ...fill, ...g })} />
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
        <Check label="" checked={fill.reverse} onChange={(reverse) => set({ ...fill, reverse })} />
      </div>
      <div className="props-sub">Fill layer · the gradient spans the canvas</div>
    </div>
  )
}

function ShapeProperties({ layer }: { layer: LayerNode }) {
  const shape = layer.shape!
  const line = shape.kind === 'line'
  const shown = () => ({
    w: String(Math.round(shape.w)),
    h: String(Math.round(shape.h)),
    x: String(Math.round(shape.x)),
    y: String(Math.round(shape.y)),
    a: String(Math.round((shape.angle ?? 0) * 10) / 10),
  })
  const [text, setText] = useState(shown)
  const target = useShapeTarget()
  const commit = () => {
    const base = shown()
    const read = (key: keyof typeof base, fallback: number, min: number) => {
      if (text[key] === base[key]) return fallback
      const n = Number(text[key])
      return Number.isFinite(n) && n >= min ? n : fallback
    }
    const spec = {
      ...shape,
      w: read('w', shape.w, line ? -1e6 : 1),
      h: read('h', shape.h, line ? -1e6 : 1),
      x: read('x', shape.x, -1e6),
      y: read('y', shape.y, -1e6),
      ...(line ? {} : { angle: read('a', shape.angle ?? 0, -360) }),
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
        onBlur={commit}
        onKeyDown={(e) => {
          if (e.key === 'Enter') commit()
          e.stopPropagation()
        }}
      />
    </>
  )
  const label = { ellipse: 'Ellipse', rounded_rect: 'Rounded Rectangle', rect: 'Rectangle', polygon: 'Polygon', line: 'Line' }[shape.kind]
  return (
    <div className="props">
      <div className="props-title">
        <Icon name={SHAPE_ICONS[shape.kind]} size={14} /> {label}
      </div>
      <div className="props-grid shape-grid">
        {field('w', 'W')}
        {field('h', 'H')}
        {field('x', 'X')}
        {field('y', 'Y')}
        {line ? null : field('a', '∠')}
      </div>
      <div className="props-heading">Appearance</div>
      <div className="shape-style-row">
        <ShapeStyleControls target={target} />
      </div>
    </div>
  )
}

function AdjustmentsPage() {
  const doc = useDoc()
  if (!doc) return <div className="empty">No document</div>
  return (
    <div className="adjustments-list">
      <span className="muted">Add an adjustment layer</span>
      {ADJUSTMENT_FAMILIES.map((family, i) => (
        <div key={i} className="adjustment-family">
          {LAYER_ADJUSTMENTS.filter((kind) => family.includes(kind) || (i === ADJUSTMENT_FAMILIES.length - 1 && !ADJUSTMENT_FAMILIES.some((f) => f.includes(kind)))).map((kind) => (
            <span key={kind} className="adjustment-add" title={`New ${ADJUST_LABELS[kind]} adjustment layer`} onPointerUp={() => actions.newAdjustmentLayer(kind)}>
              {ADJUST_LABELS[kind]}
            </span>
          ))}
        </div>
      ))}
    </div>
  )
}

const ADJUSTMENT_FAMILIES: ReadonlyArray<readonly string[]> = [
  ['brightness_contrast', 'levels', 'curves', 'exposure'],
  ['vibrance', 'hue_saturation', 'color_balance', 'black_white', 'photo_filter', 'channel_mixer'],
  ['invert', 'posterize', 'threshold', 'gradient_map', 'selective_color'],
]

export function PropertiesPanel() {
  const doc = useDoc()
  const layer = doc?.activeLayer
  const adjustments = <AdjustmentsPage key="adjustments" />
  if (doc && layer?.kind === 'shape' && layer.shape) {
    const page = <ShapeProperties key={`${layer.id}:${JSON.stringify(layer.shape)}`} layer={layer} />
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  if (doc && layer?.kind === 'smart' && layer.smart) {
    const s = layer.smart
    const sx = Math.hypot(s.matrix[0]!, s.matrix[3]!)
    const sy = Math.hypot(s.matrix[1]!, s.matrix[4]!)
    const angle = (Math.atan2(s.matrix[3]!, s.matrix[0]!) * 180) / Math.PI
    const page = (
      <div className="props" key={`${layer.id}:${s.version}`}>
        <div className="props-title">
          <Icon name="copy" size={14} /> Embedded Smart Object
        </div>
        <div className="props-grid fill-grid">
          <span>Contents</span>
          <span>
            {s.w} × {s.h} px
          </span>
          <span>Scale</span>
          <span>
            {(sx * 100).toFixed(1)}% × {(sy * 100).toFixed(1)}%
          </span>
          <span>Angle</span>
          <span>{angle.toFixed(1)}°</span>
        </div>
        <div className="props-sub">Transforms resample the embedded contents, so scaling down and back up loses nothing. Rasterize to paint on it.</div>
      </div>
    )
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  if (doc && layer?.kind === 'fill' && layer.fill_layer) {
    const page = <FillProperties key={`${layer.id}:${JSON.stringify(layer.fill_layer)}`} layer={layer} />
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  if (doc && layer?.mask && doc.maskTarget && layer.kind !== 'adjustment') {
    const page = <MaskProperties key={layer.id} layer={layer} />
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  if (doc && layer?.kind === 'adjustment') {
    const page = <AdjustmentProperties key={layer.id} layer={layer} />
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  const box = layer ? contentBounds(layer) : { x: 0, y: 0, w: 0, h: 0 }
  const editable = !!layer && doc ? ownsPixels(layer) && box.w > 0 && box.h > 0 && !effectiveLocks(doc.layers, layer.id).position : false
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
          {layer && editable ? (
            <>
              <Section id="props.transform" title="Transform">
                <TransformFields id={layer.id} box={box} />
              </Section>
              {layer.kind === 'text' ? (
                <>
                  <Section id="props.character" title="Character">
                    <CharacterPage embedded />
                  </Section>
                  <Section id="props.paragraph" title="Paragraph">
                    <ParagraphPage embedded />
                  </Section>
                </>
              ) : null}
            </>
          ) : (
            <div className="props-grid">
              <span>W</span>
              <span>{layer && box.w > 0 ? box.w : doc.snapshot.width} px</span>
              <span>H</span>
              <span>{layer && box.h > 0 ? box.h : doc.snapshot.height} px</span>
              <span>X</span>
              <span>{layer ? box.x : 0} px</span>
              <span>Y</span>
              <span>{layer ? box.y : 0} px</span>
            </div>
          )}
          <div className="props-sub">
            Canvas {doc.snapshot.width} × {doc.snapshot.height} · RGB/8 · {doc.snapshot.color?.profile?.name ?? doc.snapshot.working_color_space}
          </div>
        </div>
      )}
    </>
  )
  return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
}

function MaskProperties({ layer }: { layer: LayerNode }) {
  const mask = layer.mask!
  const [density, setDensity] = useState(Math.round((mask.density ?? 1) * 100))
  const [feather, setFeather] = useState(Math.round((mask.feather ?? 0) * 10) / 10)
  useEffect(() => setDensity(Math.round((mask.density ?? 1) * 100)), [mask.density])
  useEffect(() => setFeather(Math.round((mask.feather ?? 0) * 10) / 10), [mask.feather])
  return (
    <div className="props mask-props">
      <div className="props-title">
        <Icon name="mask" size={14} /> Masks
      </div>
      <div className="props-sub">Pixel Mask{mask.enabled ? '' : ' (disabled)'}</div>
      <Field label="Density:">
        <Slider
          value={density}
          min={0}
          max={100}
          format={(v) => `${v}%`}
          onChange={(v) => {
            setDensity(v)
            actions.previewMaskProperties(layer.id, { density: v / 100 })
          }}
          onCommit={(v) => actions.commitMaskProperties(layer.id, { density: v / 100 })}
        />
      </Field>
      <Field label="Feather:">
        <Slider
          value={feather}
          min={0}
          max={250}
          step={0.1}
          format={(v) => `${v.toFixed(1)} px`}
          onChange={(v) => {
            setFeather(v)
            actions.previewMaskProperties(layer.id, { feather: v })
          }}
          onCommit={(v) => actions.commitMaskProperties(layer.id, { feather: v })}
        />
      </Field>
      <div className="props-sub">Refine:</div>
      <div className="props-buttons">
        <button
          onClick={() => {
            actions.selectionFromMask(layer.id, 'replace')
            store.set({ dialog: 'selectAndMask' })
          }}
        >
          Select and Mask…
        </button>
        <button onClick={() => store.set({ dialog: 'colorRange' })}>Color Range…</button>
        <button onClick={() => actions.invertMask(layer.id)}>Invert</button>
      </div>
      <div className="props-actions">
        <button title="Load selection from mask" onClick={() => actions.selectionFromMask(layer.id, 'replace')}>
          <Icon name="marquee" size={14} />
        </button>
        <button title="Apply mask" onClick={() => actions.applyMask(layer.id)}>
          <Icon name="merge" size={14} />
        </button>
        <button title={mask.enabled ? 'Disable mask' : 'Enable mask'} onClick={() => actions.enableMask(layer.id, !mask.enabled)}>
          <Icon name={mask.enabled ? 'eye' : 'eyeOff'} size={14} />
        </button>
        <button title="Delete mask" onClick={() => actions.deleteMask(layer.id)}>
          <Icon name="trash" size={14} />
        </button>
      </div>
    </div>
  )
}

function TransformFields({ id, box }: { id: string; box: Rect }) {
  const [linked, setLinked] = useState(false)
  const place = (next: Partial<Rect>) => actions.placeLayer(id, box, { ...box, ...next })
  const setW = (w: number) => place(linked ? { w, h: Math.max(1, Math.round((box.h * w) / box.w)) } : { w })
  const setH = (h: number) => place(linked ? { h, w: Math.max(1, Math.round((box.w * h) / box.h)) } : { h })
  return (
    <div className="props-transform">
      <span className="muted">W</span>
      <NumberInput value={box.w} min={1} max={65536} unit="px" onChange={setW} />
      <span className={linked ? 'props-link on' : 'props-link'} title="Link width and height" onPointerDown={() => setLinked(!linked)}>
        <Icon name="link" size={12} />
      </span>
      <span className="muted">H</span>
      <NumberInput value={box.h} min={1} max={65536} unit="px" onChange={setH} />
      <span className="muted">X</span>
      <NumberInput value={box.x} min={-65536} max={65536} unit="px" onChange={(x) => place({ x })} />
      <span />
      <span className="muted">Y</span>
      <NumberInput value={box.y} min={-65536} max={65536} unit="px" onChange={(y) => place({ y })} />
    </div>
  )
}

function PatternFillProperties({ layer, fill }: { layer: LayerNode; fill: Extract<FillLayerWire, { kind: 'pattern' }> }) {
  const patterns = store.state.patterns
  const scale = fill.scale ?? 100
  return (
    <div className="props">
      <div className="props-title">
        <Icon name="image" size={14} /> Pattern Fill
      </div>
      <div className="props-grid fill-grid">
        <span>Pattern</span>
        <span className="pattern-picker">
          {patterns.map((p) => (
            <span
              key={p.id}
              className="pattern-swatch"
              title={`${p.name} (${p.w} × ${p.h})`}
              onPointerUp={() => actions.updateFillLayer(layer.id, { kind: 'pattern', w: p.w, h: p.h, scale, binary_index: 0 }, p.rgba)}
            >
              <ImageCanvas width={24} height={24} data={patternThumb(p, 24)} />
            </span>
          ))}
        </span>
        <span>Scale</span>
        <input
          className="props-input"
          defaultValue={String(scale)}
          onBlur={(e) => {
            const v = Math.round(Number(e.target.value))
            if (Number.isFinite(v) && v !== scale) actions.updateFillLayer(layer.id, { kind: 'pattern', w: fill.w, h: fill.h, scale: Math.min(1000, Math.max(1, v)) })
          }}
          onKeyDown={(e) => {
            if (e.key === 'Enter') (e.target as HTMLInputElement).blur()
            e.stopPropagation()
          }}
        />
        <span>Tile</span>
        <span>
          {fill.w} × {fill.h} px
        </span>
      </div>
      <div className="props-sub">Pattern fill layer · tiles from the canvas origin; scale resamples the tile</div>
    </div>
  )
}
