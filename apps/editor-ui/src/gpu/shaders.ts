import { ADJUST_CONSTS, COMPOSITE_PARAMS, FILTER_PARAMS, FILTER_PASS } from './layout.ts'

const BLEND = `
fn softD(cb: f32) -> f32 {
  if (cb <= 0.25) { return ((16.0 * cb - 12.0) * cb + 4.0) * cb; }
  return sqrt(cb);
}

fn blend1(mode: u32, cb: f32, cs: f32) -> f32 {
  switch mode {
    case 1u: { return cb * cs; }
    case 2u: { return cb + cs - cb * cs; }
    case 3u: {
      if (cb <= 0.5) { return cs * 2.0 * cb; }
      let t = 2.0 * cb - 1.0;
      return cs + t - cs * t;
    }
    case 4u: { return min(cb, cs); }
    case 5u: { return max(cb, cs); }
    case 6u: {
      if (cb == 0.0) { return 0.0; }
      if (cs >= 1.0) { return 1.0; }
      return min(1.0, cb / (1.0 - cs));
    }
    case 7u: {
      if (cb >= 1.0) { return 1.0; }
      if (cs <= 0.0) { return 0.0; }
      return 1.0 - min(1.0, (1.0 - cb) / cs);
    }
    case 8u: {
      if (cs <= 0.5) { return cb * 2.0 * cs; }
      let t = 2.0 * cs - 1.0;
      return cb + t - cb * t;
    }
    case 9u: {
      if (cs <= 0.5) { return cb - (1.0 - 2.0 * cs) * cb * (1.0 - cb); }
      return cb + (2.0 * cs - 1.0) * (softD(cb) - cb);
    }
    case 10u: { return abs(cb - cs); }
    case 11u: { return cb + cs - 2.0 * cb * cs; }
    case 12u: { return min(1.0, cb + cs); }
    default: { return cs; }
  }
}

fn blend3(mode: u32, cb: vec3<f32>, cs: vec3<f32>) -> vec3<f32> {
  return vec3<f32>(blend1(mode, cb.r, cs.r), blend1(mode, cb.g, cs.g), blend1(mode, cb.b, cs.b));
}

fn over(acc: vec4<f32>, src: vec4<f32>, opacity: f32, mode: u32) -> vec4<f32> {
  let as_ = src.a * opacity;
  if (as_ <= 0.0) { return acc; }
  let ab = acc.a;
  let cb = acc.rgb;
  let csp = (1.0 - ab) * src.rgb + ab * blend3(mode, cb, src.rgb);
  let ao = as_ + ab * (1.0 - as_);
  if (ao <= 0.0) { return vec4<f32>(0.0); }
  return vec4<f32>((as_ * csp + ab * cb * (1.0 - as_)) / ao, ao);
}

// Dodge / Burn / Sponge (protocol §5): tool 5 dodge, 6 burn, 7 saturate, 8 desaturate;
// range 0 shadows, 1 midtones, 2 highlights; alpha unchanged. Same order as the worker.
fn toneStroke(dst: vec4<f32>, s: f32, tool: u32, range: u32) -> vec4<f32> {
  if (s <= 0.0 || dst.a <= 0.0) { return dst; }
  let c = round(clamp(dst.rgb, vec3<f32>(0.0), vec3<f32>(1.0)) * 255.0) / 255.0;
  let l = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
  if (tool == 5u || tool == 6u) {
    var w = 4.0 * l * (1.0 - l);
    if (range == 0u) { w = (1.0 - l) * (1.0 - l); }
    if (range == 2u) { w = l * l; }
    let t = s * w;
    if (tool == 5u) { return vec4<f32>(c + (vec3<f32>(1.0) - c) * t, dst.a); }
    return vec4<f32>(c - c * t, dst.a);
  }
  let g = select(1.0 - s, 1.0 + s, tool == 7u);
  return vec4<f32>(clamp(vec3<f32>(l) + (c - vec3<f32>(l)) * g, vec3<f32>(0.0), vec3<f32>(1.0)), dst.a);
}

// Blur / Sharpen (protocol §5): tool 9 blur, 10 sharpen. b is the 5x5 binomial blur of
// the layer before the stroke on premultiplied colour ((1 4 6 4 1) / 16 each way, edge
// pixels repeated); same order as the worker.

fn focusStroke(dst: vec4<f32>, s: f32, tool: u32, b: vec4<f32>) -> vec4<f32> {
  if (s <= 0.0) { return dst; }
  let o = vec4<f32>(dst.rgb * dst.a, dst.a);
  var t = b;
  if (tool == 10u) {
    let ta = clamp(2.0 * o.a - b.a, 0.0, 1.0);
    t = vec4<f32>(clamp(2.0 * o.rgb - b.rgb, vec3<f32>(0.0), vec3<f32>(ta)), ta);
  }
  let r = o + (t - o) * s;
  if (r.a <= 0.0) { return vec4<f32>(0.0); }
  return vec4<f32>(min(r.rgb / r.a, vec3<f32>(1.0)), r.a);
}

fn applyStroke(dst: vec4<f32>, s: f32, tool: u32, color: vec3<f32>) -> vec4<f32> {
  if (s <= 0.0) { return dst; }
  if (tool == 2u) { return vec4<f32>(dst.rgb, dst.a * (1.0 - s)); }
  if (tool == 3u) { return vec4<f32>(mix(dst.rgb, color, s), dst.a); }
  let a = s + dst.a * (1.0 - s);
  if (a <= 0.0) { return vec4<f32>(0.0); }
  return vec4<f32>((color * s + dst.rgb * dst.a * (1.0 - s)) / a, a);
}
`

