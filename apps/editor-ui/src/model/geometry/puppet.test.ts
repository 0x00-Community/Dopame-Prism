import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { mlsMap, pinHandles, PUPPET_DEFAULTS, type Handle, type Pin, type PuppetMode } from './puppet.ts'
import { buildPuppetMesh, deformMesh, expandedMask, geodesic, mapOnMesh, meshField, pinAngle, type Coverage } from './puppetMesh.ts'

function near(actual: readonly number[], expected: readonly number[], eps = 1e-6): void {
  assert.equal(actual.length, expected.length)
  actual.forEach((v, i) => assert.ok(Math.abs(v - expected[i]!) <= eps, `index ${i}: ${v} vs ${expected[i]} (eps ${eps})`))
}

function cover(w: number, h: number, inside: (x: number, y: number) => boolean, scale = 1): Coverage {
  const data = new Uint8Array(w * h * 4)
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) data[(y * w + x) * 4 + 3] = inside(x, y) ? 255 : 0
  return { data, w, h, scale }
}

const euclid = (handles: readonly Handle[], x: number, y: number) => handles.map((h) => 1 / ((h.fx - x) ** 2 + (h.fy - y) ** 2))

describe('moving least squares', () => {
  const handles: Handle[] = [
    { fx: 0, fy: 0, tx: 7, ty: -4 },
    { fx: 100, fy: 0, tx: 107, ty: -4 },
    { fx: 0, fy: 100, tx: 7, ty: 96 },
  ]

  test('every mode reproduces a translation and maps handles onto their targets', () => {
    for (const mode of ['rigid', 'normal', 'distort'] as PuppetMode[]) {
      near(mlsMap(mode, handles, euclid(handles, 40, 50), 40, 50), [47, 46], 1e-9)
      near(mlsMap(mode, handles, [Infinity, 1, 1], 0, 0), [7, -4])
    }
    near(mlsMap('rigid', [], [], 3, 4), [3, 4])
  })

  test('rigid keeps scale, normal follows a uniform scale and distort follows a shear', () => {
    const scaled = handles.map((h) => ({ ...h, tx: h.fx * 2, ty: h.fy * 2 }))
    near(mlsMap('normal', scaled, euclid(scaled, 30, 30), 30, 30), [60, 60], 1e-6)
    const rigid = mlsMap('rigid', scaled, euclid(scaled, 30, 30), 30, 30)
    assert.ok(Math.abs(rigid[0] - 60) > 5)
    const sheared = handles.map((h) => ({ ...h, tx: h.fx + 0.5 * h.fy, ty: h.fy }))
    near(mlsMap('distort', sheared, euclid(sheared, 30, 40), 30, 40), [50, 40], 1e-6)
  })

  test('a fixed pin angle adds four rotated satellite handles', () => {
    const pins: Pin[] = [{ sx: 10, sy: 10, x: 20, y: 10, angle: Math.PI / 2 }, { sx: 50, sy: 50, x: 50, y: 50 }]
    const { handles: hs, owner } = pinHandles(pins, 5)
    assert.equal(hs.length, 6)
    assert.deepEqual(owner, [0, 0, 0, 0, 0, 1])
    near([hs[1]!.tx, hs[1]!.ty], [20, 15], 1e-9)
  })
})

