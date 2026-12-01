import { BLEND, PAGES, LEVEL_LOOKUP, LEVELS_STRUCT } from './common.ts'

export const BAKE = `
${BLEND}
${PAGES}
${LEVELS_STRUCT}

struct Bake {
  origin: vec2<u32>,
  size: vec2<u32>,
  canvas: vec2<u32>,
  tool: u32,
  opacity: f32,
  color: vec4<f32>,
  hasSel: u32,
  slot: u32,
  tipColors: u32,
  strokeMode: u32,
  selRect: vec4<i32>,
  wet: u32,
}

@group(0) @binding(0) var source: texture_2d<f32>;
@group(0) @binding(1) var<storage, read> mask: array<f32>;
@group(0) @binding(2) var dst: texture_storage_2d_array<rgba8unorm, write>;
@group(0) @binding(3) var<uniform> B: Bake;
@group(0) @binding(4) var sel: texture_2d<f32>;
@group(0) @binding(5) var<storage, read> layerTable: array<u32>;
@group(0) @binding(6) var<storage, read> strokeTable: array<u32>;
@group(0) @binding(7) var<uniform> Lv: Levels;
@group(0) @binding(8) var cloneSrc: texture_2d<f32>;
@group(0) @binding(9) var<storage, read> tipColor: array<f32>;

${LEVEL_LOOKUP}

fn selAt(q: vec2<i32>) -> f32 {
  if (B.hasSel == 0u) { return 1.0; }
  let o = q - B.selRect.xy;
  if (any(o < vec2<i32>(0)) || any(o >= B.selRect.zw)) { return 0.0; }
  return textureLoad(sel, o, 0).r;
}

@compute @workgroup_size(8, 8)
fn main(@builtin(global_invocation_id) gid: vec3<u32>) {
  if (gid.x >= B.size.x || gid.y >= B.size.y) { return; }
  let p = vec2<i32>(B.origin + gid.xy);
  let page = layerTable[entryIndex(B.slot, 0u, p)];
  if (page == 0u || page == MISSING) { return; }
  let src = textureLoad(source, vec2<i32>(gid.xy), 0);
  let stroke = strokeTable[tileIndex(p, B.canvas.x)];
  var m = 0.0;
  if (stroke != 0u) { m = mask[strokeIndex(stroke - 1u, p)]; }
  if (B.wet != 0u) { m = wetEdge(m); }
  let s = m * B.opacity * selAt(p);
  if (B.tool >= 9u) {
    let off = vec2<i32>(B.color.xy);
    let size = vec2<i32>(B.color.zw);
    let c0 = vec2<i32>(gid.xy) + off;
    var taps = array<f32, 5>(0.0625, 0.25, 0.375, 0.25, 0.0625);
    var acc = vec4<f32>(0.0);
    for (var k = 0; k < 5; k++) {
      let y = clamp(c0.y + k - 2, 0, size.y - 1);
      var row = vec4<f32>(0.0);
      for (var i = 0; i < 5; i++) {
        let c = textureLoad(cloneSrc, vec2<i32>(clamp(c0.x + i - 2, 0, size.x - 1), y), 0);
        row += vec4<f32>(c.rgb * c.a, c.a) * taps[i];
      }
      acc += row * taps[k];
    }
    textureStore(dst, cellXY(page - 1u, p), sheetOf(page - 1u), focusStroke(src, s, B.tool, acc));
    return;
  }
  if (B.tool >= 5u) {
    textureStore(dst, cellXY(page - 1u, p), sheetOf(page - 1u), toneStroke(src, s, B.tool, u32(B.color.r)));
    return;
  }
  if (B.tool == 4u) {
    let f = textureLoad(cloneSrc, vec2<i32>(gid.xy), 0);
    textureStore(dst, cellXY(page - 1u, p), sheetOf(page - 1u), applyStroke(src, s * f.a, 1u, f.rgb));
    return;
  }
  var color = B.color.rgb;
  if (B.tipColors != 0u && stroke != 0u) {
    let i = strokeIndex(stroke - 1u, p) * 3u;
    color = vec3<f32>(tipColor[i], tipColor[i + 1u], tipColor[i + 2u]);
  }
  textureStore(dst, cellXY(page - 1u, p), sheetOf(page - 1u), paintStroke(src, s, B.tool, color, B.strokeMode, p));
}
`
