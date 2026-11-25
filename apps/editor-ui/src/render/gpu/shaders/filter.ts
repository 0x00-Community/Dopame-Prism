import { FILTER_PARAMS, FILTER_PASS } from '../layout.ts'
import { PAGES, LEVEL_LOOKUP, LEVELS_STRUCT, LAYER_AT } from './common.ts'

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

fn cloudsValue(seed: u32, q: vec2<i32>) -> f32 {
  return clamp((fbmValue(seed, vec2<f32>(q) + vec2<f32>(0.5)) - 0.5) * 2.0 + 0.5, 0.0, 1.0);
}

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

var<private> GHOSTS: array<vec4<f32>, 20> = array<vec4<f32>, 20>(
  vec4<f32>(0.35, 0.06, 0.25, 0.0), vec4<f32>(0.7, 0.12, 0.18, 0.0), vec4<f32>(1.2, 0.05, 0.3, 0.0), vec4<f32>(1.6, 0.2, 0.12, 0.0), vec4<f32>(2.0, 0.09, 0.2, 0.0),
  vec4<f32>(0.5, 0.08, 0.2, 0.0), vec4<f32>(1.1, 0.15, 0.15, 0.0), vec4<f32>(1.8, 0.06, 0.25, 0.0), vec4<f32>(0.0), vec4<f32>(0.0),
  vec4<f32>(0.6, 0.04, 0.35, 0.0), vec4<f32>(1.3, 0.1, 0.2, 0.0), vec4<f32>(1.7, 0.18, 0.12, 0.0), vec4<f32>(0.0), vec4<f32>(0.0),
  vec4<f32>(0.8, 0.07, 0.2, 0.0), vec4<f32>(1.5, 0.12, 0.15, 0.0), vec4<f32>(0.0), vec4<f32>(0.0), vec4<f32>(0.0),
);

var<private> GHOST_RGB: array<vec3<f32>, 20> = array<vec3<f32>, 20>(
  vec3<f32>(0.6, 1.0, 0.6), vec3<f32>(0.5, 0.7, 1.0), vec3<f32>(1.0, 0.6, 0.4), vec3<f32>(0.6, 0.6, 1.0), vec3<f32>(1.0, 0.9, 0.5),
  vec3<f32>(1.0, 0.7, 0.5), vec3<f32>(0.6, 0.8, 1.0), vec3<f32>(0.8, 1.0, 0.6), vec3<f32>(0.0), vec3<f32>(0.0),
  vec3<f32>(1.0, 1.0, 0.8), vec3<f32>(0.7, 0.7, 1.0), vec3<f32>(1.0, 0.6, 0.6), vec3<f32>(0.0), vec3<f32>(0.0),
  vec3<f32>(0.5, 0.7, 1.0), vec3<f32>(0.5, 0.7, 1.0), vec3<f32>(0.0), vec3<f32>(0.0), vec3<f32>(0.0),
);

fn lensFlare(pt: vec2<f32>) -> vec3<f32> {
  let size = vec2<f32>(weights[4], weights[5]);
  let s = sqrt(size.x * size.x + size.y * size.y) * 0.25;
  let c = vec2<f32>(weights[0], weights[1]);
  let lens = u32(weights[3]);
  let dv = pt - c;
  let d = sqrt(dv.x * dv.x + dv.y * dv.y);
  let kc = d / (0.06 * s);
  let kg = d / (0.35 * s);
  let core = exp(-kc * kc);
  let glow = 0.45 * exp(-kg * kg);
  let hd = (d - 0.75 * s) / (0.035 * s);
  let halo = 0.22 * exp(-hd * hd);
  var rgb = vec3<f32>(core + glow + 0.55 * halo, core + 0.78 * glow + 0.8 * halo, core + 0.55 * glow + halo);
  if (lens == 3u) {
    let ks = dv.y / (0.01 * s);
    let streak = 0.5 * exp(-ks * ks) * exp(-abs(dv.x) / (1.5 * s));
    rgb += streak * vec3<f32>(0.5, 0.7, 1.0);
  }
  let v = size * 0.5 - c;
  for (var k = 0u; k < 5u; k++) {
    let gh = GHOSTS[lens * 5u + k];
    if (gh.z <= 0.0) { continue; }
    let g = pt - (c + v * gh.x);
    let q = sqrt(g.x * g.x + g.y * g.y) / (gh.y * s);
    let e = clamp((q - 0.75) / 0.25, 0.0, 1.0);
    rgb += gh.z * (1.0 - e * e * (3.0 - 2.0 * e)) * GHOST_RGB[lens * 5u + k];
  }
  return weights[2] * rgb;
}

fn bern(t: f32) -> vec4<f32> {
  let s = 1.0 - t;
  return vec4<f32>(s * s * s, 3.0 * t * s * s, 3.0 * t * t * s, t * t * t);
}

