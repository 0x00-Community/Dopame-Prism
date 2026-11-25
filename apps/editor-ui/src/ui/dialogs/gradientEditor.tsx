import { useEffect, useRef, useState, type PointerEvent as ReactPointerEvent } from 'react'
import { gradientSwatch, resolveGradient, sampleGradient, type ColorStop, type GradientDef, type OpacityStop, type StopColor } from '../../model/gradient.ts'
import { addGradientPreset, removeGradientPreset } from '../../state/presets/gradientPresets.ts'
import { store, useApp } from '../../state/store.ts'
import type { Rgb3 } from '../../model/types.ts'
import { GradientPresetGrid } from '../options/gradientPicker.tsx'
import { ColorField, Dropdown, fieldKeys, ImageCanvas, NumberField } from '../widgets/widgets.tsx'
import { close, useCancel } from './frame.tsx'

const BAR = 440
const PAD = 8
const TEAR = 36

type Kind = 'color' | 'opacity'

interface Selection {
  readonly kind: Kind
  readonly index: number
}

const clamp = (v: number, lo: number, hi: number) => Math.min(hi, Math.max(lo, v))
const pct = (v: number) => String(Math.round(v * 100))
const hex = (c: Rgb3) => `#${c.map((v) => Math.round(v).toString(16).padStart(2, '0')).join('')}`

function neighbours<T extends { at: number }>(stops: readonly T[], index: number): { prev: number | null; next: number | null } {
  const order = stops.map((s, i) => [s.at, i] as const).sort((a, b) => a[0] - b[0] || a[1] - b[1])
  const k = order.findIndex(([, i]) => i === index)
  return { prev: k > 0 ? order[k - 1]![1] : null, next: k + 1 < order.length ? order[k + 1]![1] : null }
}

function Marker({ kind, fill, selected, left }: { kind: Kind; fill: string; selected: boolean; left: number }) {
  const up = kind === 'color'
  return (
    <svg className="gradient-stop" width={13} height={16} style={{ left: left - 6.5 }} viewBox="0 0 13 16">
      {up ? (
        <>
          <path d="M6.5 0.5 L12.5 6 L0.5 6 Z" fill={selected ? '#1473e6' : '#d0d0d0'} stroke="#202020" />
          <rect x={0.5} y={6} width={12} height={9.5} fill={fill} stroke="#202020" />
        </>
      ) : (
        <>
          <rect x={0.5} y={0.5} width={12} height={9.5} fill={fill} stroke="#202020" />
          <path d="M0.5 10 L12.5 10 L6.5 15.5 Z" fill={selected ? '#1473e6' : '#d0d0d0'} stroke="#202020" />
        </>
      )}
    </svg>
  )
}

export function GradientEditorDialog() {
  const initial = useApp((s) => s.gradient.def)
  useCancel(close)
  return (
    <GradientEditor
      initial={initial}
      onOk={(def) => {
        store.set((s) => ({ gradient: { ...s.gradient, def } }))
        close()
      }}
      onCancel={close}
    />
  )
}

