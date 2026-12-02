import { channelViewMixer, GRAYSCALE_MIXER } from '../model/adjustments.ts'
import type { DisplayBackend, LayerDisplayMeta } from '../model/display.ts'
import { QUICK_MASK_LAYER } from '../model/layerTree.ts'
import type { ChannelInfo, Snapshot, WireColorStop } from '../model/types.ts'

const GRAY_MODE_LAYER = '\u0000gray-mode'
const DUOTONE_LAYER = '\u0000duotone-mode'
const CHANNEL_VIEW_LAYER = '\u0000channel-view'
export type ColorChannel = 'red' | 'green' | 'blue'
const COLOR_CHANNELS: readonly ColorChannel[] = ['red', 'green', 'blue']

export interface ChannelsHost {
  readonly snapshot: Snapshot
  readonly display: DisplayBackend
}

export class ChannelView {
  #quickShown = false
  #channelViewShown = false
  #duotoneShown = false
  #duotonePreview: readonly WireColorStop[] | null = null
  #activeChannel: string | null = null
  #channelSolo = true
  readonly #host: ChannelsHost

  constructor(host: ChannelsHost) {
    this.#host = host
  }

  get active(): string | null {
    return this.#activeChannel
  }

  get channels(): readonly ChannelInfo[] {
    return this.#host.snapshot.channels ?? []
  }

  get quickMask(): ChannelInfo | null {
    return this.channels.find((c) => c.quick_mask) ?? null
  }

  get overlayChannel(): ChannelInfo | null {
    return this.quickMask ?? this.channels.find((c) => c.id === this.#activeChannel) ?? null
  }

  get channelSolo(): boolean {
    return !this.quickMask && (!!this.overlayChannel || !!this.colorChannel) && this.#channelSolo
  }

  get colorChannel(): ColorChannel | null {
    if (this.quickMask || (this.#host.snapshot.color_mode && this.#host.snapshot.color_mode !== 'rgb')) return null
    return COLOR_CHANNELS.find((c) => c === this.#activeChannel) ?? null
  }

  get channelTarget(): string | null {
    return this.overlayChannel?.id ?? null
  }

  get canReselect(): boolean {
    return !!this.#host.snapshot.can_reselect && !this.quickMask
  }

  previewDuotone(stops: readonly WireColorStop[] | null): void {
    this.#duotonePreview = stops
  }

  setChannelSolo(solo: boolean): boolean {
    if (this.#channelSolo === solo) return false
    this.#channelSolo = solo
    return true
  }

  setChannelTarget(id: string | null): boolean {
    if (this.quickMask || this.#activeChannel === id) return false
    this.#activeChannel = id
    this.#channelSolo = true
    return true
  }

  hideQuickMask(): void {
    this.#quickShown = false
  }

  forgetShown(): void {
    this.#quickShown = false
    this.#channelViewShown = false
    this.#duotoneShown = false
  }

  appendTo(program: LayerDisplayMeta[]): ChannelInfo | null {
    const snapshot = this.#host.snapshot
    const display = this.#host.display
    const mode = snapshot.color_mode
    if (mode === 'gray' || mode === 'duotone' || mode === 'bitmap') program.push({ id: GRAY_MODE_LAYER, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255, op: 'adjust', adjust: GRAYSCALE_MIXER })
    const duotone = this.#duotonePreview ?? (mode === 'duotone' ? snapshot.duotone?.stops : undefined)
    if (duotone && (mode === 'gray' || mode === 'duotone'))
      program.push({ id: DUOTONE_LAYER, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255, op: 'adjust', adjust: { kind: 'gradient_map', params: {}, stops: duotone } })
    else if (this.#duotoneShown) display.release(DUOTONE_LAYER)
    this.#duotoneShown = !!duotone
    const single = this.channelSolo ? this.colorChannel : null
    if (single) program.push({ id: CHANNEL_VIEW_LAYER, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255, op: 'adjust', adjust: channelViewMixer(single) })
    else if (this.#channelViewShown) display.release(CHANNEL_VIEW_LAYER)
    this.#channelViewShown = !!single
    const quick = this.overlayChannel
    if (quick) program.push({ id: QUICK_MASK_LAYER, visible: true, opacity: quick.opacity ?? 0.5, mode: 0, mask: 1, maskValue: quick.default, op: 'quickmask', solo: this.channelSolo, overlay: { color: quick.color ?? [255, 0, 0], opacity: quick.opacity ?? 0.5, mode: 0 } })
    else if (this.#quickShown) display.release(QUICK_MASK_LAYER)
    this.#quickShown = !!quick
    return quick
  }
}
