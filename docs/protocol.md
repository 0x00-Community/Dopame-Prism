# Wire protocol v1 (page ↔ Backend ↔ native worker)

Normative for `native/` (C++17 worker), `apps/editor-backend` and `apps/editor-ui`. Implements SPEC-06 (control plane), SPEC-03 M1 / SPEC-07 M2 (pixels never travel in JSON), SPEC-02 (transactions). Schemas: `packages/contracts/`.

## 1. Transport

| Hop | Transport | Framing |
|---|---|---|
| page → Backend | `POST /rpc` over the runtime-forwarded unix socket | request and response bodies are one **HTTP frame body** |
| Backend → worker | child process stdin / stdout (private pipes, SPEC-06 M5) | **frame** |
| worker stderr | log lines, forwarded to the Backend log | text |

**Frame** (all integers little-endian):

```
u32 magic      0x31465044  ("DPF1")
u32 json_len   ≤ 16 MiB
u32 bin_len    ≤ 256 MiB
json_len bytes UTF-8 JSON (control message)
bin_len  bytes binary payload (pixels, PNG, …), may be empty
```

**HTTP frame body** (page ↔ Backend): `u32 json_len | json | bin` (no magic, no `bin_len`: the rest of the body is `bin`). Responses use `content-type: application/x-dopame-frame`.

The worker answers requests strictly in order on one stdout; the Backend keeps a FIFO of pending requests. The worker never writes anything but frames to stdout. It exits with code 0 when stdin reaches EOF (ARCH ADR-005: no `setsid`, exit on EOF) and flushes its journal before exiting.

## 2. Control envelope

Request:

```json
{ "protocol_version": "1.0", "request_id": "r17", "session_id": "s1", "method": "edit.commit",
  "trace_id": "t-…", "deadline_ms": 5000, "idempotency_key": "tx-…", "payload": { } }
```

Response:

```json
{ "protocol_version": "1.0", "request_id": "r17", "trace_id": "t-…", "ok": true, "result": { }, "worker_ms": 0.42 }
{ "protocol_version": "1.0", "request_id": "r17", "trace_id": "t-…", "ok": false,
  "error": { "code": "REVISION_CONFLICT", "message": "…", "retryable": false } }
```

`worker_ms` is the time the worker spent on the request (SPEC-12 M1 span). Error codes (SPEC-06 M2, contracts `StatusCode`): `INVALID_ARGUMENT`, `NOT_FOUND`, `REVISION_CONFLICT`, `PERMISSION_DENIED`, `OUT_OF_BUDGET`, `UNSUPPORTED`, `INTERRUPTED`, `DEADLINE_EXCEEDED`, `INTERNAL_ERROR`. Unknown methods → `UNSUPPORTED`. Unknown `protocol_version` → `UNSUPPORTED` and nothing else happens.

Side-effecting methods (`document.create`, `document.open_png`, `edit.commit`, `edit.undo`, `edit.redo`) honour `idempotency_key`: the worker keeps the last 256 keys with their responses; a repeated key returns the stored response (and binary) without applying anything again (SPEC-06 M4). A request whose `deadline_ms` (relative, measured from when the worker read the frame) has passed before it starts is answered with `DEADLINE_EXCEEDED` and has no effect.

## 3. Methods

| Method | Payload | Result | Binary |
|---|---|---|---|
| `session.handshake` | `{client, protocol_versions: ["1.0"]}` | `{protocol_version, worker_version, capabilities[], limits{max_json, max_bin, tile_size, max_canvas}, endianness: "little", simd, threads}` | — |
| `document.create` | `{name, width, height, background: "white" \| "transparent" \| [r,g,b,a]}` | snapshot | — |
| `document.open_png` | `{name}` | snapshot | in: PNG bytes |
| `document.snapshot` | `{document_id}` | snapshot | — |
| `document.close` | `{document_id}` | `{}` | — |
| `document.export_png` | `{document_id}` | `{width, height, bytes}` | out: PNG of the composite |
| `layer.read` | `{document_id, layer_id, rect{x,y,w,h}}` | `{rect, stride, format: "rgba8", alpha: "straight", generation}` | out: RGBA8 rows of `rect ∩ canvas` (`rect` in the result is the clipped one; `stride = w*4`) |
| `composite.read` | `{document_id, rect}` | same as `layer.read` (without `generation`) | out: RGBA8 composite (§6) |
| `layer.thumbnail` | `{document_id, layer_id, max: 64}` | `{width, height}` | out: RGBA8, aspect-fit into `max × max`, box filtered |
| `edit.validate` | `{document_id, transaction}` | `{warnings[]}` or error | — |
| `edit.commit` | `{document_id, transaction}` | receipt | in: op binaries (see `image.place`) |
| `edit.undo` / `edit.redo` | `{document_id, expected_revision}` | receipt | — |
| `history.list` | `{document_id}` | `{entries: [{transaction_id, label, revision, origin}], cursor}` | — |
| `job.cancel` | `{job_id}` | `{cancelled: false}` (no long jobs yet) | — |
| `capabilities.list` | `{}` | `{methods[], ops[], blend_modes[]}` | — |

