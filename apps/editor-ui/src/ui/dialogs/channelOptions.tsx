import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import { store, useApp, useDoc } from '../../state/store.ts'
import type { Rgb } from '../../model/types.ts'
import { ColorField, Field, NumberField } from '../widgets/widgets.tsx'
import { close, Radios, useCancel, useEnter } from './frame.tsx'

type Indicates = 'masked' | 'selected'

export function ChannelOptionsDialog() {
  const doc = useDoc()
  const target = useApp((s) => s.channelOptionsFor)
  const quickDefaults = useApp((s) => s.quickMaskOptions)
  const quick = target === 'Q'
  const channel = doc?.channels.find((c) => c.id === target) ?? null
  const initial = channel ?? (quick ? { name: 'Quick Mask', ...quickDefaults } : null)
  const [name, setName] = useState(channel?.name ?? '')
  const [indicates, setIndicates] = useState<Indicates>(initial?.selected_areas ? 'selected' : 'masked')
  const [color, setColor] = useState<Rgb>([...(initial?.color ?? [255, 0, 0])] as Rgb)
  const [opacity, setOpacity] = useState(Math.round((initial?.opacity ?? 0.5) * 100))
  const ok = () => {
    const options = { color: [color[0], color[1], color[2]] as const, opacity: opacity / 100, selected_areas: indicates === 'selected' }
    if (quick) store.set({ quickMaskOptions: options })
    if (channel) actions.setChannelOptions(channel.id, { ...options, ...(quick || !name.trim() || name.trim() === channel.name ? {} : { name: name.trim() }) })
    store.set({ dialog: null, channelOptionsFor: null })
  }
  useEnter(ok)
  useCancel(close)
  if (!initial) return null
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">{quick ? 'Quick Mask Options' : 'Channel Options'}</div>
        <div className="dialog-body column adjust">
          {quick ? null : (
            <Field label="Name:">
              <input aria-label="Name" value={name} autoFocus onChange={(e) => setName(e.target.value)} onFocus={(e) => e.currentTarget.select()} />
            </Field>
          )}
          <span className="dialog-section">Color Indicates:</span>
          <Radios<Indicates>
            value={indicates}
            options={[
              { id: 'masked', label: 'Masked Areas' },
              { id: 'selected', label: 'Selected Areas' },
            ]}
            onChange={setIndicates}
          />
          <span className="dialog-section">Color</span>
          <Field label="Color:">
            <ColorField value={color} onChange={setColor} live={false} />
          </Field>
          <Field label="Opacity:">
            <NumberField value={opacity} min={0} max={100} unit="%" width={56} onChange={setOpacity} />
          </Field>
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
