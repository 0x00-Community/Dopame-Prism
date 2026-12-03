export const FILTER_DISTORT = `var<private> GHOSTS: array<vec4<f32>, 20> = array<vec4<f32>, 20>(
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

fn warpNewton(at: vec2<f32>, start: vec2<f32>, base: u32, stride: u32, edge: vec2<f32>) -> vec3<f32> {
  let origin = vec2<f32>(weights[base], weights[base + 1u]);
  let pt = at - origin;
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
        let k = base + (u32(j) * stride + u32(i)) * 2u;
        let c = vec2<f32>(weights[k], weights[k + 1u]) - origin;
        s += bu[i] * bv[j] * c;
        su += du[i] * bv[j] * c;
        sv += bu[i] * dv[j] * c;
      }
    }
    let e = s - pt;
    if (dot(e, e) < 1e-6) {
      let ok = all(uv >= -edge) && all(uv <= vec2<f32>(1.0) + edge);
      return vec3<f32>(uv, select(0.0, 1.0, ok));
    }
    let det = su.x * sv.y - sv.x * su.y;
    if (abs(det) < 1e-12) { return vec3<f32>(uv, 0.0); }
    uv = clamp(uv - vec2<f32>(sv.y * e.x - sv.x * e.y, -su.y * e.x + su.x * e.y) / det, vec2<f32>(-0.5), vec2<f32>(1.5));
  }
  return vec3<f32>(uv, 0.0);
}

fn warpSeed(k: i32) -> vec2<f32> {
  if (k == 0) { return vec2<f32>(0.5); }
  return vec2<f32>(f32(1 + 2 * ((k - 1) % 3)), f32(1 + 2 * ((k - 1) / 3))) / 6.0;
}

fn warpSource(pt: vec2<f32>) -> vec2<f32> {
  let edge = vec2<f32>(1.0) / max(vec2<f32>(weights[2], weights[3]), vec2<f32>(1.0));
  for (var k = 0; k < 10; k++) {
    let r = warpNewton(pt, warpSeed(k), 8u, 4u, edge);
    if (r.z > 0.5) {
      return vec2<f32>(weights[0], weights[1]) + r.xy * vec2<f32>(weights[2], weights[3]);
    }
  }
  return vec2<f32>(-1e9);
}

fn warpGridSource(pt: vec2<f32>) -> vec2<f32> {
  let cols = u32(weights[4]);
  let rows = u32(weights[5]);
  let stride = 3u * cols + 1u;
  let us = 8u + 2u * stride * (3u * rows + 1u);
  let vs = us + cols + 1u;
  let boxes = vs + rows + 1u;
  let bins = boxes + 4u * cols * rows;
  let nbx = u32(weights[bins + 3u]);
  let nby = u32(weights[bins + 4u]);
  let b = floor((pt - vec2<f32>(weights[bins], weights[bins + 1u])) / weights[bins + 2u]);
  if (b.x < 0.0 || b.y < 0.0 || b.x >= f32(nbx) || b.y >= f32(nby)) { return vec2<f32>(-1e9); }
  let bin = u32(b.y) * nbx + u32(b.x);
  let first = u32(weights[bins + 5u + bin]);
  let last = u32(weights[bins + 6u + bin]);
  let list = bins + 6u + nbx * nby;
  let size = vec2<f32>(weights[2], weights[3]);
  let unit = vec2<f32>(1.0) / max(size, vec2<f32>(1.0));
  for (var q = first; q < last; q++) {
    let k = u32(weights[list + q]);
    let bb = vec4<f32>(weights[boxes + 4u * k], weights[boxes + 4u * k + 1u], weights[boxes + 4u * k + 2u], weights[boxes + 4u * k + 3u]);
    if (pt.x < bb.x || pt.y < bb.y || pt.x > bb.z || pt.y > bb.w) { continue; }
    let i = k % cols;
    let j = k / cols;
    let s0 = vec2<f32>(weights[us + i], weights[vs + j]);
    let ds = vec2<f32>(weights[us + i + 1u], weights[vs + j + 1u]) - s0;
    let edge = unit / max(ds, vec2<f32>(1e-9));
    let base = 8u + (3u * j * stride + 3u * i) * 2u;
    for (var n = 0; n < 10; n++) {
      let r = warpNewton(pt, warpSeed(n), base, stride, edge);
      if (r.z > 0.5) {
        return vec2<f32>(weights[0], weights[1]) + (s0 + r.xy * ds) * size;
      }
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
  if (F.kind == 37u && weights[4] > 0.0) { return warpGridSource(pt); }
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
}`