export function GradientEditor({
  initial,
  onOk,
  onCancel,
  opacity = true,
}: {
  initial: GradientDef
  onOk: (def: GradientDef) => void
  onCancel: () => void
  opacity?: boolean
}) {
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const [def, setDef] = useState<GradientDef>(initial)
  const [name, setName] = useState(initial.name)
  const [sel, setSel] = useState<Selection | null>({ kind: 'color', index: 0 })
  const [tearing, setTearing] = useState(false)
  const bar = useRef<HTMLDivElement>(null)
  const resolved = resolveGradient(def, false, fg, bg)
  const colorOf = (c: StopColor): Rgb3 => (c === 'fg' ? fg : c === 'bg' ? bg : c)

  const edit = (next: GradientDef) => {
    setDef(next)
    setName('Custom')
  }
  const custom = (colors: readonly ColorStop[], opacities: readonly OpacityStop[]): GradientDef => ({ name: 'Custom', colors, opacities })
  const setColorStop = (i: number, patch: Partial<ColorStop>) => edit(custom(def.colors.map((s, k) => (k === i ? { ...s, ...patch } : s)), def.opacities))
  const setOpacityStop = (i: number, patch: Partial<OpacityStop>) => edit(custom(def.colors, def.opacities.map((s, k) => (k === i ? { ...s, ...patch } : s))))
  const removeStop = (s: Selection) => {
    if (s.kind === 'color' && def.colors.length > 2) edit(custom(def.colors.filter((_, k) => k !== s.index), def.opacities))
    if (s.kind === 'opacity' && def.opacities.length > 2) edit(custom(def.colors, def.opacities.filter((_, k) => k !== s.index)))
    setSel(null)
  }
  const atOf = (clientX: number) => {
    const r = bar.current!.getBoundingClientRect()
    return clamp((clientX - r.left - PAD) / BAR, 0, 1)
  }

  const dragStop = (e: ReactPointerEvent, kind: Kind, index: number) => {
    e.stopPropagation()
    setSel({ kind, index })
    const y0 = e.clientY
    let current = def
    let torn = false
    const move = (ev: PointerEvent) => {
      const at = atOf(ev.clientX)
      const count = kind === 'color' ? current.colors.length : current.opacities.length
      torn = count > 2 && Math.abs(ev.clientY - y0) > TEAR
      setTearing(torn)
      current =
        kind === 'color'
          ? custom(current.colors.map((s, k) => (k === index ? { ...s, at } : s)), current.opacities)
          : custom(current.colors, current.opacities.map((s, k) => (k === index ? { ...s, at } : s)))
      edit(current)
    }
    const up = () => {
      window.removeEventListener('pointermove', move)
      window.removeEventListener('pointerup', up)
      setTearing(false)
      if (torn) {
        const keep = (_: unknown, k: number) => k !== index
        edit(kind === 'color' ? custom(current.colors.filter(keep), current.opacities) : custom(current.colors, current.opacities.filter(keep)))
        setSel(null)
      }
    }
    window.addEventListener('pointermove', move)
    window.addEventListener('pointerup', up)
  }

  const dragMid = (e: ReactPointerEvent, kind: Kind, from: number, to: number) => {
    e.stopPropagation()
    const stops = kind === 'color' ? def.colors : def.opacities
    const a = stops[from]!.at
    const b = stops[to]!.at
    let current = def
    const move = (ev: PointerEvent) => {
      const mid = b > a ? clamp((atOf(ev.clientX) - a) / (b - a), 0.05, 0.95) : 0.5
      current =
        kind === 'color'
          ? custom(current.colors.map((s, k) => (k === from ? { ...s, mid } : s)), current.opacities)
          : custom(current.colors, current.opacities.map((s, k) => (k === from ? { ...s, mid } : s)))
      edit(current)
    }
    const up = () => {
      window.removeEventListener('pointermove', move)
      window.removeEventListener('pointerup', up)
    }
    window.addEventListener('pointermove', move)
    window.addEventListener('pointerup', up)
  }

  const addStop = (e: ReactPointerEvent, kind: Kind) => {
    const at = atOf(e.clientX)
    const c = sampleGradient(resolved, at)
    if (kind === 'color') {
      const color: Rgb3 = [Math.round(c[0]), Math.round(c[1]), Math.round(c[2])]
      edit(custom([...def.colors, { at, mid: 0.5, color }], def.opacities))
      setSel({ kind, index: def.colors.length })
    } else {
      edit(custom(def.colors, [...def.opacities, { at, mid: 0.5, opacity: Math.round(c[3] / 2.55) / 100 }]))
      setSel({ kind, index: def.opacities.length })
    }
  }

  const mids = (kind: Kind) => {
    if (!sel || sel.kind !== kind) return null
    const stops: ReadonlyArray<{ at: number; mid: number }> = kind === 'color' ? def.colors : def.opacities
    const { prev, next } = neighbours(stops, sel.index)
    const pairs: Array<readonly [number, number]> = []
    if (prev !== null) pairs.push([prev, sel.index])
    if (next !== null) pairs.push([sel.index, next])
    return pairs.map(([from, to]) => {
      const a = stops[from]!
      const b = stops[to]!
      const x = PAD + (a.at + (b.at - a.at) * a.mid) * BAR
      return (
        <span
          key={`${from}-${to}`}
          className="gradient-mid"
          style={{ left: x - 4 }}
          title={`Midpoint ${pct(a.mid)}%`}
          onPointerDown={(e) => dragMid(e, kind, from, to)}
        />
      )
    })
  }

  const ok = () => onOk({ ...def, name })
  const latest = useRef({ ok, onCancel })
  latest.current = { ok, onCancel }
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.key !== 'Enter' && e.key !== 'Escape') return
      e.preventDefault()
      e.stopImmediatePropagation()
      if (e.key === 'Enter') latest.current.ok()
      else latest.current.onCancel()
    }
    window.addEventListener('keydown', key, true)
    return () => window.removeEventListener('keydown', key, true)
  }, [])

  const selColor = sel?.kind === 'color' ? def.colors[sel.index] : undefined
  const selOpacity = sel?.kind === 'opacity' ? def.opacities[sel.index] : undefined
  const colorMode: 'user' | 'fg' | 'bg' = selColor ? (typeof selColor.color === 'string' ? selColor.color : 'user') : 'user'

  return (
    <div className="dialog-backdrop">
      <div className="dialog gradient-editor">
        <div className="dialog-title">Gradient Editor</div>
        <div className="dialog-body column">
          <div className="gradient-editor-presets">
            <GradientPresetGrid
              current={def}
              onPick={(d) => {
                setDef(d)
                setName(d.name)
                setSel(null)
              }}
              onRemove={removeGradientPreset}
            />
          </div>
          <div className="gradient-editor-name">
            <span>Name:</span>
            <input value={name} onChange={(e) => setName(e.target.value)} onKeyDown={fieldKeys} />
            <button onPointerUp={() => addGradientPreset({ ...def, name: name.trim() || 'Custom' })}>New</button>
          </div>
          <div className="gradient-editor-type">Gradient Type: Solid</div>
          <div className={tearing ? 'gradient-bar tearing' : 'gradient-bar'} ref={bar}>
            <div
              className={opacity ? 'gradient-stops-row opacity' : 'gradient-stops-row opacity hidden'}
              title="Click to add an opacity stop"
              onPointerDown={(e) => opacity && addStop(e, 'opacity')}
            >
              {def.opacities.map((s, i) => {
                const g = Math.round(255 * (1 - s.opacity))
                return (
                  <span key={i} onPointerDown={(e) => dragStop(e, 'opacity', i)}>
                    <Marker kind="opacity" fill={`rgb(${g},${g},${g})`} selected={sel?.kind === 'opacity' && sel.index === i} left={PAD + s.at * BAR} />
                  </span>
                )
              })}
              {mids('opacity')}
            </div>
            <div className="gradient-ramp" style={{ left: PAD }}>
              <ImageCanvas width={BAR} height={28} data={gradientSwatch(BAR, 28, resolved, null)} />
            </div>
            <div className="gradient-stops-row color" title="Click to add a color stop" onPointerDown={(e) => addStop(e, 'color')}>
              {def.colors.map((s, i) => (
                <span key={i} onPointerDown={(e) => dragStop(e, 'color', i)}>
                  <Marker kind="color" fill={hex(colorOf(s.color))} selected={sel?.kind === 'color' && sel.index === i} left={PAD + s.at * BAR} />
                </span>
              ))}
              {mids('color')}
            </div>
          </div>
          <fieldset className="gradient-editor-stops">
            <legend>Stops</legend>
            <div className={selOpacity ? 'gradient-stop-fields' : opacity ? 'gradient-stop-fields disabled' : 'gradient-stop-fields hidden'}>
              <span>Opacity:</span>
              <NumberField
                className=""
                width={48}
                value={selOpacity ? Math.round(selOpacity.opacity * 100) : 0}
                min={0}
                max={100}
                format={(v) => (selOpacity ? String(v) : '')}
                disabled={!selOpacity}
                live
                onChange={(v) => sel && selOpacity && setOpacityStop(sel.index, { opacity: v / 100 })}
              />
              <span>%</span>
              <span>Location:</span>
              <NumberField
                className=""
                width={48}
                value={selOpacity ? Math.round(selOpacity.at * 100) : 0}
                min={0}
                max={100}
                format={(v) => (selOpacity ? String(v) : '')}
                disabled={!selOpacity}
                live
                onChange={(v) => sel && selOpacity && setOpacityStop(sel.index, { at: v / 100 })}
              />
              <span>%</span>
              <button disabled={!selOpacity || def.opacities.length <= 2} onPointerUp={() => sel && removeStop(sel)}>
                Delete
              </button>
            </div>
            <div className={selColor ? 'gradient-stop-fields' : 'gradient-stop-fields disabled'}>
              <span>Color:</span>
              {selColor ? (
                <ColorField value={colorOf(selColor.color)} onChange={(color) => sel && setColorStop(sel.index, { color })} />
              ) : (
                <span className="style-swatch" />
              )}
              <Dropdown<'user' | 'fg' | 'bg'>
                value={colorMode}
                width={110}
                options={[
                  { id: 'user', label: 'User Color' },
                  { id: 'fg', label: 'Foreground' },
                  { id: 'bg', label: 'Background' },
                ]}
                onChange={(m) => sel && selColor && setColorStop(sel.index, { color: m === 'user' ? colorOf(selColor.color) : m })}
              />
              <span>Location:</span>
              <NumberField
                className=""
                width={48}
                value={selColor ? Math.round(selColor.at * 100) : 0}
                min={0}
                max={100}
                format={(v) => (selColor ? String(v) : '')}
                disabled={!selColor}
                live
                onChange={(v) => sel && selColor && setColorStop(sel.index, { at: v / 100 })}
              />
              <span>%</span>
              <button disabled={!selColor || def.colors.length <= 2} onPointerUp={() => sel && removeStop(sel)}>
                Delete
              </button>
            </div>
          </fieldset>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={onCancel}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}
