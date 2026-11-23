import * as actions from '../../core/actions.ts'
import { GRADIENT_KINDS, gradientSwatch, twoStop } from '../../core/gradient.ts'
import { store, useApp, useDoc, type ColorReplaceSettings, type ReplaceMode } from '../../core/store.ts'
import { Check, Dropdown, Field, Icon, ImageCanvas, NumberInput, Slider } from '../widgets.tsx'
import { TOOLS } from '../toolDefs.ts'
import { BrushPicker } from './BrushPicker.tsx'
import { RulerOptions } from './RulerOptions.tsx'
import { GradientPicker } from './GradientPicker.tsx'
import { SelectionModes } from './SelectionModes.tsx'
import { TypeOptions } from './TypeOptions.tsx'
import { WARP_STYLES, type WarpStyle } from '../../tools/warp.ts'

const KIND_ICONS = new Map(GRADIENT_KINDS.map(([k]) => [k, gradientSwatch(18, 18, twoStop([0, 0, 0, 255], [255, 255, 255, 255]), k)]))

export function OptionsBar() {
  const tool = useApp((s) => s.tool)
  const brush = useApp((s) => (s.tool === 'eraser' || s.tool === 'backgroundEraser' ? s.eraser : s.brush))
  const bge = useApp((s) => s.bgEraser)
  const setBge = (patch: Partial<typeof bge>) => store.set((s) => ({ bgEraser: { ...s.bgEraser, ...patch } }))
  const bucket = useApp((s) => s.bucket)
  const magic = useApp((s) => s.magicEraser)
  const patch = useApp((s) => s.patch)
  const caMove = useApp((s) => s.caMove)
  const redEye = useApp((s) => s.redEye)
  const cloneAligned = useApp((s) => s.cloneAligned)
  const tone = useApp((s) => s.tone)
  const focus = useApp((s) => s.focus)
  const cloneSource = useApp((s) => s.cloneSource)
  const gradient = useApp((s) => s.gradient)
  const select = useApp((s) => s.select)
  const crop = useApp((s) => s.crop)
  const wand = useApp((s) => s.wand)
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const doc = useDoc()
  const transform = useApp((s) => s.transform)
  const warp = useApp((s) => s.warp)
  const tilt = useApp((s) => s.tiltShift)
  const iris = useApp((s) => s.iris)
  const puppet = useApp((s) => s.puppet)
  const field = useApp((s) => s.fieldBlur)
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
    return (
      <div className="options-bar">
        <span className="options-tool" title={transform.contentAware ? 'Content-Aware Scale' : 'Free Transform'}>
          <Icon name="move" size={16} />
        </span>
        <span className="options-divider" />
        <Field label="X:">
          <span className="field-static">{cx.toFixed(1)} px</span>
        </Field>
        <Field label="Y:">
          <span className="field-static">{cy.toFixed(1)} px</span>
        </Field>
        <span className="options-divider" />
        <Field label="W:">
          <span className="field-static">{(transform.sx * 100).toFixed(1)}%</span>
        </Field>
        <Field label="H:">
          <span className="field-static">{(transform.sy * 100).toFixed(1)}%</span>
        </Field>
        <span className="options-divider" />
        <Field label="∠">
          <span className="field-static">{((transform.angle * 180) / Math.PI).toFixed(1)}°</span>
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
  const setWand = (patch: Partial<typeof wand>) => store.set((s) => ({ wand: { ...s.wand, ...patch } }))
  return (
    <div className="options-bar">
      <span className="options-tool" title={def?.label}>
        {def ? <Icon name={def.icon} size={16} /> : null}
        <Icon name="chevronDown" size={10} />
      </span>
      <span className="options-divider" />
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
          <Check label="Sample All Layers" checked={false} disabled />
          {tool === 'sharpen' ? <Check label="Protect Detail" checked={false} disabled /> : null}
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
      {tool === 'brush' || tool === 'pencil' || tool === 'colorReplace' || tool === 'patternStamp' || tool === 'eraser' || tool === 'cloneStamp' || tool === 'historyBrush' || tool === 'healing' || tool === 'spotHealing' ? (
        <>
          <BrushPicker brush={brush} />
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
          </Field>
          {tool !== 'pencil' ? (
            <Field label="Hardness:">
              <Slider value={Math.round(brush.hardness * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ hardness: v / 100 })} width={90} />
            </Field>
          ) : null}
          <span className="options-divider" />
          {tool === 'colorReplace' ? (
            <ColorReplaceOptions />
          ) : (
            <Field label="Mode:">
              <span className="field-static">Normal</span>
            </Field>
          )}
          <Field label="Opacity:">
            <Slider value={Math.round(brush.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ opacity: v / 100 })} width={90} />
          </Field>
          {tool !== 'pencil' && tool !== 'colorReplace' ? (
            <Field label="Flow:">
              <Slider value={Math.round(brush.flow * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ flow: v / 100 })} width={90} />
            </Field>
          ) : null}
          <span className="options-note muted" title="Platform gap G4: no tablet pressure on this runtime">
            Pressure: n/a
          </span>
          {tool === 'patternStamp' ? <PatternStampOptions /> : null}
          {tool === 'cloneStamp' || tool === 'healing' ? (
            <>
              <span className="options-divider" />
              <Check label="Aligned" checked={cloneAligned} onChange={(v) => store.set({ cloneAligned: v, cloneOffset: null })} />
              <Field label="Sample:">
                <span className="field-static">Current Layer</span>
              </Field>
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
            <span className="field-static">Normal</span>
          </Field>
          <Field label="Opacity:">
            <Slider value={Math.round(bucket.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => setBucket({ opacity: v / 100 })} width={90} />
          </Field>
          <Field label="Tolerance:">
            <Slider value={bucket.tolerance} min={0} max={255} format={(v) => `${v}`} onChange={(v) => setBucket({ tolerance: v })} width={90} />
          </Field>
          <Check label="Anti-alias" checked={false} disabled />
          <Check label="Contiguous" checked={bucket.contiguous} onChange={(v) => setBucket({ contiguous: v })} />
          <Check label="All Layers" checked={bucket.allLayers} onChange={(v) => setBucket({ allLayers: v })} />
        </>
      ) : null}
      {tool === 'rectangle' || tool === 'roundedRect' || tool === 'ellipseShape' || tool === 'polygonShape' || tool === 'lineShape' ? (
        <>
          <span className="segmented compact">
            <span className="active" title="Shape layer">Shape</span>
          </span>
          <Field label="Fill:">
            <span className="options-swatch" style={{ background: `rgb(${fg[0]},${fg[1]},${fg[2]})` }} title="New shapes use the foreground color" />
          </Field>
          {tool === 'roundedRect' ? (
            <Field label="Radius:">
              <input
                className="field-number"
                defaultValue={String(store.state.shapeRadius)}
                onChange={(e) => {
                  const v = Number(e.target.value)
                  if (Number.isFinite(v) && v >= 0 && v <= 10000) store.set({ shapeRadius: v })
                }}
                onKeyDown={(e) => e.stopPropagation()}
              />
              <span className="field-unit">px</span>
            </Field>
          ) : null}
          {tool === 'polygonShape' ? (
            <>
              <ShapeNumber label="Sides:" value={store.state.shapeSides} min={3} max={100} onChange={(shapeSides) => store.set({ shapeSides })} />
              <ShapeNumber
                label="Star Ratio:"
                unit="%"
                value={Math.round(store.state.shapeStar * 100)}
                min={0}
                max={99}
                onChange={(v) => store.set({ shapeStar: v / 100 })}
              />
            </>
          ) : null}
          {tool === 'lineShape' ? (
            <ShapeNumber label="Weight:" unit="px" value={store.state.lineWeight} min={1} max={1000} onChange={(lineWeight) => store.set({ lineWeight })} />
          ) : null}
          <span className="muted">{tool === 'lineShape' ? 'Shift: 45° steps' : 'Shift: square / circle · Option: from the center'}</span>
        </>
      ) : null}
      {tool === 'gradient' ? (
        <>
          <GradientPicker def={gradient.def} reverse={gradient.reverse} onPick={(def) => setGradient({ def })} />
          <span className="gradient-kinds">
            {GRADIENT_KINDS.map(([k, label]) => (
              <span key={k} className={gradient.kind === k ? 'active' : ''} title={label} aria-label={label} onPointerUp={() => setGradient({ kind: k })}>
                <ImageCanvas width={18} height={18} data={KIND_ICONS.get(k) ?? null} />
              </span>
            ))}
          </span>
          <span className="options-divider" />
          <Field label="Mode:">
            <span className="field-static">Normal</span>
          </Field>
          <Field label="Opacity:">
            <Slider value={Math.round(gradient.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => setGradient({ opacity: v / 100 })} width={90} />
          </Field>
          <Check label="Reverse" checked={gradient.reverse} onChange={(v) => setGradient({ reverse: v })} />
          <Check label="Dither" checked={false} disabled />
        </>
      ) : null}
      {tool === 'move' ? (
        <>
          <Check label="Auto-Select:" checked={false} disabled />
          <span className="field-static disabled">Layer</span>
          <Check label="Show Transform Controls" checked={false} disabled />
          <span className="options-divider" />
          <span className="muted">Shift constrains to horizontal / vertical</span>
        </>
      ) : null}
      {tool === 'marquee' || tool === 'ellipse' || tool === 'rowMarquee' || tool === 'columnMarquee' || tool === 'lasso' || tool === 'polygon' || tool === 'magneticLasso' ? (
        <>
          <SelectionModes />
          <span className="options-divider" />
          <Field label="Feather:">
            <NumberInput value={select.feather} min={0} max={250} unit="px" onChange={(v) => setSelect({ feather: v })} />
          </Field>
          <Check label="Anti-alias" checked={tool !== 'marquee' && select.antialias} disabled={tool === 'marquee'} onChange={(v) => setSelect({ antialias: v })} />
          {tool === 'magneticLasso' ? <MagneticOptions /> : null}
          {tool === 'marquee' || tool === 'ellipse' ? (
            <Field label="Style:">
              <span className="field-static">Normal</span>
            </Field>
          ) : null}
          <span className="options-divider" />
          <button className="small" disabled title="Not implemented yet">
            Select and Mask…
          </button>
          {doc?.selection ? <span className="muted">{`${doc.selection.w} × ${doc.selection.h} px`}</span> : null}
        </>
      ) : null}
      {tool === 'type' ? <TypeOptions /> : null}
      {tool === 'crop' ? (
        <>
          <Field label="Ratio:">
            <span className="field-static">Free</span>
          </Field>
          <span className="field-static">{crop ? `${crop.w} × ${crop.h} px` : ''}</span>
          <span className="options-divider" />
          <Check label="Delete Cropped Pixels" checked disabled />
          <span className="grow" />
          <button className="small" title="Cancel the current crop (Esc)" onPointerUp={() => actions.cancelCrop()}>
            <Icon name="x" size={13} />
          </button>
          <button className="small primary" title="Commit the current crop (Enter)" onPointerUp={() => actions.commitCrop()}>
            <Icon name="check" size={13} />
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
          <span className="muted">Drag over the area; Option subtracts</span>
        </>
      ) : null}
      {tool === 'wand' ? (
        <>
          <SelectionModes />
          <span className="options-divider" />
          <Field label="Sample Size:">
            <span className="field-static">Point Sample</span>
          </Field>
          <Field label="Tolerance:">
            <NumberInput value={wand.tolerance} min={0} max={255} onChange={(v) => setWand({ tolerance: v })} />
          </Field>
          <Check label="Anti-alias" checked={false} disabled />
          <Check label="Contiguous" checked={wand.contiguous} onChange={(v) => setWand({ contiguous: v })} />
          <Check label="Sample All Layers" checked={wand.allLayers} onChange={(v) => setWand({ allLayers: v })} />
          <span className="options-divider" />
          <button className="small" disabled title="Not implemented yet">
            Select and Mask…
          </button>
        </>
      ) : null}
      {tool === 'ruler' ? <RulerOptions /> : null}
      {tool === 'colorSampler' ? (
        <>
          <Field label="Sample Size:">
            <span className="field-static">Point Sample</span>
          </Field>
          <button className="small" onPointerUp={() => store.set({ samplers: [] })}>
            Clear All
          </button>
          <span className="muted">Click to add (up to 4) · Option-click to delete · values in Window › Info</span>
        </>
      ) : null}
      {tool === 'eyedropper' ? (
        <>
          <Field label="Sample Size:">
            <span className="field-static">Point Sample</span>
          </Field>
          <Field label="Sample:">
            <span className="field-static">All Layers</span>
          </Field>
        </>
      ) : null}
      {tool === 'zoom' ? (
        <>
          <span className="muted">Click to zoom in · ⌥-click to zoom out</span>
          <span className="options-divider" />
          <button className="small" onPointerUp={() => actions.actualPixels()}>
            100%
          </button>
          <button className="small" onPointerUp={() => actions.fit()}>
            Fit Screen
          </button>
        </>
      ) : null}
      {tool === 'hand' ? (
        <>
          <button className="small" onPointerUp={() => actions.actualPixels()}>
            100%
          </button>
          <button className="small" onPointerUp={() => actions.fit()}>
            Fit Screen
          </button>
        </>
      ) : null}
    </div>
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

interface ShapeNumberProps {
  label: string
  value: number
  min: number
  max: number
  unit?: string
  onChange: (v: number) => void
}

function ShapeNumber({ label, value, min, max, unit, onChange }: ShapeNumberProps) {
  return (
    <Field label={label}>
      <input
        className="field-number"
        defaultValue={String(value)}
        onChange={(e) => {
          const v = Math.round(Number(e.target.value))
          if (Number.isFinite(v) && v >= min && v <= max) onChange(v)
        }}
        onKeyDown={(e) => e.stopPropagation()}
      />
      {unit ? <span className="field-unit">{unit}</span> : null}
    </Field>
  )
}

function MagneticOptions() {
  const m = useApp((s) => s.magnetic)
  const set = (patch: Partial<typeof m>) => store.set((s) => ({ magnetic: { ...s.magnetic, ...patch } }))
  return (
    <>
      <span className="options-divider" />
      <Field label="Width:">
        <NumberInput value={m.width} min={1} max={256} unit="px" onChange={(width) => set({ width })} />
      </Field>
      <Field label="Contrast:">
        <NumberInput value={m.contrast} min={1} max={100} unit="%" onChange={(contrast) => set({ contrast })} />
      </Field>
      <Field label="Frequency:">
        <NumberInput value={m.frequency} min={0} max={100} onChange={(frequency) => set({ frequency })} />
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
