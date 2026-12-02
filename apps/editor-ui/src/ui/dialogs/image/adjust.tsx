import { useEffect, useState } from 'react'
import * as actions from '../../../actions/index.ts'
import { store, useApp } from '../../../state/store.ts'
import { defaultAdjustment } from '../../../model/adjustments.ts'
import type { Adjustment, AdjustKind } from '../../../model/types.ts'
import { AdjustControls } from '../../widgets/adjustControls.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'
import { DialogFrame, close } from '../frame.tsx'

function useHistogram(): actions.ChannelBins | null {
  const [bins, setBins] = useState<actions.ChannelBins | null>(null)
  useEffect(() => {
    void actions.layerHistogram().then(setBins)
  }, [])
  return bins
}

export function useAdjustPreview(adj: Adjustment, preview: boolean): void {
  useEffect(() => {
    actions.previewAdjust(preview ? adj : null)
  }, [JSON.stringify(adj), preview])
  useEffect(() => () => actions.previewAdjust(null), [])
}

function AdjustDialog({ kind, title }: { kind: AdjustKind; title: string }) {
  const bins = useHistogram()
  const s = useDialogValues()
  const [adj, setAdj] = s<Adjustment>(() => initialAdjustment(kind))
  const [preview, setPreview] = useState(true)
  const picking = useApp((st) => st.adjustPick) !== null
  useAdjustPreview(adj, preview)
  const ok = () => {
    close()
    actions.applyAdjust(adj)
  }
  return (
    <DialogFrame title={title} body="dialog-body column adjust" passthrough={picking} buttons={{ ok, preview: { checked: preview, onChange: setPreview } }}>
      <AdjustControls adj={adj} onChange={setAdj} bins={bins} />
    </DialogFrame>
  )
}

export const LevelsDialog = () => <AdjustDialog kind="levels" title="Levels" />
export const HueSaturationDialog = () => <AdjustDialog kind="hue_saturation" title="Hue/Saturation" />
export const ThresholdDialog = () => <AdjustDialog kind="threshold" title="Threshold" />
export const CurvesDialog = () => <AdjustDialog kind="curves" title="Curves" />
export const BrightnessContrastDialog = () => <AdjustDialog kind="brightness_contrast" title="Brightness/Contrast" />
export const PosterizeDialog = () => <AdjustDialog kind="posterize" title="Posterize" />
export const ExposureDialog = () => <AdjustDialog kind="exposure" title="Exposure" />
export const VibranceDialog = () => <AdjustDialog kind="vibrance" title="Vibrance" />
export const ColorBalanceDialog = () => <AdjustDialog kind="color_balance" title="Color Balance" />
export const BlackWhiteDialog = () => <AdjustDialog kind="black_white" title="Black and White" />
export const GradientMapDialog = () => <AdjustDialog kind="gradient_map" title="Gradient Map" />
export const PhotoFilterDialog = () => <AdjustDialog kind="photo_filter" title="Photo Filter" />
export const ChannelMixerDialog = () => <AdjustDialog kind="channel_mixer" title="Channel Mixer" />
export const SelectiveColorDialog = () => <AdjustDialog kind="selective_color" title="Selective Color" />

function initialAdjustment(kind: AdjustKind): Adjustment {
  if (kind !== 'gradient_map') return defaultAdjustment(kind)
  const { fg, bg } = store.state
  return { kind, params: { from_r: fg[0], from_g: fg[1], from_b: fg[2], to_r: bg[0], to_g: bg[1], to_b: bg[2] } }
}
