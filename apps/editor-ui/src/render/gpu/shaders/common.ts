import { ADJUST_CONSTS } from '../layout.ts'

export const BLEND = `
const BLEND_EDGE: f32 = 1e-4;

fn wetEdge(c: f32) -> f32 {
  let m = clamp(c, 0.0, 1.0);
  return m * (2.0 - 1.5 * m);
}

fn dodge1(cb: f32, cs: f32) -> f32 {
  if (cb <= BLEND_EDGE) { return 0.0; }
  if (cs >= 1.0) { return 1.0; }
  return min(1.0, cb / (1.0 - cs));
}

fn burn1(cb: f32, cs: f32) -> f32 {
  if (cb >= 1.0 - BLEND_EDGE) { return 1.0; }
  if (cs <= 0.0) { return 0.0; }
  return 1.0 - min(1.0, (1.0 - cb) / cs);
}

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
    case 6u: { return dodge1(cb, cs); }
    case 7u: { return burn1(cb, cs); }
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
    case 14u: { return max(0.0, cb + cs - 1.0); }
    case 17u: {
      if (cs <= 0.5) {
        if (cs <= 0.0) { return 0.0; }
        return 1.0 - min(1.0, (1.0 - cb) / (2.0 * cs));
      }
      if (cs >= 1.0) { return 1.0; }
      return min(1.0, cb / (2.0 * (1.0 - cs)));
    }
    case 18u: { return clamp(cb + 2.0 * cs - 1.0, 0.0, 1.0); }
    case 19u: {
      if (cs <= 0.5) { return min(cb, 2.0 * cs); }
      return max(cb, 2.0 * cs - 1.0);
    }
    case 20u: {
      if (cb <= BLEND_EDGE) { return 0.0; }
      if (cb >= 1.0 - BLEND_EDGE) { return 1.0; }
      return select(0.0, 1.0, cb + cs >= 1.0 - 1e-5);
    }
    case 21u: { return max(0.0, cb - cs); }
    case 22u: {
      if (cs <= 0.0) { return select(1.0, 0.0, cb <= 0.0); }
      return min(1.0, cb / cs);
    }
    default: { return cs; }
  }
}

fn lumOf(c: vec3<f32>) -> f32 {
  return 0.3 * c.r + 0.59 * c.g + 0.11 * c.b;
}

fn clipColor(c0: vec3<f32>) -> vec3<f32> {
  var c = c0;
  let l = lumOf(c0);
  let n = min(c0.r, min(c0.g, c0.b));
  let x = max(c0.r, max(c0.g, c0.b));
  if (n < 0.0) {
    let d = l - n;
    if (l > 0.0 && d > 0.0) { c = vec3<f32>(l) + (c - vec3<f32>(l)) * l / d; } else { c = vec3<f32>(l); }
  }
  if (x > 1.0) {
    let d = x - l;
    if (l < 1.0 && d > 0.0) { c = vec3<f32>(l) + (c - vec3<f32>(l)) * (1.0 - l) / d; } else { c = vec3<f32>(l); }
  }
  return c;
}

fn setLum(c: vec3<f32>, l: f32) -> vec3<f32> {
  return clipColor(c + vec3<f32>(l - lumOf(c)));
}

fn satOf(c: vec3<f32>) -> f32 {
  return max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
}

fn setSat(c: vec3<f32>, s: f32) -> vec3<f32> {
  let hi = max(c.r, max(c.g, c.b));
  let lo = min(c.r, min(c.g, c.b));
  if (hi > lo) { return (c - vec3<f32>(lo)) * s / (hi - lo); }
  return vec3<f32>(0.0);
}

fn blend3(mode: u32, cb: vec3<f32>, cs: vec3<f32>) -> vec3<f32> {
  switch mode {
    case 15u: { return select(cb, cs, lumOf(cs - cb) < -1e-5); }
    case 16u: { return select(cb, cs, lumOf(cs - cb) > 1e-5); }
    case 23u: { return setLum(setSat(cs, satOf(cb)), lumOf(cb)); }
    case 24u: { return setLum(setSat(cb, satOf(cs)), lumOf(cb)); }
    case 25u: { return setLum(cs, lumOf(cb)); }
    case 26u: { return setLum(cb, lumOf(cs)); }
    default: { return vec3<f32>(blend1(mode, cb.r, cs.r), blend1(mode, cb.g, cs.g), blend1(mode, cb.b, cs.b)); }
  }
}

fn fillSpecial(mode: u32) -> bool {
  return mode == 6u || mode == 7u || mode == 10u || mode == 12u || mode == 14u || mode == 17u || mode == 18u || mode == 20u;
}

fn fillNeutral(mode: u32) -> f32 {
  if (mode == 7u || mode == 14u) { return 1.0; }
  if (mode == 17u || mode == 18u) { return 0.5; }
  return 0.0;
}

fn blendFill1(mode: u32, cb: f32, cs: f32, fill: f32) -> f32 {
  if (mode == 20u) { return clamp((cb - fill * (1.0 - cs)) / (1.0 - fill), 0.0, 1.0); }
  let n = fillNeutral(mode);
  return blend1(mode, cb, n + (cs - n) * fill);
}

fn overFill(acc: vec4<f32>, src: vec4<f32>, opacity: f32, fill: f32, mode: u32) -> vec4<f32> {
  let ab = acc.a;
  let cb = acc.rgb;
  if (fill < 1.0 && fillSpecial(mode)) {
    let o = src.a * opacity;
    if (o <= 0.0) { return acc; }
    let alone = o * fill;
    let ao = ab + (1.0 - ab) * alone;
    if (ao <= 0.0) { return vec4<f32>(0.0); }
    let b = vec3<f32>(blendFill1(mode, cb.r, src.r, fill), blendFill1(mode, cb.g, src.g, fill), blendFill1(mode, cb.b, src.b, fill));
    return vec4<f32>((ab * (1.0 - o) * cb + ab * o * b + (1.0 - ab) * alone * src.rgb) / ao, ao);
  }
  let as_ = src.a * opacity * fill;
  if (as_ <= 0.0) { return acc; }
  let csp = (1.0 - ab) * src.rgb + ab * blend3(mode, cb, src.rgb);
  let ao = as_ + ab * (1.0 - as_);
  if (ao <= 0.0) { return vec4<f32>(0.0); }
  return vec4<f32>((as_ * csp + ab * cb * (1.0 - as_)) / ao, ao);
}

fn over(acc: vec4<f32>, src: vec4<f32>, opacity: f32, mode: u32) -> vec4<f32> {
  return overFill(acc, src, opacity, 1.0, mode);
}

fn coordHash(p: vec2<i32>) -> u32 {
  var h = (bitcast<u32>(p.x) * 0x8da6b343u) ^ (bitcast<u32>(p.y) * 0xd8163841u);
  h = h ^ (h >> 13u);
  h = h * 0x5bd1e995u;
  h = h ^ (h >> 15u);
  return h;
}

fn dissolveNoise(p: vec2<i32>) -> f32 {
  return (f32(coordHash(p) & 0xffffu) + 0.5) / 65536.0;
}

fn overAt(acc: vec4<f32>, src: vec4<f32>, opacity: f32, fill: f32, mode: u32, p: vec2<i32>) -> vec4<f32> {
  if (mode == 13u) {
    if (dissolveNoise(p) >= src.a * opacity * fill) { return acc; }
    return over(acc, vec4<f32>(src.rgb, 1.0), 1.0, 0u);
  }
  return overFill(acc, src, opacity, fill, mode);
}

fn toneStroke(dst: vec4<f32>, s: f32, tool: u32, range: u32) -> vec4<f32> {
  if (s <= 0.0 || dst.a <= 0.0) { return dst; }
  let c = floor(clamp(dst.rgb, vec3<f32>(0.0), vec3<f32>(1.0)) * 255.0 + vec3<f32>(0.5)) / 255.0;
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

fn focusStroke(dst: vec4<f32>, s: f32, tool: u32, b: vec4<f32>) -> vec4<f32> {
  if (s <= 0.0) { return dst; }
  let o = vec4<f32>(dst.rgb * dst.a, dst.a);
  var t = b;
  if (tool == 10u || tool == 11u) {
    let ta = clamp(2.0 * o.a - b.a, 0.0, 1.0);
    var hp = o.rgb - b.rgb;
    if (tool == 11u) { hp = hp / (vec3<f32>(1.0) + 4.0 * abs(hp)); }
    t = vec4<f32>(clamp(o.rgb + hp, vec3<f32>(0.0), vec3<f32>(ta)), ta);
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

fn paintStroke(dst: vec4<f32>, s: f32, tool: u32, color: vec3<f32>, mode: u32, p: vec2<i32>) -> vec4<f32> {
  if (mode == 0u || tool != 1u) { return applyStroke(dst, s, tool, color); }
  if (s <= 0.0) { return dst; }
  if (mode == 101u) { return vec4<f32>(dst.rgb, dst.a * (1.0 - s)); }
  if (mode == 100u) {
    let a = dst.a + s * (1.0 - dst.a);
    if (a <= 0.0) { return vec4<f32>(0.0); }
    return vec4<f32>((dst.rgb * dst.a + color * s * (1.0 - dst.a)) / a, a);
  }
  return overAt(dst, vec4<f32>(color, 1.0), s, 1.0, mode, p);
}
`

