export const MAX_BOARDS = 16

export const DISPLAY = `
struct View {
  viewport: vec2<f32>,
  canvas: vec2<f32>,
  pan: vec2<f32>,
  zoom: f32,
  dpr: f32,
  selMin: vec2<f32>,
  selMax: vec2<f32>,
  cursor: vec2<f32>,
  cursorRadius: f32,
  time: f32,
  background: vec4<f32>,
  hasSelection: u32,
  showCursor: u32,
  showLine: u32,
  selView: u32,
  lineA: vec2<f32>,
  lineB: vec2<f32>,
  selOffset: vec2<f32>,
  rot: vec2<f32>,
  region: vec4<f32>,
  scale: f32,
  tipCos: f32,
  tipSin: f32,
  tipRound: f32,
  selM: vec4<f32>,
  selT: vec2<f32>,
  selXf: u32,
  viewFlags: u32,
  checker: vec4<f32>,
  ovM: vec4<f32>,
  ovT: vec2<f32>,
  ovOpacity: f32,
  ovFlags: u32,
  ovClip: vec4<f32>,
  boards: array<vec4<f32>, ${MAX_BOARDS}>,
}

@group(0) @binding(0) var image: texture_2d<f32>;
@group(0) @binding(1) var smp: sampler;
@group(0) @binding(2) var<uniform> V: View;
@group(0) @binding(3) var sel: texture_2d<f32>;

struct ColorXf {
  r0: vec4<f32>,
  r1: vec4<f32>,
  r2: vec4<f32>,
  on: vec4<u32>,
  lut: array<vec4<f32>, 256>,
  p0: vec4<f32>,
  p1: vec4<f32>,
  p2: vec4<f32>,
  pm: vec4<u32>,
}

@group(0) @binding(4) var<uniform> X: ColorXf;
@group(0) @binding(5) var<storage, read> proofNodes: array<vec4<f32>>;

fn lutNode(x: u32, y: u32, z: u32) -> vec4<f32> {
  let n = X.pm.y;
  return proofNodes[(z * n + y) * n + x];
}

fn lutPath(p0: vec4<f32>, p1: vec4<f32>, p2: vec4<f32>, p3: vec4<f32>, w: vec3<f32>) -> vec4<f32> {
  return p0 + (p1 - p0) * w.x + (p2 - p1) * w.y + (p3 - p2) * w.z;
}

fn proofLut(c: vec3<f32>) -> vec4<f32> {
  let n = X.pm.y;
  let p = clamp(c, vec3<f32>(0.0), vec3<f32>(1.0)) * f32(n - 1u);
  let x = min(u32(floor(p.x)), n - 2u);
  let y = min(u32(floor(p.y)), n - 2u);
  let z = min(u32(floor(p.z)), n - 2u);
  let f = p - vec3<f32>(f32(x), f32(y), f32(z));
  let p000 = lutNode(x, y, z);
  let p111 = lutNode(x + 1u, y + 1u, z + 1u);
  if (f.x >= f.y && f.y >= f.z) { return lutPath(p000, lutNode(x + 1u, y, z), lutNode(x + 1u, y + 1u, z), p111, f.xyz); }
  if (f.x >= f.z && f.z >= f.y) { return lutPath(p000, lutNode(x + 1u, y, z), lutNode(x + 1u, y, z + 1u), p111, f.xzy); }
  if (f.z >= f.x && f.x >= f.y) { return lutPath(p000, lutNode(x, y, z + 1u), lutNode(x + 1u, y, z + 1u), p111, f.zxy); }
  if (f.y >= f.x && f.x >= f.z) { return lutPath(p000, lutNode(x, y + 1u, z), lutNode(x + 1u, y + 1u, z), p111, f.yxz); }
  if (f.y >= f.z && f.z >= f.x) { return lutPath(p000, lutNode(x, y + 1u, z), lutNode(x, y + 1u, z + 1u), p111, f.yzx); }
  return lutPath(p000, lutNode(x, y, z + 1u), lutNode(x, y + 1u, z + 1u), p111, f.zyx);
}

fn docLinear(v: f32, c: u32) -> f32 {
  let p = clamp(v, 0.0, 1.0) * 255.0;
  let i = min(u32(floor(p)), 255u);
  let j = min(i + 1u, 255u);
  return mix(X.lut[i][c], X.lut[j][c], p - f32(i));
}

fn srgbEncode(l: f32) -> f32 {
  let v = clamp(l, 0.0, 1.0);
  if (v <= 0.0031308) { return 12.92 * v; }
  return 1.055 * pow(v, 1.0 / 2.4) - 0.055;
}

fn srgbDecode(v: f32) -> f32 {
  let c = clamp(v, 0.0, 1.0);
  if (c <= 0.04045) { return c / 12.92; }
  return pow((c + 0.055) / 1.055, 2.4);
}

fn proofed(c: vec3<f32>) -> vec3<f32> {
  if (X.pm.x == 1u) {
    let l = vec3<f32>(srgbDecode(c.r), srgbDecode(c.g), srgbDecode(c.b));
    return vec3<f32>(srgbEncode(dot(X.p0.xyz, l)), srgbEncode(dot(X.p1.xyz, l)), srgbEncode(dot(X.p2.xyz, l)));
  }
  if (X.pm.x == 2u) {
    return pow(clamp(c, vec3<f32>(0.0), vec3<f32>(1.0)), vec3<f32>(X.p0.x));
  }
  return c;
}

fn toDisplay(c: vec3<f32>) -> vec3<f32> {
  if (X.pm.y != 0u) {
    let o = proofLut(c);
    if (X.pm.z != 0u && o.w >= 0.5) { return vec3<f32>(128.0 / 255.0); }
    if (X.pm.x == 3u) { return clamp(o.rgb, vec3<f32>(0.0), vec3<f32>(1.0)); }
  }
  if (X.on.x == 0u) { return proofed(c); }
  let l = vec3<f32>(docLinear(c.r, 0u), docLinear(c.g, 1u), docLinear(c.b, 2u));
  return proofed(vec3<f32>(srgbEncode(dot(X.r0.xyz, l)), srgbEncode(dot(X.r1.xyz, l)), srgbEncode(dot(X.r2.xyz, l))));
}

fn selectedAt(doc: vec2<f32>) -> bool {
  var q = vec2<i32>(floor(doc - V.selOffset));
  if (V.selXf != 0u) {
    q = vec2<i32>(floor(vec2<f32>(V.selM.x * doc.x + V.selM.z * doc.y + V.selT.x, V.selM.y * doc.x + V.selM.w * doc.y + V.selT.y)));
  }
  if (any(q < vec2<i32>(V.selMin)) || any(q >= vec2<i32>(V.selMax))) { return false; }
  return textureLoad(sel, q - vec2<i32>(V.selMin), 0).r >= 0.5;
}

struct Out {
  @builtin(position) position: vec4<f32>,
}

@vertex
fn vs(@builtin(vertex_index) i: u32) -> Out {
  var xy = array<vec2<f32>, 3>(vec2<f32>(-1.0, -1.0), vec2<f32>(3.0, -1.0), vec2<f32>(-1.0, 3.0));
  var o: Out;
  o.position = vec4<f32>(xy[i], 0.0, 1.0);
  return o;
}

fn under(doc: vec2<f32>, screen: vec2<f32>) -> vec3<f32> {
  let n = u32(V.checker.w);
  if (n == 0u || n > ${MAX_BOARDS}u) { return checker(screen); }
  for (var i = 0u; i < n; i++) {
    let r = V.boards[i];
    if (all(doc >= r.xy) && all(doc < r.xy + r.zw)) { return checker(screen); }
  }
  return V.background.rgb;
}

fn checker(screen: vec2<f32>) -> vec3<f32> {
  if (V.checker.x <= 0.0) { return vec3<f32>(V.checker.y); }
  let cell = floor(screen / (V.checker.x * V.dpr));
  let odd = (i32(cell.x) + i32(cell.y)) & 1;
  return select(vec3<f32>(V.checker.y), vec3<f32>(V.checker.z), odd == 1);
}

fn loadDoc(q: vec2<i32>) -> vec4<f32> {
  let c = textureLoad(image, clamp(q, vec2<i32>(0), vec2<i32>(V.region.zw) - vec2<i32>(1)), 0);
  return vec4<f32>(c.rgb * c.a, c.a);
}

fn sampleDoc(doc: vec2<f32>) -> vec4<f32> {
  let at = doc / V.scale - V.region.xy;
  if (V.zoom * V.dpr >= 1.0) {
    if ((V.viewFlags & 2u) != 0u) {
      let texel = vec2<i32>(floor(at));
      return textureLoad(image, clamp(texel, vec2<i32>(0), vec2<i32>(V.region.zw) - vec2<i32>(1)), 0);
    }
    let m = V.zoom * V.dpr * V.scale;
    let t = at - vec2<f32>(0.5);
    let i = floor(t);
    let w = clamp((t - i - vec2<f32>(0.5)) * m + vec2<f32>(0.5), vec2<f32>(0.0), vec2<f32>(1.0));
    let q = vec2<i32>(i);
    let top = mix(loadDoc(q), loadDoc(q + vec2<i32>(1, 0)), w.x);
    let bottom = mix(loadDoc(q + vec2<i32>(0, 1)), loadDoc(q + vec2<i32>(1, 1)), w.x);
    let p = mix(top, bottom, w.y);
    if (p.a <= 0.0) { return vec4<f32>(0.0); }
    return vec4<f32>(p.rgb / p.a, p.a);
  }
  let footprint = 1.0 / (V.zoom * V.dpr * V.scale);
  let size = vec2<f32>(textureDimensions(image));
  let uv = at / size;
  let d = vec2<f32>(footprint * 0.25) / size;
  var sum = vec4<f32>(0.0);
  sum += textureSampleLevel(image, smp, uv + vec2<f32>(-d.x, -d.y), 0.0);
  sum += textureSampleLevel(image, smp, uv + vec2<f32>(d.x, -d.y), 0.0);
  sum += textureSampleLevel(image, smp, uv + vec2<f32>(-d.x, d.y), 0.0);
  sum += textureSampleLevel(image, smp, uv + vec2<f32>(d.x, d.y), 0.0);
  return sum * 0.25;
}

fn ants(screen: vec2<f32>) -> f32 {
  let shift = V.time * 8.0;
  let cell = floor(screen / (4.0 * V.dpr) + vec2<f32>(shift, -shift));
  return select(0.0, 1.0, ((i32(cell.x) + i32(cell.y)) & 1) == 0);
}

@fragment
fn fs(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
  let screen = position.xy;
  let mid = V.viewport * 0.5;
  let off = screen - mid;
  let turned = vec2<f32>(V.rot.x * off.x + V.rot.y * off.y, -V.rot.y * off.x + V.rot.x * off.y);
  let flat = mid + vec2<f32>(select(turned.x, -turned.x, (V.viewFlags & 1u) != 0u), turned.y);
  let doc = (flat - V.pan) / (V.zoom * V.dpr);
  var color = V.background.rgb;
  if (all(doc >= vec2<f32>(0.0)) && all(doc < V.canvas)) {
    let src = sampleDoc(doc);
    color = mix(under(doc, screen), toDisplay(src.rgb), src.a);
    if (V.selView != 0u) {
      var s = 0.0;
      let q = vec2<i32>(floor(doc - V.selOffset));
      if (V.hasSelection != 0u && all(q >= vec2<i32>(V.selMin)) && all(q < vec2<i32>(V.selMax))) {
        s = textureLoad(sel, q - vec2<i32>(V.selMin), 0).r;
      }
      if (V.selView == 1u) {
        color = mix(color, color * 0.5 + vec3<f32>(0.5, 0.0, 0.0), 1.0 - s);
      } else if (V.selView == 2u) {
        color = color * s;
      } else if (V.selView == 3u) {
        color = mix(vec3<f32>(1.0), color, s);
      } else if (V.selView == 4u) {
        color = vec3<f32>(s);
      } else if (V.selView == 5u) {
        color = mix(checker(screen), color, 0.5 + 0.5 * s);
      } else {
        color = mix(checker(screen), color, s);
      }
    }
    if ((V.ovFlags & 1u) != 0u && ((V.ovFlags & 2u) == 0u || length(screen - V.ovClip.xy) <= V.ovClip.z)) {
      let s = vec2<f32>(V.ovM.x * doc.x + V.ovM.z * doc.y + V.ovT.x, V.ovM.y * doc.x + V.ovM.w * doc.y + V.ovT.y);
      let at = s / V.scale - V.region.xy;
      if (all(s >= vec2<f32>(0.0)) && all(s < V.canvas) && all(at >= vec2<f32>(0.0)) && all(at < V.region.zw)) {
        let o = sampleDoc(s);
        var oc = toDisplay(o.rgb);
        if ((V.ovFlags & 4u) != 0u) { oc = vec3<f32>(1.0) - oc; }
        color = mix(color, oc, V.ovOpacity * o.a);
      }
    }
  }
  if (V.hasSelection != 0u && V.selView == 0u) {
    let step = 1.0 / (V.zoom * V.dpr);
    let lo = (V.selMin + V.selOffset - vec2<f32>(1.0)) * V.zoom * V.dpr + V.pan;
    let hi = (V.selMax + V.selOffset + vec2<f32>(1.0)) * V.zoom * V.dpr + V.pan;
    if (V.selXf != 0u || (all(flat >= lo) && all(flat <= hi))) {
      let here = selectedAt(doc);
      let onEdge = here != selectedAt(doc + vec2<f32>(step, 0.0)) || here != selectedAt(doc + vec2<f32>(0.0, step)) || here != selectedAt(doc + vec2<f32>(step, step));
      if (onEdge) { color = vec3<f32>(ants(screen)); }
    }
  }
  if (V.showCursor != 0u) {
    let r = max(V.cursorRadius * V.zoom * V.dpr, 2.0 * V.dpr);
    var dist = abs(length(screen - V.cursor) - r);
    if (V.tipRound > 0.0 && V.tipRound < 1.0) {
      let o = screen - V.cursor;
      let u = o.x * V.tipCos - o.y * V.tipSin;
      let w = (o.x * V.tipSin + o.y * V.tipCos) / V.tipRound;
      let g = max(length(vec2<f32>(u, w)), 1e-3);
      let grad = length(vec2<f32>(u, w / V.tipRound)) / g;
      dist = abs(g - r) / max(grad, 1e-3);
    }
    if (dist < 0.75 * V.dpr) { color = vec3<f32>(1.0) - color; }
    if (dist >= 0.75 * V.dpr && dist < 1.5 * V.dpr) { color = mix(color, vec3<f32>(0.0), 0.35); }
  }
  if (V.showLine != 0u) {
    let ab = V.lineB - V.lineA;
    let len2 = max(dot(ab, ab), 1e-6);
    let t = clamp(dot(screen - V.lineA, ab) / len2, 0.0, 1.0);
    let dist = length(screen - (V.lineA + ab * t));
    if (dist < 0.8 * V.dpr) { color = vec3<f32>(1.0) - color; }
    let ends = min(length(screen - V.lineA), length(screen - V.lineB));
    if (abs(ends - 3.0 * V.dpr) < 0.8 * V.dpr) { color = vec3<f32>(1.0) - color; }
  }
  return vec4<f32>(color, 1.0);
}
`
