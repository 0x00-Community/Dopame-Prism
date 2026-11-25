import { useEffect, useRef } from 'react'
import { tipOf, type BrushTip } from '../../state/presets/brushTips.ts'
import { store } from '../../state/store.ts'
import { brushTexture } from '../../paint/brushTexture.ts'
import type { BrushSettings } from '../../state/store.ts'
import type { Rgb } from '../../model/types.ts'
import { jitterColor } from '../../paint/colorDynamics.ts'
import { DabPath, DabShaper, ScatterDabs, SHAPE_STRIDE, hasDynamics, posed, seeded } from '../../paint/dabs.ts'

function sampledPixels(n: number, b: { angle: number; roundness: number }, t: BrushTip): Uint8ClampedArray {
  const data = new Uint8ClampedArray(n * n * 4)
  const side = Math.max(t.w, t.h)
  const k = side / (n - 4)
  const a = (b.angle * Math.PI) / 180
  const cs = Math.cos(a)
  const sn = Math.sin(a)
  for (let y = 0; y < n; y++) {
    for (let x = 0; x < n; x++) {
      const dx = x + 0.5 - n / 2
      const dy = y + 0.5 - n / 2
      const u = (dx * cs - dy * sn) * k + t.w / 2
      const v = ((dx * sn + dy * cs) / b.roundness) * k + t.h / 2
      const tx = Math.floor(u)
      const ty = Math.floor(v)
      const c = tx >= 0 && ty >= 0 && tx < t.w && ty < t.h ? t.data[ty * t.w + tx]! / 255 : 0
      const i = (y * n + x) * 4
      const g = 235 - c * 235
      data[i] = data[i + 1] = data[i + 2] = g
      data[i + 3] = 255
    }
  }
  return data
}

export function tipPixels(n: number, b: { hardness: number; angle: number; roundness: number; tip?: string | null }): Uint8ClampedArray {
  const sampled = b.tip ? tipOf(b.tip) : undefined
  if (sampled) return sampledPixels(n, b, sampled)
  const data = new Uint8ClampedArray(n * n * 4)
  const r = n / 2 - 2
  const inner = Math.min(b.hardness, Math.max(0, 1 - 1 / r))
  const a = (b.angle * Math.PI) / 180
  const cs = Math.cos(a)
  const sn = Math.sin(a)
  for (let y = 0; y < n; y++) {
    for (let x = 0; x < n; x++) {
      const dx = x + 0.5 - n / 2
      const dy = y + 0.5 - n / 2
      const u = dx * cs - dy * sn
      const v = (dx * sn + dy * cs) / b.roundness
      const d = Math.hypot(u, v) / r
      const t = (d - inner) / (1 - inner)
      const k = d >= 1 ? 0 : d <= inner ? 1 : 1 - t * t * (3 - 2 * t)
      const i = (y * n + x) * 4
      const g = 235 - k * 235
      data[i] = data[i + 1] = data[i + 2] = g
      data[i + 3] = 255
    }
  }
  return data
}

function tintedTip(t: BrushTip, r: number, g: number, b: number): HTMLCanvasElement | null {
  const c = document.createElement('canvas')
  c.width = t.w
  c.height = t.h
  const ctx = c.getContext('2d')
  if (!ctx) return null
  const img = ctx.createImageData(t.w, t.h)
  for (let i = 0; i < t.data.length; i++) {
    img.data[i * 4] = r
    img.data[i * 4 + 1] = g
    img.data[i * 4 + 2] = b
    img.data[i * 4 + 3] = t.data[i]!
  }
  ctx.putImageData(img, 0, 0)
  return c
}

