import * as actions from '../../../actions/index.ts'
import { store, useDoc } from '../../../state/store.ts'
import { Check, Dropdown, Field, Icon, NumberField } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

type Resample = 'bicubic' | 'bilinear' | 'nearest'

const RESAMPLE: ReadonlyArray<{ id: Resample; label: string }> = [
  { id: 'bicubic', label: 'Bicubic (smooth gradients)' },
  { id: 'bilinear', label: 'Bilinear' },
  { id: 'nearest', label: 'Nearest Neighbor (hard edges)' },
]

function megabytes(w: number, h: number): string {
  return `${((w * h * 3) / 2 ** 20).toFixed(1)}M`
}

export function RotateArbitraryDialog() {
  const keep = useDialogValues()
  const [v, setV] = keep(0)
  const [direction, setDirection] = keep<'cw' | 'ccw'>('cw')
  const ok = () => {
    store.set({ dialog: null })
    actions.rotateArbitrary(direction === 'cw' ? v : -v)
  }
  return (
    <DialogFrame title="Rotate Canvas" body="dialog-body column adjust" buttons={{ ok }}>
      <Field label="Angle:">
        <NumberField className="num" value={v} min={-359.99} max={359.99} step={0.01} format={(a) => String(+a.toFixed(2))} live autoFocus onChange={setV} />
      </Field>
      <Check label="°CW" checked={direction === 'cw'} onChange={() => setDirection('cw')} />
      <Check label="°CCW" checked={direction === 'ccw'} onChange={() => setDirection('ccw')} />
    </DialogFrame>
  )
}

export function TrimDialog() {
  const keep = useDialogValues()
  const [basis, setBasis] = keep<'transparent' | 'topLeft' | 'bottomRight'>('topLeft')
  const [sides, setSides] = keep({ top: true, bottom: true, left: true, right: true })
  const ok = () => {
    store.set({ dialog: null })
    void actions.trimImage(basis, sides)
  }
  const side = (key: keyof typeof sides, label: string) => <Check label={label} checked={sides[key]} onChange={(v) => setSides({ ...sides, [key]: v })} />
  return (
    <DialogFrame title="Trim" body="dialog-body column adjust" buttons={{ ok }}>
      <span className="muted">Based On</span>
      <Check label="Transparent Pixels" checked={basis === 'transparent'} onChange={() => setBasis('transparent')} />
      <Check label="Top Left Pixel Color" checked={basis === 'topLeft'} onChange={() => setBasis('topLeft')} />
      <Check label="Bottom Right Pixel Color" checked={basis === 'bottomRight'} onChange={() => setBasis('bottomRight')} />
      <span className="muted">Trim Away</span>
      {side('top', 'Top')}
      {side('bottom', 'Bottom')}
      {side('left', 'Left')}
      {side('right', 'Right')}
    </DialogFrame>
  )
}

export function ImageSizeDialog() {
  const doc = useDoc()
  const W = doc?.snapshot.width ?? 1
  const H = doc?.snapshot.height ?? 1
  const keep = useDialogValues()
  const [w, setW] = keep(W)
  const [h, setH] = keep(H)
  const [linked, setLinked] = keep(true)
  const [resample, setResample] = keep<Resample>('bicubic')
  const valid = w >= 1 && h >= 1 && w <= 16384 && h <= 16384
  const ok = () => {
    if (!valid) return
    close()
    if (w !== W || h !== H) actions.resizeImage(w, h, resample)
  }
  return (
    <DialogFrame title="Image Size" buttons={{ ok: { run: ok, disabled: !valid } }}>
      <div className="muted">
        Image Size: {megabytes(w, h)} (was {megabytes(W, H)}) · Dimensions: {W} px × {H} px
      </div>
      <div className="size-grid">
        <div className="dialog-form">
          <div className="linked-pair">
            <Field label="Width:">
              <NumberField
                className="num"
                value={w}
                min={1}
                max={16384}
                live
                autoFocus
                onChange={(v) => {
                  setW(v)
                  if (linked) setH(Math.max(1, Math.round((v * H) / W)))
                }}
              />
              <span className="field-unit">px</span>
            </Field>
            <Field label="Height:">
              <NumberField
                className="num"
                value={h}
                min={1}
                max={16384}
                live
                onChange={(v) => {
                  setH(v)
                  if (linked) setW(Math.max(1, Math.round((v * W) / H)))
                }}
              />
              <span className="field-unit">px</span>
            </Field>
            <span className={linked ? 'size-link on' : 'size-link'} title="Constrain proportions" onPointerUp={() => setLinked(!linked)}>
              <Icon name="link" size={14} />
            </span>
          </div>
          <Field label="Resample:">
            <Dropdown<Resample> value={resample} options={RESAMPLE} onChange={setResample} width={220} />
          </Field>
        </div>
      </div>
    </DialogFrame>
  )
}

const ANCHORS: ReadonlyArray<readonly [number, number]> = [
  [0, 0],
  [0.5, 0],
  [1, 0],
  [0, 0.5],
  [0.5, 0.5],
  [1, 0.5],
  [0, 1],
  [0.5, 1],
  [1, 1],
]

export function CanvasSizeDialog() {
  const doc = useDoc()
  const W = doc?.snapshot.width ?? 1
  const H = doc?.snapshot.height ?? 1
  const keep = useDialogValues()
  const [w, setW] = keep(W)
  const [h, setH] = keep(H)
  const [relative, setRelative] = keep(false)
  const [anchor, setAnchor] = keep<readonly [number, number]>([0.5, 0.5])
  const width = relative ? W + w : w
  const height = relative ? H + h : h
  const valid = width >= 1 && height >= 1 && width <= 16384 && height <= 16384
  const ok = () => {
    if (!valid) return
    close()
    if (width !== W || height !== H) actions.resizeCanvas(width, height, anchor)
  }
  return (
    <DialogFrame title="Canvas Size" buttons={{ ok: { run: ok, disabled: !valid } }}>
      <div className="muted">
        Current Size: {megabytes(W, H)} · Width: {W} px · Height: {H} px
      </div>
      <div className="muted">New Size: {megabytes(Math.max(width, 0), Math.max(height, 0))}</div>
      <div className="size-grid">
        <div className="dialog-form">
          <Field label="Width:">
            <NumberField className="num" value={w} min={relative ? 1 - W : 1} max={relative ? 16384 - W : 16384} live autoFocus onChange={setW} />
            <span className="field-unit">px</span>
          </Field>
          <Field label="Height:">
            <NumberField className="num" value={h} min={relative ? 1 - H : 1} max={relative ? 16384 - H : 16384} live onChange={setH} />
            <span className="field-unit">px</span>
          </Field>
          <Check
            label="Relative"
            checked={relative}
            onChange={(v) => {
              setRelative(v)
              setW(v ? 0 : W)
              setH(v ? 0 : H)
            }}
          />
        </div>
        <div className="anchor-block">
          <span className="muted">Anchor:</span>
          <div className="anchor-grid">
            {ANCHORS.map((a) => (
              <span key={a.join(',')} className={a[0] === anchor[0] && a[1] === anchor[1] ? 'anchor on' : 'anchor'} onPointerUp={() => setAnchor(a)} />
            ))}
          </div>
        </div>
      </div>
      <div className="muted">Canvas extension color: Background (on the Background layer; other layers get transparency)</div>
    </DialogFrame>
  )
}
