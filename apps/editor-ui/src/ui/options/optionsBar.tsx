import { useLayoutEffect, useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { GRADIENT_INTERPOLATIONS, GRADIENT_KINDS, gradientSwatch, twoStop, type GradientInterpolation } from '../../model/gradient.ts'
import { isTypeTool, isVerticalTypeTool, resetToolSettings, store, useApp, useDoc, type ColorReplaceSettings } from '../../state/store.ts'
import type { ReplaceMode } from '../../model/ops.ts'
import { PopupMenu } from '../widgets/popupMenu.tsx'
import { Check, Dropdown, Field, Icon, ImageCanvas, NumberField, Slider } from '../widgets/widgets.tsx'
import { TOOLS } from '../app/toolDefs.ts'
import { Popover } from '../widgets/popover.tsx'
import { SYMMETRY_TOOLS } from '../../paint/symmetry.ts'
import { SymmetryMenu } from './symmetryMenu.tsx'
import { SmoothingMenu } from './smoothingMenu.tsx'
import { BLEND_MODES, type BlendMode } from '../../model/types.ts'
import type { PaintMode } from '../../state/store.ts'

const PAINT_MODES: readonly { id: PaintMode; label: string; group?: number }[] = [
  ...BLEND_MODES.filter((m) => m.group === 0),
  { id: 'behind', label: 'Behind', group: 0 },
  { id: 'clear', label: 'Clear', group: 0 },
  ...BLEND_MODES.filter((m) => m.group !== 0),
]
import { MixerOptions } from './mixerOptions.tsx'
import { allShapes } from '../../state/presets/customShapes.ts'
import { ShapeGrid, ShapeIcon } from '../widgets/shapeGrid.tsx'
import { BrushPicker } from './brushPicker.tsx'
import { ToolPresetPicker } from '../panels/toolPresets.tsx'
import { RulerOptions } from './rulerOptions.tsx'
import { GradientPicker } from './gradientPicker.tsx'
import { SelectionModes, SelectSubjectButton } from './selectionModes.tsx'
import { TypeOptions } from './typeOptions.tsx'
import { ArtboardOptions } from './artboardOptions.tsx'
import { WARP_STYLES, type WarpStyle } from '../../model/geometry/warp.ts'
import { isBrushTool } from '../viewport/gestures/paint.ts'
import { floatingPanels } from '../../state/panels.ts'
import { ShapeStyleControls, useShapeTarget } from '../widgets/shapeStyle.tsx'
import { OverflowStrip } from './overflow.tsx'

const STYLE_SIZES = { normal: {}, ratio: { styleW: 1, styleH: 1 }, size: { styleW: 64, styleH: 64 } } as const

const PATH_TOOLS = new Set(['pen', 'freeformPen', 'curvaturePen', 'addAnchor', 'deleteAnchor', 'convertPoint', 'pathSelect', 'directSelect'])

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

const KIND_ICONS = new Map(GRADIENT_KINDS.map(([k]) => [k, gradientSwatch(18, 18, twoStop([0, 0, 0, 255], [255, 255, 255, 255]), k)]))

function TextOrientationToggle() {
  const vertical = useApp((s) => {
    const layer = s.textEdit ? null : store.doc?.activeLayer
    return s.textEdit ? !!s.textEdit.spec.vertical : layer?.kind === 'text' ? !!layer.text?.vertical : isVerticalTypeTool(s.tool)
  })
  return (
    <button
      className={vertical ? 'icon-button on rot90' : 'icon-button rot90'}
      title="Toggle text orientation"
      aria-label="Toggle text orientation"
      aria-pressed={vertical}
      onClick={() => actions.toggleTextOrientation()}
    >
      <Icon name="type" size={14} />
    </button>
  )
}

function PressureToggle({ icon, on, label, onChange }: { icon: 'pressureOpacity' | 'pressureSize'; on: boolean; label: string; onChange: (v: boolean) => void }) {
  return (
    <button className={on ? 'icon-button on' : 'icon-button'} title={`${label} (when off, Brush Settings controls pressure)`} aria-label={label} aria-pressed={on} onClick={() => onChange(!on)}>
      <Icon name={icon} size={15} />
    </button>
  )
}

export function OptionsBar() {
  return (
    <OverflowStrip>{(measure) => <OptionsBody onLayout={measure} />}</OverflowStrip>
  )
}

function OptionsBody({ onLayout }: { onLayout: () => void }) {
  useLayoutEffect(onLayout)
  const tool = useApp((s) => s.tool)
  const brush = useApp((s) => (s.tool === 'eraser' || s.tool === 'backgroundEraser' ? s.eraser : s.brush))
  const bge = useApp((s) => s.bgEraser)
  const setBge = (patch: Partial<typeof bge>) => store.set((s) => ({ bgEraser: { ...s.bgEraser, ...patch } }))
  const bucket = useApp((s) => s.bucket)
  const magic = useApp((s) => s.magicEraser)
  const patch = useApp((s) => s.patch)
  const caMove = useApp((s) => s.caMove)
  const spot = useApp((s) => s.spot)
  const removeOpts = useApp((s) => s.remove)
  const removeDraft = useApp((s) => s.removeDraft)
  const redEye = useApp((s) => s.redEye)
  const cloneAligned = useApp((s) => s.cloneAligned)
  const tone = useApp((s) => s.tone)
  const focus = useApp((s) => s.focus)
  const cloneSource = useApp((s) => s.cloneSource)
  const gradient = useApp((s) => s.gradient)
  const select = useApp((s) => s.select)
  const crop = useApp((s) => s.crop)
  const cropDelete = useApp((s) => s.cropDelete)
  const wand = useApp((s) => s.wand)
  const objectSel = useApp((s) => s.objectSel)
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const doc = useDoc()
  const transform = useApp((s) => s.transform)
  const warp = useApp((s) => s.warp)
  const tilt = useApp((s) => s.tiltShift)
  const iris = useApp((s) => s.iris)
  const puppet = useApp((s) => s.puppet)
  const persp = useApp((s) => s.perspWarp)
  const ca = useApp((s) => s.caFill)
  const sm = useApp((s) => s.selectMask)
  const field = useApp((s) => s.fieldBlur)
  const eyedrop = useApp((s) => s.eyedropper)
  const moveOptions = useApp((s) => s.moveOptions)
  const zoomOut = useApp((s) => s.zoomOut)
  const eraserMode = useApp((s) => s.eraserMode)
  const pencilAutoErase = useApp((s) => s.pencilAutoErase)
  const eraseToHistory = useApp((s) => s.eraseToHistory)
  const cropRatio = useApp((s) => s.cropRatio)
  const activePath = useApp((s) => s.activePath)
  const [chip, setChip] = useState<{ x: number; y: number } | null>(null)
  const def = TOOLS.find((t) => t.id === tool)
  if (field) {
    const pin = field.pins[field.selected]
    return (
      <div className="options-bar">
        <span className="options-tool" title="Field Blur">
          <Icon name="droplet" size={16} />
        </span>
        <span className="options-divider" />
        <Field label="Blur:">
          <Slider value={Math.round(pin?.blur ?? 0)} min={0} max={500} format={(v) => `${v} px`} onChange={(b) => actions.setFieldPinBlur(b)} width={160} />
        </Field>
        <span className="field-static">Click to add a pin, drag to move, Option-click to remove; Blur sets the selected pin</span>
        <span className="grow" />
        <button className="small" title="Cancel (Esc)" onPointerUp={() => actions.cancelFieldBlur()}>
          <Icon name="x" size={13} />
        </button>
        <button className="small primary" title="OK (Enter)" onPointerUp={() => actions.commitFieldBlur()}>
          <Icon name="check" size={13} />
        </button>
      </div>
    )
  }
  if (sm) {
    return (
      <div className="options-bar">
        <span className="segmented" role="radiogroup" aria-label="Select and Mask tool">
          <button className={sm.tool === 'refine' ? 'small on' : 'small'} role="radio" aria-checked={sm.tool === 'refine'} title="Refine Edge Brush Tool (R)" onClick={() => actions.setSelectMask({ tool: 'refine' })}>
            <Icon name="brushCleaning" size={14} /> Refine Edge
          </button>
          <button className={sm.tool === 'brush' ? 'small on' : 'small'} role="radio" aria-checked={sm.tool === 'brush'} title="Brush Tool (B)" onClick={() => actions.setSelectMask({ tool: 'brush' })}>
            <Icon name="brush" size={14} /> Brush
          </button>
        </span>
        <span className="options-divider" />
        <span className="segmented" role="radiogroup" aria-label="Brush mode">
          <button className={sm.mode === 'add' ? 'small on' : 'small'} role="radio" aria-checked={sm.mode === 'add'} title="Expand detection area / add to selection" onClick={() => actions.setSelectMask({ mode: 'add' })}>
            <Icon name="plus" size={13} />
          </button>
          <button className={sm.mode === 'subtract' ? 'small on' : 'small'} role="radio" aria-checked={sm.mode === 'subtract'} disabled={sm.tool === 'refine'} title="Subtract from selection (Option)" onClick={() => actions.setSelectMask({ mode: 'subtract' })}>
            <Icon name="minus" size={13} />
          </button>
        </span>
        <Field label="Size:">
          <Slider value={sm.size} min={1} max={1000} format={(v) => `${v} px`} onChange={(size) => actions.setSelectMask({ size })} width={130} />
        </Field>
        <button className="small" disabled={sm.strokes.length === 0} title="Remove the last stroke (⌘Z)" onClick={() => actions.undoSelectMaskStroke()}>
          <Icon name="undo" size={13} />
        </button>
        <span className="options-note muted">{sm.tool === 'refine' ? 'Paint over hair or fur to widen the refined edge' : 'Paint to add to the selection · Option subtracts'}</span>
      </div>
    )
  }
  if (ca) {
    return (
      <div className="options-bar">
        <span className="options-tool" title="Content-Aware Fill">
          <Icon name="patch" size={16} />
        </span>
        <span className="options-divider" />
        <Field label="Sampling Area:">
          <Dropdown<'auto' | 'rectangular' | 'custom'>
            value={ca.sampling}
            options={[
              { id: 'auto', label: 'Auto' },
              { id: 'rectangular', label: 'Rectangular' },
              { id: 'custom', label: 'Custom' },
            ]}
            width={120}
            onChange={(sampling) => actions.updateContentAwareFill({ sampling })}
          />
        </Field>
        <Field label="Brush:">
          <NumberField label="Sampling brush size" value={ca.brush} min={1} max={500} unit="px" onChange={(brush) => actions.updateContentAwareFill({ brush })} />
        </Field>
        <Field label="Output To:">
          <Dropdown<'current' | 'new_layer'>
            value={ca.output}
            options={[
              { id: 'current', label: 'Current Layer' },
              { id: 'new_layer', label: 'New Layer' },
            ]}
            width={130}
            onChange={(output) => actions.updateContentAwareFill({ output })}
          />
        </Field>
        <button className="small" onClick={() => actions.previewContentAwareFill()}>
          Preview
        </button>
        <span className="field-static muted">Paint the green sampling area · ⌥ subtracts</span>
        <span className="grow" />
        <button className="small" title="Cancel (Esc)" onPointerUp={() => actions.cancelContentAwareFill()}>
          <Icon name="x" size={13} />
        </button>
        <button className="small primary" title="OK (Enter)" onPointerUp={() => actions.commitContentAwareFill()}>
          <Icon name="check" size={13} />
        </button>
      </div>
    )
  }
  if (persp) {
    return (
      <div className="options-bar">
        <span className="options-tool" title="Perspective Warp">
          <Icon name="perspectiveCrop" size={16} />
        </span>
        <span className="options-divider" />
        <span className="segmented" role="radiogroup" aria-label="Perspective Warp mode">
          {(['layout', 'warp'] as const).map((m) => (
            <button key={m} className={persp.mode === m ? 'small on' : 'small'} role="radio" aria-checked={persp.mode === m} onClick={() => actions.setPerspectiveWarpMode(m)}>
              {m === 'layout' ? 'Layout' : 'Warp'}
            </button>
          ))}
        </span>
        <Field label="Planes:">
          <span className="field-static">{persp.planes.length}</span>
        </Field>
        <span className="field-static">{persp.mode === 'layout' ? 'Drag to draw a plane; drag corners to fit it; new planes snap to existing corners' : 'Drag corners to change the perspective'}</span>
        <span className="grow" />
        <button className="small" title="Cancel (Esc)" onPointerUp={() => actions.cancelPerspectiveWarp()}>
          <Icon name="x" size={13} />
        </button>
        <button className="small primary" title="OK (Enter)" onPointerUp={() => actions.commitPerspectiveWarp()}>
          <Icon name="check" size={13} />
        </button>
      </div>
    )
  }
  if (puppet) {
    return (
      <div className="options-bar">
        <span className="options-tool" title="Puppet Warp">
          <Icon name="pointer" size={16} />
        </span>
        <span className="options-divider" />
        <Field label="Mode:">
          <span className="field-static">Rigid</span>
        </Field>
        <Field label="Pins:">
          <span className="field-static">{puppet.pins.length}</span>
        </Field>
        <span className="field-static">Click to add a pin, drag a pin to bend, Option-click a pin to remove it</span>
        <span className="grow" />
        <button className="small" title="Cancel (Esc)" onPointerUp={() => actions.cancelPuppetWarp()}>
          <Icon name="x" size={13} />
        </button>
        <button className="small primary" title="OK (Enter)" onPointerUp={() => actions.commitPuppetWarp()}>
          <Icon name="check" size={13} />
        </button>
      </div>
    )
  }
  if (iris) {
    return (
      <div className="options-bar">
        <span className="options-tool" title="Iris Blur">
          <Icon name="droplet" size={16} />
        </span>
        <span className="options-divider" />
        <Field label="Blur:">
          <Slider value={Math.round(iris.blur)} min={0} max={500} format={(v) => `${v} px`} onChange={(blur) => actions.updateIrisBlur({ blur })} width={160} />
        </Field>
        <span className="field-static">Drag the pin to move, the white dots to resize and set the sharp area, the blue dot to rotate</span>
        <span className="grow" />
        <button className="small" title="Cancel (Esc)" onPointerUp={() => actions.cancelIrisBlur()}>
          <Icon name="x" size={13} />
        </button>
        <button className="small primary" title="OK (Enter)" onPointerUp={() => actions.commitIrisBlur()}>
          <Icon name="check" size={13} />
        </button>
      </div>
    )
  }
  if (tilt) {
    return (
      <div className="options-bar">
        <span className="options-tool" title="Tilt-Shift">
          <Icon name="droplet" size={16} />
        </span>
        <span className="options-divider" />
        <Field label="Blur:">
          <Slider
            value={Math.round(tilt.blur)}
            min={0}
            max={500}
            format={(v) => `${v} px`}
            onChange={(blur) => actions.updateTiltShift({ blur })}
            width={160}
          />
        </Field>
        <span className="field-static">Drag the pin to move, the white dots to set focus and transition, the blue dot to rotate</span>
        <span className="grow" />
        <button className="small" title="Cancel (Esc)" onPointerUp={() => actions.cancelTiltShift()}>
          <Icon name="x" size={13} />
        </button>
        <button className="small primary" title="OK (Enter)" onPointerUp={() => actions.commitTiltShift()}>
          <Icon name="check" size={13} />
        </button>
      </div>
    )
  }
  if (warp) {
    return (
      <div className="options-bar">
        <span className="options-tool" title="Warp">
          <Icon name="move" size={16} />
        </span>
        <span className="options-divider" />
        <Field label="Warp:">
          <Dropdown<WarpStyle> value={warp.style} options={WARP_STYLES} width={110} onChange={(s) => actions.setWarpStyle(s, warp.bend)} />
        </Field>
        <Field label="Bend:">
          <span className={warp.style === 'custom' ? 'disabled' : ''}>
            <Slider value={warp.bend} min={-100} max={100} format={(v) => `${v}%`} onChange={(b) => actions.setWarpStyle(warp.style, b)} width={120} />
          </span>
        </Field>
        <span className="grow" />
        <button className="small" title="Cancel transform (Esc)" onPointerUp={() => actions.cancelWarp()}>
          <Icon name="x" size={13} />
        </button>
        <button className="small primary" title="Commit transform (Enter)" onPointerUp={() => actions.commitWarp()}>
          <Icon name="check" size={13} />
        </button>
      </div>
    )
  }
  if (transform) {
    const cx = transform.bounds.x + transform.bounds.w / 2 + transform.tx
    const cy = transform.bounds.y + transform.bounds.h / 2 + transform.ty
    const degrees = (transform.angle * 180) / Math.PI
    const setT = (part: Partial<typeof transform>) => actions.updateTransform({ ...transform, ...part })
    const commitKeys = { onSubmit: actions.commitTransform, onCancel: actions.cancelTransform }
    return (
      <div className="options-bar">
        <span className="options-tool" title={transform.contentAware ? 'Content-Aware Scale' : 'Free Transform'}>
          <Icon name="move" size={16} />
        </span>
        <span className="options-divider" />
        <Field label="X:">
          <NumberField {...commitKeys} value={Math.round(cx)} min={-65536} max={65536} unit="px" onChange={(x) => setT({ tx: transform.tx + x - cx })} />
        </Field>
        <Field label="Y:">
          <NumberField {...commitKeys} value={Math.round(cy)} min={-65536} max={65536} unit="px" onChange={(y) => setT({ ty: transform.ty + y - cy })} />
        </Field>
        <span className="options-divider" />
        <Field label="W:">
          <NumberField {...commitKeys} value={Math.round(transform.sx * 100)} min={-10000} max={10000} unit="%" onChange={(w) => w !== 0 && setT({ sx: w / 100 })} />
        </Field>
        <Field label="H:">
          <NumberField {...commitKeys} value={Math.round(transform.sy * 100)} min={-10000} max={10000} unit="%" onChange={(h) => h !== 0 && setT({ sy: h / 100 })} />
        </Field>
        <span className="options-divider" />
        <Field label="∠">
          <NumberField {...commitKeys} value={Math.round(degrees)} min={-360} max={360} unit="°" onChange={(a) => setT({ angle: (a * Math.PI) / 180 })} />
        </Field>
        <Field label="Interpolation:">
          <span className="field-static">Bicubic</span>
        </Field>
        <span className="grow" />
        <button className="small" title="Cancel transform (Esc)" onPointerUp={() => actions.cancelTransform()}>
          <Icon name="x" size={13} />
        </button>
        <button className="small primary" title="Commit transform (Enter)" onPointerUp={() => actions.commitTransform()}>
          <Icon name="check" size={13} />
        </button>
      </div>
    )
  }
  const setBucket = (patch: Partial<typeof bucket>) => store.set((s) => ({ bucket: { ...s.bucket, ...patch } }))
  const setGradient = (patch: Partial<typeof gradient>) => store.set((s) => ({ gradient: { ...s.gradient, ...patch } }))
  const setSelect = (patch: Partial<typeof select>) => store.set((s) => ({ select: { ...s.select, ...patch } }))
  const styleUnit = select.style === 'size' ? { unit: 'px' } : {}
  const setWand = (patch: Partial<typeof wand>) => store.set((s) => ({ wand: { ...s.wand, ...patch } }))
  return (
    <div className="options-bar">
      <span
        className="options-tool"
        title={`${def?.label ?? ''} — tool presets`}
        onPointerDown={(e) => {
          const r = e.currentTarget.getBoundingClientRect()
          setChip({ x: r.x, y: r.bottom + 2 })
        }}
      >
        {def ? <Icon name={def.icon} size={16} /> : null}
        <Icon name="chevronDown" size={10} />
      </span>
      {chip ? <ToolPresetPicker anchor={chip} onClose={() => setChip(null)} /> : null}
      <span className="options-divider" />
      {tool === 'mixer' ? <MixerOptions /> : null}
      {tool === 'blur' || tool === 'sharpen' || tool === 'smudge' ? (
        <>
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
          </Field>
          <Field label="Hardness:">
            <Slider value={Math.round(brush.hardness * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ hardness: v / 100 })} width={90} />
          </Field>
          <span className="options-divider" />
          <Field label="Mode:">
            <span className="field-static">Normal</span>
          </Field>
          <Field label="Strength:">
            <Slider value={Math.round(focus[tool] * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => store.set((s) => ({ focus: { ...s.focus, [tool]: v / 100 } }))} width={90} />
          </Field>
          <Check label="Sample All Layers" checked={focus.sampleAll} onChange={(sampleAll) => store.set((s) => ({ focus: { ...s.focus, sampleAll } }))} />
          {tool === 'sharpen' ? <Check label="Protect Detail" checked={focus.protect} onChange={(protect) => store.set((s) => ({ focus: { ...s.focus, protect } }))} /> : null}
          {tool === 'smudge' ? <Check label="Finger Painting" checked={focus.finger} onChange={(finger) => store.set((s) => ({ focus: { ...s.focus, finger } }))} /> : null}
        </>
      ) : null}
      {tool === 'dodge' || tool === 'burn' || tool === 'sponge' ? (
        <>
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
          </Field>
          <Field label="Hardness:">
            <Slider value={Math.round(brush.hardness * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ hardness: v / 100 })} width={90} />
          </Field>
          <span className="options-divider" />
          {tool === 'sponge' ? (
            <>
              <Field label="Mode:">
                <Dropdown<'saturate' | 'desaturate'>
                  value={tone.sponge}
                  options={[
                    { id: 'desaturate', label: 'Desaturate' },
                    { id: 'saturate', label: 'Saturate' },
                  ]}
                  width={120}
                  onChange={(sponge) => store.set((s) => ({ tone: { ...s.tone, sponge } }))}
                />
              </Field>
              <Field label="Flow:">
                <Slider value={Math.round(tone.spongeFlow * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => store.set((s) => ({ tone: { ...s.tone, spongeFlow: v / 100 } }))} width={90} />
              </Field>
            </>
          ) : (
            <>
              <Field label="Range:">
                <Dropdown<'shadows' | 'midtones' | 'highlights'>
                  value={tone.range}
                  options={[
                    { id: 'shadows', label: 'Shadows' },
                    { id: 'midtones', label: 'Midtones' },
                    { id: 'highlights', label: 'Highlights' },
                  ]}
                  width={120}
                  onChange={(range) => store.set((s) => ({ tone: { ...s.tone, range } }))}
                />
              </Field>
              <Field label="Exposure:">
                <Slider value={Math.round(tone.exposure * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => store.set((s) => ({ tone: { ...s.tone, exposure: v / 100 } }))} width={90} />
              </Field>
            </>
          )}
        </>
      ) : null}
      {isBrushTool(tool) ? (
        <>
          <BrushPicker brush={brush} />
          <span className="options-divider" />
          {tool === 'colorReplace' ? (
            <ColorReplaceOptions />
          ) : tool === 'brush' || tool === 'pencil' ? (
            <Field label="Mode:">
              <Dropdown<PaintMode>
                value={brush.paintMode}
                options={PAINT_MODES}
                width={120}
                onChange={(paintMode) => actions.adjustBrush({ paintMode })}
              />
            </Field>
          ) : tool === 'eraser' ? (
            <Field label="Mode:">
              <Dropdown<'brush' | 'pencil'>
                value={eraserMode}
                options={[
                  { id: 'brush', label: 'Brush' },
                  { id: 'pencil', label: 'Pencil' },
                ]}
                width={90}
                onChange={(eraserMode) => store.set({ eraserMode })}
              />
            </Field>
          ) : null}
          <Field label="Opacity:">
            <Slider value={Math.round(brush.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ opacity: v / 100 })} width={90} />
          </Field>
          {tool !== 'colorReplace' ? (
            <PressureToggle
              icon="pressureOpacity"
              on={brush.pressureOpacity}
              label="Always use pressure for opacity"
              onChange={(pressureOpacity) => actions.adjustBrush({ pressureOpacity })}
            />
          ) : null}
          {tool !== 'pencil' && tool !== 'colorReplace' ? (
            <Field label="Flow:">
              <Slider value={Math.round(brush.flow * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ flow: v / 100 })} width={90} />
            </Field>
          ) : null}
          {tool !== 'pencil' && tool !== 'colorReplace' && tool !== 'healing' && tool !== 'spotHealing' && !(tool === 'eraser' && eraserMode === 'pencil') ? (
            <button
              className={brush.airbrush ? 'icon-button on' : 'icon-button'}
              title="Enable airbrush-style build-up effects"
              aria-label="Airbrush"
              aria-pressed={brush.airbrush}
              onClick={() => actions.adjustBrush({ airbrush: !brush.airbrush })}
            >
              <Icon name="airbrush" size={15} />
            </button>
          ) : null}
          <Field label="Smoothing:">
            <Slider value={Math.round(brush.smoothing * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ smoothing: v / 100 })} width={70} />
          </Field>
          <SmoothingMenu brush={brush} />
          {tool !== 'pencil' ? (
            <Field label="∠">
              <NumberField value={Math.round(brush.angle)} min={-180} max={180} unit="°" onChange={(angle) => actions.adjustBrush({ angle })} />
            </Field>
          ) : null}
          {tool === 'pencil' ? <Check label="Auto Erase" checked={pencilAutoErase} onChange={(v) => store.set({ pencilAutoErase: v })} /> : null}
          {tool === 'eraser' ? <Check label="Erase to History" checked={eraseToHistory} onChange={(v) => store.set({ eraseToHistory: v })} /> : null}
          <PressureToggle icon="pressureSize" on={brush.pressureSize} label="Always use pressure for size" onChange={(pressureSize) => actions.adjustBrush({ pressureSize })} />
          {SYMMETRY_TOOLS.includes(tool) ? <SymmetryMenu /> : null}
          {tool === 'patternStamp' ? <PatternStampOptions /> : null}
          {tool === 'spotHealing' ? (
            <>
              <span className="options-divider" />
              <Field label="Type:">
                <Check label="Content-Aware" checked={spot.type === 'content_aware'} onChange={() => store.set((s) => ({ spot: { ...s.spot, type: 'content_aware' } }))} />
                <Check label="Create Texture" checked={spot.type === 'texture'} onChange={() => store.set((s) => ({ spot: { ...s.spot, type: 'texture' } }))} />
                <Check label="Proximity Match" checked={spot.type === 'proximity'} onChange={() => store.set((s) => ({ spot: { ...s.spot, type: 'proximity' } }))} />
              </Field>
              <Check label="Sample All Layers" checked={spot.sampleAll} onChange={(sampleAll) => store.set((s) => ({ spot: { ...s.spot, sampleAll } }))} />
            </>
          ) : null}
          {tool === 'cloneStamp' || tool === 'healing' ? (
            <>
              <span className="options-divider" />
              <Check label="Aligned" checked={cloneAligned} onChange={(v) => store.set({ cloneAligned: v, cloneOffset: null })} />
              <span className="options-note muted">{cloneSource ? `Source ${Math.round(cloneSource.x)}, ${Math.round(cloneSource.y)}` : '⌥-click to define a source point'}</span>
            </>
          ) : null}
        </>
      ) : null}
      {tool === 'backgroundEraser' ? (
        <>
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
          </Field>
          <Field label="Sampling:">
            <Dropdown<'continuous' | 'once'> value={bge.sampling} options={[{ id: 'continuous', label: 'Continuous' }, { id: 'once', label: 'Once' }]} width={110} onChange={(sampling) => setBge({ sampling })} />
          </Field>
          <Field label="Limits:">
            <Dropdown<'contiguous' | 'discontiguous'> value={bge.limits} options={[{ id: 'contiguous', label: 'Contiguous' }, { id: 'discontiguous', label: 'Discontiguous' }]} width={130} onChange={(limits) => setBge({ limits })} />
          </Field>
          <Field label="Tolerance:">
            <Slider value={Math.round((bge.tolerance / 255) * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => setBge({ tolerance: Math.round((v / 100) * 255) })} width={90} />
          </Field>
          <Check label="Protect Foreground Color" checked={bge.protect} onChange={(protect) => setBge({ protect })} />
        </>
      ) : null}
      {tool === 'remove' ? (
        <>
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
          </Field>
          <Check label="Sample All Layers" checked={removeOpts.sampleAll} onChange={(sampleAll) => store.set((s) => ({ remove: { ...s.remove, sampleAll } }))} />
          <Check label="Remove after each stroke" checked={removeOpts.eachStroke} onChange={(eachStroke) => store.set((s) => ({ remove: { ...s.remove, eachStroke } }))} />
          {removeDraft && !removeDraft.live ? (
            <>
              <span className="grow" />
              <button className="small" title="Cancel (Esc)" onPointerUp={() => actions.cancelRemove()}>
                <Icon name="x" size={13} />
              </button>
              <button className="small primary" title="Remove (Enter)" onPointerUp={() => actions.commitRemove()}>
                <Icon name="check" size={13} />
              </button>
            </>
          ) : null}
        </>
      ) : null}
      {tool === 'patch' ? (
        <>
          <Field label="Patch:">
            <span className="field-static">Normal</span>
          </Field>
          <Check label="Source" checked={patch.mode === 'source'} onChange={() => store.set({ patch: { mode: 'source' } })} />
          <Check label="Destination" checked={patch.mode === 'destination'} onChange={() => store.set({ patch: { mode: 'destination' } })} />
        </>
      ) : null}
      {tool === 'contentAwareMove' ? (
        <>
          <Field label="Mode:">
            <Dropdown<'move' | 'extend'>
              value={caMove}
              options={[
                { id: 'move', label: 'Move' },
                { id: 'extend', label: 'Extend' },
              ]}
              width={100}
              onChange={(v) => store.set({ caMove: v })}
            />
          </Field>
          <span className="muted">Select the object, then drag it; the hole is filled content-aware</span>
        </>
      ) : null}
      {tool === 'redEye' ? (
        <>
          <Field label="Pupil Size:">
            <Slider
              value={redEye.pupil}
              min={1}
              max={100}
              format={(v) => `${v}%`}
              onChange={(pupil) => store.set((s) => ({ redEye: { ...s.redEye, pupil } }))}
              width={90}
            />
          </Field>
          <Field label="Darken Amount:">
            <Slider
              value={redEye.darken}
              min={1}
              max={100}
              format={(v) => `${v}%`}
              onChange={(darken) => store.set((s) => ({ redEye: { ...s.redEye, darken } }))}
              width={90}
            />
          </Field>
        </>
      ) : null}
      {tool === 'magicEraser' ? (
        <>
          <Field label="Tolerance:">
            <Slider value={magic.tolerance} min={0} max={255} format={(v) => `${v}`} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, tolerance: v } }))} width={90} />
          </Field>
          <Check label="Anti-alias" checked={magic.antialias} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, antialias: v } }))} />
          <Check label="Contiguous" checked={magic.contiguous} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, contiguous: v } }))} />
          <Check label="Sample All Layers" checked={magic.allLayers} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, allLayers: v } }))} />
          <Field label="Opacity:">
            <Slider value={Math.round(magic.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, opacity: v / 100 } }))} width={90} />
          </Field>
        </>
      ) : null}
      {tool === 'bucket' ? (
        <>
          <Field label="Fill:">
            <span className="field-static">Foreground</span>
          </Field>
          <Field label="Mode:">
            <Dropdown<BlendMode> value={bucket.mode} options={BLEND_MODES} width={120} onChange={(mode) => setBucket({ mode })} />
          </Field>
          <Field label="Opacity:">
            <Slider value={Math.round(bucket.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => setBucket({ opacity: v / 100 })} width={90} />
          </Field>
          <Field label="Tolerance:">
            <Slider value={bucket.tolerance} min={0} max={255} format={(v) => `${v}`} onChange={(v) => setBucket({ tolerance: v })} width={90} />
          </Field>
          <Check label="Anti-alias" checked={bucket.antialias} onChange={(antialias) => setBucket({ antialias })} />
          <Check label="Contiguous" checked={bucket.contiguous} onChange={(v) => setBucket({ contiguous: v })} />
          <Check label="All Layers" checked={bucket.allLayers} onChange={(v) => setBucket({ allLayers: v })} />
        </>
      ) : null}
      {tool === 'rectangle' || tool === 'roundedRect' || tool === 'ellipseShape' || tool === 'triangleShape' || tool === 'polygonShape' || tool === 'lineShape' ? <ShapeOptions /> : null}
      {tool === 'customShape' ? <CustomShapeOptions /> : null}
      {tool === 'gradient' ? (
        <>
          <GradientPicker def={gradient.def} reverse={gradient.reverse} method={gradient.interpolation ?? 'perceptual'} onPick={(def) => setGradient({ def })} />
          <span className="gradient-kinds">
            {GRADIENT_KINDS.map(([k, label]) => (
              <span key={k} className={gradient.kind === k ? 'active' : ''} title={label} aria-label={label} onPointerUp={() => setGradient({ kind: k })}>
                <ImageCanvas width={18} height={18} data={KIND_ICONS.get(k) ?? null} />
              </span>
            ))}
          </span>
          <span className="options-divider" />
          <Field label="Mode:">
            <Dropdown<BlendMode> value={gradient.mode} options={BLEND_MODES} width={120} onChange={(mode) => setGradient({ mode })} />
          </Field>
          <Field label="Opacity:">
            <Slider value={Math.round(gradient.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => setGradient({ opacity: v / 100 })} width={90} />
          </Field>
          <Check label="Reverse" checked={gradient.reverse} onChange={(v) => setGradient({ reverse: v })} />
          <Check label="Dither" checked={gradient.dither} onChange={(dither) => setGradient({ dither })} />
          <Field label="Method:">
            <Dropdown<GradientInterpolation>
              value={gradient.interpolation ?? 'perceptual'}
              options={GRADIENT_INTERPOLATIONS}
              width={100}
              onChange={(interpolation) => setGradient({ interpolation })}
            />
          </Field>
        </>
      ) : null}
      {tool === 'move' ? (
        <>
          <Check label="Auto-Select:" checked={moveOptions.auto} onChange={(auto) => store.set((s) => ({ moveOptions: { ...s.moveOptions, auto } }))} />
          <Dropdown<'layer' | 'group'>
            value={moveOptions.target}
            options={[
              { id: 'layer', label: 'Layer' },
              { id: 'group', label: 'Group' },
            ]}
            width={84}
            onChange={(target) => store.set((s) => ({ moveOptions: { ...s.moveOptions, target } }))}
          />
          <span className="options-divider" />
          <span className="options-group" title="Align layers (to the selection when there is one)">
            <button className="icon-button" title="Align left edges" onClick={() => actions.alignLayers('left')}>
              <Icon name="alignLeft" size={14} />
            </button>
            <button className="icon-button" title="Align horizontal centers" onClick={() => actions.alignLayers('hcenter')}>
              <Icon name="alignCenter" size={14} />
            </button>
            <button className="icon-button" title="Align right edges" onClick={() => actions.alignLayers('right')}>
              <Icon name="alignRight" size={14} />
            </button>
            <button className="icon-button rot90" title="Align top edges" onClick={() => actions.alignLayers('top')}>
              <Icon name="alignLeft" size={14} />
            </button>
            <button className="icon-button rot90" title="Align vertical centers" onClick={() => actions.alignLayers('vcenter')}>
              <Icon name="alignCenter" size={14} />
            </button>
            <button className="icon-button rot90" title="Align bottom edges" onClick={() => actions.alignLayers('bottom')}>
              <Icon name="alignRight" size={14} />
            </button>
          </span>
          <span className="options-group" title="Distribute three or more layers">
            <button className="icon-button" title="Distribute horizontal centers" onClick={() => actions.distributeLayers('hcenter')}>
              <Icon name="alignJustify" size={14} />
            </button>
            <button className="icon-button rot90" title="Distribute vertical centers" onClick={() => actions.distributeLayers('vcenter')}>
              <Icon name="alignJustify" size={14} />
            </button>
          </span>
          <span className="options-divider" />
          <span className="options-note muted">⌘-drag toggles Auto-Select · Shift constrains</span>
        </>
      ) : null}
      {tool === 'marquee' || tool === 'ellipse' || tool === 'rowMarquee' || tool === 'columnMarquee' || tool === 'lasso' || tool === 'polygon' || tool === 'magneticLasso' ? (
        <>
          <SelectionModes />
          <span className="options-divider" />
          <Field label="Feather:">
            <NumberField value={select.feather} min={0} max={250} unit="px" onChange={(v) => setSelect({ feather: v })} />
          </Field>
          <Check label="Anti-alias" checked={tool !== 'marquee' && select.antialias} disabled={tool === 'marquee'} onChange={(v) => setSelect({ antialias: v })} />
          {tool === 'magneticLasso' ? <MagneticOptions /> : null}
          {tool === 'marquee' || tool === 'ellipse' ? (
            <>
              <Field label="Style:">
                <Dropdown<'normal' | 'ratio' | 'size'>
                  value={select.style}
                  options={[
                    { id: 'normal', label: 'Normal' },
                    { id: 'ratio', label: 'Fixed Ratio' },
                    { id: 'size', label: 'Fixed Size' },
                  ]}
                  width={110}
                  onChange={(style) => setSelect({ style, ...STYLE_SIZES[style] })}
                />
              </Field>
              {select.style !== 'normal' ? (
                <>
                  <Field label="Width:">
                    <NumberField value={select.styleW} min={1} max={16384} {...styleUnit} onChange={(styleW) => setSelect({ styleW })} />
                  </Field>
                  <button className="icon-button" title="Swap height and width" onClick={() => setSelect({ styleW: select.styleH, styleH: select.styleW })}>
                    <Icon name="swap" size={13} />
                  </button>
                  <Field label="Height:">
                    <NumberField value={select.styleH} min={1} max={16384} {...styleUnit} onChange={(styleH) => setSelect({ styleH })} />
                  </Field>
                </>
              ) : null}
            </>
          ) : null}
          <span className="options-divider" />
          <button className="small" disabled={!doc?.selection} onClick={() => store.set({ dialog: 'selectAndMask' })}>
            Select and Mask…
          </button>
          {doc?.selection ? <span className="muted">{`${doc.selection.w} × ${doc.selection.h} px`}</span> : null}
        </>
      ) : null}
      {tool === 'note' ? <NoteOptions /> : null}
      {tool === 'count' ? <CountOptions /> : null}
      {isTypeTool(tool) ? (
        <>
          <TextOrientationToggle />
          <TypeOptions />
          <button
            className="icon-button"
            title="Toggle the Character and Paragraph panels"
            onClick={() => store.set((s) => ({ panels: floatingPanels(s, 'type', !s.panels.type) }))}
          >
            <Icon name="type" size={14} />
          </button>
        </>
      ) : null}
      {PATH_TOOLS.has(tool) ? (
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
      ) : null}
      {tool === 'artboard' ? <ArtboardOptions /> : null}
      {tool === 'crop' ? (
        <>
          <Field label="Ratio:">
            <Dropdown<string>
              value={cropRatio}
              options={[
                { id: 'free', label: 'Ratio (free)' },
                { id: 'original', label: 'Original Ratio' },
                { id: '1:1', label: '1 : 1 (Square)' },
                { id: '4:5', label: '4 : 5 (8 : 10)' },
                { id: '5:7', label: '5 : 7' },
                { id: '2:3', label: '2 : 3 (4 : 6)' },
                { id: '3:2', label: '3 : 2' },
                { id: '16:9', label: '16 : 9' },
                { id: '9:16', label: '9 : 16' },
              ]}
              width={130}
              onChange={(cropRatio) => store.set({ cropRatio })}
            />
          </Field>
          <button className="small" disabled={cropRatio === 'free'} onClick={() => store.set({ cropRatio: 'free' })}>
            Clear
          </button>
          <span className="field-static">{crop ? `${crop.w} × ${crop.h} px` : ''}</span>
          <span className="options-divider" />
          <Check label="Delete Cropped Pixels" checked={cropDelete} onChange={(v) => store.set({ cropDelete: v })} />
          <span className="grow" />
          <button className="small" title="Cancel the current crop (Esc)" onPointerUp={() => actions.cancelCrop()}>
            <Icon name="x" size={13} />
          </button>
          <button className="small primary" title="Commit the current crop (Enter)" onPointerUp={() => actions.commitCrop()}>
            <Icon name="check" size={13} />
          </button>
        </>
      ) : null}
      {tool === 'objectSelection' ? (
        <>
          <SelectionModes />
          <span className="options-divider" />
          <Field label="Mode:">
            <Dropdown<'rect' | 'lasso'>
              value={objectSel.mode}
              options={[
                { id: 'rect', label: 'Rectangle' },
                { id: 'lasso', label: 'Lasso' },
              ]}
              width={96}
              onChange={(mode) => store.set((s) => ({ objectSel: { ...s.objectSel, mode } }))}
            />
          </Field>
          <Check label="Sample All Layers" checked={wand.allLayers} onChange={(v) => setWand({ allLayers: v })} />
          <Check label="Hard Edge" checked={objectSel.hardEdge} onChange={(v) => store.set((s) => ({ objectSel: { ...s.objectSel, hardEdge: v } }))} />
          <Check label="Object Subtract" checked={objectSel.objectSubtract} onChange={(v) => store.set((s) => ({ objectSel: { ...s.objectSel, objectSubtract: v } }))} />
          <span className="options-divider" />
          <SelectSubjectButton />
          <button className="small" disabled={!doc?.selection} onClick={() => store.set({ dialog: 'selectAndMask' })}>
            Select and Mask…
          </button>
        </>
      ) : null}
      {tool === 'quickSelection' ? (
        <>
          <SelectionModes />
          <span className="options-divider" />
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
          </Field>
          <Check label="Sample All Layers" checked={wand.allLayers} onChange={(v) => setWand({ allLayers: v })} />
          <Check label="Enhance Edge" checked={wand.enhanceEdge === true} onChange={(v) => setWand({ enhanceEdge: v })} />
          <span className="options-divider" />
          <SelectSubjectButton />
          <button className="small" disabled={!doc?.selection} onClick={() => store.set({ dialog: 'selectAndMask' })}>
            Select and Mask…
          </button>
          <span className="options-note muted">Drag over the area; Option subtracts</span>
        </>
      ) : null}
      {tool === 'wand' ? (
        <>
          <SelectionModes />
          <span className="options-divider" />
          <Field label="Tolerance:">
            <NumberField value={wand.tolerance} min={0} max={255} onChange={(v) => setWand({ tolerance: v })} />
          </Field>
          <Check label="Contiguous" checked={wand.contiguous} onChange={(v) => setWand({ contiguous: v })} />
          <Check label="Sample All Layers" checked={wand.allLayers} onChange={(v) => setWand({ allLayers: v })} />
          <span className="options-divider" />
          <SelectSubjectButton />
          <button className="small" disabled={!doc?.selection} onClick={() => store.set({ dialog: 'selectAndMask' })}>
            Select and Mask…
          </button>
        </>
      ) : null}
      {tool === 'ruler' ? <RulerOptions /> : null}
      {tool === 'colorSampler' ? (
        <>
          <button className="small" onClick={() => store.set({ samplers: [] })}>
            Clear All
          </button>
          <span className="muted">Click to add (up to 4) · Option-click to delete · values in Window › Info</span>
        </>
      ) : null}
      {tool === 'eyedropper' ? (
        <>
          <Field label="Sample Size:">
            <Dropdown<string>
              value={String(eyedrop.size)}
              options={[1, 3, 5, 11, 31, 51, 101].map((n) => ({ id: String(n), label: n === 1 ? 'Point Sample' : `${n} by ${n} Average` }))}
              width={150}
              onChange={(v) => store.set((s) => ({ eyedropper: { ...s.eyedropper, size: Number(v) } }))}
            />
          </Field>
          <Field label="Sample:">
            <Dropdown<'all' | 'layer'>
              value={eyedrop.source}
              options={[
                { id: 'all', label: 'All Layers' },
                { id: 'layer', label: 'Current Layer' },
              ]}
              width={120}
              onChange={(source) => store.set((s) => ({ eyedropper: { ...s.eyedropper, source } }))}
            />
          </Field>
        </>
      ) : null}
      {tool === 'zoom' ? (
        <>
          <span className="segmented">
            <button className={zoomOut ? '' : 'on'} title="Zoom in" onClick={() => store.set({ zoomOut: false })}>
              <Icon name="zoom" size={14} />
            </button>
            <button className={zoomOut ? 'on' : ''} title="Zoom out" onClick={() => store.set({ zoomOut: true })}>
              <Icon name="zoomOut" size={14} />
            </button>
          </span>
          <span className="options-divider" />
          <button className="small" onClick={() => actions.actualPixels()}>
            100%
          </button>
          <button className="small" onClick={() => actions.fit()}>
            Fit Screen
          </button>
          <button className="small" onClick={() => actions.fillScreen()}>
            Fill Screen
          </button>
          <span className="options-note muted">⌥ toggles zoom in / out</span>
        </>
      ) : null}
      {tool === 'rotateView' ? <RotateViewOptions /> : null}
      {tool === 'perspectiveCrop' ? <PerspectiveCropOptions /> : null}
      {tool === 'hand' ? (
        <>
          <button className="small" onClick={() => actions.actualPixels()}>
            100%
          </button>
          <button className="small" onClick={() => actions.fit()}>
            Fit Screen
          </button>
          <button className="small" onClick={() => actions.fillScreen()}>
            Fill Screen
          </button>
        </>
      ) : null}
    </div>
  )
}