const ADJUST_FN = `
fn hslOf(c: vec3<f32>) -> vec3<f32> {
  let mx = max(c.r, max(c.g, c.b));
  let mn = min(c.r, min(c.g, c.b));
  let l = (mx + mn) * 0.5;
  let d = mx - mn;
  if (d == 0.0) { return vec3<f32>(0.0, 0.0, l); }
  let s = d / (1.0 - abs(2.0 * l - 1.0));
  var h = 0.0;
  if (mx == c.r) {
    h = 60.0 * ((c.g - c.b) / d);
    if (h < 0.0) { h = h + 360.0; }
  } else if (mx == c.g) {
    h = 60.0 * ((c.b - c.r) / d + 2.0);
  } else {
    h = 60.0 * ((c.r - c.g) / d + 4.0);
  }
  return vec3<f32>(h, s, l);
}

fn hslChannel(n: f32, q: f32, l: f32, a: f32) -> f32 {
  var k = n + q;
  if (k >= 12.0) { k = k - 12.0; }
  return l - a * max(min(min(k - 3.0, 9.0 - k), 1.0), -1.0);
}

fn rgbOf(h: f32, s: f32, l: f32) -> vec3<f32> {
  let a = s * min(l, 1.0 - l);
  let q = h / 30.0;
  return vec3<f32>(hslChannel(0.0, q, l, a), hslChannel(8.0, q, l, a), hslChannel(4.0, q, l, a));
}

@group(0) @binding(7) var<storage, read> lut: array<f32>;

fn posterize1(c: f32, levels: u32) -> f32 {
  let v = u32(round(c * 255.0));
  let n = levels - 1u;
  let t = (2u * v * n + 255u) / 510u;
  return f32((2u * t * 255u + n) / (2u * n)) / 255.0;
}

${ADJUST_CONSTS}
// Hue/Saturation (hue in degrees, saturation and lightness as -1..1), as the worker's
// hue_saturation.
fn hueSat(c: vec3<f32>, p: vec3<f32>) -> vec3<f32> {
  let hsl = hslOf(c);
  var h = hsl.x + p.x;
  if (h < 0.0) { h = h + 360.0; }
  if (h >= 360.0) { h = h - 360.0; }
  let s = clamp(hsl.y * (1.0 + p.y), 0.0, 1.0);
  let rgb = rgbOf(h, s, hsl.z);
  if (p.z >= 0.0) { return rgb * (1.0 - p.z) + vec3<f32>(p.z); }
  return rgb * (1.0 + p.z);
}

fn adjustRgb(c: vec3<f32>, kind: u32, a: vec4<f32>, b: vec4<f32>) -> vec3<f32> {
  switch kind {
    case ADJ_INVERT: { return vec3<f32>(1.0) - c; }
    case ADJ_DESATURATE: {
      let l = (max(c.r, max(c.g, c.b)) + min(c.r, min(c.g, c.b))) * 0.5;
      return vec3<f32>(l);
    }
    case ADJ_THRESHOLD: {
      let q = vec3<u32>(round(c * 255.0));
      let y = 299u * q.r + 587u * q.g + 114u * q.b;
      return vec3<f32>(select(0.0, 1.0, y >= 1000u * u32(a.x)));
    }
    case ADJ_LEVELS: {
      let t = clamp((c - vec3<f32>(a.x)) / (a.y - a.x), vec3<f32>(0.0), vec3<f32>(1.0));
      let g = 1.0 / a.z;
      let p = select(pow(t, vec3<f32>(g)), vec3<f32>(0.0), t <= vec3<f32>(0.0));
      return vec3<f32>(a.w) + (b.x - a.w) * p;
    }
    case ADJ_HUE_SATURATION: { return hueSat(c, a.xyz); }
    case ADJ_REPLACE_COLOR: {
      // Color Range's weight for the sampled colour a.xyz with fuzziness a.w, on the
      // 8-bit pixel; the pixel moves toward its Hue/Saturation result b.xyz by it.
      let d = length(round(c * 255.0) - a.xyz);
      var w = select(0.0, 1.0, d == 0.0);
      if (a.w > 0.0) { w = clamp((a.w - d) / (a.w / 2.0), 0.0, 1.0); }
      return c + (hueSat(c, b.xyz) - c) * w;
    }
    case ADJ_CURVES: {
      let q = vec3<u32>(round(c * 255.0)) + vec3<u32>(u32(b.x));
      return vec3<f32>(lut[q.r], lut[q.g], lut[q.b]) / 255.0;
    }
    case ADJ_BRIGHTNESS_CONTRAST: { return clamp((c - vec3<f32>(0.5)) * a.y + vec3<f32>(0.5) + vec3<f32>(a.x), vec3<f32>(0.0), vec3<f32>(1.0)); }
    case ADJ_POSTERIZE: {
      let l = u32(a.x);
      return vec3<f32>(posterize1(c.r, l), posterize1(c.g, l), posterize1(c.b, l));
    }
    case ADJ_EXPOSURE: {
      let x = linearOf(c) * exp2(a.x) + vec3<f32>(a.y);
      let g = select(pow(max(x, vec3<f32>(1e-30)), vec3<f32>(1.0 / a.z)), vec3<f32>(0.0), x <= vec3<f32>(0.0));
      return srgbOf(clamp(g, vec3<f32>(0.0), vec3<f32>(1.0)));
    }
    case ADJ_VIBRANCE: {
      let hsl = hslOf(c);
      let s1 = clamp(hsl.y * (1.0 + a.y), 0.0, 1.0);
      let s2 = clamp(s1 * (1.0 + a.x * (1.0 - s1)), 0.0, 1.0);
      return rgbOf(hsl.x, s2, hsl.z);
    }
    case ADJ_COLOR_BALANCE: {
      let q = vec3<u32>(round(c * 255.0));
      let mx = max(q.r, max(q.g, q.b));
      let mn = min(q.r, min(q.g, q.b));
      let l8 = (mx + mn + 1u) / 2u;
      let base = u32(b.x);
      var n = clamp(c + vec3<f32>(lut[base + l8], lut[base + 256u + l8], lut[base + 512u + l8]), vec3<f32>(0.0), vec3<f32>(1.0));
      if (a.x != 0.0) {
        let hsl = hslOf(n);
        n = rgbOf(hsl.x, hsl.y, f32(mx + mn) / 510.0);
      }
      return n;
    }
    case ADJ_BLACK_WHITE: {
      var top = 0u;
      var second = 1u;
      if (c.r >= c.g && c.r >= c.b) { top = 0u; second = select(2u, 1u, c.g >= c.b); }
      else if (c.g >= c.b) { top = 1u; second = select(2u, 0u, c.r >= c.b); }
      else { top = 2u; second = select(1u, 0u, c.r >= c.g); }
      let mx = c[top];
      let mid = c[second];
      let mn = c[3u - top - second];
      let w = array<f32, 6>(a.x, a.y, a.z, a.w, b.x, b.y);
      let primary = array<u32, 3>(0u, 2u, 4u);
      var sec = 5u;
      if (top + second == 1u) { sec = 1u; } else if (top + second == 3u) { sec = 3u; }
      let grey = clamp(mn + (mid - mn) * w[sec] + (mx - mid) * w[primary[top]], 0.0, 1.0);
      return vec3<f32>(grey);
    }
    case ADJ_PHOTO_FILTER: {
      // The worker's photo filter: multiply by the filter, mixed by density (a.w);
      // b.y: Preserve Luminosity restores the HSL lightness.
      var n = c + (c * a.rgb - c) * a.w;
      if (b.y != 0.0) {
        let q = vec3<u32>(round(c * 255.0));
        let mx = max(q.r, max(q.g, q.b));
        let mn = min(q.r, min(q.g, q.b));
        let hsl = hslOf(n);
        n = rgbOf(hsl.x, hsl.y, f32(mx + mn) / 510.0);
      }
      return n;
    }
    case ADJ_CHANNEL_MIXER: {
      let base = u32(b.x);
      var o = vec3<f32>(0.0);
      for (var ch = 0u; ch < 3u; ch++) {
        let row = base + select(ch * 4u, 0u, a.x != 0.0);
        o[ch] = clamp(c.r * lut[row] + c.g * lut[row + 1u] + c.b * lut[row + 2u] + lut[row + 3u], 0.0, 1.0);
      }
      return o;
    }
    case ADJ_SELECTIVE_COLOR: {
      // selective_color in the worker (adjust.cpp): range weights, then each ink moves
      // by weight * (its change + black's), scaled by the ink when Relative.
      let base = u32(b.x);
      var hi = 2u;
      if (c.r >= c.g && c.r >= c.b) { hi = 0u; } else if (c.g >= c.b) { hi = 1u; }
      var lo = 2u;
      if (c.r <= c.g && c.r <= c.b) { lo = 0u; } else if (c.g <= c.b) { lo = 1u; }
      let mx = c[hi];
      let mn = c[lo];
      let mid = c.r + c.g + c.b - mx - mn;
      var w: array<f32, 9>;
      w[0] = select(0.0, mx - mid, hi == 0u);
      w[1] = select(0.0, mid - mn, lo == 2u);
      w[2] = select(0.0, mx - mid, hi == 1u);
      w[3] = select(0.0, mid - mn, lo == 0u);
      w[4] = select(0.0, mx - mid, hi == 2u);
      w[5] = select(0.0, mid - mn, lo == 1u);
      w[6] = select(0.0, (mn - 0.5) * 2.0, mn > 0.5);
      w[7] = max(0.0, 1.0 - (abs(mx - 0.5) + abs(mn - 0.5)));
      w[8] = select(0.0, (0.5 - mx) * 2.0, mx < 0.5);
      var o = vec3<f32>(0.0);
      for (var ch = 0u; ch < 3u; ch++) {
        let ink = 1.0 - c[ch];
        var delta = 0.0;
        for (var i = 0u; i < 9u; i++) {
          if (w[i] > 0.0) { delta = delta + w[i] * (lut[base + i * 4u + ch] + lut[base + i * 4u + 3u]); }
        }
        o[ch] = 1.0 - clamp(ink + delta * select(1.0, ink, a.x != 0.0), 0.0, 1.0);
      }
      return o;
    }
    case ADJ_GRADIENT_MAP: {
      let q = vec3<u32>(round(c * 255.0));
      let y = f32(299u * q.r + 587u * q.g + 114u * q.b) / 255000.0;
      return a.xyz + (b.xyz - a.xyz) * y;
    }
    default: { return c; }
  }
}

fn linearOf(c: vec3<f32>) -> vec3<f32> {
  return select(pow((c + vec3<f32>(0.055)) / 1.055, vec3<f32>(2.4)), c / 12.92, c <= vec3<f32>(0.04045));
}

fn srgbOf(c: vec3<f32>) -> vec3<f32> {
  return select(1.055 * pow(c, vec3<f32>(1.0 / 2.4)) - vec3<f32>(0.055), c * 12.92, c <= vec3<f32>(0.0031308));
}
`

export const PAGES = `
fn cellXY(page: u32, q: vec2<i32>) -> vec2<i32> {
  let c = page % 64u;
  return vec2<i32>(i32(c % 8u) * 256, i32(c / 8u) * 256) + (q & vec2<i32>(255));
}

fn sheetOf(page: u32) -> i32 {
  return i32(page / 64u);
}

fn tileIndex(q: vec2<i32>, canvasW: u32) -> u32 {
  return u32(q.y >> 8u) * ((canvasW + 255u) / 256u) + u32(q.x >> 8u);
}

fn tilesPer(canvas: vec2<u32>) -> u32 {
  return ((canvas.x + 255u) / 256u) * ((canvas.y + 255u) / 256u);
}

fn strokeIndex(page: u32, q: vec2<i32>) -> u32 {
  return page * 65536u + u32(q.y & 255) * 256u + u32(q.x & 255);
}
`

export const LEVEL_LOOKUP = `
const MISSING: u32 = 0xffffffffu;

fn lvOffset(l: u32) -> u32 {
  if (l < 4u) { return Lv.offset[l]; }
  return Lv.offset4;
}

fn lvTx(l: u32) -> u32 {
  if (l < 4u) { return Lv.tx[l]; }
  return Lv.tx4;
}

fn entryIndex(slot: u32, l: u32, q: vec2<i32>) -> u32 {
  return slot * Lv.stride + lvOffset(l) + u32(q.y >> 8u) * lvTx(l) + u32(q.x >> 8u);
}
`

export const LEVELS_STRUCT = `
struct Levels {
  offset: vec4<u32>,
  tx: vec4<u32>,
  offset4: u32,
  tx4: u32,
  stride: u32,
  pad: u32,
}
`

export const LAYER_AT = `
fn layerAt(slot: u32, l: u32, q: vec2<i32>) -> vec4<f32> {
  for (var k = l; k < 5u; k++) {
    let qk = q >> vec2<u32>(k - l);
    let e = layerTable[entryIndex(slot, k, qk)];
    if (e == MISSING) { continue; }
    if (e == 0u) { return vec4<f32>(0.0); }
    let page = e - 1u;
    if (k == 0u) { return textureLoad(layers, cellXY(page, qk), sheetOf(page), 0); }
    return textureLoad(layerLevels, cellXY(page, qk), sheetOf(page), 0);
  }
  return vec4<f32>(0.0);
}

// Blur / Sharpen preview: the 5x5 blur of the layer at the display level (exact at
// 100 %, display pixels when zoomed out).
fn focusBlurAt(slot: u32, l: u32, q: vec2<i32>, canvas: vec2<i32>) -> vec4<f32> {
  var taps = array<f32, 5>(0.0625, 0.25, 0.375, 0.25, 0.0625);
  var acc = vec4<f32>(0.0);
  for (var k = 0; k < 5; k++) {
    let y = clamp(q.y + k - 2, 0, canvas.y - 1);
    var row = vec4<f32>(0.0);
    for (var i = 0; i < 5; i++) {
      let c = layerAt(slot, l, vec2<i32>(clamp(q.x + i - 2, 0, canvas.x - 1), y));
      row += vec4<f32>(c.rgb * c.a, c.a) * taps[i];
    }
    acc += row * taps[k];
  }
  return acc;
}
`

export const STAMP = `
struct Stamp {
  origin: vec2<u32>,
  size: vec2<u32>,
  canvas: vec2<u32>,
  count: u32,
  radius: f32,
  inner: f32,
  flow: f32,
  clipMin: vec2<i32>,
  clipMax: vec2<i32>,
  // Brush tip: cos, sin of the angle, 1 / roundness, 1 when round (protocol §5)
  tip: vec4<f32>,
}

${PAGES}

@group(0) @binding(0) var<storage, read_write> mask: array<f32>;
@group(0) @binding(1) var<storage, read> dabs: array<vec2<f32>>;
@group(0) @binding(2) var<uniform> S: Stamp;
@group(0) @binding(3) var<storage, read> strokeTable: array<u32>;

fn dabAlpha(d: f32) -> f32 {
  if (d >= 1.0) { return 0.0; }
  if (d <= S.inner) { return 1.0; }
  let t = (d - S.inner) / (1.0 - S.inner);
  return 1.0 - t * t * (3.0 - 2.0 * t);
}

@compute @workgroup_size(8, 8)
fn main(@builtin(global_invocation_id) gid: vec3<u32>) {
  if (gid.x >= S.size.x || gid.y >= S.size.y) { return; }
  let p = S.origin + gid.xy;
  let pi = vec2<i32>(p);
  if (any(pi < S.clipMin) || any(pi >= S.clipMax)) { return; }
  let c = vec2<f32>(p) + vec2<f32>(0.5);
  let page = strokeTable[tileIndex(pi, S.canvas.x)];
  if (page == 0u) { return; }
  let index = strokeIndex(page - 1u, pi);
  var keep = 1.0 - mask[index];
  var touched = false;
  for (var i = 0u; i < S.count; i++) {
    let delta = c - dabs[i];
    var d = sqrt(delta.x * delta.x + delta.y * delta.y) / S.radius;
    if (S.tip.w == 0.0) {
      // The worker's elliptical tip: u along the long axis, v across it / roundness.
      let u = delta.x * S.tip.x - delta.y * S.tip.y;
      let v = (delta.x * S.tip.y + delta.y * S.tip.x) * S.tip.z;
      d = sqrt(u * u + v * v) / S.radius;
    }
    let a = dabAlpha(d);
    if (a > 0.0) {
      keep = keep * (1.0 - S.flow * a);
      touched = true;
    }
  }
  if (touched) { mask[index] = 1.0 - keep; }
}
`

