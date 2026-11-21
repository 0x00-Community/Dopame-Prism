type SyntheticInput = { type: string; [key: string]: unknown }

const [shape = 'sine', x0s = '200', y0s = '300', ws = '600', hs = '200', stepss = '80'] = process.argv.slice(2)
const x0 = Number(x0s)
const y0 = Number(y0s)
const w = Number(ws)
const h = Number(hs)
const steps = Number(stepss)

function point(t: number): [number, number] {
  if (shape === 'spiral') {
    const a = t * Math.PI * 6
    const r = (Math.min(w, h) / 2) * t
    return [x0 + w / 2 + Math.cos(a) * r, y0 + h / 2 + Math.sin(a) * r]
  }
  if (shape === 'line') return [x0 + w * t, y0 + h * t]
  if (shape === 'circle') {
    const a = t * Math.PI * 2.05
    return [x0 + w / 2 + (Math.cos(a) * w) / 2, y0 + h / 2 + (Math.sin(a) * h) / 2]
  }
  return [x0 + w * t, y0 + h / 2 + (Math.sin(t * Math.PI * 4) * h) / 2]
}

const events: SyntheticInput[] = []
const [sx, sy] = point(0)
events.push({ type: 'move', x: sx, y: sy }, { type: 'down', x: sx, y: sy, button: 'left' })
for (let i = 1; i <= steps; i++) {
  const [x, y] = point(i / steps)
  events.push({ type: 'move', x: Math.round(x * 10) / 10, y: Math.round(y * 10) / 10 })
}
const [ex, ey] = point(1)
events.push({ type: 'up', x: ex, y: ey, button: 'left' })
process.stdout.write(JSON.stringify(events))