function draw(ctx: CanvasRenderingContext2D, b: BrushSettings, w: number, h: number, maxSize: number, fg: Rgb, bg: Rgb): void {
  ctx.fillStyle = '#ffffff'
  ctx.fillRect(0, 0, w, h)
  const size = Math.min(b.size, maxSize)
  const margin = Math.max(6, size)
  const shaper = hasDynamics(b) ? new DabShaper(b, seeded(11), size) : null
  const path = new DabPath(size * b.roundness, b.spacing, shaper && !b.scattering ? shaper.sizeScale.bind(shaper) : null)
  const scatter = b.scattering ? new ScatterDabs(size, b, seeded(7)) : null
  const dabs: number[] = []
  const shapes: number[] = []
  for (let i = 0; i <= 120; i++) {
    const t = i / 120
    const x = margin + t * (w - 2 * margin)
    const y = h / 2 + Math.sin(t * Math.PI * 2) * Math.max(0, h / 2 - margin)
    const added = path.add(x, y, posed({ pressure: Math.sin(t * Math.PI), tiltX: 60 * Math.cos(t * Math.PI), tiltY: 0, twist: t * 360 }, true, b))
    const placed = scatter ? scatter.apply(added, path.recent) : added
    dabs.push(...placed)
    if (shaper) shapes.push(...shaper.apply(placed, scatter ? scatter.recent : path.recent))
  }
  const strokeColor = b.colorDynamics ? jitterColor(fg, bg, b, seeded(3)) : fg
  const perTip = b.colorDynamics && b.colorPerTip
  const tipRandom = seeded(3)
  const r = size / 2
  const sampled = b.tip ? tipOf(b.tip) : undefined
  const strokeStamp = sampled ? tintedTip(sampled, strokeColor[0], strokeColor[1], strokeColor[2]) : null
  for (let i = 0; i + 1 < dabs.length; i += 2) {
    const [cr, cg, cb] = perTip ? jitterColor(fg, bg, b, tipRandom) : strokeColor
    const stamp = sampled ? (perTip ? tintedTip(sampled, cr, cg, cb) : strokeStamp) : null
    const k = (i / 2) * SHAPE_STRIDE
    const sh = shaper ? shapes.slice(k, k + SHAPE_STRIDE) : [1, 1, 0, 1, 1]
    const rr = Math.max(0.3, r * sh[0]!)
    ctx.save()
    ctx.translate(dabs[i]!, dabs[i + 1]!)
    ctx.rotate((-(b.angle + sh[2]!) * Math.PI) / 180)
    ctx.scale(1, b.roundness * sh[3]!)
    const alpha = b.flow * sh[1]! * sh[4]!
    if (stamp && sampled) {
      const side = Math.max(sampled.w, sampled.h)
      ctx.globalAlpha = alpha
      ctx.drawImage(stamp, (-rr * sampled.w) / side, (-rr * sampled.h) / side, (2 * rr * sampled.w) / side, (2 * rr * sampled.h) / side)
      ctx.restore()
      continue
    }
    if (b.hardness >= 0.98) {
      ctx.fillStyle = `rgba(${cr},${cg},${cb},${alpha})`
    } else {
      const g = ctx.createRadialGradient(0, 0, rr * b.hardness, 0, 0, rr)
      g.addColorStop(0, `rgba(${cr},${cg},${cb},${alpha})`)
      g.addColorStop(1, `rgba(${cr},${cg},${cb},0)`)
      ctx.fillStyle = g
    }
    ctx.beginPath()
    ctx.arc(0, 0, rr, 0, Math.PI * 2)
    ctx.fill()
    ctx.restore()
  }
  if (b.dualBrush) {
    const m = document.createElement('canvas')
    m.width = w
    m.height = h
    const mc = m.getContext('2d')
    if (mc) {
      mc.fillStyle = '#000000'
      mc.fillRect(0, 0, w, h)
      mc.globalCompositeOperation = 'destination-out'
      const dsize = Math.max(1, (b.dualSize * size) / Math.max(1, b.size))
      const dpath = new DabPath(dsize, b.dualSpacing)
      const dscatter =
        b.dualScatter > 0 || b.dualCount > 1 ? new ScatterDabs(dsize, { scatter: b.dualScatter, bothAxes: b.dualBothAxes, count: b.dualCount, countJitter: 0 }, seeded(5)) : null
      for (let i = 0; i <= 120; i++) {
        const t = i / 120
        const x = margin + t * (w - 2 * margin)
        const y = h / 2 + Math.sin(t * Math.PI * 2) * Math.max(0, h / 2 - margin)
        const added = dpath.add(x, y)
        const placed = dscatter ? dscatter.apply(added, dpath.recent) : added
        for (let k = 0; k + 1 < placed.length; k += 2) {
          mc.beginPath()
          mc.arc(placed[k]!, placed[k + 1]!, dsize / 2, 0, Math.PI * 2)
          mc.fill()
        }
      }
      ctx.save()
      ctx.globalCompositeOperation = 'destination-out'
      ctx.drawImage(m, 0, 0)
      ctx.globalCompositeOperation = 'destination-over'
      ctx.fillStyle = '#ffffff'
      ctx.fillRect(0, 0, w, h)
      ctx.restore()
    }
  }
  const tex = brushTexture(store.state.patterns, b)
  if (tex) {
    const t = document.createElement('canvas')
    t.width = tex.w
    t.height = tex.h
    const tc = t.getContext('2d')
    if (tc) {
      const img = tc.createImageData(tex.w, tex.h)
      for (let i = 0; i < tex.data.length; i++) img.data[i * 4 + 3] = Math.round((255 - tex.data[i]!) * tex.depth)
      tc.putImageData(img, 0, 0)
      const pat = ctx.createPattern(t, 'repeat')
      if (pat) {
        ctx.save()
        ctx.globalCompositeOperation = 'destination-out'
        ctx.globalAlpha = 1
        ctx.fillStyle = pat
        ctx.fillRect(0, 0, w, h)
        ctx.restore()
        ctx.save()
        ctx.globalCompositeOperation = 'destination-over'
        ctx.fillStyle = '#ffffff'
        ctx.fillRect(0, 0, w, h)
        ctx.restore()
      }
    }
  }
}

export function BrushStroke({
  settings,
  width,
  height,
  maxSize,
  fg,
  bg,
  className,
}: {
  settings: BrushSettings
  width: number
  height: number
  maxSize: number
  fg: Rgb
  bg: Rgb
  className: string
}) {
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    const ctx = canvas?.getContext('2d')
    if (!canvas || !ctx) return
    const dpr = window.devicePixelRatio || 1
    canvas.width = width * dpr
    canvas.height = height * dpr
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0)
    draw(ctx, settings, width, height, maxSize, fg, bg)
  }, [JSON.stringify(settings), fg.join(), bg.join(), width, height, maxSize])
  return <canvas ref={ref} className={className} style={{ width, height }} aria-hidden="true" />
}