export const ADJUST_FN = `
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

fn lightenRgb(c: vec3<f32>, l: f32) -> vec3<f32> {
  if (l >= 0.0) { return c * (1.0 - l) + vec3<f32>(l); }
  return c * (1.0 + l);
}

fn rangeWeight(r: u32, h: f32) -> f32 {
  var t = h - lut[r];
  if (t < 0.0) { t = t + 360.0; }
  let lo = lut[r + 1u];
  let mid = lut[r + 2u];
  let hi = lut[r + 3u];
  if (t <= lo) { return select(t / lo, 1.0, lo <= 0.0); }
  if (t <= mid) { return 1.0; }
  if (t <= hi) { return select((hi - t) / (hi - mid), 1.0, hi <= mid); }
  return 0.0;
}

fn hueSatRanges(c: vec3<f32>, a: vec4<f32>, b: vec4<f32>) -> vec3<f32> {
  if (a.w != 0.0) {
    let l = hslOf(c).z;
    var ll = l * (1.0 + a.z);
    if (a.z >= 0.0) { ll = l * (1.0 - a.z) + a.z; }
    return rgbOf(a.x, min(abs(a.y), 1.0), ll);
  }
  if (b.y == 0.0) { return hueSat(c, a.xyz); }
  let hsl = hslOf(c);
  var dh = 0.0;
  var ds = 0.0;
  var dl = 0.0;
  for (var i = 0u; i < 6u; i++) {
    let r = u32(b.x) + i * 7u;
    let w = rangeWeight(r, hsl.x);
    dh = dh + w * lut[r + 4u];
    ds = ds + w * lut[r + 5u];
    dl = dl + w * lut[r + 6u];
  }
  var h = hsl.x + a.x + dh;
  h = h - 360.0 * floor(h / 360.0);
  let s = clamp(hsl.y * (1.0 + clamp(a.y + ds, -1.0, 1.0)), 0.0, 1.0);
  var rgb = lightenRgb(rgbOf(h, s, hsl.z), a.z);
  let m = min(abs(dl), 1.0);
  if (m > 0.0) {
    let t = select(min(rgb.r, min(rgb.g, rgb.b)), max(rgb.r, max(rgb.g, rgb.b)), dl > 0.0);
    rgb = rgb + (vec3<f32>(t) - rgb) * m;
  }
  return rgb;
}

fn bwTint(g: f32, t: vec3<f32>) -> vec3<f32> {
  var c = t + vec3<f32>(g - (0.3 * t.r + 0.59 * t.g + 0.11 * t.b));
  let l = 0.3 * c.r + 0.59 * c.g + 0.11 * c.b;
  let n = min(c.r, min(c.g, c.b));
  let x = max(c.r, max(c.g, c.b));
  if (n < 0.0 && l - n > 0.0) { c = vec3<f32>(l) + (c - vec3<f32>(l)) * l / (l - n); }
  if (x > 1.0 && x - l > 0.0) { c = vec3<f32>(l) + (c - vec3<f32>(l)) * (1.0 - l) / (x - l); }
  return clamp(c, vec3<f32>(0.0), vec3<f32>(1.0));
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
      let base = u32(b.x);
      let q = vec3<u32>(round(clamp(c, vec3<f32>(0.0), vec3<f32>(1.0)) * 255.0)) + vec3<u32>(base, base + 256u, base + 512u);
      return vec3<f32>(lut[q.r], lut[q.g], lut[q.b]);
    }
    case ADJ_HUE_SATURATION: { return hueSatRanges(c, a, b); }
    case ADJ_REPLACE_COLOR: {
      let d = length(round(c * 255.0) - a.xyz);
      var w = select(0.0, 1.0, d == 0.0);
      if (a.w > 0.0) { w = clamp((a.w - d) / (a.w / 2.0), 0.0, 1.0); }
      return c + (hueSat(c, b.xyz) - c) * w;
    }
    case ADJ_CURVES: {
      let base = u32(b.x);
      let q = vec3<u32>(round(clamp(c, vec3<f32>(0.0), vec3<f32>(1.0)) * 255.0)) + vec3<u32>(base, base + 256u, base + 512u);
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
      if (b.z != 0.0) {
        let at = u32(b.w);
        return bwTint(grey, vec3<f32>(lut[at], lut[at + 1u], lut[at + 2u]));
      }
      return vec3<f32>(grey);
    }
    case ADJ_PHOTO_FILTER: {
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
      if (a.w > 0.5) {
        let at = u32(b.w) + min(u32(y * 4095.0 + 0.5), 4095u) * 3u;
        return vec3<f32>(lut[at], lut[at + 1u], lut[at + 2u]);
      }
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

export function selAt(uniform: string, enabled = 'hasSel'): string {
  return `fn selAt(q: vec2<i32>) -> f32 {
  if (${uniform}.${enabled} == 0u) { return 1.0; }
  let o = q - ${uniform}.selRect.xy;
  if (any(o < vec2<i32>(0)) || any(o >= ${uniform}.selRect.zw)) { return 0.0; }
  return textureLoad(sel, o, 0).r;
}`
}
