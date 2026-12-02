import { useLayoutEffect, type ComponentType } from 'react'
import { ArtboardOptions } from '../artboardOptions.tsx'
import { MixerOptions } from '../mixerOptions.tsx'
import { RulerOptions } from '../rulerOptions.tsx'
import type { ToolOptionsProps } from './common.tsx'

function measured(Body: ComponentType): ComponentType<ToolOptionsProps> {
  return function Measured({ onLayout }: ToolOptionsProps) {
    useLayoutEffect(onLayout)
    return <Body />
  }
}

export const Artboard = measured(ArtboardOptions)
export const Mixer = measured(MixerOptions)
export const Ruler = measured(RulerOptions)