export const COMPOSITE = `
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
  grRadial: u32,
  grReverse: u32,
  // Distort / Perspective preview: w = pw.x X + pw.y Y + 1 (interp 3: in front when w < 0)
  pw: vec2<f32>,
}

${COMPOSITE_PARAMS.wgsl}
${PAGES}
${LEVELS_STRUCT}

@group(0) @binding(0) var layers: texture_2d_array<f32>;
@group(0) @binding(1) var<storage, read> metas: array<LayerMeta>;
@group(0) @binding(2) var<storage, read> mask: array<f32>;
@group(0) @binding(3) var outTex: texture_storage_2d<rgba8unorm, write>;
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

${LEVEL_LOOKUP}

fn scaleN() -> i32 {
  return i32(1u << P.level);
}

fn selAt(q: vec2<i32>) -> f32 {
  if (P.selOn == 0u) { return 1.0; }
  let o = q - P.selRect.xy;
  if (any(o < vec2<i32>(0)) || any(o >= P.selRect.zw)) { return 0.0; }
  return textureLoad(sel, o, 0).r;
}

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
  return mask[strokeIndex(page - 1u, q)];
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

fn compositeAt(o: vec2<i32>) -> vec4<f32> {
  let n = scaleN();
  let nf = f32(n);
  let canvas = (vec2<i32>(P.canvas) + vec2<i32>(n - 1)) / n;
  var acc = vec4<f32>(0.0);
  var stack: array<vec4<f32>, 8>;
  var depth = 0u;
  for (var i = 0u; i < P.count; i++) {
    let m = metas[i];
    if (m.op == 1u) {
      if (depth < 8u) { stack[depth] = acc; }
      depth++;
      if (m.isolated != 0u) { acc = vec4<f32>(0.0); }
      continue;
    }
    if (m.op == 2u) {
      if (depth == 0u) { continue; }
      depth--;
      let back = stack[min(depth, 7u)];
      // A group mask scales the group's opacity per pixel (end_group in the worker).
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
      if (m.isolated != 0u) {
        acc = over(back, acc, k, m.mode);
      } else {
        acc = mixStraight(back, acc, k);
      }
      continue;
    }
    if (m.visible == 0u || m.opacity <= 0.0) { continue; }
    if (m.op == 4u) {
      // Quick Mask (protocol §5.15): Photoshop's overlay, red at the meta's opacity
      // (50 %) over what is not selected; the brush preview paints the channel.
      let qa = vec2<i32>(floor(vec2<f32>(o * n) / nf));
      var nm = maskAt(m.slot, P.level, qa, m.maskValue);
      if (i == P.activeIndex && P.tool != 0u && P.editMask == 1u) {
        let s = strokeBlock(qa) * P.strokeOpacity * selAtL(qa);
        nm = nm + (P.gray - nm) * s;
      }
      acc = over(acc, vec4<f32>(1.0, 0.0, 0.0, 1.0 - nm), m.opacity, 0u);
      continue;
    }
    if (m.op == 3u) {
      // Adjustment layer (protocol §6): adjust the 8-bit colour composited so far,
      // blend it back at coverage opacity * mask as over an opaque backdrop; alpha
      // stays. Matches adjust_span in the worker.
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
      let c8 = round(clamp(acc.rgb, vec3<f32>(0.0), vec3<f32>(1.0)) * 255.0) / 255.0;
      let rgb = adjustRgb(c8, m.adjKind, m.adjA, m.adjB);
      let mixed = over(vec4<f32>(acc.rgb, 1.0), vec4<f32>(rgb, 1.0), k, m.mode);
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
        src = mixStraight(src, textureLoad(filtered, fq, 0), selAtL(q));
      }
    }
    if (i == P.activeIndex && P.floatOn != 0u) {
      let k0 = selAtL(q);
      var hole = vec4<f32>(src.rgb, src.a * (1.0 - k0));
      if (P.fillOn != 0u) { hole = mixStraight(src, P.fill, k0); }
      src = hole;
      if (P.floatOn == 2u) {
        // Free Transform of the selection: the lifted pixels through the inverse
        // matrix, bilinear like a layer transform (the commit is bicubic).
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
      // Clone Stamp: the layer's own pixels from the source offset, at coverage x alpha.
      let s = strokeBlock(q) * P.strokeOpacity * selAtL(q);
      let qs = vec2<i32>(floor(vec2<f32>(q * n - P.cloneD) / nf));
      if (s > 0.0 && all(qs >= vec2<i32>(0)) && all(qs < canvas)) {
        // History Brush: the source is another display layer (the layer at a History step).
        let f = layerAt(select(m.slot, P.cloneSlot, P.cloneOwn != 0u), P.level, qs);
        src = applyStroke(src, s * f.a, 1u, f.rgb);
      }
    } else if (i == P.activeIndex && P.tool >= 9u && P.editMask == 0u) {
      let s = strokeBlock(q) * P.strokeOpacity * selAtL(q);
      if (s > 0.0) { src = focusStroke(src, s, P.tool, focusBlurAt(m.slot, P.level, q, canvas)); }
    } else if (i == P.activeIndex && P.tool >= 5u && P.editMask == 0u) {
      let s = strokeBlock(q) * P.strokeOpacity * selAtL(q);
      src = toneStroke(src, s, P.tool, u32(P.color.r));
    } else if (i == P.activeIndex && P.tool != 0u && P.editMask == 0u) {
      let s = strokeBlock(q) * P.strokeOpacity * selAtL(q);
      src = applyStroke(src, s, P.tool, P.color.rgb);
    }
    if (i == P.activeIndex && P.adjKind != 0u && src.a > 0.0) {
      let k = selAtL(q);
      let rgb = adjustRgb(src.rgb, P.adjKind, P.adjA, P.adjB);
      src = vec4<f32>(src.rgb + (rgb - src.rgb) * k, src.a);
    }
    if (m.grOn != 0u && src.a > 0.0) {
      // Gradient Overlay (protocol §5.12): before Color Overlay, as over an opaque backdrop.
      let p = (vec2<f32>(q) + vec2<f32>(0.5)) * nf;
      var t = dot(p, m.grLine.xy) + m.grLine.z;
      if (m.grRadial != 0u) { t = length(p - m.grLine.xy) * m.grLine.z; }
      t = clamp(t, 0.0, 1.0);
      if (m.grReverse != 0u) { t = 1.0 - t; }
      let gc = mix(m.grFrom.rgb, m.grTo.rgb, t);
      let tinted = over(vec4<f32>(src.rgb, 1.0), vec4<f32>(gc, 1.0), m.grFrom.a, m.grMode);
      src = vec4<f32>(tinted.rgb, src.a);
    }
    if (m.ovOn != 0u && src.a > 0.0) {
      // Color Overlay (protocol §5.12): recolour like the worker's fill raster, as
      // over an opaque backdrop so alpha stays.
      let tinted = over(vec4<f32>(src.rgb, 1.0), vec4<f32>(m.ovColor.rgb, 1.0), m.ovColor.a, m.ovMode);
      src = vec4<f32>(tinted.rgb, src.a);
    }
    if (m.pad != 0u) {
      var nm = maskAt(m.slot, P.level, q, m.maskValue);
      if (i == P.activeIndex && P.tool != 0u && P.editMask == 1u) {
        let s = strokeBlock(q) * P.strokeOpacity * selAtL(q);
        nm = nm + (P.gray - nm) * s;
      }
      if (m.pad == 1u) { src = vec4<f32>(src.rgb, src.a * nm); }
    }
    if (m.isolated == 2u) {
      // Clipped (source-atop): blend as if the group so far were opaque, keep its alpha.
      if (acc.a > 0.0) { acc = vec4<f32>(over(vec4<f32>(acc.rgb, 1.0), src, m.opacity, m.mode).rgb, acc.a); }
      continue;
    }
    acc = over(acc, src, m.opacity, m.mode);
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

// Smudge preview (protocol §5), one dispatch per dab in stroke order, the same steps
// as the worker: mode 0 loads the brush buffer (Finger Painting colour, or the first
// dab's box), mode 1 runs a dab: pick up accum = accum * S + c * (1 - S) at every box
// pixel, then paste c + (accum - c) * coverage into the layer atlas.
export const SMUDGE = `
${PAGES}
${LEVELS_STRUCT}

struct Smudge {
  box: vec4<i32>,
  org: vec2<i32>,
  d: u32,
  mode: u32,
  centre: vec2<f32>,
  radius: f32,
  inner: f32,
  flow: f32,
  strength: f32,
  hasSel: u32,
  slot: u32,
  color: vec4<f32>,
  selRect: vec4<i32>,
  finger: u32,
}

@group(0) @binding(0) var src: texture_2d<f32>;
@group(0) @binding(1) var<storage, read_write> accum: array<vec4<f32>>;
@group(0) @binding(2) var dst: texture_storage_2d_array<rgba8unorm, write>;
@group(0) @binding(3) var<uniform> U: Smudge;
@group(0) @binding(4) var sel: texture_2d<f32>;
@group(0) @binding(5) var<storage, read> layerTable: array<u32>;
@group(0) @binding(6) var<uniform> Lv: Levels;

${LEVEL_LOOKUP}

fn selAt(q: vec2<i32>) -> f32 {
  if (U.hasSel == 0u) { return 1.0; }
  let o = q - U.selRect.xy;
  if (any(o < vec2<i32>(0)) || any(o >= U.selRect.zw)) { return 0.0; }
  return textureLoad(sel, o, 0).r;
}

fn dabAlpha(d: f32) -> f32 {
  if (d >= 1.0) { return 0.0; }
  if (d <= U.inner) { return 1.0; }
  let t = (d - U.inner) / (1.0 - U.inner);
  return 1.0 - t * t * (3.0 - 2.0 * t);
}

