import { Histogram, SliderField, type AdjustControlsProps } from './adjustShared.tsx'
import { CurvesControls } from './adjustCurves.tsx'
import { LevelsControls } from './adjustLevels.tsx'
import { HueSaturationControls } from './adjustHue.tsx'
import { BlackWhiteControls, ChannelMixerControls, ColorBalanceControls, GradientMapControls, PhotoFilterControls, SelectiveColorControls } from './adjustColor.tsx'

export function AdjustControls(props: AdjustControlsProps) {
  const { adj, bins } = props
  switch (adj.kind) {
    case 'levels':
      return <LevelsControls {...props} />
    case 'curves':
      return <CurvesControls {...props} />
    case 'hue_saturation':
      return <HueSaturationControls {...props} />
    case 'brightness_contrast':
      return (
        <>
          <SliderField {...props} label="Brightness:" name="brightness" min={-150} max={150} />
          <SliderField {...props} label="Contrast:" name="contrast" min={-50} max={100} />
        </>
      )
    case 'threshold':
      return (
        <>
          <Histogram bins={bins?.l ?? null} marks={[adj.params.level ?? 128]} />
          <SliderField {...props} label="Threshold Level:" name="level" min={1} max={255} width={200} />
        </>
      )
    case 'posterize':
      return <SliderField {...props} label="Levels:" name="levels" min={2} max={255} width={200} />
    case 'exposure':
      return (
        <>
          <SliderField {...props} label="Exposure:" name="exposure" min={-20} max={20} step={0.01} digits={2} />
          <SliderField {...props} label="Offset:" name="offset" min={-0.5} max={0.5} step={0.0001} digits={4} />
          <SliderField {...props} label="Gamma Correction:" name="gamma" min={0.01} max={9.99} step={0.01} digits={2} fallback={1} />
        </>
      )
    case 'vibrance':
      return (
        <>
          <SliderField {...props} label="Vibrance:" name="vibrance" min={-100} max={100} />
          <SliderField {...props} label="Saturation:" name="saturation" min={-100} max={100} />
        </>
      )
    case 'color_balance':
      return <ColorBalanceControls {...props} />
    case 'black_white':
      return <BlackWhiteControls {...props} />
    case 'gradient_map':
      return <GradientMapControls {...props} />
    case 'photo_filter':
      return <PhotoFilterControls {...props} />
    case 'channel_mixer':
      return <ChannelMixerControls {...props} />
    case 'selective_color':
      return <SelectiveColorControls {...props} />
    default:
      return <span className="muted">This adjustment has no settings.</span>
  }
}
