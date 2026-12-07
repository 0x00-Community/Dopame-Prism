import { useEffect, useState } from 'react'
import { usePointer } from '../hooks/pointer.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { Panel } from '../widgets/widgets.tsx'
import { rgbToHex } from '../../model/color.ts'
import { bitDepth } from '../../model/colorProfile.ts'

export function InfoPanel() {
  const doc = useDoc()
  const p = usePointer()
  const [rgb, setRgb] = useState<readonly [number, number, number, number] | null>(null)
  const [wide, setWide] = useState<readonly [number, number, number] | null>(null)
  const depth = bitDepth(doc?.snapshot.color)
  const samplers = useApp((s) => s.samplers)
  const [samples, setSamples] = useState<ReadonlyArray<readonly [number, number, number]>>([])
  useEffect(() => {
    if (!doc) return
    let cancelled = false
    void Promise.all(samplers.map((s) => doc.sampleComposite(s.x, s.y))).then((all) => {
      if (!cancelled) setSamples(all.map((px) => [px[0] ?? 0, px[1] ?? 0, px[2] ?? 0] as const))
    })
    return () => {
      cancelled = true
    }
  }, [doc, samplers, doc?.version])
  useEffect(() => {
    if (!doc || !p || p.x < 0 || p.y < 0 || p.x >= doc.snapshot.width || p.y >= doc.snapshot.height) {
      setRgb(null)
      setWide(null)
      return
    }
    let cancelled = false
    const timer = setTimeout(async () => {
      const px = await doc.sampleComposite(p.x, p.y)
      if (!cancelled && px.length >= 4) setRgb([px[0]!, px[1]!, px[2]!, px[3]!])
      if (depth !== 16) return setWide(null)
      const planes = await doc.readPlanes({ x: p.x, y: p.y, w: 1, h: 1 }, null)
      if (!cancelled && planes.length >= 8) setWide([0, 1, 2].map((c) => (planes[c]! << 8) | planes[4 + c]!) as [number, number, number])
    }, 60)
    return () => {
      cancelled = true
      clearTimeout(timer)
    }
  }, [doc, p?.x, p?.y, doc?.version, depth])
  if (!doc) return <Panel id="info" tabs={['Info']} pages={[<div key="none" className="empty">No document</div>]} />
  const sel = doc.selection
  const hex = rgb ? rgbToHex(rgb.slice(0, 3)) : ''
  const shown = depth === 16 ? wide : rgb
  const profile = doc.snapshot.color?.profile
  const mode = { gray: 'Grayscale', indexed: 'Indexed', duotone: 'Duotone', bitmap: 'Bitmap', rgb: 'RGB' }[doc.snapshot.color_mode ?? 'rgb']
  const page = (
    <div className="info-grid">
      <div className="info-cell">
        <span>R:</span>
        <span className="mono">{shown ? shown[0] : ''}</span>
        <span>G:</span>
        <span className="mono">{shown ? shown[1] : ''}</span>
        <span>B:</span>
        <span className="mono">{shown ? shown[2] : ''}</span>
        <span className="info-depth">
          <span className="muted">{depth === 16 ? '16-bit (0–65535)' : '8-bit'}</span>
          <span className="mono muted">{hex}</span>
        </span>
      </div>
      <div className="info-cell">
        <span>X:</span>
        <span className="mono">{p ? p.x : ''}</span>
        <span>Y:</span>
        <span className="mono">{p ? p.y : ''}</span>
        <span>W:</span>
        <span className="mono">{sel ? sel.w : ''}</span>
        <span>H:</span>
        <span className="mono">{sel ? sel.h : ''}</span>
      </div>
      {samplers.map((s, i) => (
        <div key={i} className="info-cell info-sampler">
          <span>#{i + 1}</span>
          <span className="mono">
            R {samples[i]?.[0] ?? ''} G {samples[i]?.[1] ?? ''} B {samples[i]?.[2] ?? ''}
          </span>
        </div>
      ))}
      <div className="info-doc muted">
        Doc: {doc.snapshot.width} × {doc.snapshot.height} px · {mode}/{depth} · {profile?.tagged ? profile.name : 'Untagged'}
        {rgb && rgb[3] < 255 ? ` · alpha ${rgb[3]}` : ''}
      </div>
    </div>
  )
  return <Panel id="info" tabs={['Info']} pages={[page]} />
}
