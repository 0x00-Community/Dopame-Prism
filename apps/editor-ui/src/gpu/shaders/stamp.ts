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
}

${PAGES}

@group(0) @binding(0) var<storage, read_write> mask: array<f32>;
@group(0) @binding(1) var<storage, read> dabs: array<vec2<f32>>;
@group(0) @binding(2) var<uniform> S: Stamp;
@group(0) @binding(3) var<storage, read> strokeTable: array<u32>;
@group(0) @binding(4) var<storage, read> shapes: array<vec4<f32>>;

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
  var keep = 1.0 - mask[index];
  var touched = false;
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
    let a = dabAlpha(d, inner);
    if (a > 0.0) {
      if (lo == 0.0) {
        keep = keep * (1.0 - flow * a);
      } else if (keep > lo) {
        keep = keep - (keep - lo) * flow * a;
      }
      touched = true;
    }
  }
  if (touched) { mask[index] = 1.0 - keep; }
}
`
