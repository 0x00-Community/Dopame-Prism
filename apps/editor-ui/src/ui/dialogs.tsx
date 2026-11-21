import { useEffect, useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { store, useDoc } from '../core/store.ts'
import { Check } from './chrome.tsx'
import { Dropdown, Field, Icon } from './widgets.tsx'

type Resample = 'bicubic' | 'bilinear' | 'nearest'

const RESAMPLE: ReadonlyArray<{ id: Resample; label: string }> = [
  { id: 'bicubic', label: 'Bicubic (smooth gradients)' },
  { id: 'bilinear', label: 'Bilinear' },
  { id: 'nearest', label: 'Nearest Neighbor (hard edges)' },
]

function megabytes(w: number, h: number): string {
  return `${((w * h * 3) / 2 ** 20).toFixed(1)}M`
}

function digits(value: string): number {
  return Number(value.replace(/[^\d]/g, '')) || 0
}

function useEnter(run: () => void): void {
  const latest = useRef(run)
  latest.current = run
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.key !== 'Enter') return
      e.preventDefault()
      latest.current()
    }
    window.addEventListener('keydown', key)
    return () => window.removeEventListener('keydown', key)
  }, [])
}

function close(): void {
  store.set({ dialog: null })
}

export function FeatherDialog() {
  const [radius, setRadius] = useState(5)
  const valid = radius > 0 && radius <= 250
  const ok = () => {
    if (!valid) return
    close()
    actions.featherSelection(radius)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog">
        <div className="dialog-title">Feather Selection</div>
        <div className="dialog-body column">
          <div className="dialog-form">
            <Field label="Feather Radius:">
              <input value={String(radius)} onChange={(e) => setRadius(digits(e.target.value))} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
            </Field>
            <span className="muted">pixels</span>
          </div>
          <Check label="Apply effect at canvas bounds" checked={false} disabled />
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
            <span className={linked ? 'size-link on' : 'size-link'} title="Constrain proportions" onPointerUp={() => setLinked(!linked)}>
              <Icon name="link" size={14} />
            </span>
            <div className="dialog-form">
              <Field label="Width">
                <input
                  value={String(w)}
                  onChange={(e) => {
                    const v = digits(e.target.value)
                    setW(v)
                    if (linked) setH(Math.max(1, Math.round((v * H) / W)))
                  }}
                  onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()}
                />
              </Field>
              <Field label="Height">
                <input
                  value={String(h)}
                  onChange={(e) => {
                    const v = digits(e.target.value)
                    setH(v)
                    if (linked) setW(Math.max(1, Math.round((v * W) / H)))
                  }}
                  onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()}
                />
              </Field>
              <Field label="Resample">
                <Dropdown<Resample> value={resample} options={RESAMPLE} onChange={setResample} width={210} />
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
              <Field label="Width">
                <input value={String(w)} onChange={(e) => setW((e.target.value.trim().startsWith('-') ? -1 : 1) * digits(e.target.value))} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
              </Field>
              <Field label="Height">
                <input value={String(h)} onChange={(e) => setH((e.target.value.trim().startsWith('-') ? -1 : 1) * digits(e.target.value))} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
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
