import { COMPOSITE_PARAMS } from '../layout.ts'
import { BLEND, ADJUST_FN, PAGES, LEVEL_LOOKUP, LEVELS_STRUCT, LAYER_AT, selAt } from './common.ts'

export const GROUP_STACK = 16
/** Knockout targets kept per pixel; KNOCKOUT_MARKS in model/layerTree.ts and kKnockoutMarks in the Worker. */
export const MARKS = 4

export function compositeShader(format: 'rgba8unorm' | 'rgba32float'): string {
  return `
${BLEND}
${ADJUST_FN}

struct LayerMeta {
  opacity: f32,
  mode: u32,
  visible: u32,
  slot: u32,
  m: vec4<f32>,
  t: vec2<f32>,
  interp: u32,
  pad: u32,
  maskValue: f32,
  op: u32,
  isolated: u32,
  adjKind: u32,
  adjA: vec4<f32>,
  adjB: vec4<f32>,
  ovColor: vec4<f32>,
  ovMode: u32,
  ovOn: u32,
  grOn: u32,
  grMode: u32,
  grFrom: vec4<f32>,
  grTo: vec4<f32>,
  grLine: vec4<f32>,
  grStyle: u32,
  grReverse: u32,
  pw: vec2<f32>,
  fill: f32,
  biOn: u32,
  grDir: vec2<f32>,
  biThis: vec4<u32>,
  biUnder: vec4<u32>,
}

${COMPOSITE_PARAMS.wgsl}
${PAGES}
${LEVELS_STRUCT}

@group(0) @binding(0) var layers: texture_2d_array<f32>;
@group(0) @binding(1) var<storage, read> metas: array<LayerMeta>;
@group(0) @binding(2) var<storage, read> mask: array<f32>;
@group(0) @binding(3) var outTex: texture_storage_2d<${format}, write>;
@group(0) @binding(4) var<uniform> P: Params;
@group(0) @binding(5) var sel: texture_2d<f32>;
@group(0) @binding(6) var masks: texture_2d_array<f32>;
@group(0) @binding(8) var<storage, read> layerTable: array<u32>;
@group(0) @binding(9) var<storage, read> maskTable: array<u32>;
@group(0) @binding(10) var<storage, read> strokeTable: array<u32>;
@group(0) @binding(12) var layerLevels: texture_2d_array<f32>;
@group(0) @binding(13) var maskLevels: texture_2d_array<f32>;
@group(0) @binding(14) var<uniform> Lv: Levels;
@group(0) @binding(15) var filtered: texture_2d<f32>;
@group(0) @binding(16) var<storage, read> tipColor: array<f32>;
@group(0) @binding(17) var merged: texture_2d<f32>;
@group(0) @binding(18) var prefix: texture_2d<f32>;

fn mergedBlurAt(q: vec2<i32>) -> vec4<f32> {
  let size = vec2<i32>(P.canvas);
  let base = q * i32(1u << P.level);
  var taps = array<f32, 5>(0.0625, 0.25, 0.375, 0.25, 0.0625);
  var acc = vec4<f32>(0.0);
  for (var k = 0; k < 5; k++) {
    let y = clamp(base.y + k - 2, 0, size.y - 1);
    var row = vec4<f32>(0.0);
    for (var i = 0; i < 5; i++) {
      let c = textureLoad(merged, vec2<i32>(clamp(base.x + i - 2, 0, size.x - 1), y), 0);
      row += vec4<f32>(c.rgb * c.a, c.a) * taps[i];
    }
    acc += row * taps[k];
  }
  return acc;
}

${LEVEL_LOOKUP}

fn strokeColorAt(q: vec2<i32>) -> vec3<f32> {
  if (P.tipColors == 0u) { return P.color.rgb; }
  let base = q * i32(1u << P.level);
  let page = strokeTable[tileIndex(base, P.canvas.x)];
  if (page == 0u) { return P.color.rgb; }
  let i = strokeIndex(page - 1u, base) * 3u;
  return vec3<f32>(tipColor[i], tipColor[i + 1u], tipColor[i + 2u]);
}

fn scaleN() -> i32 {
  return i32(1u << P.level);
}

${selAt('P', 'selOn')}

fn selAtL(q: vec2<i32>) -> f32 {
  let n = scaleN();
  return selAt(q * n + vec2<i32>(n / 2));
}

${LAYER_AT}

fn maskAt(slot: u32, l: u32, q: vec2<i32>, fallback: f32) -> f32 {
  for (var k = l; k < 5u; k++) {
    let qk = q >> vec2<u32>(k - l);
    let e = maskTable[entryIndex(slot, k, qk)];
    if (e == MISSING) { continue; }
    if (e == 0u) { return fallback; }
    let page = e - 1u;
    if (k == 0u) { return textureLoad(masks, cellXY(page, qk), sheetOf(page), 0).r; }
    return textureLoad(maskLevels, cellXY(page, qk), sheetOf(page), 0).r;
  }
  return fallback;
}

fn strokeAt(q: vec2<i32>) -> f32 {
  let page = strokeTable[tileIndex(q, P.canvas.x)];
  if (page == 0u) { return 0.0; }
  let m = mask[strokeIndex(page - 1u, q)];
  if (P.strokeWet != 0u) { return wetEdge(m); }
  return m;
}

fn strokeBlock(q: vec2<i32>) -> f32 {
  if (P.level == 0u) { return strokeAt(q); }
  let n = scaleN();
  let base = q * n;
  if (strokeTable[tileIndex(base, P.canvas.x)] == 0u) { return 0.0; }
  let canvas = vec2<i32>(P.canvas);
  var sum = 0.0;
  var count = 0.0;
  for (var dy = 0; dy < n; dy++) {
    for (var dx = 0; dx < n; dx++) {
      let r = base + vec2<i32>(dx, dy);
      if (any(r >= canvas)) { continue; }
      sum += strokeAt(r);
      count += 1.0;
    }
  }
  return sum / max(count, 1.0);
}

fn mixStraight(l: vec4<f32>, f: vec4<f32>, k: f32) -> vec4<f32> {
  let a = l.a + (f.a - l.a) * k;
  if (a <= 0.0) { return vec4<f32>(0.0); }
  return vec4<f32>((l.rgb * l.a * (1.0 - k) + f.rgb * f.a * k) / a, a);
}

fn texel(slot: u32, q: vec2<i32>, canvas: vec2<i32>) -> vec4<f32> {
  if (any(q < vec2<i32>(0)) || any(q >= canvas)) { return vec4<f32>(0.0); }
  let v = layerAt(slot, P.level, q);
  return vec4<f32>(v.rgb * v.a, v.a);
}

fn bilinear(slot: u32, s: vec2<f32>, canvas: vec2<i32>) -> vec4<f32> {
  let f = floor(s);
  let w = s - f;
  let q = vec2<i32>(f);
  let a = mix(texel(slot, q, canvas), texel(slot, q + vec2<i32>(1, 0), canvas), w.x);
  let b = mix(texel(slot, q + vec2<i32>(0, 1), canvas), texel(slot, q + vec2<i32>(1, 1), canvas), w.x);
  let v = mix(a, b, w.y);
  if (v.a <= 0.0) { return vec4<f32>(0.0); }
  return vec4<f32>(v.rgb / v.a, v.a);
}

fn biLevel(v: f32) -> i32 {
  return i32(floor(clamp(v, 0.0, 1.0) * 255.0 + 0.5));
}

fn biRange(packed: u32, v: i32) -> f32 {
  let bl = i32(packed & 255u);
  let bh = i32((packed >> 8u) & 255u);
  let wl = i32((packed >> 16u) & 255u);
  let wh = i32(packed >> 24u);
  if (v < bl || v > wh) { return 0.0; }
  var k = 1.0;
  if (v < bh) { k = f32(v - bl + 1) / f32(bh - bl + 1); }
  if (v > wl) { k = k * (f32(wh - v + 1) / f32(wh - wl + 1)); }
  return k;
}

fn biSide(r: vec4<u32>, c: vec3<f32>) -> f32 {
  let l = vec3<i32>(biLevel(c.r), biLevel(c.g), biLevel(c.b));
  let gray = (30 * l.x + 59 * l.y + 11 * l.z + 49) / 100;
  var k = biRange(r.x, gray);
  k = k * biRange(r.y, l.x);
  k = k * biRange(r.z, l.y);
  k = k * biRange(r.w, l.z);
  return k;
}

fn blendIfWeight(m: LayerMeta, own: vec4<f32>, under: vec4<f32>) -> f32 {
  if (m.biOn == 0u) { return 1.0; }
  var k = 1.0;
  if (own.a > 0.0) { k = biSide(m.biThis, own.rgb); }
  if (under.a > 0.0) { k = k * biSide(m.biUnder, under.rgb); }
  return k;
}

fn place(acc: vec4<f32>, src: vec4<f32>, k: f32, fill: f32, mode: u32, atop: bool, p: vec2<i32>) -> vec4<f32> {
  if (!atop) { return overAt(acc, src, k, fill, mode, p); }
  if (acc.a <= 0.0) { return acc; }
  return vec4<f32>(overAt(vec4<f32>(acc.rgb, 1.0), src, k, fill, mode, p).rgb, acc.a);
}

const BOARD = 9u;

fn insideBoard(m: LayerMeta, p: vec2<i32>) -> bool {
  let r = vec4<i32>(m.adjA);
  return all(p >= r.xy) && all(p < r.xy + r.zw);
}

fn compositeAt(o: vec2<i32>) -> vec4<f32> {
  let n = scaleN();
  let nf = f32(n);
  let canvas = (vec2<i32>(P.canvas) + vec2<i32>(n - 1)) / n;
  var acc = vec4<f32>(0.0);
  if (P.start > 0u) { acc = textureLoad(prefix, o - P.prefixO, 0); }
  var stack: array<vec4<f32>, ${GROUP_STACK}>;
  var marks: array<vec4<f32>, ${MARKS}>;
  var depth = 0u;
  var skipping = 0u;
  let centre = o * n + vec2<i32>(n / 2);
  for (var i = P.start; i < P.count; i++) {
    let m = metas[i];
    if (skipping > 0u) {
      if (m.op == 1u) { skipping++; }
      if (m.op == 2u) { skipping--; }
      continue;
    }
    if (m.op == 5u) {
      marks[min(m.adjKind, ${MARKS - 1}u)] = acc;
      continue;
    }
    if (m.op == 1u) {
      if (m.adjKind == BOARD && !insideBoard(m, centre)) {
        skipping = 1u;
        continue;
      }
      if (depth < ${GROUP_STACK}u) { stack[depth] = acc; }
      depth++;
      if (m.isolated != 0u) { acc = vec4<f32>(0.0); }
      if (m.adjKind == BOARD && m.adjB.a > 0.0) { acc = vec4<f32>(m.adjB.rgb, 1.0); }
      continue;
    }
    if (m.op == 2u) {
      if (depth == 0u) { continue; }
      depth--;
      let back = stack[min(depth, ${GROUP_STACK - 1}u)];
      if (m.adjKind == BOARD && !insideBoard(m, centre)) {
        acc = back;
        continue;
      }
      var k = m.opacity;
      if (m.pad != 0u) {
        let qa = vec2<i32>(floor(vec2<f32>(o * n) / nf));
        var nm = maskAt(m.slot, P.level, qa, m.maskValue);
        if (i == P.activeIndex && P.tool != 0u && P.editMask == 1u) {
          let s = strokeBlock(qa) * P.strokeOpacity * selAtL(qa);
          nm = nm + (P.gray - nm) * s;
        }
        if (m.pad == 1u) { k = k * nm; }
      }
      k = k * blendIfWeight(m, acc, back);
      if (m.isolated == 5u) {
        // Knockout (native.md §6.118): lerp(back, K ⊕ opaque E at fill, E.a * k) in premultiplied colour.
        let s = acc.a * k;
        if (s > 0.0) {
          var key = vec4<f32>(0.0);
          if (m.adjKind > 0u) { key = marks[min(m.adjKind - 1u, ${MARKS - 1}u)]; }
          let kp = overAt(key, vec4<f32>(acc.rgb, 1.0), 1.0, m.fill, m.mode, o * n);
          let a = back.a + (kp.a - back.a) * s;
          var rgb = vec3<f32>(0.0);
          if (a > 0.0) { rgb = (back.rgb * back.a * (1.0 - s) + kp.rgb * kp.a * s) / a; }
          acc = vec4<f32>(rgb, a);
        } else {
          acc = back;
        }
        continue;
      }
      if (m.isolated == 3u) {
        if (back.a > 0.0 && k > 0.0) {
          let mixed = overAt(vec4<f32>(back.rgb, 1.0), vec4<f32>(acc.rgb, 1.0), k, 1.0, m.mode, o * n);
          acc = vec4<f32>(mixed.rgb, back.a);
        } else {
          acc = back;
        }
      } else if (m.isolated == 4u) {
        let under = stack[min(max(depth, 1u) - 1u, ${GROUP_STACK - 1}u)];
        var rgb = vec3<f32>(0.0);
        if (acc.a > 0.0) {
          rgb = clamp((back.rgb * back.a - (1.0 - acc.a) * under.rgb * under.a) / acc.a, vec3<f32>(0.0), vec3<f32>(1.0));
        }
        acc = vec4<f32>(rgb, acc.a * k);
      } else if (m.isolated == 2u) {
        acc = place(back, acc, k, 1.0, m.mode, true, o * n);
      } else if (m.isolated != 0u) {
        acc = overAt(back, acc, k, 1.0, m.mode, o * n);
      } else {
        acc = mixStraight(back, acc, k);
      }
      continue;
    }
    if (m.visible == 0u || (m.opacity <= 0.0 && m.grOn == 0u && m.ovOn == 0u)) { continue; }
    if (m.op == 4u) {
      let qa = vec2<i32>(floor(vec2<f32>(o * n) / nf));
      var nm = maskAt(m.slot, P.level, qa, m.maskValue);
      if (i == P.activeIndex && P.tool != 0u && P.editMask == 1u) {
        let s = strokeBlock(qa) * P.strokeOpacity * selAtL(qa);
        nm = nm + (P.gray - nm) * s;
      }
      if (m.adjKind == 1u) {
        acc = vec4<f32>(nm, nm, nm, 1.0);
      } else {
        let tint = select(vec3<f32>(1.0, 0.0, 0.0), m.ovColor.rgb, m.ovOn != 0u);
        acc = over(acc, vec4<f32>(tint, 1.0 - nm), m.opacity, 0u);
      }
      continue;
    }
    if (m.op == 3u) {
      if (acc.a <= 0.0) { continue; }
      var k = m.opacity;
      if (m.pad != 0u) {
        let qa = vec2<i32>(floor(vec2<f32>(o * n) / nf));
        var nm = maskAt(m.slot, P.level, qa, m.maskValue);
        if (i == P.activeIndex && P.tool != 0u && P.editMask == 1u) {
          let s = strokeBlock(qa) * P.strokeOpacity * selAtL(qa);
          nm = nm + (P.gray - nm) * s;
        }
        if (m.pad == 1u) { k = k * nm; }
      }
      if (k <= 0.0) { continue; }
      let c8 = floor(clamp(acc.rgb, vec3<f32>(0.0), vec3<f32>(1.0)) * 255.0 + vec3<f32>(0.5)) / 255.0;
      let rgb = adjustRgb(c8, m.adjKind, m.adjA, m.adjB);
      k = k * blendIfWeight(m, vec4<f32>(rgb, 1.0), vec4<f32>(acc.rgb, 1.0));
      if (k <= 0.0) { continue; }
      let mixed = overAt(vec4<f32>(acc.rgb, 1.0), vec4<f32>(rgb, 1.0), k, m.fill, m.mode, o * n);
      acc = vec4<f32>(mixed.rgb, acc.a);
      continue;
    }
    var src = vec4<f32>(0.0);
    var q = vec2<i32>(0);
    if (m.interp == 0u) {
      q = vec2<i32>(floor((vec2<f32>(o * n) + m.t) / nf));
      if (any(q < vec2<i32>(0)) || any(q >= canvas)) { continue; }
      src = layerAt(m.slot, P.level, q);
    } else {
      let c = (vec2<f32>(o) + vec2<f32>(0.5)) * nf;
      let w = m.pw.x * c.x + m.pw.y * c.y + 1.0;
      if (select(w, -w, m.interp == 3u) <= 1e-6) { continue; }
      let s = (vec2<f32>(m.m.x * c.x + m.m.z * c.y + m.t.x, m.m.y * c.x + m.m.w * c.y + m.t.y)) / w / nf - vec2<f32>(0.5);
      src = bilinear(m.slot, s, canvas);
      if (src.a <= 0.0) { continue; }
      q = vec2<i32>(floor(s + vec2<f32>(0.5)));
      if (any(q < vec2<i32>(0)) || any(q >= canvas)) { q = clamp(q, vec2<i32>(0), canvas - vec2<i32>(1)); }
    }
    if (i == P.activeIndex && P.filterOn != 0u) {
      let fq = q - P.filterO;
      if (all(fq >= vec2<i32>(0)) && all(fq < vec2<i32>(textureDimensions(filtered)))) {
        src = mixStraight(src, textureLoad(filtered, fq, 0), select(selAtL(q), 1.0, P.filterOn == 2u));
      }
    }
    if (i == P.activeIndex && P.floatOn != 0u) {
      let k0 = selAtL(q);
      var hole = vec4<f32>(src.rgb, src.a * (1.0 - k0));
      if (P.fillOn != 0u) { hole = mixStraight(src, P.fill, k0); }
      src = hole;
      if (P.floatOn == 2u) {
        let c = (vec2<f32>(q) + vec2<f32>(0.5)) * nf;
        let s = vec2<f32>(P.floatM.x * c.x + P.floatM.z * c.y + P.floatT.x, P.floatM.y * c.x + P.floatM.w * c.y + P.floatT.y) / nf - vec2<f32>(0.5);
        let f = bilinear(m.slot, s, canvas);
        let qs = vec2<i32>(floor(s + vec2<f32>(0.5)));
        if (f.a > 0.0 && all(qs >= vec2<i32>(0)) && all(qs < canvas)) {
          src = applyStroke(hole, f.a * selAtL(qs), 1u, f.rgb);
        }
      } else {
        let qs = vec2<i32>(floor(vec2<f32>(q * n - P.floatD) / nf));
        if (all(qs >= vec2<i32>(0)) && all(qs < canvas)) {
          let f = layerAt(m.slot, P.level, qs);
          src = applyStroke(hole, f.a * selAtL(qs), 1u, f.rgb);
        }
      }
    }
    if (i == P.activeIndex && P.tool == 4u && P.editMask == 0u) {
      let s = strokeBlock(q) * P.strokeOpacity * selAtL(q);
      let cslot = select(m.slot, P.cloneSlot, P.cloneOwn != 0u);
      if (s > 0.0 && P.cloneXf != 0u) {
        let c = (vec2<f32>(q) + vec2<f32>(0.5)) * nf;
        let sp = vec2<f32>(P.cloneM.x * c.x + P.cloneM.z * c.y + P.cloneT.x, P.cloneM.y * c.x + P.cloneM.w * c.y + P.cloneT.y) / nf - vec2<f32>(0.5);
        let f = bilinear(cslot, sp, canvas);
        src = applyStroke(src, s * f.a, 1u, f.rgb);
      } else {
        let qs = vec2<i32>(floor(vec2<f32>(q * n - P.cloneD) / nf));
        if (s > 0.0 && all(qs >= vec2<i32>(0)) && all(qs < canvas)) {
          let f = layerAt(cslot, P.level, qs);
          src = applyStroke(src, s * f.a, 1u, f.rgb);
        }
      }
    } else if (i == P.activeIndex && P.tool >= 9u && P.editMask == 0u) {
      let s = strokeBlock(q) * P.strokeOpacity * selAtL(q);
      if (s > 0.0) { src = focusStroke(src, s, P.tool, select(focusBlurAt(m.slot, P.level, q, canvas), mergedBlurAt(q), P.sampleAll != 0u)); }
    } else if (i == P.activeIndex && P.tool >= 5u && P.editMask == 0u) {
      let s = strokeBlock(q) * P.strokeOpacity * selAtL(q);
      src = toneStroke(src, s, P.tool, u32(P.color.r));
    } else if (i == P.activeIndex && P.tool != 0u && P.editMask == 0u) {
      let s = strokeBlock(q) * P.strokeOpacity * selAtL(q);
      src = paintStroke(src, s, P.tool, strokeColorAt(q), P.strokeMode, q * n);
    }
    if (i == P.activeIndex && P.adjKind != 0u && src.a > 0.0) {
      let k = selAtL(q);
      let rgb = adjustRgb(src.rgb, P.adjKind, P.adjA, P.adjB);
      src = vec4<f32>(src.rgb + (rgb - src.rgb) * k, src.a);
    }
    var gc = vec3<f32>(0.0);
    var ga = 0.0;
    if (m.grOn != 0u) {
      let p = (vec2<f32>(q) + vec2<f32>(0.5)) * nf;
      let v = p - m.grLine.xy;
      let along = dot(v, m.grDir);
      let side = v.x * m.grDir.y - v.y * m.grDir.x;
      var t = dot(p, m.grLine.xy) + m.grLine.z;
      if (m.grStyle == 1u) { t = length(v) * m.grLine.z; }
      if (m.grStyle == 2u) {
        t = atan2(side, along) / 6.283185307179586;
        if (t < 0.0) { t = t + 1.0; }
      }
      if (m.grStyle == 3u) { t = abs(along) * m.grLine.z; }
      if (m.grStyle == 4u) { t = (abs(along) + abs(side)) * m.grLine.z; }
      t = clamp(t, 0.0, 1.0);
      if (m.grReverse != 0u) { t = 1.0 - t; }
      if (m.grOn >= 2u) {
        let at = m.grOn - 2u + min(u32(t * 4095.0 + 0.5), 4095u) * 4u;
        gc = vec3<f32>(lut[at], lut[at + 1u], lut[at + 2u]);
        ga = lut[at + 3u];
      } else {
        gc = mix(m.grFrom.rgb, m.grTo.rgb, t);
        ga = mix(m.grLine.w, m.grTo.w, t);
      }
    }
    if (m.pad != 0u) {
      let mq = select(q, vec2<i32>(floor(vec2<f32>(o * n) / nf)), m.pad == 3u);
      var nm = maskAt(m.slot, P.level, mq, m.maskValue);
      if (i == P.activeIndex && P.tool != 0u && P.editMask == 1u) {
        let s = strokeBlock(mq) * P.strokeOpacity * selAtL(mq);
        nm = nm + (P.gray - nm) * s;
      }
      if (m.pad == 1u || m.pad == 3u) { src = vec4<f32>(src.rgb, src.a * nm); }
    }
    let atop = m.isolated == 2u;
    let dp = o * n;
    var under = acc;
    if (atop) { under = vec4<f32>(acc.rgb, select(0.0, 1.0, acc.a > 0.0)); }
    acc = place(acc, src, m.opacity * blendIfWeight(m, src, under), m.fill, m.mode, atop, dp);
    if (m.grOn != 0u && src.a > 0.0) { acc = place(acc, vec4<f32>(gc, src.a), m.grFrom.a * ga, 1.0, m.grMode, atop, dp); }
    if (m.ovOn != 0u && src.a > 0.0) { acc = place(acc, vec4<f32>(m.ovColor.rgb, src.a), m.ovColor.a, 1.0, m.ovMode, atop, dp); }
  }
  return acc;
}

@compute @workgroup_size(8, 8)
fn main(@builtin(global_invocation_id) gid: vec3<u32>) {
  if (gid.x >= P.size.x || gid.y >= P.size.y) { return; }
  let o = vec2<i32>(P.origin + gid.xy);
  textureStore(outTex, o - P.region, compositeAt(o));
}
`
}

export const COMPOSITE = compositeShader('rgba8unorm')
export const COMPOSITE_PREFIX = compositeShader('rgba32float')
