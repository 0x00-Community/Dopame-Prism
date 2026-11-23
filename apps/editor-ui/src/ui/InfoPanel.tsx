import { useEffect, useState } from 'react'
import { usePointer } from '../core/pointer.ts'
import { useApp, useDoc } from '../core/store.ts'
import { Panel } from './widgets.tsx'

// Photoshop's Info panel: the colour under the pointer (8-bit RGB of the composite),
// its position, the selection's size and the document's.
export function InfoPanel() {
  const doc = useDoc()
  const p = usePointer()
  const [rgb, setRgb] = useState<readonly [number, number, number, number] | null>(null)
  const samplers = useApp((s) => s.samplers)
  const [samples, setSamples] = useState<ReadonlyArray<readonly [number, number, number]>>([])
  // Color samplers: re-read after every change to the document.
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
      return
    }
    let cancelled = false
    const timer = setTimeout(async () => {
      const px = await doc.sampleComposite(p.x, p.y)
      if (!cancelled && px.length >= 4) setRgb([px[0]!, px[1]!, px[2]!, px[3]!])
    }, 60)
    return () => {
      cancelled = true
      clearTimeout(timer)
    }
  }, [doc, p?.x, p?.y, doc?.version])
  if (!doc) return <Panel id="info" tabs={['Info']} pages={[<div key="none" className="empty">No document</div>]} />
  const sel = doc.selection
  const hex = rgb ? `#${rgb.slice(0, 3).map((v) => v.toString(16).padStart(2, '0')).join('')}` : ''
  const page = (
    <div className="info-grid">
      <div className="info-cell">
        <span>R:</span>
        <span className="mono">{rgb ? rgb[0] : ''}</span>
        <span>G:</span>
        <span className="mono">{rgb ? rgb[1] : ''}</span>
        <span>B:</span>
        <span className="mono">{rgb ? rgb[2] : ''}</span>
        <span className="muted">8-bit</span>
        <span className="mono muted">{hex}</span>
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
        Doc: {doc.snapshot.width} × {doc.snapshot.height} px{rgb && rgb[3] < 255 ? ` · alpha ${rgb[3]}` : ''}
      </div>
    </div>
  )
  return <Panel id="info" tabs={['Info']} pages={[page]} />
}