function NoteOptions() {
  const author = useApp((s) => s.noteAuthor)
  const doc = useDoc()
  const notes = doc?.snapshot.annotations?.notes ?? []
  return (
    <>
      <Field label="Author:">
        <input className="options-input" aria-label="Author" value={author} placeholder="Name" onChange={(e) => store.set({ noteAuthor: e.target.value })} onKeyDown={(e) => e.stopPropagation()} />
      </Field>
      <button className="small" disabled={!notes.length} onClick={() => actions.annotations.clearNotes()}>
        Clear All
      </button>
      <button className="icon-button" title="Toggle the Notes panel" aria-label="Toggle the Notes panel" onClick={() => store.set((s) => ({ panels: floatingPanels(s, 'notes', !s.panels.notes) }))}>
        <Icon name="note" size={14} />
      </button>
    </>
  )
}

function CountOptions() {
  const doc = useDoc()
  const active = useApp((s) => s.countGroup)
  const groups = doc?.snapshot.annotations?.counts ?? []
  const group = groups[active]
  const names = groups.length ? groups.map((g, i) => ({ id: String(i), label: g.name })) : [{ id: '0', label: 'Count Group 1' }]
  return (
    <>
      <Field label="Count:">
        <span className="field-static">{group?.points.length ?? 0}</span>
      </Field>
      <Dropdown<string> value={String(Math.min(active, names.length - 1))} options={names} width={150} onChange={(v) => store.set({ countGroup: Number(v) })} />
      <button
        className={group?.visible === false ? 'icon-button' : 'icon-button on'}
        title="Toggle count group visibility"
        aria-label="Count group visible"
        aria-pressed={group?.visible !== false}
        disabled={!group}
        onClick={() => actions.annotations.updateCountGroup({ visible: group?.visible === false })}
      >
        <Icon name="eye" size={14} />
      </button>
      <button className="icon-button" title="Create a new count group" aria-label="New count group" onClick={() => actions.annotations.newCountGroup()}>
        <Icon name="plus" size={14} />
      </button>
      <button className="small" disabled={!group?.points.length} onClick={() => actions.annotations.clearCount()}>
        Clear
      </button>
      <span className="options-note muted">Click to count · Option-click a number to remove it</span>
    </>
  )
}

