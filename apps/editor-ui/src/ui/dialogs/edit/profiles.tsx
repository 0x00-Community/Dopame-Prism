import * as actions from '../../../actions/index.ts'
import { BUILTIN_PROFILES, type ProfilePolicy } from '../../../model/colorProfile.ts'
import { store, useApp, useDoc } from '../../../state/store.ts'
import { Dropdown, Field } from '../../widgets/widgets.tsx'
import { DialogFrame, Radios, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

const WORKING = BUILTIN_PROFILES[0]!
const PROFILE_OPTIONS = BUILTIN_PROFILES.map((p) => ({ id: p.key, label: p.name }))

export function ProfileMismatchDialog() {
  const pending = useApp((s) => s.profileMismatch)
  const keep = useDialogValues()
  const [policy, setPolicy] = keep<ProfilePolicy>(() => (store.state.prefs.rgbPolicy === 'convert' ? 'convert' : store.state.prefs.rgbPolicy === 'off' ? 'discard' : 'keep'))
  const finish = (choice: ProfilePolicy | null) => {
    store.set({ dialog: null, profileMismatch: null })
    pending?.resolve(choice)
  }
  if (!pending) return null
  return (
    <DialogFrame title="Embedded Profile Mismatch" buttons={{ ok: () => finish(policy), cancel: () => finish(null) }}>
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
    </DialogFrame>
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
  const keep = useDialogValues()
  const [mode, setMode] = keep<'none' | 'working' | 'profile'>(!now.tagged ? 'none' : now.key === WORKING.key ? 'working' : 'profile')
  const [profile, setProfile] = keep(now.key && now.key !== WORKING.key ? now.key : 'display-p3')
  const ok = () => {
    close()
    void actions.assignProfile(mode === 'none' ? 'none' : mode === 'working' ? WORKING.key : profile)
  }
  if (!doc) return null
  return (
    <DialogFrame title="Assign Profile" buttons={{ ok }}>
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
    </DialogFrame>
  )
}

export function ConvertProfileDialog() {
  const doc = useDoc()
  const now = currentProfile()
  const keep = useDialogValues()
  const [profile, setProfile] = keep(now.key === WORKING.key ? 'display-p3' : WORKING.key)
  const ok = () => {
    close()
    void actions.convertProfile(profile)
  }
  if (!doc) return null
  return (
    <DialogFrame title="Convert to Profile" buttons={{ ok }}>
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
    </DialogFrame>
  )
}
