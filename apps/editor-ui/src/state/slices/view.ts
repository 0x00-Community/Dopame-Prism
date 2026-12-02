import { type CmykProof, DEFAULT_CMYK_PROOF, type ProofProfile } from '../../model/proofLut.ts'
import type { MeasureScale, Measurement } from '../types.ts'
import type { ProofSetup } from '../../model/colorProfile.ts'

export interface SnapTargets {
  readonly guides: boolean
  readonly grid: boolean
  readonly layers: boolean
  readonly bounds: boolean
}

export interface ViewState {
  readonly rulers: boolean
  readonly showGuides: boolean
  readonly showNotes: boolean
  readonly showCount: boolean
  readonly extras: boolean
  readonly showLayerEdges: boolean
  readonly showSelectionEdges: boolean
  readonly showTargetPath: boolean
  readonly snap: boolean
  readonly showGrid: boolean
  readonly proofSetup: ProofSetup
  readonly proofColors: boolean
  readonly cmykProof: CmykProof
  readonly gamutWarning: boolean
  readonly proofProfiles: readonly ProofProfile[]
  readonly workingCmyk: string | null
  readonly pixelGrid: boolean
  readonly snapTo: SnapTargets
  readonly gridSpacing: number
  readonly gridSubdivisions: number
  readonly lockGuides: boolean
  readonly selectionView: number
  readonly measurements: readonly Measurement[]
  readonly measureScale: MeasureScale
  readonly countGroup: number
  readonly noteAuthor: string
}

export const VIEW_DEFAULTS: ViewState = {
  rulers: true,
  showGuides: true,
  showNotes: true,
  showCount: true,
  extras: true,
  showLayerEdges: false,
  showSelectionEdges: true,
  showTargetPath: true,
  snap: true,
  showGrid: false,
  proofSetup: 'cmyk',
  proofColors: false,
  cmykProof: DEFAULT_CMYK_PROOF,
  gamutWarning: false,
  proofProfiles: [],
  workingCmyk: null,
  pixelGrid: true,
  snapTo: { guides: true, grid: true, layers: true, bounds: true },
  gridSpacing: 100,
  gridSubdivisions: 4,
  lockGuides: false,
  selectionView: 0,
  measurements: [],
  measureScale: { pixels: 1, length: 1, units: 'pixels' },
  countGroup: 0,
  noteAuthor: '',
}