function CustomShapeOptions() {
  const user = useApp((s) => s.userShapes)
  useApp((s) => s.customShape)
  const [open, setOpen] = useState(false)
  const anchor = useRef<HTMLButtonElement>(null)
  const current = actions.currentCustomShape()
  const shapes = allShapes(user)
  return (
    <>
      <Field label="Shape:">
        <span className="shape-picker-anchor">
          <button ref={anchor} className="small shape-picker-button" aria-label="Custom shape" aria-haspopup="true" onClick={() => setOpen(!open)}>
            <ShapeIcon shape={current} size={18} />
            <span>{current.name}</span>
            <Icon name="chevronDown" size={12} />
          </button>
          {open ? (
            <Popover anchor={anchor} onClose={() => setOpen(false)} className="shape-picker">
              <ShapeGrid
                shapes={shapes}
                current={current.id}
                onPick={(shape, e) => {
                  if (e.altKey && shape.user) actions.deleteCustomShape(shape.id)
                  else store.set({ customShape: shape.id })
                  if (!e.altKey) setOpen(false)
                }}
              />
            </Popover>
          ) : null}
        </span>
      </Field>
      <span className="options-note muted">Fill: foreground color · Shift keeps proportions · ⌥ draws from the centre</span>
    </>
  )
}

function PerspectiveCropOptions() {
  const quad = useApp((s) => s.perspCrop)
  const size = useApp((s) => s.perspSize)
  const auto = quad ? actions.perspectiveCropSize(quad) : null
  const shown = size ?? auto
  return (
    <>
      <Field label="W:">
        <NumberField label="Width" value={shown?.w ?? 0} min={1} max={16384} unit="px" onChange={(w) => store.set({ perspSize: { w, h: shown?.h ?? w } })} />
      </Field>
      <Field label="H:">
        <NumberField label="Height" value={shown?.h ?? 0} min={1} max={16384} unit="px" onChange={(h) => store.set({ perspSize: { w: shown?.w ?? h, h } })} />
      </Field>
      <button className="small" disabled={!size} onClick={() => store.set({ perspSize: null })}>
        Clear
      </button>
      <button className="small" disabled={!quad} onClick={() => actions.commitPerspectiveCrop()}>
        ✓
      </button>
      <button className="small" disabled={!quad} onClick={() => actions.setPerspectiveCrop(null)}>
        ✗
      </button>
      <span className="options-note muted">Drag a box, then drag its corners onto the plane · Enter crops · Esc cancels</span>
    </>
  )
}