@compute @workgroup_size(8, 8)
fn main(@builtin(global_invocation_id) gid: vec3<u32>) {
  if (U.mode == 0u) {
    if (gid.x >= U.d || gid.y >= U.d) { return; }
    let idx = gid.y * U.d + gid.x;
    if (U.finger != 0u) {
      accum[idx] = vec4<f32>(U.color.rgb, 1.0);
      return;
    }
    let o = U.org + vec2<i32>(gid.xy) - U.box.xy;
    if (any(o < vec2<i32>(0)) || any(o >= U.box.zw)) {
      accum[idx] = vec4<f32>(0.0);
      return;
    }
    let c = textureLoad(src, o, 0);
    accum[idx] = vec4<f32>(c.rgb * c.a, c.a);
    return;
  }
  if (i32(gid.x) >= U.box.z || i32(gid.y) >= U.box.w) { return; }
  let p = U.box.xy + vec2<i32>(gid.xy);
  let u = p - U.org;
  let idx = u32(u.y) * U.d + u32(u.x);
  let c0 = textureLoad(src, vec2<i32>(gid.xy), 0);
  let c = vec4<f32>(c0.rgb * c0.a, c0.a);
  let a = accum[idx] * U.strength + c * (1.0 - U.strength);
  accum[idx] = a;
  let delta = vec2<f32>(p) + vec2<f32>(0.5) - U.centre;
  let cov = dabAlpha(sqrt(delta.x * delta.x + delta.y * delta.y) / U.radius) * U.flow * selAt(p);
  if (cov <= 0.0) { return; }
  let o = c + (a - c) * cov;
  var out = vec4<f32>(0.0);
  if (o.a > 0.0) { out = vec4<f32>(min(o.rgb / o.a, vec3<f32>(1.0)), o.a); }
  let e = layerTable[entryIndex(U.slot, 0u, p)];
  if (e == 0u || e == MISSING) { return; }
  textureStore(dst, cellXY(e - 1u, p), sheetOf(e - 1u), out);
}
`

export const BAKE = `
${BLEND}
${PAGES}
${LEVELS_STRUCT}

struct Bake {
  origin: vec2<u32>,
  size: vec2<u32>,
  canvas: vec2<u32>,
  tool: u32,
  opacity: f32,
  color: vec4<f32>,
  hasSel: u32,
  slot: u32,
  pad0: u32,
  pad1: u32,
  selRect: vec4<i32>,
}

@group(0) @binding(0) var source: texture_2d<f32>;
@group(0) @binding(1) var<storage, read> mask: array<f32>;
@group(0) @binding(2) var dst: texture_storage_2d_array<rgba8unorm, write>;
@group(0) @binding(3) var<uniform> B: Bake;
@group(0) @binding(4) var sel: texture_2d<f32>;
@group(0) @binding(5) var<storage, read> layerTable: array<u32>;
@group(0) @binding(6) var<storage, read> strokeTable: array<u32>;
@group(0) @binding(7) var<uniform> Lv: Levels;
@group(0) @binding(8) var cloneSrc: texture_2d<f32>;

${LEVEL_LOOKUP}

fn selAt(q: vec2<i32>) -> f32 {
  if (B.hasSel == 0u) { return 1.0; }
  let o = q - B.selRect.xy;
  if (any(o < vec2<i32>(0)) || any(o >= B.selRect.zw)) { return 0.0; }
  return textureLoad(sel, o, 0).r;
}

@compute @workgroup_size(8, 8)
fn main(@builtin(global_invocation_id) gid: vec3<u32>) {
  if (gid.x >= B.size.x || gid.y >= B.size.y) { return; }
  let p = vec2<i32>(B.origin + gid.xy);
  let page = layerTable[entryIndex(B.slot, 0u, p)];
  if (page == 0u || page == MISSING) { return; }
  let src = textureLoad(source, vec2<i32>(gid.xy), 0);
  let stroke = strokeTable[tileIndex(p, B.canvas.x)];
  var m = 0.0;
  if (stroke != 0u) { m = mask[strokeIndex(stroke - 1u, p)]; }
  let s = m * B.opacity * selAt(p);
  if (B.tool >= 9u) {
    // Blur / Sharpen: cloneSrc holds the stroke rect grown by 2 px (clipped to the
    // canvas); B.color is the rect's offset in it and its size.
    let off = vec2<i32>(B.color.xy);
    let size = vec2<i32>(B.color.zw);
    let c0 = vec2<i32>(gid.xy) + off;
    var taps = array<f32, 5>(0.0625, 0.25, 0.375, 0.25, 0.0625);
    var acc = vec4<f32>(0.0);
    for (var k = 0; k < 5; k++) {
      let y = clamp(c0.y + k - 2, 0, size.y - 1);
      var row = vec4<f32>(0.0);
      for (var i = 0; i < 5; i++) {
        let c = textureLoad(cloneSrc, vec2<i32>(clamp(c0.x + i - 2, 0, size.x - 1), y), 0);
        row += vec4<f32>(c.rgb * c.a, c.a) * taps[i];
      }
      acc += row * taps[k];
    }
    textureStore(dst, cellXY(page - 1u, p), sheetOf(page - 1u), focusStroke(src, s, B.tool, acc));
    return;
  }
  if (B.tool >= 5u) {
    textureStore(dst, cellXY(page - 1u, p), sheetOf(page - 1u), toneStroke(src, s, B.tool, u32(B.color.r)));
    return;
  }
  if (B.tool == 4u) {
    // Clone Stamp: cloneSrc holds the layer at the source offset, aligned with source.
    let f = textureLoad(cloneSrc, vec2<i32>(gid.xy), 0);
    textureStore(dst, cellXY(page - 1u, p), sheetOf(page - 1u), applyStroke(src, s * f.a, 1u, f.rgb));
    return;
  }
  textureStore(dst, cellXY(page - 1u, p), sheetOf(page - 1u), applyStroke(src, s, B.tool, B.color.rgb));
}
`

export const ADJUST = `
${ADJUST_FN}
${PAGES}
${LEVELS_STRUCT}

struct Params {
  origin: vec2<u32>,
  size: vec2<u32>,
  kind: u32,
  hasSel: u32,
  slot: u32,
  pad: u32,
  canvas: vec2<u32>,
  pad2: vec2<u32>,
  a: vec4<f32>,
  b: vec4<f32>,
  selRect: vec4<i32>,
}

@group(0) @binding(0) var source: texture_2d<f32>;
@group(0) @binding(1) var dst: texture_storage_2d_array<rgba8unorm, write>;
@group(0) @binding(2) var<uniform> P: Params;
@group(0) @binding(3) var sel: texture_2d<f32>;
@group(0) @binding(4) var<storage, read> layerTable: array<u32>;
@group(0) @binding(5) var<uniform> Lv: Levels;

${LEVEL_LOOKUP}

fn selAt(q: vec2<i32>) -> f32 {
  if (P.hasSel == 0u) { return 1.0; }
  let o = q - P.selRect.xy;
  if (any(o < vec2<i32>(0)) || any(o >= P.selRect.zw)) { return 0.0; }
  return textureLoad(sel, o, 0).r;
}

@compute @workgroup_size(8, 8)
fn main(@builtin(global_invocation_id) gid: vec3<u32>) {
  if (gid.x >= P.size.x || gid.y >= P.size.y) { return; }
  let p = vec2<i32>(P.origin + gid.xy);
  let page = layerTable[entryIndex(P.slot, 0u, p)];
  if (page == 0u || page == MISSING) { return; }
  let at = cellXY(page - 1u, p);
  let src = textureLoad(source, vec2<i32>(gid.xy), 0);
  let k = selAt(p);
  if (src.a <= 0.0 || k <= 0.0) {
    textureStore(dst, at, sheetOf(page - 1u), src);
    return;
  }
  let rgb = adjustRgb(src.rgb, P.kind, P.a, P.b);
  textureStore(dst, at, sheetOf(page - 1u), vec4<f32>(src.rgb + (rgb - src.rgb) * k, src.a));
}
`

export const MASK_BAKE = `
${PAGES}

struct Params {
  srcOrigin: vec2<i32>,
  canvasW: u32,
  hasSel: u32,
  opacity: f32,
  gray: f32,
  pad: vec2<u32>,
  selRect: vec4<i32>,
  cellOrigin: vec2<i32>,
  tileOrigin: vec2<i32>,
}

@group(0) @binding(0) var source: texture_2d<f32>;
@group(0) @binding(1) var<storage, read> mask: array<f32>;
@group(0) @binding(2) var<uniform> P: Params;
@group(0) @binding(3) var sel: texture_2d<f32>;
@group(0) @binding(4) var<storage, read> strokeTable: array<u32>;

@vertex
fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {
  var xy = array<vec2<f32>, 3>(vec2<f32>(-1.0, -1.0), vec2<f32>(3.0, -1.0), vec2<f32>(-1.0, 3.0));
  return vec4<f32>(xy[i], 0.0, 1.0);
}

fn selAt(q: vec2<i32>) -> f32 {
  if (P.hasSel == 0u) { return 1.0; }
  let o = q - P.selRect.xy;
  if (any(o < vec2<i32>(0)) || any(o >= P.selRect.zw)) { return 0.0; }
  return textureLoad(sel, o, 0).r;
}

@fragment
fn fs(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
  let p = P.tileOrigin + vec2<i32>(floor(position.xy)) - P.cellOrigin;
  let n = textureLoad(source, p - P.srcOrigin, 0).r;
  let stroke = strokeTable[tileIndex(p, P.canvasW)];
  var m = 0.0;
  if (stroke != 0u) { m = mask[strokeIndex(stroke - 1u, p)]; }
  let s = m * P.opacity * selAt(p);
  return vec4<f32>(n + (P.gray - n) * s, 0.0, 0.0, 1.0);
}
`

export const DOWNSAMPLE = `
${PAGES}
${LEVELS_STRUCT}

struct Down {
  origin: vec2<u32>,
  size: vec2<u32>,
  canvas: vec2<u32>,
  slot: u32,
  level: u32,
  mask: u32,
  fill: f32,
  pad: vec2<u32>,
}

@group(0) @binding(0) var base: texture_2d_array<f32>;
@group(0) @binding(1) var dst: texture_storage_2d_array<rgba8unorm, write>;
@group(0) @binding(2) var<storage, read> table: array<u32>;
@group(0) @binding(3) var<uniform> D: Down;
@group(0) @binding(4) var<uniform> Lv: Levels;

${LEVEL_LOOKUP}

@compute @workgroup_size(8, 8)
fn main(@builtin(global_invocation_id) gid: vec3<u32>) {
  if (gid.x >= D.size.x || gid.y >= D.size.y) { return; }
  let o = vec2<i32>(D.origin + gid.xy);
  let dstPage = table[entryIndex(D.slot, D.level, o)];
  if (dstPage == 0u || dstPage == MISSING) { return; }
  let n = i32(1u << D.level);
  let b = o * n;
  let src = table[entryIndex(D.slot, 0u, b)];
  if (src == MISSING) { return; }
  var v = vec4<f32>(D.fill, D.fill, D.fill, select(0.0, 1.0, D.mask != 0u));
  if (src != 0u) {
    let canvas = vec2<i32>(D.canvas);
    var rgb = vec3<f32>(0.0);
    var a = 0.0;
    var count = 0.0;
    for (var dy = 0; dy < n; dy++) {
      for (var dx = 0; dx < n; dx++) {
        let q = b + vec2<i32>(dx, dy);
        if (any(q >= canvas)) { continue; }
        let t = textureLoad(base, cellXY(src - 1u, q), sheetOf(src - 1u), 0);
        if (D.mask != 0u) {
          a += t.r;
        } else {
          rgb += t.rgb * t.a;
          a += t.a;
        }
        count += 1.0;
      }
    }
    if (D.mask != 0u) {
      let m = a / max(count, 1.0);
      v = vec4<f32>(m, m, m, 1.0);
    } else if (a > 0.0) {
      v = vec4<f32>(rgb / a, a / max(count, 1.0));
    } else {
      v = vec4<f32>(0.0);
    }
  }
  textureStore(dst, cellXY(dstPage - 1u, o), sheetOf(dstPage - 1u), v);
}
`

export function filterShader(format: 'rgba32float' | 'rgba16float'): string {
  return `