describe('puppet mesh', () => {
  const legs = cover(100, 80, (x, y) => (y < 30 && x > 10 && x < 90) || (y >= 30 && ((x > 10 && x < 35) || (x > 65 && x < 90))))

  test('expansion grows and shrinks the covered area; density changes the vertex count', () => {
    const count = (m: Uint8Array) => m.reduce((a, b) => a + b, 0)
    const base = count(expandedMask(legs, 0))
    assert.ok(count(expandedMask(legs, 4)) > base)
    assert.ok(count(expandedMask(legs, -4)) < base)
    const fewer = buildPuppetMesh(legs, { ...PUPPET_DEFAULTS, density: 'fewer' })!
    const more = buildPuppetMesh(legs, { ...PUPPET_DEFAULTS, density: 'more' })!
    assert.ok(more.vx.length > 2 * fewer.vx.length)
    assert.equal(buildPuppetMesh(cover(8, 8, () => false), PUPPET_DEFAULTS), null)
  })

  test('geodesic distance follows the mesh, so the gap between the legs is a long way round', () => {
    const mesh = buildPuppetMesh(legs, PUPPET_DEFAULTS)!
    const d = geodesic(mesh, 22, 75)
    let other = Infinity
    for (let v = 0; v < mesh.vx.length; v++) if (Math.hypot(mesh.vx[v]! - 77, mesh.vy[v]! - 75) < mesh.spacing) other = Math.min(other, d[v]!)
    assert.ok(other > 90, `geodesic ${other}`)
  })

  test('moving one leg pin leaves the other leg in place', () => {
    const mesh = buildPuppetMesh(legs, PUPPET_DEFAULTS)!
    const pins: Pin[] = [
      { sx: 50, sy: 15, x: 50, y: 15 },
      { sx: 22, sy: 75, x: 5, y: 60 },
      { sx: 77, sy: 60, x: 77, y: 60 },
    ]
    const def = deformMesh(mesh, pins, PUPPET_DEFAULTS)
    const at = mapOnMesh(mesh.tris, mesh.vx, mesh.vy, def.x, def.y, 77, 75)!
    near(at, [77, 75], 2.5)
    const moved = mapOnMesh(mesh.tris, mesh.vx, mesh.vy, def.x, def.y, 22, 75)!
    near(moved, [5, 60], 0.05)
  })

  test('rigid and distort differ, and a fixed angle turns the mesh around its pin', () => {
    const mesh = buildPuppetMesh(legs, PUPPET_DEFAULTS)!
    const pins: Pin[] = [
      { sx: 50, sy: 15, x: 50, y: 15 },
      { sx: 22, sy: 75, x: 10, y: 85 },
      { sx: 77, sy: 75, x: 95, y: 85 },
    ]
    const rigid = deformMesh(mesh, pins, { ...PUPPET_DEFAULTS, mode: 'rigid' })
    const distort = deformMesh(mesh, pins, { ...PUPPET_DEFAULTS, mode: 'distort' })
    let diff = 0
    for (let v = 0; v < mesh.vx.length; v++) diff = Math.max(diff, Math.hypot(rigid.x[v]! - distort.x[v]!, rigid.y[v]! - distort.y[v]!))
    assert.ok(diff > 1, `max difference ${diff}`)
    const turned: Pin[] = [{ sx: 50, sy: 15, x: 50, y: 15, angle: 0.6 }, { sx: 22, sy: 75, x: 22, y: 75 }]
    const def = deformMesh(mesh, turned, PUPPET_DEFAULTS)
    assert.ok(Math.abs(pinAngle(mesh, def, { ...turned[0]!, angle: undefined }) - 0.6) < 0.25)
    assert.equal(pinAngle(mesh, def, turned[0]!), 0.6)
  })

  test('the field is zero inside an unmoved mesh and points back to the source inside a moved one', () => {
    const mesh = buildPuppetMesh(legs, PUPPET_DEFAULTS)!
    const still = meshField(mesh, { x: mesh.vx, y: mesh.vy }, 100, 80, 51)
    assert.equal(still.d.length, still.gw * still.gh * 2)
    const node = (x: number, y: number) => (Math.round((y * (still.gh - 1)) / 80) * still.gw + Math.round((x * (still.gw - 1)) / 100)) * 2
    near([still.d[node(50, 10)]!, still.d[node(50, 10)]!], [0, 0], 1e-6)
    const shifted = meshField(mesh, { x: mesh.vx.map((v) => v + 4), y: mesh.vy }, 100, 80, 51)
    near([shifted.d[node(50, 10)]!, shifted.d[node(50, 10) + 1]!], [-4, 0], 1e-5)
  })

  test('nodes left behind by a moved mesh sample transparent source pixels', () => {
    const mesh = buildPuppetMesh(legs, PUPPET_DEFAULTS)!
    const far = meshField(mesh, { x: mesh.vx.map((v) => v + 60), y: mesh.vy }, 100, 80, 101)
    let leaks = 0
    for (let j = 0; j < far.gh; j++) {
      for (let i = 0; i < far.gw; i++) {
        const x = Math.round((i * 100) / (far.gw - 1) + far.d[(j * far.gw + i) * 2]!)
        const y = Math.round((j * 80) / (far.gh - 1) + far.d[(j * far.gw + i) * 2 + 1]!)
        const moved = i * 100 / (far.gw - 1) < 60
        if (moved && x >= 0 && y >= 0 && x < 100 && y < 80 && legs.data[(y * 100 + x) * 4 + 3]! > 0) leaks++
      }
    }
    assert.equal(leaks, 0)
  })
})