**Snapshot** (Document IR, SPEC-01; `packages/contracts/document-ir.schema.json` plus product fields):

```json
{ "schema_version": "1.0", "document_id": "D1", "name": "Untitled-1", "revision": 3,
  "width": 1920, "height": 1080, "working_color_space": "srgb",
  "color": { "transfer": "srgb", "alpha_mode": "straight", "pixel_format": "rgba8", "blend_space": "srgb-nonlinear" },
  "nodes": [ { "id": "L1", "kind": "raster", "parent_id": null, "name": "Background", "visible": true,
               "opacity": 1, "blend_mode": "normal", "generation": 4, "bounds": {"x":0,"y":0,"w":1920,"h":1080} } ] }
```

`nodes` is bottom-to-top. IDs are opaque strings issued by the worker (`L<n>` for layers, `D<n>` for documents) and never reused within a worker session. `generation` increases whenever the layer's pixels change. `bounds` is the bounding box of non-transparent pixels (empty layer: `w = h = 0`).

**Transaction** (SPEC-02; `edit-transaction.schema.json`):

```json
{ "schema_version": "1.0", "transaction_id": "tx-…", "document_id": "D1", "expected_revision": 3, "origin": "human",
  "label": "Brush Tool",
  "policy": { "principal": "user", "scopes": ["document:write"], "approved": true },
  "operations": [ { "op": "stroke.apply", "target_id": "L2", "args": { } } ] }
```

`expected_revision ≠ revision` → `REVISION_CONFLICT`. Operations apply in order and atomically: if any fails, the document is unchanged (SPEC-02 M3). A principal without `document:write` → `PERMISSION_DENIED`. `origin: "agent"` requires `approved: true` (SPEC-08 M3), else `PERMISSION_DENIED`.

**Receipt** (SPEC-02 M5):

```json
{ "transaction_id": "tx-…", "revision": 4, "journal_id": "j-4",
  "affected": { "objects": ["L2"], "created": ["L3"], "deleted": [], "structure": false,
                "rects": [ { "layer_id": "L2", "x": 100, "y": 80, "w": 64, "h": 64 } ] },
  "snapshot": { } }
```

`structure: true` when layer order, names, visibility, opacity, blend mode or the layer set changed. `rects` lists, per layer, the bounding rect of pixels that may have changed (so the page re-reads only those). `snapshot` is always included (it is small).

## 4. Operations

| op | target | args | binary |
|---|---|---|---|
| `layer.create` | — | `{name, index?, fill?: [r,g,b,a]}` (index counts from the bottom; default: above the top) | — |
| `layer.delete` | layer | `{}` (the last layer cannot be deleted → `INVALID_ARGUMENT`) | — |
| `layer.duplicate` | layer | `{name?}` (copy placed directly above) | — |
| `layer.rename` | layer | `{name}` | — |
| `layer.opacity.set` | layer | `{opacity}` 0..1 | — |
| `layer.visibility.set` | layer | `{visible}` | — |
| `layer.blend.set` | layer | `{mode}` (§6) | — |
| `layer.reorder` | layer | `{index}` | — |
| `layer.translate` | layer | `{dx, dy}` integers; pixels moved outside the canvas are dropped | — |
| `layer.merge_down` | layer | `{}` composites the layer onto the one below with its opacity and blend mode, then deletes it | — |
| `stroke.apply` | layer | §5 | — |
| `fill.apply` | layer | `{color: [r,g,b,a], rect?}` (no `rect` = whole layer); normal source-over of the colour | — |
| `pixels.clear` | layer | `{rect?}` | — |
| `image.place` | — | `{name, x, y, index?, binary_index: 0}` new layer from a PNG in the request binary | PNG |
| `fill.flood` | layer | `{x, y, color: [r,g,b,a], tolerance: 0..255, contiguous: true, sample: "layer" \| "composite", clip?}` §5.1 | — |
| `gradient.apply` | layer | `{kind: "linear" \| "radial", x0, y0, x1, y1, from: [r,g,b,a], to: [r,g,b,a], opacity: 0..1, clip?}` §5.2 | — |
| `canvas.resize` | — (document) | `{width, height, anchor: [ax, ay], fill?: [r,g,b,a]}` §5.3 | — |
| `image.resize` | — (document) | `{width, height, resample: "nearest" \| "bilinear" \| "bicubic"}` §5.4 | — |
| `layer.transform` | layer | `{matrix: [a, b, c, d, e, f], resample: "nearest" \| "bilinear" \| "bicubic"}` §5.5 | — |

