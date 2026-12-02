import { useEffect, useState } from 'react'
import * as actions from '../../../actions/index.ts'
import { PROOF_INTENTS, type ProofIntent } from '../../../model/proofLut.ts'
import { store, useApp } from '../../../state/store.ts'
import { Check, Dropdown, Field } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'

const INTENT_OPTIONS = (Object.keys(PROOF_INTENTS) as ProofIntent[]).map((id) => ({ id, label: PROOF_INTENTS[id] }))

export function ProofSetupDialog() {
  const profiles = useApp((s) => s.proofProfiles)
  const proof = useApp((s) => s.cmykProof)
  useEffect(() => {
    void actions.loadProofProfiles()
  }, [])
  const [before] = useState(() => ({ cmykProof: store.state.cmykProof, proofColors: store.state.proofColors, proofSetup: store.state.proofSetup }))
  const options = profiles.map((p) => ({ id: p.path, label: p.synthetic ? `${p.name} (built-in approximation)` : p.name }))
  const set = (patch: Partial<typeof proof>) => actions.setCmykProof({ ...proof, ...patch, custom: true })
  const cancel = () => {
    store.set(before)
    close()
  }
  const paper = proof.simulate === 'paper'
  return (
    <DialogFrame title="Customize Proof Condition" buttons={{ ok: close, cancel }}>
      <Field label="Device to Simulate:">
        {options.length > 0 && proof.profile ? (
          <Dropdown<string> value={proof.profile} options={options} onChange={(path) => set({ profile: path, name: profiles.find((p) => p.path === path)?.name ?? path })} width={280} />
        ) : (
          <span className="field-static">Looking for CMYK profiles…</span>
        )}
      </Field>
      <Field label="Rendering Intent:">
        <Dropdown<ProofIntent> value={proof.intent} options={INTENT_OPTIONS} onChange={(intent) => set({ intent })} width={200} />
      </Field>
      <Field label="">
        <Check label="Black Point Compensation" checked={proof.bpc} disabled={proof.intent === 'absolute'} onChange={(bpc) => set({ bpc })} />
      </Field>
      <span className="muted">Display Options (On-Screen)</span>
      <Field label="">
        <Check label="Simulate Paper Color" checked={paper} onChange={(v) => set({ simulate: v ? 'paper' : 'none' })} />
      </Field>
      <Field label="">
        <Check label="Simulate Black Ink" checked={paper || proof.simulate === 'ink'} disabled={paper} onChange={(v) => set({ simulate: v ? 'ink' : 'none' })} />
      </Field>
      <span className="muted">Profiles come from the system ICC folders; the built-in approximation is a synthetic press profile for systems without one.</span>
    </DialogFrame>
  )
}
