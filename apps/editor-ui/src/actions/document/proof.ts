import type { DocumentSession } from '../../session/session.ts'
import { proofProfiles } from '../../session/session.ts'
import { type CmykProof, type ProofLut, proofKey } from '../../model/proofLut.ts'
import { perf } from '../../platform/perf.ts'
import { store } from '../../state/store.ts'
import { viewport } from '../../platform/viewport.ts'

const LUTS = new WeakMap<DocumentSession, { key: string; lut: Promise<ProofLut | null> }>()
let listing: Promise<void> | null = null

export function loadProofProfiles(force = false): Promise<void> {
  if (listing && !force) return listing
  listing = proofProfiles()
    .then(({ profiles, working }) => {
      const cmyk = store.state.cmykProof
      const known = profiles.some((p) => p.path === cmyk.profile)
      const name = (path: string) => profiles.find((p) => p.path === path)?.name ?? path
      const profile = known && cmyk.custom ? cmyk.profile! : working
      store.set({ proofProfiles: profiles, workingCmyk: working, cmykProof: { ...cmyk, profile, name: name(profile) } })
    })
    .catch((e: unknown) => {
      listing = null
      console.warn('[proof] profile list failed', e)
    })
  return listing
}

export function setCmykProof(proof: CmykProof): void {
  store.set({ cmykProof: proof, proofSetup: 'cmyk', proofColors: true })
}

export function chooseWorkingCmyk(): void {
  const working = store.state.workingCmyk
  const name = store.state.proofProfiles.find((p) => p.path === working)?.name ?? 'Working CMYK'
  setCmykProof({ ...store.state.cmykProof, profile: working, name, custom: false })
}

export function toggleGamutWarning(): void {
  store.set({ gamutWarning: !store.state.gamutWarning })
}

function lutFor(doc: DocumentSession, proof: CmykProof): { key: string; lut: Promise<ProofLut | null> } {
  const space = doc.display.displaySpace
  const key = proofKey(proof, space, doc.snapshot.color?.profile?.hash ?? '')
  const hit = LUTS.get(doc)
  if (hit && hit.key === key) return hit
  const t0 = performance.now()
  const lut = doc
    .proofLut(proof, space)
    .then(({ lut, buildMs, name }) => {
      perf.sample('proof:lut', performance.now() - t0)
      console.info(`[proof] lut ${lut.size}^3 ${name} ${proof.intent} bpc=${proof.bpc} simulate=${proof.simulate} ${space} build ${buildMs.toFixed(1)} ms round trip ${(performance.now() - t0).toFixed(1)} ms out-of-gamut nodes ${lut.outOfGamut} bytes ${lut.nodes.byteLength}`)
      return lut
    })
    .catch((e: unknown) => {
      console.warn('[proof] lut failed', e)
      LUTS.delete(doc)
      return null
    })
  const entry = { key, lut }
  LUTS.set(doc, entry)
  return entry
}

export function syncProof(): void {
  const s = store.state
  const cmyk = s.proofColors && s.proofSetup === 'cmyk'
  const need = (cmyk || s.gamutWarning) && s.cmykProof.profile !== null
  for (const doc of s.docs) {
    doc.display.setProof(s.proofColors ? s.proofSetup : null)
    if (!need) {
      doc.display.setProofLut(null, false)
      continue
    }
    const entry = lutFor(doc, s.cmykProof)
    void entry.lut.then((lut) => {
      const now = store.state
      if (LUTS.get(doc) !== entry) return
      if (!now.docs.includes(doc)) return
      if (!((now.proofColors && now.proofSetup === 'cmyk') || now.gamutWarning)) return
      doc.display.setProofLut(lut, now.gamutWarning)
      viewport.invalidate()
    })
  }
  if ((cmyk || s.gamutWarning) && s.cmykProof.profile === null) void loadProofProfiles().then(() => syncProof())
  viewport.invalidate()
}
