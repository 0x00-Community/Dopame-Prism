export const CLONE_RESAMPLE = `
struct Resample {
  origin: vec2<i32>,
  size: vec2<i32>,
  srcOrigin: vec2<i32>,
  srcSize: vec2<i32>,
  m: vec4<f32>,
  t: vec2<f32>,
  pad: vec2<f32>,
}

@group(0) @binding(0) var src: texture_2d<f32>;
@group(0) @binding(1) var dst: texture_storage_2d<rgba8unorm, write>;
@group(0) @binding(2) var<uniform> R: Resample;

fn texel(q: vec2<i32>) -> vec4<f32> {
  let o = q - R.srcOrigin;
  if (any(o < vec2<i32>(0)) || any(o >= R.srcSize)) { return vec4<f32>(0.0); }
  let v = textureLoad(src, o, 0);
  return vec4<f32>(v.rgb * v.a, v.a);
}

@compute @workgroup_size(8, 8)
fn main(@builtin(global_invocation_id) gid: vec3<u32>) {
  let g = vec2<i32>(gid.xy);
  if (any(g >= R.size)) { return; }
  let c = vec2<f32>(R.origin + g) + vec2<f32>(0.5);
  let s = vec2<f32>(R.m.x * c.x + R.m.z * c.y + R.t.x, R.m.y * c.x + R.m.w * c.y + R.t.y) - vec2<f32>(0.5);
  let f = floor(s);
  let w = s - f;
  let q = vec2<i32>(f);
  let a = mix(texel(q), texel(q + vec2<i32>(1, 0)), w.x);
  let b = mix(texel(q + vec2<i32>(0, 1)), texel(q + vec2<i32>(1, 1)), w.x);
  let v = mix(a, b, w.y);
  var out = vec4<f32>(0.0);
  if (v.a > 0.0) { out = vec4<f32>(clamp(v.rgb / v.a, vec3<f32>(0.0), vec3<f32>(1.0)), clamp(v.a, 0.0, 1.0)); }
  textureStore(dst, g, out);
}
`
