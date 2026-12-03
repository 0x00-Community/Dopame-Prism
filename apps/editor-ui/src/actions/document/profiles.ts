import type { ProfilePolicy } from '../../model/colorProfile.ts'
import { recordStep } from '../../state/presets/macroStore.ts'
import { op } from '../../model/ops.ts'
import { store } from '../../state/store.ts'
import { guarded } from '../core/internal.ts'
import type { DocumentSession } from '../../session/session.ts'

export function assignProfile(profile: string, doc: DocumentSession | null = store.doc): Promise<void> {
  if (!doc) return Promise.resolve()
  recordStep('Assign Profile', { kind: 'profile', mode: 'assign', profile })
  return guarded(() => doc.commit('Assign Profile', [op('image.assign_profile', '', { profile })])) as Promise<void>
}

export function convertProfile(profile: string, doc: DocumentSession | null = store.doc): Promise<void> {
  if (!doc) return Promise.resolve()
  recordStep('Convert to Profile', { kind: 'profile', mode: 'convert', profile })
  return guarded(() => doc.commit('Convert to Profile', [op('image.convert_profile', '', { profile })])) as Promise<void>
}

export function askProfilePolicy(file: string, embedded: string): Promise<ProfilePolicy | null> {
  return new Promise((resolve) => store.set({ dialog: 'profileMismatch', profileMismatch: { file, embedded, resolve } }))
}