function RotateViewOptions() {
  const doc = useDoc()
  const angle = doc?.view.rotation ?? 0
  return (
    <>
      <Field label="Rotation Angle:">
        <NumberField label="Rotation Angle" value={angle} min={-180} max={180} step={1} unit="°" onChange={(v) => actions.setRotation(v)} />
      </Field>
      <button className="small" disabled={!doc || angle === 0} onClick={() => actions.resetRotation()}>
        Reset View
      </button>
      <span className="options-note muted">Drag to rotate the view · Shift snaps to 15° · Esc resets</span>
    </>
  )
}

function ColorReplaceOptions() {
  const cr = useApp((s) => s.colorReplace)
  const set = (patch: Partial<ColorReplaceSettings>) => store.set((s) => ({ colorReplace: { ...s.colorReplace, ...patch } }))
  return (
    <>
      <Field label="Mode:">
        <Dropdown<ReplaceMode>
          value={cr.mode}
          options={[
            { id: 'hue', label: 'Hue' },
            { id: 'saturation', label: 'Saturation' },
            { id: 'color', label: 'Color' },
            { id: 'luminosity', label: 'Luminosity' },
          ]}
          width={110}
          onChange={(mode) => set({ mode })}
        />
      </Field>
      <Field label="Sampling:">
        <Dropdown<ColorReplaceSettings['sampling']>
          value={cr.sampling}
          options={[
            { id: 'continuous', label: 'Continuous' },
            { id: 'once', label: 'Once' },
            { id: 'swatch', label: 'Background Swatch' },
          ]}
          width={150}
          onChange={(sampling) => set({ sampling })}
        />
      </Field>
      <Field label="Limits:">
        <Dropdown<ColorReplaceSettings['limits']>
          value={cr.limits}
          options={[
            { id: 'contiguous', label: 'Contiguous' },
            { id: 'discontiguous', label: 'Discontiguous' },
          ]}
          width={130}
          onChange={(limits) => set({ limits })}
        />
      </Field>
      <Field label="Tolerance:">
        <Slider value={cr.tolerance} min={1} max={100} format={(v) => `${v}%`} onChange={(tolerance) => set({ tolerance })} width={90} />
      </Field>
    </>
  )
}


