import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import { BUILTIN_PROFILES, type ProfilePolicy } from '../../model/colorProfile.ts'
import { store, useApp, useDoc } from '../../state/store.ts'
import { Dropdown, Field } from '../widgets/widgets.tsx'
import { Radios, close, useCancel, useEnter } from './frame.tsx'

const WORKING = BUILTIN_PROFILES[0]!
const PROFILE_OPTIONS = BUILTIN_PROFILES.map((p) => ({ id: p.key, label: p.name }))

export function ProfileMismatchDialog() {
  const pending = useApp((s) => s.profileMismatch)
  const [policy, setPolicy] = useState<ProfilePolicy>(() => (store.state.prefs.rgbPolicy === 'convert' ? 'convert' : store.state.prefs.rgbPolicy === 'off' ? 'discard' : 'keep'))
  const finish = (choice: ProfilePolicy | null) => {
    store.set({ dialog: null, profileMismatch: null })
    pending?.resolve(choice)
  }
  useEnter(() => finish(policy))
  useCancel(() => finish(null))
  if (!pending) return null
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Embedded Profile Mismatch</div>
        <div className="dialog-body column">
          <span>The document “{pending.file}” has an embedded color profile that does not match the current RGB working space.</span>
          <Field label="Embedded:">
            <span className="field-static">{pending.embedded}</span>
          </Field>
          <Field label="Working:">
            <span className="field-static">RGB: {WORKING.name}</span>
          </Field>
          <span className="muted">How do you want to proceed?</span>
          <Radios<ProfilePolicy>
            value={policy}
            options={[
              { id: 'keep', label: 'Use the embedded profile (instead of the working space)' },
              { id: 'convert', label: "Convert document's colors to the working space" },
              { id: 'discard', label: "Discard the embedded profile (don't color manage)" },
            ]}
            onChange={setPolicy}
          />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={() => finish(null)}>Cancel</button>
          <button className="primary" onPointerUp={() => finish(policy)}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

function currentProfile(): { tagged: boolean; name: string; key: string | null } {
  const p = store.doc?.snapshot.color?.profile
  if (!p || !p.tagged) return { tagged: false, name: 'Untagged RGB', key: null }
  const builtin = BUILTIN_PROFILES.find((b) => b.name === p.name)
  return { tagged: true, name: p.name, key: builtin?.key ?? null }
}

export function AssignProfileDialog() {
  const doc = useDoc()
  const now = currentProfile()
  const [mode, setMode] = useState<'none' | 'working' | 'profile'>(!now.tagged ? 'none' : now.key === WORKING.key ? 'working' : 'profile')
  const [profile, setProfile] = useState(now.key && now.key !== WORKING.key ? now.key : 'display-p3')
  const ok = () => {
    close()
    void actions.assignProfile(mode === 'none' ? 'none' : mode === 'working' ? WORKING.key : profile)
  }
  useEnter(ok)
  if (!doc) return null
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Assign Profile</div>
        <div className="dialog-body column">
          <span className="muted">Assign Profile:</span>
          <Radios<'none' | 'working' | 'profile'>
            value={mode}
            options={[
              { id: 'none', label: "Don't Color Manage This Document" },
              { id: 'working', label: `Working RGB: ${WORKING.name}` },
              { id: 'profile', label: 'Profile:' },
            ]}
            onChange={setMode}
          />
          <Field label="">
            <Dropdown<string> value={profile} options={PROFILE_OPTIONS} onChange={(v) => (setProfile(v), setMode('profile'))} width={240} />
          </Field>
          <span className="muted">The color numbers stay the same; only their meaning (and the display) changes. Current: {now.name}</span>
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

export function ConvertProfileDialog() {
  const doc = useDoc()
  const now = currentProfile()
  const [profile, setProfile] = useState(now.key === WORKING.key ? 'display-p3' : WORKING.key)
  const ok = () => {
    close()
    void actions.convertProfile(profile)
  }
  useEnter(ok)
  if (!doc) return null
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Convert to Profile</div>
        <div className="dialog-body column">
          <span className="muted">Source Space</span>
          <Field label="Profile:">
            <span className="field-static">{now.tagged ? now.name : `${now.name} (treated as ${WORKING.name})`}</span>
          </Field>
          <span className="muted">Destination Space</span>
          <Field label="Profile:">
            <Dropdown<string> value={profile} options={PROFILE_OPTIONS} onChange={setProfile} width={240} />
          </Field>
          <span className="muted">Conversion Options</span>
          <Field label="Intent:">
            <span className="field-static">Relative Colorimetric</span>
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
