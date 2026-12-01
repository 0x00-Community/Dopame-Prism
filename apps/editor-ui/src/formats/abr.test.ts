import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { parseAbr } from './abr.ts'

class W {
  out: number[] = []
  u8(v: number) {
    this.out.push(v & 255)
    return this
  }
  u16(v: number) {
    return this.u8(v >> 8).u8(v)
  }
  u32(v: number) {
    return this.u16(v >>> 16).u16(v & 0xffff)
  }
  tag(s: string) {
    for (const c of s) this.u8(c.charCodeAt(0))
    return this
  }
  f64(v: number) {
    const b = new Uint8Array(8)
    new DataView(b.buffer).setFloat64(0, v, false)
    for (const x of b) this.u8(x)
    return this
  }
  uni(s: string) {
    this.u32(s.length + 1)
    for (const c of s) this.u16(c.charCodeAt(0))
    return this.u16(0)
  }
  key(s: string) {
    return s.length === 4 ? this.u32(0).tag(s) : this.u32(s.length).tag(s)
  }
  bytes(b: ArrayLike<number>) {
    for (let i = 0; i < b.length; i++) this.u8(b[i]!)
    return this
  }
}

function tipRecord(sub: number, key: string, w: number, h: number, data: number[], rle: boolean): number[] {
  const t = new W()
  t.u8(key.length).tag(key)
  while (t.out.length < (sub === 1 ? 47 : 301)) t.u8(0)
  t.u32(0).u32(0).u32(h).u32(w).u16(8).u8(rle ? 1 : 0)
  if (!rle) t.bytes(data)
  else {
    const rows: number[][] = []
    for (let y = 0; y < h; y++) {
      const row = data.slice(y * w, y * w + w)
      rows.push(row.every((v) => v === row[0]) ? [257 - w, row[0]!] : [w - 1, ...row])
    }
    for (const r of rows) t.u16(r.length)
    for (const r of rows) t.bytes(r)
  }
  return t.out
}

function abr(sub: number, withDesc: boolean): Uint8Array {
  const w = new W().u16(6).u16(sub)
  const a = Array.from({ length: 12 }, (_, i) => (i * 20) % 256)
  const b = Array.from({ length: 6 * 4 }, (_, i) => (i < 12 ? 255 : 7))
  const recs = [tipRecord(sub, '$aaa', 4, 3, a, false), tipRecord(sub, '$bbb', 6, 4, b, true)]
  const samp = new W()
  for (const r of recs) {
    samp.u32(r.length).bytes(r)
    while (samp.out.length % 4) samp.u8(0)
  }
  w.tag('8BIMpatt').u32(0)
  w.tag('8BIMsamp').u32(samp.out.length).bytes(samp.out)
  if (withDesc) {
    const d = new W().u32(16).uni('').key('null').u32(1).key('Brsh').tag('VlLs').u32(2)
    const preset = (name: string, key: string, dia: number, spc: number, dyn: boolean) => {
      d.tag('Objc').uni('').key('brushPreset').u32(dyn ? 3 : 2)
      d.key('Nm  ').tag('TEXT').uni(name)
      d.key('Brsh').tag('Objc').uni('').key('sampledBrush').u32(3)
      d.key('Dmtr').tag('UntF').tag('#Pxl').f64(dia)
      d.key('Spcn').tag('UntF').tag('#Prc').f64(spc)
      d.key('sampledData').tag('TEXT').uni(key)
      if (dyn) d.key('useScatter').tag('bool').u8(1)
    }
    preset('Chalk 4', '$aaa', 40, 30, false)
    preset('Grass', '$bbb', 120, 125, true)
    w.tag('8BIMdesc').u32(d.out.length).bytes(d.out)
  }
  return new Uint8Array(w.out)
}

describe('ABR import', () => {
  test('reads raw and RLE sampled tips with names, diameter and spacing (6.2)', () => {
    const r = parseAbr(abr(2, true))
    assert.equal(r.version, '6.2')
    assert.equal(r.tips.length, 2)
    const [a, b] = r.tips
    assert.deepEqual([a!.name, a!.w, a!.h, a!.diameter, a!.spacing], ['Chalk 4', 4, 3, 40, 0.3])
    assert.deepEqual([...a!.data], Array.from({ length: 12 }, (_, i) => (i * 20) % 256))
    assert.deepEqual([b!.name, b!.w, b!.h, b!.diameter, b!.spacing], ['Grass', 6, 4, 120, 1.25])
    assert.deepEqual([...b!.data], Array.from({ length: 24 }, (_, i) => (i < 12 ? 255 : 7)))
    assert.equal(r.notes.length, 1)
    assert.match(r.notes[0]!, /useScatter/)
  })

  test('6.1 records and a missing descriptor fall back to default names', () => {
    const r = parseAbr(abr(1, false))
    assert.deepEqual(r.tips.map((t) => [t.name, t.w, t.h, t.spacing]), [
      ['Sampled Brush 1', 4, 3, null],
      ['Sampled Brush 2', 6, 4, null],
    ])
    assert.match(r.notes[0]!, /no brush descriptor/)
  })

  test('old and truncated files are refused with a reason', () => {
    assert.throws(() => parseAbr(new Uint8Array([0, 1, 0, 3, 0, 0])), /version 1/)
    const whole = abr(2, true)
    assert.throws(() => parseAbr(whole.subarray(0, 4)), /no sampled brushes/)
    const cut = parseAbr(whole.subarray(0, 60))
    assert.equal(cut.tips.length, 0)
  })
})
