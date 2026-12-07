import type { DuotoneInk } from '../duotone.ts'
import type { ColorInfo } from '../colorProfile.ts'
import type { EffectChannel } from '../layerTree.ts'
import type { BlendMode, LayerNode } from './layer.ts'
import type { LayerStyleSpec, WireColorStop } from './style.ts'

export interface Rect {
  x: number
  y: number
  w: number
  h: number
}

export interface DocNote {
  readonly x: number
  readonly y: number
  readonly text: string
  readonly author?: string
  readonly color?: readonly [number, number, number]
}

export interface CountGroup {
  readonly name: string
  readonly color?: readonly [number, number, number]
  readonly visible?: boolean
  readonly points: readonly (readonly [number, number])[]
}

export interface Snapshot {
  readonly schema_version: string
  readonly document_id: string
  readonly name: string
  readonly revision: number
  readonly width: number
  readonly height: number
  readonly working_color_space: string
  readonly color?: ColorInfo
  readonly nodes: readonly LayerNode[]
  readonly selection?: { readonly bounds: Rect; readonly generation: number } | null
  readonly channels?: readonly ChannelInfo[]
  readonly can_reselect?: boolean
  readonly paths?: readonly PathInfo[]
  readonly comps?: readonly LayerComp[]
  readonly global_light?: { readonly angle: number; readonly altitude: number }
  readonly annotations?: { readonly notes?: readonly DocNote[]; readonly counts?: readonly CountGroup[] }
  readonly guides?: Guides
  readonly info?: DocInfo
  readonly color_mode?: 'rgb' | 'gray' | 'indexed' | 'duotone' | 'bitmap'
  readonly duotone?: { readonly inks: readonly DuotoneInk[]; readonly stops: readonly WireColorStop[] } | null
  readonly palette?: readonly (readonly [number, number, number])[]
}

export interface LayerCompState {
  readonly visible: boolean
  readonly opacity: number
  readonly blend: BlendMode | 'pass-through'
  readonly x: number
  readonly y: number
  readonly style: LayerStyleSpec | null
}

export interface LayerComp {
  readonly name: string
  readonly visibility: boolean
  readonly position: boolean
  readonly appearance: boolean
  readonly layers: Readonly<Record<string, LayerCompState>>
}

export type PathAnchor = readonly [number, number, number, number, number, number]

export interface Subpath {
  readonly closed: boolean
  readonly anchors: readonly PathAnchor[]
  readonly op?: 'add' | 'subtract' | 'intersect' | 'exclude'
}

export interface PathInfo {
  readonly id: string
  readonly name: string
  readonly subpaths: readonly Subpath[]
  readonly vector_mask?: string
  readonly type_path?: string
}

export interface ChannelInfo {
  readonly id: string
  readonly name: string
  readonly default: number
  readonly generation: number
  readonly stored?: Rect
  readonly quick_mask: boolean
  readonly color?: readonly [number, number, number]
  readonly opacity?: number
  readonly selected_areas?: boolean
}

export interface PrecisionNote {
  readonly op: string
  readonly when: string
  readonly loss: string
}

export interface Receipt {
  readonly transaction_id: string
  readonly history_trimmed?: number
  readonly revision: number
  readonly journal_id?: string
  readonly affected: {
    readonly objects: readonly string[]
    readonly created: readonly string[]
    readonly deleted: readonly string[]
    readonly structure: boolean
    readonly rects: readonly ({ layer_id: string; channel?: 'pixels' | 'mask' | 'fill' | EffectChannel } & Rect)[]
    readonly selection?: boolean
    readonly channels?: boolean
    readonly channel_rects?: readonly ({ channel_id: string } & Rect)[]
    readonly paths?: boolean
  }
  readonly precision?: readonly PrecisionNote[]
  readonly snapshot: Snapshot
  readonly partial?: true
}

export interface PartialReceipt {
  readonly transaction_id: string
  readonly revision: number
  readonly journal_id?: string
  readonly committed: true
  readonly partial: true
}

export interface HistoryEntry {
  readonly transaction_id: string
  readonly label: string
  readonly revision: number
  readonly origin: string
  readonly precision?: readonly PrecisionNote[]
}

export type ExportFormat = 'png' | 'jpeg' | 'gif' | 'tiff' | 'bmp' | 'psd' | 'psb' | 'tga' | 'pbm' | 'pgm' | 'ppm' | 'pam' | 'raw'

export interface CompatReport {
  readonly preserved: readonly string[]
  readonly degraded: readonly string[]
  readonly lost: readonly string[]
}

export interface JournalDamage {
  readonly file: string
  readonly offset: number
  readonly last_good_revision: number
  readonly reason?: string
  readonly later_segments?: readonly string[]
}

export interface JournalEntry {
  readonly journal_id: string
  readonly name: string
  readonly revision: number
  readonly width: number
  readonly height: number
  readonly time_ms: number
  readonly records: number
  readonly bytes: number
  readonly recoverable: boolean
  readonly adopted?: boolean
  readonly damaged?: JournalDamage
}

export type KeptReason = 'quarantined' | 'discarded' | 'older layout' | 'damaged layout' | 'unreferenced' | 'temporary' | 'cut copy' | 'older format'

export interface KeptFile {
  readonly name: string
  readonly bytes: number
  readonly reason?: KeptReason
}

export interface JournalCleanup {
  readonly removed: readonly KeptFile[]
  readonly removed_bytes: number
  readonly refused: readonly string[]
  readonly failed: readonly string[]
}

export interface JournalHealth {
  readonly status: 'ok' | 'degraded'
  readonly kept_files: readonly KeptFile[]
  readonly kept_bytes: number
  readonly adopted?: readonly string[]
  readonly unreadable?: readonly string[]
  readonly undiscarded: readonly string[]
  readonly remove_failed: readonly string[]
  readonly read_only: readonly string[]
  readonly request_log: 'ok' | 'damaged' | 'unsealed' | 'unsynced'
  // Set when the recovery folder cannot be read: why, in the worker's words. Nothing is listed and no journaled
  // write is taken until it can be read.
  readonly directory?: string
}

export interface Guides {
  readonly h: readonly number[]
  readonly v: readonly number[]
}

export interface DocInfo {
  readonly title?: string
  readonly author?: string
  readonly description?: string
  readonly keywords?: readonly string[]
  readonly copyright_status?: 'copyrighted' | 'public'
  readonly copyright_notice?: string
  readonly copyright_url?: string
}