function MagneticOptions() {
  const m = useApp((s) => s.magnetic)
  const set = (patch: Partial<typeof m>) => store.set((s) => ({ magnetic: { ...s.magnetic, ...patch } }))
  return (
    <>
      <span className="options-divider" />
      <Field label="Width:">
        <NumberField value={m.width} min={1} max={256} unit="px" onChange={(width) => set({ width })} />
      </Field>
      <Field label="Contrast:">
        <NumberField value={m.contrast} min={1} max={100} unit="%" onChange={(contrast) => set({ contrast })} />
      </Field>
      <Field label="Frequency:">
        <NumberField value={m.frequency} min={0} max={100} onChange={(frequency) => set({ frequency })} />
      </Field>
    </>
  )
}

function PatternStampOptions() {
  const patterns = useApp((s) => s.patterns)
  const ps = useApp((s) => s.patternStamp)
  const current = patterns.find((p) => p.id === ps.patternId) ?? patterns[0]
  return (
    <>
      <span className="options-divider" />
      <Field label="Pattern:">
        <Dropdown<string>
          value={current?.id ?? ''}
          options={patterns.map((p) => ({ id: p.id, label: p.name }))}
          width={150}
          onChange={(patternId) => store.set((s) => ({ patternStamp: { ...s.patternStamp, patternId } }))}
        />
      </Field>
      <Check label="Aligned" checked={ps.aligned} onChange={(aligned) => store.set((s) => ({ patternStamp: { ...s.patternStamp, aligned } }))} />
    </>
  )
}

function ShapeOptions() {
  const target = useShapeTarget()
  const tool = useApp((s) => s.tool)
  return (
    <>
      <span className="segmented compact">
        <span className="active" title="Shape layer">
          Shape
        </span>
      </span>
      <ShapeStyleControls target={target} />
      <span className="muted">{target.layer ? 'Editing the selected shape layer' : tool === 'lineShape' ? 'Shift: 45° steps' : 'Shift: square / circle · Option: from the center'}</span>
    </>
  )
}
