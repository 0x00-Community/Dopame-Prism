import { useEffect, useState } from 'react'
import * as actions from '../../core/actions.ts'
import { store } from '../../core/store.ts'
import { defaultAdjustment } from '../../core/adjustments.ts'
import type { Adjustment, AdjustKind } from '../../core/types.ts'
import { AdjustControls } from '../adjustControls.tsx'
import { Check } from '../widgets.tsx'
import { useEnter, close } from './frame.tsx'

function useHistogram(): Uint32Array | null {
  const [bins, setBins] = useState<Uint32Array | null>(null)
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

// Image > Adjustments: the shared controls with Preview, applied destructively on OK.
function AdjustDialog({ kind, title, size }: { kind: AdjustKind; title: string; size?: 'medium' }) {
  const bins = useHistogram()
  const [adj, setAdj] = useState<Adjustment>(() => initialAdjustment(kind))
  const [preview, setPreview] = useState(true)
  useAdjustPreview(adj, preview)
  const ok = () => {
    close()
    actions.applyAdjust(adj)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className={size ? `dialog ${size}` : 'dialog'}>
        <div className="dialog-title">{title}</div>
        <div className="dialog-body column adjust">
          <AdjustControls adj={adj} onChange={setAdj} bins={bins} />
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export const LevelsDialog = () => <AdjustDialog kind="levels" title="Levels" size="medium" />
export const HueSaturationDialog = () => <AdjustDialog kind="hue_saturation" title="Hue/Saturation" size="medium" />
export const ThresholdDialog = () => <AdjustDialog kind="threshold" title="Threshold" size="medium" />
export const CurvesDialog = () => <AdjustDialog kind="curves" title="Curves" size="medium" />
export const BrightnessContrastDialog = () => <AdjustDialog kind="brightness_contrast" title="Brightness/Contrast" size="medium" />
export const PosterizeDialog = () => <AdjustDialog kind="posterize" title="Posterize" />
export const ExposureDialog = () => <AdjustDialog kind="exposure" title="Exposure" size="medium" />
export const VibranceDialog = () => <AdjustDialog kind="vibrance" title="Vibrance" size="medium" />
export const ColorBalanceDialog = () => <AdjustDialog kind="color_balance" title="Color Balance" size="medium" />
export const BlackWhiteDialog = () => <AdjustDialog kind="black_white" title="Black and White" size="medium" />
export const GradientMapDialog = () => <AdjustDialog kind="gradient_map" title="Gradient Map" size="medium" />
export const PhotoFilterDialog = () => <AdjustDialog kind="photo_filter" title="Photo Filter" size="medium" />
export const ChannelMixerDialog = () => <AdjustDialog kind="channel_mixer" title="Channel Mixer" size="medium" />
export const SelectiveColorDialog = () => <AdjustDialog kind="selective_color" title="Selective Color" size="medium" />

// Photoshop's Gradient Map starts from the foreground and background colors.
function initialAdjustment(kind: AdjustKind): Adjustment {
  if (kind !== 'gradient_map') return defaultAdjustment(kind)
  const { fg, bg } = store.state
  return { kind, params: { from_r: fg[0], from_g: fg[1], from_b: fg[2], to_r: bg[0], to_g: bg[1], to_b: bg[2] } }
}
