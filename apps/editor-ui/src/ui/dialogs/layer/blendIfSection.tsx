import { useRef, useState, type PointerEvent as ReactPointerEvent } from 'react'
import type { BlendIfChannel, BlendIfWire, BlendRangeWire } from '../../../model/types.ts'
import { BLEND_IF_CHANNELS, dragHandle, formatRange, rangeOf, withRange, type BlendHandle } from '../../../model/blendIf.ts'
import { Dropdown, Field } from '../../widgets/widgets.tsx'

const BLEND_IF_LABELS: Record<BlendIfChannel, string> = { gray: 'Gray', red: 'Red', green: 'Green', blue: 'Blue' }
const BLEND_IF_RAMP: Record<BlendIfChannel, string> = {
  gray: 'linear-gradient(to right, rgb(0, 0, 0), rgb(255, 255, 255))',
  red: 'linear-gradient(to right, rgb(0, 0, 0), rgb(255, 0, 0))',
  green: 'linear-gradient(to right, rgb(0, 0, 0), rgb(0, 255, 0))',
  blue: 'linear-gradient(to right, rgb(0, 0, 0), rgb(0, 0, 255))',
}
const BLEND_BAR = 256
const BLEND_HIT = 7

function BlendIfSlider({ label, channel, range, onChange }: { label: string; channel: BlendIfChannel; range: BlendRangeWire; onChange: (r: BlendRangeWire) => void }) {
  const drag = useRef<{ handle: BlendHandle | 'black' | 'white'; alt: boolean; start: number; range: BlendRangeWire } | null>(null)
  const bar = useRef<HTMLDivElement>(null)
  const valueAt = (clientX: number) => {
    const box = bar.current?.getBoundingClientRect()
    if (!box) return 0
    return Math.max(0, Math.min(255, Math.round(((clientX - box.left) / box.width) * 255)))
  }
  const [bl, bh, wl, wh] = range
  const down = (e: ReactPointerEvent<HTMLDivElement>) => {
    const box = bar.current?.getBoundingClientRect()
    if (!box) return
    const px = e.clientX - box.left
    const at = (v: number) => (v / 255) * box.width
    const hits: { handle: BlendHandle | 'black' | 'white'; d: number }[] = [
      { handle: bl === bh ? 'black' : 'black-lo', d: Math.abs(px - at(bl)) },
      { handle: bl === bh ? 'black' : 'black-hi', d: Math.abs(px - at(bh)) },
      { handle: wl === wh ? 'white' : 'white-lo', d: Math.abs(px - at(wl)) },
      { handle: wl === wh ? 'white' : 'white-hi', d: Math.abs(px - at(wh)) },
    ]
    const best = hits.reduce((a, b) => (b.d < a.d || (b.d === a.d && px > at(wl) && b.handle.startsWith('white')) ? b : a))
    if (best.d > BLEND_HIT) return
    e.currentTarget.setPointerCapture(e.pointerId)
    drag.current = { handle: best.handle, alt: e.altKey, start: valueAt(e.clientX), range }
    e.preventDefault()
  }
  const move = (e: ReactPointerEvent<HTMLDivElement>) => {
    const d = drag.current
    if (!d) return
    const v = valueAt(e.clientX)
    let handle = d.handle
    if (handle === 'black' || handle === 'white') {
      if (!d.alt) {
        handle = handle === 'black' ? 'black-lo' : 'white-hi'
      } else {
        if (v === d.start) return
        handle = handle === 'black' ? (v < d.start ? 'black-lo' : 'black-hi') : v < d.start ? 'white-lo' : 'white-hi'
        d.handle = handle
      }
    }
    onChange(dragHandle(d.range, handle, v, d.alt))
    d.range = dragHandle(d.range, handle, v, d.alt)
  }
  const up = () => {
    drag.current = null
  }
  const x = (v: number) => (v / 255) * BLEND_BAR
  const tri = (v: number, half: 'both' | 'left' | 'right', white: boolean) => {
    const c = x(v)
    const pts = half === 'left' ? `${c},0 ${c - 5},9 ${c},9` : half === 'right' ? `${c},0 ${c},9 ${c + 5},9` : `${c},0 ${c - 5},9 ${c + 5},9`
    return <polygon points={pts} className={white ? 'blend-if-handle white' : 'blend-if-handle black'} />
  }
  return (
    <div className="blend-if-slider" data-blend-if={label === 'This Layer:' ? 'this' : 'under'}>
      <div className="blend-if-values">
        <span className="blend-if-label">{label}</span>
        <span className="blend-if-number">{formatRange(bl, bh)}</span>
        <span className="blend-if-number end">{formatRange(wl, wh)}</span>
      </div>
      <div className="blend-if-track" onPointerDown={down} onPointerMove={move} onPointerUp={up} onPointerCancel={up}>
        <div ref={bar} className="blend-if-ramp" style={{ background: BLEND_IF_RAMP[channel] }} />
        <svg className="blend-if-handles" width={BLEND_BAR + 12} height={10} viewBox={`-6 0 ${BLEND_BAR + 12} 10`}>
          {bl === bh ? tri(bl, 'both', false) : [tri(bl, 'left', false), tri(bh, 'right', false)]}
          {wl === wh ? tri(wl, 'both', true) : [tri(wl, 'left', true), tri(wh, 'right', true)]}
        </svg>
      </div>
    </div>
  )
}

export function BlendIfSection({ value, onChange }: { value: BlendIfWire | null; onChange: (v: BlendIfWire | null) => void }) {
  const [channel, setChannel] = useState<BlendIfChannel>('gray')
  return (
    <>
      <Field label="Blend If:">
        <Dropdown<BlendIfChannel> value={channel} options={BLEND_IF_CHANNELS.map((c) => ({ id: c, label: BLEND_IF_LABELS[c] }))} width={110} onChange={setChannel} />
      </Field>
      <div className="blend-if">
        <BlendIfSlider label="This Layer:" channel={channel} range={rangeOf(value, channel, 'this')} onChange={(r) => onChange(withRange(value, channel, 'this', r))} />
        <BlendIfSlider label="Underlying Layer:" channel={channel} range={rangeOf(value, channel, 'under')} onChange={(r) => onChange(withRange(value, channel, 'under', r))} />
      </div>
    </>
  )
}