Colours are 8-bit sRGB-encoded integers `0..255`; alpha in colours is `0..255` too. Rects are document pixels, `{x, y, w, h}`, clipped to the canvas. Several ops with binaries in one request: the binary is `u32 count | (u32 len | bytes) × count`; with one binary op the binary is just that PNG (`binary_index` 0).

## 5. Brush and eraser (`stroke.apply`)

```json
{ "tool": "brush" | "eraser", "color": [r,g,b], "size": 30, "hardness": 0.8, "opacity": 1, "flow": 1,
  "clip": {"x":…, "y":…, "w":…, "h":…} | null, "dabs": [x0, y0, x1, y1, …] }
```

The page generates the dab centres (document pixels, float) from pointer input and sends the same list it used for the live preview, so CPU and GPU results come from identical input. This is the CPU reference (golden) semantics; the WGSL path (`apps/editor-ui/src/gpu/`) must match it within ±1 per 8-bit channel.

For each pixel with centre `p = (x + 0.5, y + 0.5)` inside `clip` (if given) and inside the canvas:

```
r      = max(size / 2, 0.5)
inner  = min(hardness, max(0, 1 - 1 / r))          // at least ~1 px of antialiased edge
a(d)   = d >= 1 ? 0 : d <= inner ? 1 : 1 - smoothstep01((d - inner) / (1 - inner))
         smoothstep01(t) = t*t*(3 - 2t)
M      = 1 - Π over dabs i of (1 - flow * a(|p - c_i| / r))     // order-independent
S      = M * opacity
```

Applied to the target layer pixel (`C_l`, `A_l` straight alpha, all channels as `v/255` floats):

```
brush:  A = S + A_l (1 - S);  C = A > 0 ? (C_b S + C_l A_l (1 - S)) / A : 0
eraser: A = A_l (1 - S);      C = C_l
store:  v8 = floor(clamp(v, 0, 1) * 255 + 0.5)
```

Pixels with `S == 0` are left bit-identical. Compute in 32-bit float (`float`) in the order written, so CPU and GPU agree.

### 5.1 Paint bucket (`fill.flood`)

Seed pixel `(x, y)` (integer document pixels; outside the canvas → `INVALID_ARGUMENT`). The reference colour is the seed pixel of the `sample` source (`layer`: the target layer; `composite`: the composite of all visible layers, §6). A pixel matches when `max(|R-Rs|, |G-Gs|, |B-Bs|, |A-As|) <= tolerance` (8-bit values, straight alpha) — Photoshop's per-channel tolerance. `contiguous: true` fills the 4-connected region of matching pixels containing the seed; `false` fills every matching pixel. Only pixels inside `clip` (if given) are tested and filled. Each filled pixel gets the colour composited source-over with alpha `color[3]/255` (same arithmetic as `fill.apply`). `affected.rects` is the bounding box of filled pixels.

### 5.2 Gradient (`gradient.apply`)

For each pixel centre `p = (x+0.5, y+0.5)` inside `clip` (if given) and the canvas: `linear`: `t = clamp(dot(p - a, b - a) / |b - a|², 0, 1)`; `radial`: `t = clamp(|p - a| / |b - a|, 0, 1)` with `a = (x0, y0)`, `b = (x1, y1)`; `|b - a| = 0` → `INVALID_ARGUMENT`. The gradient colour is `mix(from, to, t)` per channel in 8-bit sRGB-encoded straight alpha (as floats `v/255`), then composited source-over onto the layer with alpha `g_a * opacity`, using the brush formula of §5 with `S = g_a * opacity` and `C_b = g_rgb`. Store as in §5.

