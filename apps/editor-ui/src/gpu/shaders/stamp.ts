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
