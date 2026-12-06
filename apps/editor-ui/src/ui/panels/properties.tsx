import { modeLabel } from '../../model/color.ts'
import { useEffect, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { bitDepth } from '../../model/colorProfile.ts'
import { store, useApp, useDoc } from '../../state/store.ts'
import { ADJUST_LABELS, adjustmentOf, defaultAdjustment, LAYER_ADJUSTMENTS } from '../../model/adjustments.ts'
import { AdjustControls } from '../widgets/adjustControls.tsx'
import type { Adjustment, FillLayerWire, GradientStyleName, LayerNode, Rect } from '../../model/types.ts'
import { patternThumb } from '../../model/patterns.ts'
import { Check, ColorField, Dropdown, Field, Icon, ImageCanvas, NumberField, Panel, Section, Slider } from '../widgets/widgets.tsx'
import { GradientField, GradientMethod } from '../widgets/gradientField.tsx'
import { GRADIENT_STYLE_OPTIONS } from '../dialogs/layer/styleFields.tsx'
import { CharacterPage, ParagraphPage } from './type.tsx'
import { ShapeStyleControls, useShapeTarget } from '../widgets/shapeStyle.tsx'
import { contentBounds, effectiveLocks, ownsPixels } from '../../model/layerTree.ts'


const SHAPE_ICONS = { ellipse: 'ellipseShape', rounded_rect: 'roundRectShape', rect: 'rectShape', polygon: 'polygonShape', line: 'lineShape', triangle: 'triangleShape' } as const

function AdjustmentProperties({ layer }: { layer: LayerNode }) {
  const committed = adjustmentOf(layer)!
  const [adj, setAdj] = useState<Adjustment>(committed)
  const [bins, setBins] = useState<actions.ChannelBins | null>(null)
  const doc = useDoc()
  const committedKey = JSON.stringify(committed)
  useEffect(() => setAdj(committed), [committedKey])
  useEffect(() => {
    if (!doc) return
    let live = true
    void actions.compositeHistogram().then((h) => live && setBins(h))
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
          <ColorField value={fill.color} live={false} onChange={(color) => set({ ...fill, color })} />
        </div>
        <div className="props-sub">Fill layer · covers the canvas; paint its mask to shape it</div>
      </div>
    )
  }
  if (fill.kind === 'pattern') return <PatternFillProperties layer={layer} fill={fill} />
  const number = (label: string, value: number, min: number, max: number, apply: (v: number) => FillLayerWire) => (
    <>
      <span>{label}</span>
      <NumberField className="props-input" value={value} min={min} max={max} onChange={(v) => set(apply(v))} />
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
        <span>Method</span>
        <GradientMethod value={fill.interpolation} onChange={(interpolation) => set({ ...fill, interpolation })} />
        <span>Style</span>
        <Dropdown<GradientStyleName>
          value={fill.style}
          options={GRADIENT_STYLE_OPTIONS}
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
  const target = useShapeTarget()
  const field = (key: 'w' | 'h' | 'x' | 'y' | 'angle', label: string) => {
    const signed = line || key === 'x' || key === 'y'
    return (
      <>
        <span>{label}</span>
        <NumberField
          className="props-input"
          value={key === 'angle' ? Math.round((shape.angle ?? 0) * 10) / 10 : Math.round(shape[key])}
          min={key === 'angle' ? -360 : signed ? -1e6 : 1}
          max={key === 'angle' ? 360 : 1e6}
          step={key === 'angle' ? 0.1 : 1}
          onChange={(v) => actions.updateShape(layer.id, { ...shape, [key]: v })}
        />
      </>
    )
  }
  const label = { ellipse: 'Ellipse', rounded_rect: 'Rounded Rectangle', rect: 'Rectangle', polygon: 'Polygon', line: 'Line', triangle: 'Triangle' }[shape.kind]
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
        {line ? null : field('angle', '∠')}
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
  const activePath = useApp((s) => s.activePath)
  const adjustments = <AdjustmentsPage key="adjustments" />
  if (doc && layer?.vector_mask && actions.vectorMaskTargeted(doc, activePath)) {
    const page = <MaskProperties key={`${layer.id}:vector`} layer={layer} vector />
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  if (doc && layer?.kind === 'shape' && layer.shape) {
    const page = <ShapeProperties key={`${layer.id}:${JSON.stringify(layer.shape)}`} layer={layer} />
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  if (doc && layer?.kind === 'smart' && layer.smart) {
    const s = layer.smart
    const sx = Math.hypot(s.matrix[0]!, s.matrix[3]!)
    const sy = Math.hypot(s.matrix[1]!, s.matrix[4]!)
    const angle = (Math.atan2(s.matrix[3]!, s.matrix[0]!) * 180) / Math.PI
    const link = s.file?.linked ? s.file.name || s.file.id : null
    const page = (
      <div className="props" key={`${layer.id}:${s.version}`}>
        <div className="props-title">
          <Icon name="copy" size={14} /> {link ? 'Linked Smart Object' : 'Embedded Smart Object'}
        </div>
        <div className="props-grid fill-grid">
          {link ? (
            <>
              <span>Linked to</span>
              <span>{link} (not available)</span>
            </>
          ) : null}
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
        <div className="props-sub">
          {link
            ? 'The linked file is not in the document, so transforms resample the cached pixels and Edit Contents is not available. Rasterize to paint on it.'
            : 'Transforms resample the embedded contents, so scaling down and back up loses nothing. Rasterize to paint on it.'}
        </div>
      </div>
    )
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  if (doc && layer?.kind === 'fill' && layer.fill_layer) {
    const page = <FillProperties key={`${layer.id}:${JSON.stringify(layer.fill_layer)}`} layer={layer} />
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  if (doc && layer?.mask && doc.maskTarget && !doc.filterMaskTarget && layer.kind !== 'adjustment') {
    const page = <MaskProperties key={layer.id} layer={layer} />
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  if (doc && layer?.kind === 'adjustment') {
    const page = <AdjustmentProperties key={layer.id} layer={layer} />
    return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
  }
  const box = layer?.artboard ? layer.artboard.rect : layer ? contentBounds(layer) : { x: 0, y: 0, w: 0, h: 0 }
  const editable = !!layer && doc ? ownsPixels(layer) && box.w > 0 && box.h > 0 && !effectiveLocks(doc.layers, layer.id).position : false
  const page = (
    <>
      {!doc ? (
        <div className="empty">No document</div>
      ) : (
        <div className="props">
          <div className="props-title">
            <Icon name={layer?.artboard ? 'artboard' : layer?.kind === 'text' ? 'type' : layer?.kind === 'group' ? 'folder' : 'image'} size={14} />{' '}
            {layer ? (layer.artboard ? 'Artboard' : layer.kind === 'text' ? 'Type Layer' : layer.kind === 'group' ? 'Group' : 'Pixel Layer') : 'Document'}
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
            Canvas {doc.snapshot.width} × {doc.snapshot.height} · {modeLabel(doc.snapshot.color_mode, bitDepth(doc.snapshot.color))} · {doc.snapshot.color?.profile?.name ?? doc.snapshot.working_color_space}
          </div>
        </div>
      )}
    </>
  )
  return <Panel id="properties" tabs={['Properties', 'Adjustments']} pages={[page, adjustments]} />
}

interface MaskControls {
  readonly title: string
  readonly enabled: boolean
  readonly density: number
  readonly feather: number
  readonly preview: (props: { density?: number; feather?: number }) => void
  readonly commit: (props: { density?: number; feather?: number }) => void
  readonly select: () => void
  readonly apply: { readonly title: string; readonly run: () => void }
  readonly enable: (on: boolean) => void
  readonly remove: () => void
}

function maskControls(layer: LayerNode, vector: boolean): MaskControls {
  if (vector) {
    const m = layer.vector_mask!
    return {
      title: 'Vector Mask',
      enabled: m.enabled,
      density: m.density,
      feather: m.feather,
      preview: (p) => actions.previewVectorMaskProperties(layer.id, p),
      commit: (p) => actions.commitVectorMaskProperties(layer.id, p),
      select: () => actions.selectionFromPath(actions.vectorMaskPathId(layer.id), 'replace'),
      apply: { title: 'Rasterize vector mask', run: () => actions.rasterizeVectorMask(layer.id) },
      enable: (on) => actions.enableVectorMask(layer.id, on),
      remove: () => actions.deleteVectorMask(layer.id),
    }
  }
  const m = layer.mask!
  return {
    title: 'Pixel Mask',
    enabled: m.enabled,
    density: m.density ?? 1,
    feather: m.feather ?? 0,
    preview: (p) => actions.previewMaskProperties(layer.id, p),
    commit: (p) => actions.commitMaskProperties(layer.id, p),
    select: () => actions.selectionFromMask(layer.id, 'replace'),
    apply: { title: 'Apply mask', run: () => actions.applyMask(layer.id) },
    enable: (on) => actions.enableMask(layer.id, on),
    remove: () => actions.deleteMask(layer.id),
  }
}

function MaskProperties({ layer, vector = false }: { layer: LayerNode; vector?: boolean }) {
  const mask = maskControls(layer, vector)
  const [density, setDensity] = useState(Math.round(mask.density * 100))
  const [feather, setFeather] = useState(Math.round(mask.feather * 10) / 10)
  useEffect(() => setDensity(Math.round(mask.density * 100)), [mask.density])
  useEffect(() => setFeather(Math.round(mask.feather * 10) / 10), [mask.feather])
  return (
    <div className="props mask-props">
      <div className="props-title">
        <Icon name="mask" size={14} /> Masks
      </div>
      <div className="props-sub">
        {mask.title}
        {mask.enabled ? '' : ' (disabled)'}
      </div>
      <Field label="Density:">
        <Slider
          value={density}
          min={0}
          max={100}
          format={(v) => `${v}%`}
          onChange={(v) => {
            setDensity(v)
            mask.preview({ density: v / 100 })
          }}
          onCommit={(v) => mask.commit({ density: v / 100 })}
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
            mask.preview({ feather: v })
          }}
          onCommit={(v) => mask.commit({ feather: v })}
        />
      </Field>
      {vector ? null : (
        <>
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
        </>
      )}
      <div className="props-actions">
        <button title={vector ? 'Load selection from vector mask' : 'Load selection from mask'} onClick={mask.select}>
          <Icon name="marquee" size={14} />
        </button>
        <button title={mask.apply.title} onClick={mask.apply.run}>
          <Icon name="merge" size={14} />
        </button>
        <button title={mask.enabled ? 'Disable mask' : 'Enable mask'} onClick={() => mask.enable(!mask.enabled)}>
          <Icon name={mask.enabled ? 'eye' : 'eyeOff'} size={14} />
        </button>
        <button title="Delete mask" onClick={mask.remove}>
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
      <NumberField label="Width" value={box.w} min={1} max={65536} unit="px" onChange={setW} />
      <span className={linked ? 'props-link on' : 'props-link'} role="button" aria-label="Link width and height" aria-pressed={linked} title="Link width and height" onPointerDown={() => setLinked(!linked)}>
        <Icon name="link" size={12} />
      </span>
      <span className="muted">H</span>
      <NumberField label="Height" value={box.h} min={1} max={65536} unit="px" onChange={setH} />
      <span className="muted">X</span>
      <NumberField label="X" value={box.x} min={-65536} max={65536} unit="px" onChange={(x) => place({ x })} />
      <span />
      <span className="muted">Y</span>
      <NumberField label="Y" value={box.y} min={-65536} max={65536} unit="px" onChange={(y) => place({ y })} />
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
        <NumberField
          className="props-input"
          value={scale}
          min={1}
          max={1000}
          unit="%"
          onChange={(v) => actions.updateFillLayer(layer.id, { kind: 'pattern', w: fill.w, h: fill.h, scale: v })}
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
