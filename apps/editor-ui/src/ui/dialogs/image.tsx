import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import { store, useDoc } from '../../state/store.ts'
import { Check, Dropdown, Field, Icon, NumberField } from '../widgets/widgets.tsx'
import { useEnter, close } from './frame.tsx'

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
  const [v, setV] = useState(0)
  const [direction, setDirection] = useState<'cw' | 'ccw'>('cw')
  const ok = () => {
    store.set({ dialog: null })
    actions.rotateArbitrary(direction === 'cw' ? v : -v)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Rotate Canvas</div>
        <div className="dialog-body column adjust">
          <Field label="Angle:">
            <NumberField className="num" value={v} min={-359.99} max={359.99} step={0.01} format={(a) => String(+a.toFixed(2))} live autoFocus onChange={setV} />
          </Field>
          <Check label="°CW" checked={direction === 'cw'} onChange={() => setDirection('cw')} />
          <Check label="°CCW" checked={direction === 'ccw'} onChange={() => setDirection('ccw')} />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function TrimDialog() {
  const [basis, setBasis] = useState<'transparent' | 'topLeft' | 'bottomRight'>('topLeft')
  const [sides, setSides] = useState({ top: true, bottom: true, left: true, right: true })
  const ok = () => {
    store.set({ dialog: null })
    void actions.trimImage(basis, sides)
  }
  useEnter(ok)
  const side = (key: keyof typeof sides, label: string) => <Check label={label} checked={sides[key]} onChange={(v) => setSides({ ...sides, [key]: v })} />
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Trim</div>
        <div className="dialog-body column adjust">
          <span className="muted">Based On</span>
          <Check label="Transparent Pixels" checked={basis === 'transparent'} onChange={() => setBasis('transparent')} />
          <Check label="Top Left Pixel Color" checked={basis === 'topLeft'} onChange={() => setBasis('topLeft')} />
          <Check label="Bottom Right Pixel Color" checked={basis === 'bottomRight'} onChange={() => setBasis('bottomRight')} />
          <span className="muted">Trim Away</span>
          {side('top', 'Top')}
          {side('bottom', 'Bottom')}
          {side('left', 'Left')}
          {side('right', 'Right')}
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function ImageSizeDialog() {
  const doc = useDoc()
  const W = doc?.snapshot.width ?? 1
  const H = doc?.snapshot.height ?? 1
  const [w, setW] = useState(W)
  const [h, setH] = useState(H)
  const [linked, setLinked] = useState(true)
  const [resample, setResample] = useState<Resample>('bicubic')
  const valid = w >= 1 && h >= 1 && w <= 16384 && h <= 16384
  const ok = () => {
    if (!valid) return
    close()
    if (w !== W || h !== H) actions.resizeImage(w, h, resample)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Image Size</div>
        <div className="dialog-body column">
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
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!valid} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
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
  const [w, setW] = useState(W)
  const [h, setH] = useState(H)
  const [relative, setRelative] = useState(false)
  const [anchor, setAnchor] = useState<readonly [number, number]>([0.5, 0.5])
  const width = relative ? W + w : w
  const height = relative ? H + h : h
  const valid = width >= 1 && height >= 1 && width <= 16384 && height <= 16384
  const ok = () => {
    if (!valid) return
    close()
    if (width !== W || height !== H) actions.resizeCanvas(width, height, anchor)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Canvas Size</div>
        <div className="dialog-body column">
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
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!valid} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}
