import { PAGES, LEVEL_LOOKUP, LEVELS_STRUCT } from './common.ts'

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
