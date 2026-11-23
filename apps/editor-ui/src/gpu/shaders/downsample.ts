import { PAGES, LEVEL_LOOKUP, LEVELS_STRUCT } from './common.ts'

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