${PAGES}
${LEVELS_STRUCT}

${FILTER_PARAMS.wgsl}
${FILTER_PASS.wgsl}
@group(0) @binding(0) var layers: texture_2d_array<f32>;
@group(0) @binding(1) var layerLevels: texture_2d_array<f32>;
@group(0) @binding(2) var<storage, read> layerTable: array<u32>;
@group(0) @binding(3) var<uniform> Lv: Levels;
@group(0) @binding(4) var<uniform> F: Filt;
@group(0) @binding(5) var<storage, read> weights: array<f32>;
@group(0) @binding(6) var tmpIn: texture_2d<f32>;
@group(0) @binding(7) var tmpOut: texture_storage_2d<${format}, write>;
@group(0) @binding(8) var outTex: texture_storage_2d<rgba8unorm, write>;
@group(0) @binding(9) var<uniform> Q: Pass;

${LEVEL_LOOKUP}
${LAYER_AT}

fn tapAt(p: vec2<i32>, t: i32) -> vec4<f32> {
  let size = F.src.zw;
  var q = p;
  if (Q.axis == 0u) { q.x = clamp(p.x + t, 0, size.x - 1); } else { q.y = clamp(p.y + t, 0, size.y - 1); }
  return textureLoad(tmpIn, q, 0);
}

@compute @workgroup_size(8, 8)
fn load(@builtin(global_invocation_id) gid: vec3<u32>) {
  let p = vec2<i32>(gid.xy);
  if (any(p >= F.src.zw)) { return; }
  let v = layerAt(F.slot, F.level, F.src.xy + p);
  textureStore(tmpOut, p, vec4<f32>(v.rgb * v.a, v.a));
}

@compute @workgroup_size(8, 8)
fn convolve(@builtin(global_invocation_id) gid: vec3<u32>) {
  let p = vec2<i32>(gid.xy);
  if (any(p >= F.src.zw)) { return; }
  var acc = vec4<f32>(0.0);
  for (var t = -F.taps; t <= F.taps; t++) {
    acc += weights[t + F.taps] * tapAt(p, t);
  }
  textureStore(tmpOut, p, acc);
}

@compute @workgroup_size(8, 8)
fn box(@builtin(global_invocation_id) gid: vec3<u32>) {
  let p = vec2<i32>(gid.xy);
  if (any(p >= F.src.zw)) { return; }
  var acc = vec4<f32>(0.0);
  for (var t = -Q.left; t <= Q.right; t++) {
    acc += tapAt(p, t);
  }
  textureStore(tmpOut, p, acc / f32(Q.left + Q.right + 1));
}

// Minimum / Maximum (kinds 7 / 8): the running extreme along one axis. The first pass
// reads the loaded premultiplied layer and works on straight colour, with transparent
// samples neutral (2 for min, -1 for max); the second reads that.
@compute @workgroup_size(8, 8)
fn extreme(@builtin(global_invocation_id) gid: vec3<u32>) {
  let p = vec2<i32>(gid.xy);
  if (any(p >= F.src.zw)) { return; }
  let maximum = F.kind == 8u;
  let neutral = select(2.0, -1.0, maximum);
  var e = vec4<f32>(neutral);
  for (var t = -Q.left; t <= Q.right; t++) {
    var v = tapAt(p, t);
    if (Q.axis == 0u) {
      var rgb = vec3<f32>(neutral);
      if (v.a > 0.0) { rgb = min(v.rgb / v.a, vec3<f32>(1.0)); }
      v = vec4<f32>(rgb, v.a);
    }
    e = select(min(e, v), max(e, v), maximum);
  }
  textureStore(tmpOut, p, e);
}

fn blurTexel(q: vec2<i32>) -> vec4<f32> {
  return textureLoad(tmpIn, clamp(q, vec2<i32>(0), F.src.zw - vec2<i32>(1)), 0);
}

fn blurredAt(p: vec2<i32>) -> vec4<f32> {
  if (F.scale == 1.0) { return blurTexel(p - F.src.xy); }
  let c = (vec2<f32>(p) + vec2<f32>(0.5)) / F.scale - vec2<f32>(0.5) - vec2<f32>(F.src.xy);
  let f = floor(c);
  let w = c - f;
  let q = vec2<i32>(f);
  let a = mix(blurTexel(q), blurTexel(q + vec2<i32>(1, 0)), w.x);
  let b = mix(blurTexel(q + vec2<i32>(0, 1)), blurTexel(q + vec2<i32>(1, 1)), w.x);
  return mix(a, b, w.y);
}

fn quantize(v: vec3<f32>) -> vec3<f32> {
  return floor(clamp(v, vec3<f32>(0.0), vec3<f32>(1.0)) * 255.0 + vec3<f32>(0.5));
}

// clouds_value in the worker (filter.cpp): the fBm stretched to both colours.
fn cloudsValue(seed: u32, q: vec2<i32>) -> f32 {
  return clamp((fbmValue(seed, vec2<f32>(q) + vec2<f32>(0.5)) - 0.5) * 2.0 + 0.5, 0.0, 1.0);
}

// fbm_value in the worker: 8 octaves of smoothstep value noise, normalised.
fn fbmValue(seed: u32, pt: vec2<f32>) -> f32 {
  var total = 0.0;
  var amp = 1.0;
  var norm = 0.0;
  var cell = 256.0;
  for (var o = 0u; o < 8u; o++) {
    let f = pt / cell;
    let f0 = floor(f);
    var u = f - f0;
    u = u * u * (vec2<f32>(3.0) - 2.0 * u);
    let ix = u32(i32(f0.x));
    let iy = u32(i32(f0.y));
    let k = pcgHash(seed * 8u + o);
    let a00 = f32(pcgHash(ix + pcgHash(iy + k)) >> 8u) / 16777216.0;
    let a10 = f32(pcgHash(ix + 1u + pcgHash(iy + k)) >> 8u) / 16777216.0;
    let a01 = f32(pcgHash(ix + pcgHash(iy + 1u + k)) >> 8u) / 16777216.0;
    let a11 = f32(pcgHash(ix + 1u + pcgHash(iy + 1u + k)) >> 8u) / 16777216.0;
    let top = a00 + (a10 - a00) * u.x;
    let bottom = a01 + (a11 - a01) * u.x;
    total = total + (top + (bottom - top) * u.y) * amp;
    norm = norm + amp;
    amp = amp * 0.5;
    cell = cell * 0.5;
  }
  return total / norm;
}

fn premul(c: vec4<f32>) -> vec4<f32> {
  return vec4<f32>(c.rgb * c.a, c.a);
}

// Distort (kinds 9-13): the worker's distort_source; weights = [box x, y, w, h,
// value, mode / wavelength, canvas w, h].
fn distortSource(pt: vec2<f32>) -> vec2<f32> {
  let pi = 3.14159265358979323846;
  let hw = weights[2] * 0.5;
  let hh = weights[3] * 0.5;
  let c = vec2<f32>(weights[0] + hw, weights[1] + hh);
  let u = (pt.x - c.x) / hw;
  let v = (pt.y - c.y) / hh;
  let d = sqrt(u * u + v * v);
  if (F.kind == 9u) {
    if (d >= 1.0) { return pt; }
    let t = weights[4] * pi / 180.0 * (1.0 - d) * (1.0 - d);
    return c + vec2<f32>((u * cos(t) - v * sin(t)) * hw, (u * sin(t) + v * cos(t)) * hh);
  }
  if (F.kind == 10u) {
    if (d >= 1.0 || d <= 0.0) { return pt; }
    let f = pow(sin(pi * 0.5 * d), -weights[4]);
    return c + vec2<f32>(u * f * hw, v * f * hh);
  }
  if (F.kind == 11u) {
    if (d >= 1.0 || d <= 0.0) { return pt; }
    let a = weights[4];
    let e = select(1.0 / (1.0 - a), 1.0 + a, a >= 0.0);
    let f = pow(d, e) / d;
    return c + vec2<f32>(u * f * hw, v * f * hh);
  }
  if (F.kind == 12u) {
    if (weights[5] == 0.0) {
      var t = atan2(u, -v) / (2.0 * pi);
      if (t < 0.0) { t = t + 1.0; }
      return vec2<f32>(weights[0] + t * weights[2], weights[1] + d * weights[3]);
    }
    let t = (pt.x - weights[0]) / weights[2];
    let r = (pt.y - weights[1]) / weights[3];
    let a = t * 2.0 * pi;
    return vec2<f32>(c.x + r * sin(a) * hw, c.y - r * cos(a) * hh);
  }
  if (F.kind == 18u) {
    // Wave: weights[4] amplitude, [5] wavelength, [8] type (sine, triangle, square).
    let wl = max(1.0, weights[5]);
    let t = vec2<f32>(pt.y, pt.x) / wl;
    var w = sin(2.0 * pi * t);
    if (weights[8] == 1.0) { w = vec2<f32>(1.0) - 4.0 * abs(fract(t + vec2<f32>(0.25)) - vec2<f32>(0.5)); }
    if (weights[8] == 2.0) { w = select(vec2<f32>(-1.0), vec2<f32>(1.0), w >= vec2<f32>(0.0)); }
    return pt + weights[4] * w;
  }
  if (F.kind == 19u) {
    // ZigZag: weights[4] amount, [5] ridges, [8] style (around, out, pond).
    if (d >= 1.0 || d <= 0.0) { return pt; }
    let w = sin(2.0 * pi * weights[5] * d) * (1.0 - d);
    var su = u;
    var sv = v;
    if (weights[8] != 0.0) {
      let f = (d + weights[4] * 0.1 * w) / d;
      su = su * f;
      sv = sv * f;
    }
    if (weights[8] != 1.0) {
      let t = weights[4] * pi * 0.25 * w;
      let ru = su * cos(t) - sv * sin(t);
      let rv = su * sin(t) + sv * cos(t);
      su = ru;
      sv = rv;
    }
    return c + vec2<f32>(su * hw, sv * hh);
  }
  let lambda = max(1.0, weights[5]);
  let amp = weights[4] * lambda * 0.25;
  return vec2<f32>(pt.x + amp * sin(2.0 * pi * pt.y / lambda), pt.y + amp * sin(2.0 * pi * pt.x / lambda));
}

// The loaded (premultiplied) layer at q (clamped) as straight 8-bit levels.
fn straight8(q: vec2<i32>) -> vec3<f32> {
  let v = blurTexel(q);
  if (v.a <= 0.0) { return vec3<f32>(0.0); }
  return quantize(v.rgb / v.a);
}

fn pcgHash(v: u32) -> u32 {
  let state = v * 747796405u + 2891336453u;
  let word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
  return (word >> 22u) ^ word;
}