fn dbern(t: f32) -> vec4<f32> {
  let s = 1.0 - t;
  return vec4<f32>(-3.0 * s * s, 3.0 * s * s - 6.0 * t * s, 6.0 * t * s - 3.0 * t * t, 3.0 * t * t);
}

fn warpNewton(pt: vec2<f32>, start: vec2<f32>) -> vec3<f32> {
  var uv = start;
  for (var it = 0; it < 12; it++) {
    let bu = bern(uv.x);
    let du = dbern(uv.x);
    let bv = bern(uv.y);
    let dv = dbern(uv.y);
    var s = vec2<f32>(0.0);
    var su = vec2<f32>(0.0);
    var sv = vec2<f32>(0.0);
    for (var j = 0; j < 4; j++) {
      for (var i = 0; i < 4; i++) {
        let k = 8u + u32(j * 4 + i) * 2u;
        let c = vec2<f32>(weights[k], weights[k + 1u]);
        s += bu[i] * bv[j] * c;
        su += du[i] * bv[j] * c;
        sv += bu[i] * dv[j] * c;
      }
    }
    let e = s - pt;
    if (dot(e, e) < 1e-4) {
      let edge = vec2<f32>(1.0) / max(vec2<f32>(weights[2], weights[3]), vec2<f32>(1.0));
      let ok = all(uv >= -edge) && all(uv <= vec2<f32>(1.0) + edge);
      return vec3<f32>(uv, select(0.0, 1.0, ok));
    }
    let det = su.x * sv.y - sv.x * su.y;
    if (abs(det) < 1e-12) { return vec3<f32>(uv, 0.0); }
    uv = clamp(uv - vec2<f32>(sv.y * e.x - sv.x * e.y, -su.y * e.x + su.x * e.y) / det, vec2<f32>(-0.5), vec2<f32>(1.5));
  }
  return vec3<f32>(uv, 0.0);
}

fn warpSource(pt: vec2<f32>) -> vec2<f32> {
  for (var k = 0; k < 10; k++) {
    var start = vec2<f32>(0.5);
    if (k > 0) { start = vec2<f32>(f32(1 + 2 * ((k - 1) % 3)), f32(1 + 2 * ((k - 1) / 3))) / 6.0; }
    let r = warpNewton(pt, start);
    if (r.z > 0.5) {
      return vec2<f32>(weights[0], weights[1]) + r.xy * vec2<f32>(weights[2], weights[3]);
    }
  }
  return vec2<f32>(-1e9);
}

fn distortTap(q: vec2<i32>, lim: vec2<i32>) -> vec4<f32> {
  if ((F.kind == 37u || F.kind == 40u) && (any(q < vec2<i32>(0)) || any(q > lim))) { return vec4<f32>(0.0); }
  return premul(layerAt(F.slot, F.outLevel, clamp(q, vec2<i32>(0), lim)));
}

fn fieldNode(i: u32, j: u32, gw: u32) -> vec2<f32> {
  let k = 8u + (j * gw + i) * 2u;
  return vec2<f32>(weights[k], weights[k + 1u]);
}

fn fieldSource(pt: vec2<f32>) -> vec2<f32> {
  let gw = u32(weights[4]);
  let gh = u32(weights[5]);
  let g = clamp(pt * vec2<f32>(f32(gw - 1u), f32(gh - 1u)) / vec2<f32>(weights[6], weights[7]), vec2<f32>(0.0), vec2<f32>(f32(gw - 1u), f32(gh - 1u)));
  let i0 = min(u32(g.x), gw - 1u);
  let j0 = min(u32(g.y), gh - 1u);
  let i1 = min(i0 + 1u, gw - 1u);
  let j1 = min(j0 + 1u, gh - 1u);
  let t = g - vec2<f32>(f32(i0), f32(j0));
  let top = mix(fieldNode(i0, j0, gw), fieldNode(i1, j0, gw), t.x);
  let bottom = mix(fieldNode(i0, j1, gw), fieldNode(i1, j1, gw), t.x);
  return pt + mix(top, bottom, t.y);
}

