import { PAGES } from './common.ts'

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