fn unitHash(x: i32, y: i32, c: u32, k: u32) -> f32 {
  let h = pcgHash(u32(x) + pcgHash(u32(y) + pcgHash(F.seed * 16u + c * 4u + k)));
  return f32(h >> 8u) / 16777216.0;
}

// Add Noise (protocol §5.11): the worker's noise_offset, in 8-bit levels.
fn noiseOffset(x: i32, y: i32, c: u32) -> f32 {
  if ((F.flags & 1u) == 0u) { return (2.0 * unitHash(x, y, c, 0u) - 1.0) * F.amount * 128.0; }
  let s = unitHash(x, y, c, 0u) + unitHash(x, y, c, 1u) + unitHash(x, y, c, 2u) + unitHash(x, y, c, 3u);
  return (s - 2.0) * 1.7320508 * F.amount * 64.0;
}

@compute @workgroup_size(8, 8)
fn finish(@builtin(global_invocation_id) gid: vec3<u32>) {
  if (i32(gid.x) >= F.dst.z || i32(gid.y) >= F.dst.w) { return; }
  let p = F.dst.xy + vec2<i32>(gid.xy);
  // Motion Blur: the loaded (premultiplied) layer averaged over the offsets in weights.
  var motion = vec4<f32>(0.0);
  if (F.kind == 3u) {
    let n = arrayLength(&weights) / 2u;
    for (var i = 0u; i < n; i++) {
      motion += blurTexel(p - F.src.xy + vec2<i32>(i32(weights[2u * i]), i32(weights[2u * i + 1u])));
    }
    motion = motion * (1.0 / f32(n));
  }
  if (F.kind == 2u) {
    let orig = layerAt(F.slot, F.outLevel, p);
    if (orig.a <= 0.0) { textureStore(outTex, vec2<i32>(gid.xy), vec4<f32>(0.0)); return; }
    let o = quantize(orig.rgb);
    let d = p * i32(1u << F.outLevel);
    var noisy = vec3<f32>(0.0);
    for (var c = 0u; c < 3u; c++) {
      let n = noiseOffset(d.x, d.y, select(c, 0u, (F.flags & 2u) != 0u));
      noisy[c] = clamp(floor(o[c] + n + 0.5), 0.0, 255.0);
    }
    textureStore(outTex, vec2<i32>(gid.xy), vec4<f32>(noisy / 255.0, orig.a));
    return;
  }
  if (F.kind == 33u) {
    // Custom: per colour channel floor(sum(k v) / scale + offset + 0.5) over the 5x5
    // straight bytes (the worker's apply_custom); alpha unchanged.
    let n = f32(1u << F.outLevel);
    let lim = vec2<i32>(ceil(vec2<f32>(weights[27], weights[28]) / n)) - vec2<i32>(1);
    var sum = vec3<f32>(0.0);
    for (var j = -2; j <= 2; j++) {
      for (var i = -2; i <= 2; i++) {
        let k = weights[(j + 2) * 5 + i + 2];
        if (k == 0.0) { continue; }
        sum = sum + k * round(layerAt(F.slot, F.outLevel, clamp(p + vec2<i32>(i, j), vec2<i32>(0), lim)).rgb * 255.0);
      }
    }
    let o = layerAt(F.slot, F.outLevel, p);
    let v = clamp(floor(sum / weights[25] + vec3<f32>(weights[26]) + vec3<f32>(0.5)), vec3<f32>(0.0), vec3<f32>(255.0));
    let a = round(o.a * 255.0) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(vec4<f32>(v / 255.0, a), vec4<f32>(0.0), a == 0.0));
    return;
  }
  if (F.kind == 32u) {
    // Tiles: the worker's apply_tiles for the block's centre pixel (exact at level 0).
    let n = i32(1u << F.outLevel);
    let size = i32(weights[0]);
    let reach = weights[1];
    let canvasSize = vec2<i32>(i32(weights[5]), i32(weights[6]));
    let d = p * n + vec2<i32>(n / 2);
    let t = d / size;
    var hit = false;
    var src = vec2<i32>(0);
    for (var j = t.y - 1; j <= t.y + 1; j++) {
      for (var i = t.x - 1; i <= t.x + 1; i++) {
        if (i < 0 || j < 0) { continue; }
        let h = pcgHash(u32(i) + pcgHash(u32(j) + 0x7f4a7c15u));
        let u = vec2<f32>(f32(h >> 8u), f32(pcgHash(h) >> 8u)) / 16777216.0;
        let v = (u * 2.0 - vec2<f32>(1.0)) * reach;
        let off = vec2<i32>(sign(v) * floor(abs(v) + vec2<f32>(0.5)));
        let l = d - (vec2<i32>(i, j) * size + off);
        if (all(l >= vec2<i32>(0)) && all(l < vec2<i32>(size))) {
          let q = vec2<i32>(i, j) * size + l;
          if (all(q < canvasSize)) { hit = true; src = q; }
        }
      }
    }
    var o = vec4<f32>(vec3<f32>(weights[2], weights[3], weights[4]) / 255.0, 1.0);
    if (hit) { o = layerAt(F.slot, F.outLevel, src / n); }
    textureStore(outTex, vec2<i32>(gid.xy), select(o, vec4<f32>(0.0), o.a == 0.0));
    return;
  }
  if (F.kind == 31u) {
    // Trace Contour: per channel 0 where the level is crossed against the right or
    // lower neighbour (weights[1]: 0 lower side, 1 upper side), else 255.
    let n = f32(1u << F.outLevel);
    let lim = vec2<i32>(ceil(vec2<f32>(weights[2], weights[3]) / n)) - vec2<i32>(1);
    let o = round(layerAt(F.slot, F.outLevel, p) * 255.0);
    let r = round(layerAt(F.slot, F.outLevel, clamp(p + vec2<i32>(1, 0), vec2<i32>(0), lim)) * 255.0);
    let b = round(layerAt(F.slot, F.outLevel, clamp(p + vec2<i32>(0, 1), vec2<i32>(0), lim)) * 255.0);
    let lv = vec3<f32>(weights[0]);
    let above = o.rgb >= lv;
    var edge = (!above) & ((r.rgb >= lv) | (b.rgb >= lv));
    if (weights[1] != 0.0) { edge = above & ((r.rgb < lv) | (b.rgb < lv)); }
    let a = o.a / 255.0;
    let rgb = select(vec3<f32>(1.0), vec3<f32>(0.0), edge);
    textureStore(outTex, vec2<i32>(gid.xy), select(vec4<f32>(rgb, a), vec4<f32>(0.0), a == 0.0));
    return;
  }
  if (F.kind == 29u) {
    // Offset: the pixel (dx, dy) behind, in document pixels; outside the canvas
    // transparent, the nearest edge pixel, or wrapped (the worker's apply_offset).
    let n = i32(1u << F.outLevel);
    let size = vec2<i32>(i32(weights[3]), i32(weights[4]));
    var s = p * n + vec2<i32>(n / 2) - vec2<i32>(i32(weights[0]), i32(weights[1]));
    let inside = all(s >= vec2<i32>(0)) && all(s < size);
    var o = vec4<f32>(0.0);
    if (inside || weights[2] != 0.0) {
      if (weights[2] == 1.0) { s = clamp(s, vec2<i32>(0), size - vec2<i32>(1)); }
      if (weights[2] == 2.0) { s = ((s % size) + size) % size; }
      o = layerAt(F.slot, F.outLevel, s / n);
    }
    textureStore(outTex, vec2<i32>(gid.xy), select(o, vec4<f32>(0.0), o.a == 0.0));
    return;
  }
  if (F.kind == 27u || F.kind == 28u) {
    // Diffuse / Wind: the worker's apply_diffuse_wind (exact at level 0).
    let n = f32(1u << F.outLevel);
    let lim = vec2<i32>(ceil(vec2<f32>(weights[select(0, 2, F.kind == 28u)], weights[select(1, 3, F.kind == 28u)]) / n)) - vec2<i32>(1);
    var o = vec4<f32>(0.0);
    if (F.kind == 27u) {
      let h = pcgHash(u32(p.x) + pcgHash(u32(p.y) + 0x2545f491u));
      let off = vec2<i32>(i32(h % 3u) - 1, i32((h / 3u) % 3u) - 1);
      o = round(layerAt(F.slot, F.outLevel, clamp(p + off, vec2<i32>(0), lim)) * 255.0);
    } else {
      let dir = i32(weights[1]);
      let u = f32(pcgHash(u32(p.y) + 0x51ed270bu) >> 8u) / 16777216.0;
      let len = i32(round(weights[0] * (0.5 + u * 0.5)));
      o = round(layerAt(F.slot, F.outLevel, p) * 255.0);
      for (var k = 1; k <= len; k++) {
        let s = round(layerAt(F.slot, F.outLevel, clamp(p - vec2<i32>(dir * k, 0), vec2<i32>(0), lim)) * 255.0);
        o = max(o, s - vec4<f32>(f32(k) * 255.0 / f32(len + 1)));
      }
      o = floor(o + vec4<f32>(0.5));
    }
    let m = o / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(m, vec4<f32>(0.0), m.a == 0.0));
    return;
  }
  if (F.kind == 26u || F.kind == 30u) {
    // Median: per channel the middle of the (2r+1)^2 window on level F.level, found by
    // a binary search over the 8-bit value (count of samples at or below it).
    let r = i32(weights[0]);
    let s = f32(1u << F.level);
    let lim = vec2<i32>(ceil(vec2<f32>(weights[1], weights[2]) / s)) - vec2<i32>(1);
    let nOut = i32(1u << F.outLevel);
    let c = vec2<i32>(floor(vec2<f32>(p * nOut + vec2<i32>(nOut / 2)) / s));
    let want = ((2 * r + 1) * (2 * r + 1) - 1) / 2 + 1;
    var lo = vec4<i32>(0);
    var hi = vec4<i32>(255);
    for (var step = 0; step < 8; step++) {
      let mid = (lo + hi) / 2;
      var count = vec4<i32>(0);
      for (var j = -r; j <= r; j++) {
        for (var i = -r; i <= r; i++) {
          let v = vec4<i32>(round(layerAt(F.slot, F.level, clamp(c + vec2<i32>(i, j), vec2<i32>(0), lim)) * 255.0));
          count = count + select(vec4<i32>(0), vec4<i32>(1), v <= mid);
        }
      }
      let enough = count >= vec4<i32>(want);
      hi = select(hi, mid, enough);
      lo = select(mid + vec4<i32>(1), lo, enough);
    }
    var med = lo;
    if (F.kind == 30u) {
      // Dust & Scratches: keep the pixel where the median is within the threshold.
      let own = vec4<i32>(round(layerAt(F.slot, F.level, clamp(c, vec2<i32>(0), lim)) * 255.0));
      med = select(lo, own, abs(lo - own) <= vec4<i32>(i32(weights[3])));
    }
    let m = vec4<f32>(med) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(m, vec4<f32>(0.0), m.a == 0.0));
    return;
  }
  if ((F.kind >= 22u && F.kind <= 25u) || F.kind == 35u) {
    // Blur / Blur More (binomial 3x3 / 5x5) and Sharpen / Sharpen More (p + a (p - 3x3
    // blur)) on premultiplied pixels, edges repeated: the worker's apply_small_kernel.
    let n = f32(1u << F.outLevel);
    let lim = vec2<i32>(ceil(vec2<f32>(weights[0], weights[1]) / n)) - vec2<i32>(1);
    let more = F.kind == 23u;
    let reach = select(1, 2, more);
    var k3 = array<f32, 3>(1.0, 2.0, 1.0);
    var k5 = array<f32, 5>(1.0, 4.0, 6.0, 4.0, 1.0);
    var acc = vec4<f32>(0.0);
    for (var j = -reach; j <= reach; j++) {
      for (var i = -reach; i <= reach; i++) {
        var w = k3[i + 1] * k3[j + 1] / 16.0;
        if (more) { w = k5[i + 2] * k5[j + 2] / 256.0; }
        acc = acc + w * premul(layerAt(F.slot, F.outLevel, clamp(p + vec2<i32>(i, j), vec2<i32>(0), lim)));
      }
    }
    if (F.kind == 35u) {
      // Despeckle: keep the pixel where the luma Sobel magnitude / 4 is 16 or more.
      var gx = 0.0;
      var gy = 0.0;
      for (var j = -1; j <= 1; j++) {
        for (var i = -1; i <= 1; i++) {
          let c = round(layerAt(F.slot, F.outLevel, clamp(p + vec2<i32>(i, j), vec2<i32>(0), lim)).rgb * 255.0);
          let l = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
          let w = select(1.0, 2.0, i == 0 || j == 0);
          gx = gx + f32(i) * select(w, 0.0, i == 0) * l;
          gy = gy + f32(j) * select(w, 0.0, j == 0) * l;
        }
      }
      if (sqrt(gx * gx + gy * gy) * 0.25 >= 16.0) { acc = premul(layerAt(F.slot, F.outLevel, p)); }
    } else if (F.kind >= 24u) {
      let a = select(1.0, 3.0, F.kind == 25u);
      let o = premul(layerAt(F.slot, F.outLevel, p));
      acc = o + a * (o - acc);
      acc.a = clamp(acc.a, 0.0, 1.0);
      acc = vec4<f32>(clamp(acc.rgb, vec3<f32>(0.0), vec3<f32>(acc.a)), acc.a);
    }
    var rgb4 = vec3<f32>(0.0);
    if (acc.a > 0.0) { rgb4 = min(acc.rgb / acc.a, vec3<f32>(1.0)); }
    let a4 = floor(clamp(acc.a, 0.0, 1.0) * 255.0 + 0.5) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(vec4<f32>(quantize(rgb4) / 255.0, a4), vec4<f32>(0.0), a4 == 0.0));
    return;
  }
  if (F.kind == 20u || F.kind == 21u) {
    // Crystallize / Pointillize: the worker's crystal_seed for the block's centre pixel;
    // the colour at the seed (Pointillize: background beyond 0.45 cell, dots over it).
    let n = i32(1u << F.outLevel);
    let cell = weights[0];
    let d = p * n + vec2<i32>(n / 2);
    let pt = vec2<f32>(d) + vec2<f32>(0.5);
    let g = vec2<i32>(floor(pt / cell));
    var best = 1e30;
    var seed = pt;
    for (var j = g.y - 1; j <= g.y + 1; j++) {
      for (var i = g.x - 1; i <= g.x + 1; i++) {
        let h = pcgHash(u32(i) + pcgHash(u32(j) + 0x9e3779b9u));
        let jit = vec2<f32>(f32(h >> 8u), f32(pcgHash(h) >> 8u)) / 16777216.0;
        let q = (vec2<f32>(f32(i), f32(j)) + jit) * cell;
        let dd = dot(q - pt, q - pt);
        if (dd < best) { best = dd; seed = q; }
      }
    }
    let bg = vec3<f32>(weights[1], weights[2], weights[3]) / 255.0;
    let r = 0.45 * cell;
    var o = vec4<f32>(bg, 1.0);
    if (F.kind == 20u || best <= r * r) {
      let lim = vec2<i32>(i32(weights[4]) - 1, i32(weights[5]) - 1);
      let q = clamp(vec2<i32>(floor(seed)), vec2<i32>(0), lim) / n;
      o = layerAt(F.slot, F.outLevel, q);
      if (F.kind == 21u && o.a < 1.0) { o = vec4<f32>(o.rgb * o.a + bg * (1.0 - o.a), 1.0); }
    }
    let a = floor(clamp(o.a, 0.0, 1.0) * 255.0 + 0.5) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(vec4<f32>(quantize(o.rgb) / 255.0, a), vec4<f32>(0.0), a == 0.0));
    return;
  }
  if (F.kind == 16u) {
    // Mosaic: the premultiplied mean of the cell (from the canvas origin) holding this
    // block's centre, over the level-F.level texels whose centres fall inside it.
    let n = i32(1u << F.outLevel);
    let cell = i32(weights[0]);
    let d = p * n + vec2<i32>(n / 2);
    let c0 = (d / cell) * cell;
    let s = f32(1u << F.level);
    let lim = vec2<i32>(ceil(vec2<f32>(weights[1], weights[2]) / s)) - vec2<i32>(1);
    let q0 = max(vec2<i32>(ceil(vec2<f32>(c0) / s - vec2<f32>(0.5))), vec2<i32>(0));
    let q1 = min(vec2<i32>(ceil(vec2<f32>(c0 + vec2<i32>(cell)) / s - vec2<f32>(0.5))) - vec2<i32>(1), lim);
    var acc = vec4<f32>(0.0);
    var count = 0.0;
    for (var y = q0.y; y <= q1.y; y++) {
      for (var x = q0.x; x <= q1.x; x++) {
        acc = acc + premul(layerAt(F.slot, F.level, vec2<i32>(x, y)));
        count = count + 1.0;
      }
    }
    var rgb3 = vec3<f32>(0.0);
    if (acc.a > 0.0) { rgb3 = min(acc.rgb / acc.a, vec3<f32>(1.0)); }
    let a3 = floor(clamp(acc.a / max(count, 1.0), 0.0, 1.0) * 255.0 + 0.5) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(vec4<f32>(quantize(rgb3) / 255.0, a3), vec4<f32>(0.0), a3 == 0.0));
    return;
  }
  if (F.kind == 36u) {
    // HSB/HSL: hue, saturation and brightness / lightness of the bytes into R, G, B.
    let s = layerAt(F.slot, F.outLevel, p);
    let c = round(s.rgb * 255.0);
    let mx = max(c.r, max(c.g, c.b));
    let mn = min(c.r, min(c.g, c.b));
    let d = mx - mn;
    var h = 0.0;
    if (d > 0.0) {
      if (mx == c.r) { h = (c.g - c.b) / d; } else if (mx == c.g) { h = (c.b - c.r) / d + 2.0; } else { h = (c.r - c.g) / d + 4.0; }
      if (h < 0.0) { h = h + 6.0; }
    }
    var sat = 0.0;
    var v = mx;
    if (weights[0] != 0.0) {
      v = (mx + mn) * 0.5;
      let denom = 255.0 - abs(mx + mn - 255.0);
      if (denom > 0.0) { sat = d / denom * 255.0; }
    } else if (mx > 0.0) {
      sat = d / mx * 255.0;
    }
    let o = floor(vec3<f32>(h / 6.0 * 255.0, sat, v) + vec3<f32>(0.5)) / 255.0;
    let a = round(s.a * 255.0) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(vec4<f32>(o, a), vec4<f32>(0.0), a == 0.0));
    return;
  }
  if (F.kind == 17u) {
    // Solarize: channels above 127 invert.
    let s = layerAt(F.slot, F.outLevel, p);
    let v = round(s.rgb * 255.0);
    let o = select(v, vec3<f32>(255.0) - v, v > vec3<f32>(127.0));
    let a = floor(clamp(s.a, 0.0, 1.0) * 255.0 + 0.5) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(vec4<f32>(o / 255.0, a), vec4<f32>(0.0), a == 0.0));
    return;
  }
  if (F.kind == 14u || F.kind == 15u || F.kind == 34u) {
    // Clouds / Difference Clouds / Fibers: the worker's clouds_value / fibers_value at
    // the block's centre pixel.
    let n = i32(1u << F.outLevel);
    let d = p * n + vec2<i32>(n / 2);
    var t = cloudsValue(bitcast<u32>(weights[0]), d);
    if (F.kind == 34u) {
      let fp = vec2<f32>((f32(d.x) + 0.5) * 8.0, (f32(d.y) + 0.5) * 2.0 / weights[8]);
      t = clamp((fbmValue(bitcast<u32>(weights[0]), fp) - 0.5) * weights[7] / 6.0 + 0.5, 0.0, 1.0);
    }
    let fg = vec3<f32>(weights[1], weights[2], weights[3]);
    let bg = vec3<f32>(weights[4], weights[5], weights[6]);
    var v = floor(bg + (fg - bg) * t + vec3<f32>(0.5));
    var a = 1.0;
    if (F.kind == 15u) {
      let s = layerAt(F.slot, F.outLevel, p);
      v = abs(round(s.rgb * 255.0) - v);
      a = floor(clamp(s.a, 0.0, 1.0) * 255.0 + 0.5) / 255.0;
    }
    textureStore(outTex, vec2<i32>(gid.xy), select(vec4<f32>(v / 255.0, a), vec4<f32>(0.0), a == 0.0));
    return;
  }
  if ((F.kind >= 9u && F.kind <= 13u) || F.kind == 18u || F.kind == 19u) {
    // Distort: the worker's inverse map in document pixels, bilinear on the layer.
    let n = f32(1u << F.outLevel);
    let d = (vec2<f32>(p) + vec2<f32>(0.5)) * n;
    let s = distortSource(d) / n - vec2<f32>(0.5);
    let lim = vec2<i32>(ceil(vec2<f32>(weights[6], weights[7]) / n)) - vec2<i32>(1);
    let f = floor(s);
    let w = s - f;
    let q = vec2<i32>(f);
    let a00 = premul(layerAt(F.slot, F.outLevel, clamp(q, vec2<i32>(0), lim)));
    let a10 = premul(layerAt(F.slot, F.outLevel, clamp(q + vec2<i32>(1, 0), vec2<i32>(0), lim)));
    let a01 = premul(layerAt(F.slot, F.outLevel, clamp(q + vec2<i32>(0, 1), vec2<i32>(0), lim)));
    let a11 = premul(layerAt(F.slot, F.outLevel, clamp(q + vec2<i32>(1, 1), vec2<i32>(0), lim)));
    let top = a00 + (a10 - a00) * w.x;
    let bottom = a01 + (a11 - a01) * w.x;
    let acc2 = top + (bottom - top) * w.y;
    var rgb2 = vec3<f32>(0.0);
    if (acc2.a > 0.0) { rgb2 = min(acc2.rgb / acc2.a, vec3<f32>(1.0)); }
    let a2 = floor(clamp(acc2.a, 0.0, 1.0) * 255.0 + 0.5) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(vec4<f32>(quantize(rgb2) / 255.0, a2), vec4<f32>(0.0), a2 == 0.0));
    return;
  }
  if (F.kind == 7u || F.kind == 8u) {
    let e = blurTexel(p - F.src.xy);
    let rgb = select(e.rgb, vec3<f32>(0.0), (e.rgb < vec3<f32>(0.0)) | (e.rgb > vec3<f32>(1.0)));
    let a = floor(clamp(e.a, 0.0, 1.0) * 255.0 + 0.5) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(vec4<f32>(quantize(rgb) / 255.0, a), vec4<f32>(0.0), a == 0.0));
    return;
  }
  if (F.kind == 5u || F.kind == 6u) {
    // Emboss / Find Edges: the worker's formulas on straight 8-bit colour, alpha kept.
    let orig = layerAt(F.slot, F.outLevel, p);
    if (orig.a <= 0.0) { textureStore(outTex, vec2<i32>(gid.xy), vec4<f32>(0.0)); return; }
    let q = p - F.src.xy;
    var outRgb = vec3<f32>(0.0);
    if (F.kind == 5u) {
      let o = vec2<i32>(i32(weights[0]), i32(weights[1]));
      let lum = vec3<f32>(0.299, 0.587, 0.114);
      let d = dot(straight8(q - o), lum) - dot(straight8(q + o), lum);
      outRgb = vec3<f32>(clamp(floor(128.0 + F.amount * d + 0.5), 0.0, 255.0));
    } else {
      let tl = straight8(q + vec2<i32>(-1, -1));
      let t = straight8(q + vec2<i32>(0, -1));
      let tr = straight8(q + vec2<i32>(1, -1));
      let l = straight8(q + vec2<i32>(-1, 0));
      let r = straight8(q + vec2<i32>(1, 0));
      let bl = straight8(q + vec2<i32>(-1, 1));
      let b = straight8(q + vec2<i32>(0, 1));
      let br = straight8(q + vec2<i32>(1, 1));
      let gx = (tr + 2.0 * r + br) - (tl + 2.0 * l + bl);
      let gy = (bl + 2.0 * b + br) - (tl + 2.0 * t + tr);
      let g = sqrt(gx * gx + gy * gy) * 0.25;
      outRgb = clamp(floor(vec3<f32>(255.0) - g + vec3<f32>(0.5)), vec3<f32>(0.0), vec3<f32>(255.0));
    }
    textureStore(outTex, vec2<i32>(gid.xy), vec4<f32>(outRgb / 255.0, orig.a));
    return;
  }
  var acc = blurredAt(p);
  if (F.kind == 3u) { acc = motion; }
  var rgb = vec3<f32>(0.0);
  if (acc.a > 0.0) { rgb = min(acc.rgb / acc.a, vec3<f32>(1.0)); }
  var outv = vec4<f32>(quantize(rgb), floor(clamp(acc.a, 0.0, 1.0) * 255.0 + 0.5)) / 255.0;
  if (F.kind == 4u) {
    // High Pass: mid grey plus the detail the blur removed.
    let orig = layerAt(F.slot, F.outLevel, p);
    let hp = clamp(quantize(orig.rgb) - quantize(rgb) + vec3<f32>(128.0), vec3<f32>(0.0), vec3<f32>(255.0));
    outv = vec4<f32>(hp / 255.0, orig.a);
  }
  if (F.kind == 1u) {
    let orig = layerAt(F.slot, F.outLevel, p);
    let o = quantize(orig.rgb);
    let d = o - quantize(rgb);
    let sharp = clamp(o + F.amount * d, vec3<f32>(0.0), vec3<f32>(255.0));
    outv = vec4<f32>(quantize(select(o, sharp, abs(d) >= vec3<f32>(F.threshold)) / 255.0) / 255.0, orig.a);
  }
  if (outv.a == 0.0) { outv = vec4<f32>(0.0); }
  textureStore(outTex, vec2<i32>(gid.xy), outv);
}
`
}

export const DISPLAY = `
struct View {
  viewport: vec2<f32>,
  canvas: vec2<f32>,
  pan: vec2<f32>,
  zoom: f32,
  dpr: f32,
  selMin: vec2<f32>,
  selMax: vec2<f32>,
  cursor: vec2<f32>,
  cursorRadius: f32,
  time: f32,
  background: vec4<f32>,
  hasSelection: u32,
  showCursor: u32,
  showLine: u32,
  pad: u32,
  lineA: vec2<f32>,
  lineB: vec2<f32>,
  selOffset: vec2<f32>,
  vpad: vec2<f32>,
  region: vec4<f32>,
  scale: f32,
  // the brush cursor's tip: cos, sin of the angle and the roundness (0 = round)
  tipCos: f32,
  tipSin: f32,
  tipRound: f32,
  selM: vec4<f32>,
  selT: vec2<f32>,
  selXf: u32,
  vp3: u32,
}

