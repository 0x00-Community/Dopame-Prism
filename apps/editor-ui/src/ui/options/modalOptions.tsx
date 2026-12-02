import { useLayoutEffect, type ComponentType } from 'react'
import * as actions from '../../actions/index.ts'
import { useApp } from '../../state/store.ts'
import { Dropdown, Field, Icon, NumberField, Slider } from '../widgets/widgets.tsx'
import { WARP_STYLES, type WarpStyle } from '../../model/geometry/warp.ts'

function FieldBlurOptions({ onLayout }: { onLayout: () => void }) {
  useLayoutEffect(onLayout)
  const field = useApp((s) => s.fieldBlur)
  if (!field) return null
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

export function SelectMaskOptions({ onLayout }: { onLayout: () => void }) {
  useLayoutEffect(onLayout)
  const sm = useApp((s) => s.selectMask)
  if (!sm) return null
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

function ContentAwareFillOptions({ onLayout }: { onLayout: () => void }) {
  useLayoutEffect(onLayout)
  const ca = useApp((s) => s.caFill)
  if (!ca) return null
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

function PerspectiveWarpOptions({ onLayout }: { onLayout: () => void }) {
  useLayoutEffect(onLayout)
  const persp = useApp((s) => s.perspWarp)
  if (!persp) return null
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

function PuppetWarpOptions({ onLayout }: { onLayout: () => void }) {
  useLayoutEffect(onLayout)
  const puppet = useApp((s) => s.puppet)
  if (!puppet) return null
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

function IrisBlurOptions({ onLayout }: { onLayout: () => void }) {
  useLayoutEffect(onLayout)
  const iris = useApp((s) => s.iris)
  if (!iris) return null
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

function TiltShiftOptions({ onLayout }: { onLayout: () => void }) {
  useLayoutEffect(onLayout)
  const tilt = useApp((s) => s.tiltShift)
  if (!tilt) return null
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

function WarpOptions({ onLayout }: { onLayout: () => void }) {
  useLayoutEffect(onLayout)
  const warp = useApp((s) => s.warp)
  if (!warp) return null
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

function TransformOptions({ onLayout }: { onLayout: () => void }) {
  useLayoutEffect(onLayout)
  const transform = useApp((s) => s.transform)
  if (!transform) return null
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
export const MODAL_OPTIONS: Partial<Record<actions.ModalId, ComponentType<{ onLayout: () => void }>>> = {
  fieldBlur: FieldBlurOptions,
  caFill: ContentAwareFillOptions,
  perspWarp: PerspectiveWarpOptions,
  puppet: PuppetWarpOptions,
  iris: IrisBlurOptions,
  tiltShift: TiltShiftOptions,
  warp: WarpOptions,
  transform: TransformOptions,
}