fn distortSource(pt: vec2<f32>) -> vec2<f32> {
  if (F.kind == 37u) { return warpSource(pt); }
  if (F.kind == 40u) { return fieldSource(pt); }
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
    let wl = max(1.0, weights[5]);
    let t = vec2<f32>(pt.y, pt.x) / wl;
    var w = sin(2.0 * pi * t);
    if (weights[8] == 1.0) { w = vec2<f32>(1.0) - 4.0 * abs(fract(t + vec2<f32>(0.25)) - vec2<f32>(0.5)); }
    if (weights[8] == 2.0) { w = select(vec2<f32>(-1.0), vec2<f32>(1.0), w >= vec2<f32>(0.0)); }
    return pt + weights[4] * w;
  }
  if (F.kind == 19u) {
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

fn noiseOffset(x: i32, y: i32, c: u32) -> f32 {
  if ((F.flags & 1u) == 0u) { return (2.0 * unitHash(x, y, c, 0u) - 1.0) * F.amount * 128.0; }
  let s = unitHash(x, y, c, 0u) + unitHash(x, y, c, 1u) + unitHash(x, y, c, 2u) + unitHash(x, y, c, 3u);
  return (s - 2.0) * 1.7320508 * F.amount * 64.0;
}

@compute @workgroup_size(8, 8)
fn finish(@builtin(global_invocation_id) gid: vec3<u32>) {
  if (i32(gid.x) >= F.dst.z || i32(gid.y) >= F.dst.w) { return; }
  let p = F.dst.xy + vec2<i32>(gid.xy);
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
  if (F.kind == 38u) {
    let r = i32(weights[0]);
    let s = f32(1u << F.level);
    let lim = vec2<i32>(ceil(vec2<f32>(weights[1], weights[2]) / s)) - vec2<i32>(1);
    let nOut = i32(1u << F.outLevel);
    let c = vec2<i32>(floor(vec2<f32>(p * nOut + vec2<i32>(nOut / 2)) / s));
    let own = round(layerAt(F.slot, F.level, clamp(c, vec2<i32>(0), lim)) * 255.0);
    let reach = 2.5 * weights[3];
    var num = vec3<f32>(0.0);
    var den = vec3<f32>(0.0);
    for (var j = -r; j <= r; j++) {
      for (var i = -r; i <= r; i++) {
        let v = round(layerAt(F.slot, F.level, clamp(c + vec2<i32>(i, j), vec2<i32>(0), lim)) * 255.0);
        let w = max(vec3<f32>(0.0), vec3<f32>(1.0) - abs(v.rgb - own.rgb) / reach) * v.a;
        num += w * v.rgb;
        den += w;
      }
    }
    var rgb = own.rgb;
    if (own.a > 0.0) { rgb = select(own.rgb, round(num / den), den > vec3<f32>(0.0)); }
    let m = vec4<f32>(rgb, own.a) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(m, vec4<f32>(0.0), m.a == 0.0));
    return;
  }
  if (F.kind == 26u || F.kind == 30u) {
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
      let own = vec4<i32>(round(layerAt(F.slot, F.level, clamp(c, vec2<i32>(0), lim)) * 255.0));
      med = select(lo, own, abs(lo - own) <= vec4<i32>(i32(weights[3])));
    }
    let m = vec4<f32>(med) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(m, vec4<f32>(0.0), m.a == 0.0));
    return;
  }
  if ((F.kind >= 22u && F.kind <= 25u) || F.kind == 35u) {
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
  if (F.kind == 39u) {
    let n = f32(1u << F.outLevel);
    let s = layerAt(F.slot, F.outLevel, p);
    let f = clamp(lensFlare((vec2<f32>(p) + vec2<f32>(0.5)) * n), vec3<f32>(0.0), vec3<f32>(1.0));
    let v = round(s.rgb * 255.0) / 255.0;
    let o = floor((vec3<f32>(1.0) - (vec3<f32>(1.0) - v) * (vec3<f32>(1.0) - f)) * 255.0 + vec3<f32>(0.5)) / 255.0;
    let a = round(s.a * 255.0) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(vec4<f32>(o, a), vec4<f32>(0.0), a == 0.0));
    return;
  }
  if (F.kind == 36u) {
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
    let s = layerAt(F.slot, F.outLevel, p);
    let v = round(s.rgb * 255.0);
    let o = select(v, vec3<f32>(255.0) - v, v > vec3<f32>(127.0));
    let a = floor(clamp(s.a, 0.0, 1.0) * 255.0 + 0.5) / 255.0;
    textureStore(outTex, vec2<i32>(gid.xy), select(vec4<f32>(o / 255.0, a), vec4<f32>(0.0), a == 0.0));
    return;
  }
  if (F.kind == 14u || F.kind == 15u || F.kind == 34u) {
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
  if ((F.kind >= 9u && F.kind <= 13u) || F.kind == 18u || F.kind == 19u || F.kind == 37u || F.kind == 40u) {
    let n = f32(1u << F.outLevel);
    let d = (vec2<f32>(p) + vec2<f32>(0.5)) * n;
    let src = distortSource(d);
    if (src.x < -1e8) {
      textureStore(outTex, vec2<i32>(gid.xy), vec4<f32>(0.0));
      return;
    }
    let s = src / n - vec2<f32>(0.5);
    let lim = vec2<i32>(ceil(vec2<f32>(weights[6], weights[7]) / n)) - vec2<i32>(1);
    let f = floor(s);
    let w = s - f;
    let q = vec2<i32>(f);
    let a00 = distortTap(q, lim);
    let a10 = distortTap(q + vec2<i32>(1, 0), lim);
    let a01 = distortTap(q + vec2<i32>(0, 1), lim);
    let a11 = distortTap(q + vec2<i32>(1, 1), lim);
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
