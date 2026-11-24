import { PAGES } from './common.ts'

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
  hard: f32,
  tip: vec4<f32>,
  tipDim: vec2<u32>,
  texDim: vec2<u32>,
  texScale: f32,
  texDepth: f32,
  texMode: u32,
  flags: u32,
}

${PAGES}

@group(0) @binding(0) var<storage, read_write> mask: array<f32>;
@group(0) @binding(1) var<storage, read> dabs: array<vec2<f32>>;
@group(0) @binding(2) var<uniform> S: Stamp;
@group(0) @binding(3) var<storage, read> strokeTable: array<u32>;
@group(0) @binding(4) var<storage, read> shapes: array<vec4<f32>>;
@group(0) @binding(5) var<storage, read> tipData: array<f32>;
@group(0) @binding(6) var<storage, read> texData: array<f32>;
@group(0) @binding(7) var<storage, read_write> acc: array<f32>;
@group(0) @binding(8) var<storage, read_write> dualMask: array<f32>;
@group(0) @binding(9) var<storage, read_write> tipColor: array<f32>;

fn dualCombine(a: f32, b: f32) -> f32 {
  let mode = (S.flags >> 8u) & 15u;
  if (mode == 1u) { return min(a, b); }
  if (mode == 2u) { return select(1.0 - 2.0 * (1.0 - a) * (1.0 - b), 2.0 * a * b, a < 0.5); }
  if (mode == 3u) {
    if (b >= 1.0) { return select(0.0, 1.0, a > 0.0); }
    return min(1.0, a / (1.0 - b));
  }
  if (mode == 4u) {
    if (b <= 0.0) { return 0.0; }
    return max(0.0, 1.0 - (1.0 - a) / b);
  }
  if (mode == 5u) { return max(0.0, a + b - 1.0); }
  return a * b;
}

fn noised(a: f32, p: vec2<u32>) -> f32 {
  var h = (p.x * 0x8da6b343u) ^ (p.y * 0xd8163841u);
  h = h ^ (h >> 13u);
  h = h * 0x5bd1e995u;
  h = h ^ (h >> 15u);
  let t = f32(h & 0xffffu) / 65535.0;
  return min(1.0, max(0.0, a + (t - 0.5) * 3.6 * a * (1.0 - a)));
}

fn textured(a: f32, p: vec2<u32>) -> f32 {
  if (S.texDim.x == 0u) { return a; }
  let sx = i32(floor((f32(p.x) + 0.5) / S.texScale));
  let sy = i32(floor((f32(p.y) + 0.5) / S.texScale));
  let w = i32(S.texDim.x);
  let h = i32(S.texDim.y);
  let tx = ((sx % w) + w) % w;
  let ty = ((sy % h) + h) % h;
  let t = texData[u32(ty) * S.texDim.x + u32(tx)];
  if (S.texMode == 1u) { return max(0.0, a - S.texDepth * (1.0 - t)); }
  return a * (1.0 - S.texDepth * (1.0 - t));
}

fn tipTexel(x: i32, y: i32) -> f32 {
  if (x < 0 || y < 0 || x >= i32(S.tipDim.x) || y >= i32(S.tipDim.y)) { return 0.0; }
  return tipData[u32(y) * S.tipDim.x + u32(x)];
}

fn tipSample(x: f32, y: f32) -> f32 {
  let fx = x - 0.5;
  let fy = y - 0.5;
  let x0 = floor(fx);
  let y0 = floor(fy);
  let ax = fx - x0;
  let ay = fy - y0;
  let ix = i32(x0);
  let iy = i32(y0);
  let a = tipTexel(ix, iy);
  let b = tipTexel(ix + 1, iy);
  let c = tipTexel(ix, iy + 1);
  let d = tipTexel(ix + 1, iy + 1);
  let top = a + (b - a) * ax;
  let bottom = c + (d - c) * ax;
  return top + (bottom - top) * ay;
}