@group(0) @binding(0) var image: texture_2d<f32>;
@group(0) @binding(1) var smp: sampler;
@group(0) @binding(2) var<uniform> V: View;
@group(0) @binding(3) var sel: texture_2d<f32>;

fn selectedAt(doc: vec2<f32>) -> bool {
  var q = vec2<i32>(floor(doc - V.selOffset));
  if (V.selXf != 0u) {
    // Transform Selection preview: back through the inverse matrix.
    q = vec2<i32>(floor(vec2<f32>(V.selM.x * doc.x + V.selM.z * doc.y + V.selT.x, V.selM.y * doc.x + V.selM.w * doc.y + V.selT.y)));
  }
  if (any(q < vec2<i32>(V.selMin)) || any(q >= vec2<i32>(V.selMax))) { return false; }
  return textureLoad(sel, q - vec2<i32>(V.selMin), 0).r >= 0.5;
}

struct Out {
  @builtin(position) position: vec4<f32>,
}

@vertex
fn vs(@builtin(vertex_index) i: u32) -> Out {
  var xy = array<vec2<f32>, 3>(vec2<f32>(-1.0, -1.0), vec2<f32>(3.0, -1.0), vec2<f32>(-1.0, 3.0));
  var o: Out;
  o.position = vec4<f32>(xy[i], 0.0, 1.0);
  return o;
}