### 5.3 Canvas size (`canvas.resize`)

New canvas `width × height` (1..16384). `anchor` is `[ax, ay]` with each in `{0, 0.5, 1}` (Photoshop's 3×3 anchor grid: 0 = left/top, 0.5 = centre, 1 = right/bottom). Every layer's pixels move by `dx = round((width - W) * ax)`, `dy = round((height - H) * ay)` (W, H the old size); pixels outside the new canvas are dropped. Newly exposed area is transparent, except on the bottom layer when `fill` is given (the page sends the background colour when the bottom layer is the opaque Background, as Photoshop does). The receipt has `structure: true` and full-canvas rects for every layer.

### 5.4 Image size (`image.resize`)

Resamples every layer to `width × height` (1..16384). Sampling is in premultiplied alpha (straight colours are premultiplied before filtering and divided after, so transparent edges do not darken), at pixel centres: source coordinate `u = (x + 0.5) * W / width - 0.5`. `nearest`: the source pixel containing the sample point. `bilinear`: 2×2 tent, clamp to edge. `bicubic`: Catmull-Rom (a = -0.5) 4×4, clamp to edge, result clamped to 0..1. When downscaling by more than 2× in a direction, `bilinear` and `bicubic` widen the kernel by the scale factor (area-averaging) so the result does not alias. Round as in §5. Receipt as in §5.3.

### 5.5 Free transform (`layer.transform`)

`matrix` maps layer (source) document coordinates to destination document coordinates: `x' = a x + c y + e`, `y' = b x + d y + f` (the canvas 2D `setTransform` order). Each destination pixel centre `p' = (x' + 0.5, y' + 0.5)` inside the canvas is mapped back with the inverse matrix to `p`, and the source is sampled at `p - (0.5, 0.5)` with the §5.4 kernels in premultiplied alpha (outside the source canvas is transparent). When the transform shrinks by more than 2× along a source axis (per the matrix's singular values), `bilinear`/`bicubic` widen the kernel accordingly. Destination pixels whose source falls entirely outside the old layer become transparent; the layer is replaced by the result (pixels transformed off-canvas are dropped, as `layer.translate` does). A singular matrix (|det| < 1e-8) → `INVALID_ARGUMENT`. `affected.rects`: the union of the old layer bounds and the transformed bounds.

## 6. Compositing (display and export)

Layers are composited bottom to top, starting from transparent, in straight-alpha sRGB-encoded values (`blend_space: "srgb-nonlinear"`, the Photoshop default; declared in the snapshot so SPEC-04 M3's "declared space" holds). For a source pixel `(Cs, as)` with `as = A_layer * opacity` over the backdrop `(Cb, ab)`, per the W3C Compositing and Blending Level 1 formulas:

```
Cs' = (1 - ab) Cs + ab B(Cb, Cs)
ao  = as + ab (1 - as)
Co  = ao > 0 ? (as Cs' + ab Cb (1 - as)) / ao : 0
```

`B` for the supported modes: `normal` (Cs), `multiply`, `screen`, `overlay`, `darken`, `lighten`, `color-dodge`, `color-burn`, `hard-light`, `soft-light`, `difference`, `exclusion` (W3C definitions), and `linear-dodge` (`min(1, Cb + Cs)`). Hidden layers and layers with opacity 0 are skipped.

## 7. Undo, history and journal

Each committed transaction is one history entry. Undo restores the exact pre-transaction pixels (copy-on-write tile snapshots) and structure; redo reapplies the stored result. A new commit after an undo drops the redo branch. `history.list` returns entries and the cursor (number of applied entries). Undo/redo also bump `revision` (the revision always increases; it is never reused). Undo receipts carry `affected` like commits.

The journal (SPEC-10 M1) appends every committed transaction (control JSON plus the SHA-256 of each written tile) to `<data-dir>/journal/<document_id>.wal` and flushes (`fsync`) before the receipt is sent. `<data-dir>` comes from the worker's `--data-dir` argument (the Backend passes `ACDE_APP_DATA` or a temp directory). Recovery from the journal is not implemented in v1.

## 8. Limits

Tile size 256 (internal storage, sparse: missing tile = transparent). Canvas up to 16384 × 16384. `max_json` 16 MiB, `max_bin` 256 MiB. The page keeps every HTTP request body ≤ 64 MiB (PLATFORM-BASELINE PC-IPC-01, G18).
