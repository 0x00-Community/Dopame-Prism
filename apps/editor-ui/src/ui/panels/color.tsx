import { useEffect, useMemo, useRef, useState } from 'react'
import { store, useApp } from '../../core/store.ts'
import { hsvToRgb, rgbToHex, rgbToHsv } from '../../core/color.ts'
import type { Rgb } from '../../core/types.ts'
import { Icon, ImageCanvas, Panel } from '../widgets.tsx'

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