fn checker(screen: vec2<f32>) -> vec3<f32> {
  let cell = floor(screen / (8.0 * V.dpr));
  let odd = (i32(cell.x) + i32(cell.y)) & 1;
  return select(vec3<f32>(1.0), vec3<f32>(0.8), odd == 1);
}

fn sampleDoc(doc: vec2<f32>) -> vec4<f32> {
  let at = doc / V.scale - V.region.xy;
  if (V.zoom * V.dpr >= 1.0) {
    let texel = vec2<i32>(floor(at));
    return textureLoad(image, clamp(texel, vec2<i32>(0), vec2<i32>(V.region.zw) - vec2<i32>(1)), 0);
  }
  let footprint = 1.0 / (V.zoom * V.dpr * V.scale);
  let size = vec2<f32>(textureDimensions(image));
  let uv = at / size;
  let d = vec2<f32>(footprint * 0.25) / size;
  var sum = vec4<f32>(0.0);
  sum += textureSampleLevel(image, smp, uv + vec2<f32>(-d.x, -d.y), 0.0);
  sum += textureSampleLevel(image, smp, uv + vec2<f32>(d.x, -d.y), 0.0);
  sum += textureSampleLevel(image, smp, uv + vec2<f32>(-d.x, d.y), 0.0);
  sum += textureSampleLevel(image, smp, uv + vec2<f32>(d.x, d.y), 0.0);
  return sum * 0.25;
}

fn ants(screen: vec2<f32>) -> f32 {
  let shift = V.time * 8.0;
  let cell = floor(screen / (4.0 * V.dpr) + vec2<f32>(shift, -shift));
  return select(0.0, 1.0, ((i32(cell.x) + i32(cell.y)) & 1) == 0);
}

@fragment
fn fs(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
  let screen = position.xy;
  let doc = (screen - V.pan) / (V.zoom * V.dpr);
  var color = V.background.rgb;
  if (all(doc >= vec2<f32>(0.0)) && all(doc < V.canvas)) {
    let src = sampleDoc(doc);
    color = mix(checker(screen), src.rgb, src.a);
  }
  if (V.hasSelection != 0u) {
    let step = 1.0 / (V.zoom * V.dpr);
    let lo = (V.selMin + V.selOffset - vec2<f32>(1.0)) * V.zoom * V.dpr + V.pan;
    let hi = (V.selMax + V.selOffset + vec2<f32>(1.0)) * V.zoom * V.dpr + V.pan;
    if (V.selXf != 0u || (all(screen >= lo) && all(screen <= hi))) {
      let here = selectedAt(doc);
      let onEdge = here != selectedAt(doc + vec2<f32>(step, 0.0)) || here != selectedAt(doc + vec2<f32>(0.0, step)) || here != selectedAt(doc + vec2<f32>(step, step));
      if (onEdge) { color = vec3<f32>(ants(screen)); }
    }
  }
  if (V.showCursor != 0u) {
    let r = max(V.cursorRadius * V.zoom * V.dpr, 2.0 * V.dpr);
    var dist = abs(length(screen - V.cursor) - r);
    if (V.tipRound > 0.0 && V.tipRound < 1.0) {
      // The tip's outline: the ellipse distance divided by its gradient (an even line).
      let o = screen - V.cursor;
      let u = o.x * V.tipCos - o.y * V.tipSin;
      let w = (o.x * V.tipSin + o.y * V.tipCos) / V.tipRound;
      let g = max(length(vec2<f32>(u, w)), 1e-3);
      let grad = length(vec2<f32>(u, w / V.tipRound)) / g;
      dist = abs(g - r) / max(grad, 1e-3);
    }
    if (dist < 0.75 * V.dpr) { color = vec3<f32>(1.0) - color; }
    if (dist >= 0.75 * V.dpr && dist < 1.5 * V.dpr) { color = mix(color, vec3<f32>(0.0), 0.35); }
  }
  if (V.showLine != 0u) {
    let ab = V.lineB - V.lineA;
    let len2 = max(dot(ab, ab), 1e-6);
    let t = clamp(dot(screen - V.lineA, ab) / len2, 0.0, 1.0);
    let dist = length(screen - (V.lineA + ab * t));
    if (dist < 0.8 * V.dpr) { color = vec3<f32>(1.0) - color; }
    let ends = min(length(screen - V.lineA), length(screen - V.lineB));
    if (abs(ends - 3.0 * V.dpr) < 0.8 * V.dpr) { color = vec3<f32>(1.0) - color; }
  }
  return vec4<f32>(color, 1.0);
}
`
