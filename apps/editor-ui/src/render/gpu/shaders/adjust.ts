import { ADJUST_FN, PAGES, LEVEL_LOOKUP, LEVELS_STRUCT } from './common.ts'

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