fn dabAlpha(d: f32, inner: f32) -> f32 {
  if (d >= 1.0) { return 0.0; }
  if (d <= inner) { return 1.0; }
  let t = (d - inner) / (1.0 - inner);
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
  let dualOn = (S.flags & 4u) != 0u;
  let dualPass = (S.flags & 8u) != 0u;
  let wholeTex = (S.flags & 64u) != 0u;
  let split = dualOn || wholeTex;
  var keep = 1.0 - mask[index];
  if (dualPass) {
    keep = 1.0 - dualMask[index];
  } else if (split) {
    keep = 1.0 - acc[index];
  }
  var touched = false;
  let tinted = (S.flags & 32u) != 0u && !dualPass;
  var tint = vec3<f32>(0.0);
  if (tinted && keep < 1.0) { tint = vec3<f32>(tipColor[index * 3u], tipColor[index * 3u + 1u], tipColor[index * 3u + 2u]); }
  for (var i = 0u; i < S.count; i++) {
    let delta = c - dabs[i];
    let sh = shapes[i * 2u];
    let lo = shapes[i * 2u + 1u].x;
    var radius = S.radius;
    var inner = S.inner;
    var flow = S.flow;
    var tip = S.tip;
    if (any(sh != vec4<f32>(1.0, 1.0, 0.0, 1.0))) {
      radius = max(S.radius * sh.x, 0.5);
      inner = min(S.hard, max(0.0, 1.0 - 1.0 / radius));
      flow = S.flow * sh.y;
      let roundness = sh.w / S.tip.z;
      let angle = atan2(S.tip.y, S.tip.x) + sh.z * 3.14159265358979323846 / 180.0;
      tip = vec4<f32>(cos(angle), sin(angle), 1.0 / roundness, select(0.0, 1.0, roundness >= 1.0));
    }
    var d = sqrt(delta.x * delta.x + delta.y * delta.y) / radius;
    if (tip.w == 0.0) {
      let u = delta.x * tip.x - delta.y * tip.y;
      let v = (delta.x * tip.y + delta.y * tip.x) * tip.z;
      d = sqrt(u * u + v * v) / radius;
    }
    var a = dabAlpha(d, inner);
    if (S.tipDim.x > 0u) {
      let u = delta.x * tip.x - delta.y * tip.y;
      let v = (delta.x * tip.y + delta.y * tip.x) * tip.z;
      let k = f32(max(S.tipDim.x, S.tipDim.y)) / (2.0 * radius);
      a = tipSample(u * k + 0.5 * f32(S.tipDim.x), v * k + 0.5 * f32(S.tipDim.y));
    }
    if (a > 0.0) {
      if ((S.flags & 2u) != 0u) { a = noised(a, p); }
      if (!wholeTex) { a = textured(a, p); }
    }
    if (a > 0.0) {
      let k0 = keep;
      if (lo == 0.0) {
        keep = keep * (1.0 - flow * a);
      } else if (keep > lo) {
        keep = keep - (keep - lo) * flow * a;
      }
      if (tinted && keep < k0) {
        let te = (k0 - keep) / k0;
        tint = (shapes[i * 2u + 1u].yzw * te + tint * (1.0 - k0) * (1.0 - te)) / (1.0 - keep);
      }
      touched = true;
    }
  }
  if (!touched) { return; }
  if (tinted) {
    tipColor[index * 3u] = tint.x;
    tipColor[index * 3u + 1u] = tint.y;
    tipColor[index * 3u + 2u] = tint.z;
  }
  if (dualPass) {
    dualMask[index] = 1.0 - keep;
    var m = dualCombine(acc[index], 1.0 - keep);
    if (wholeTex) { m = textured(m, p); }
    mask[index] = m;
  } else if (split) {
    acc[index] = 1.0 - keep;
    var m = 1.0 - keep;
    if (dualOn) { m = dualCombine(m, dualMask[index]); }
    if (wholeTex) { m = textured(m, p); }
    mask[index] = m;
  } else {
    mask[index] = 1.0 - keep;
  }
}
`
