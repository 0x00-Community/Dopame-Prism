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

Side-effecting methods (`document.create`, `document.open_png`, `document.open`, `document.export`, `asset.begin`, `asset.commit`, `edit.commit`, `edit.undo`, `edit.redo`) honour `idempotency_key`: the worker keeps the last 256 keys with their responses; a repeated key returns the stored response (and binary) without applying anything again (SPEC-06 M4). A request whose `deadline_ms` (relative, measured from when the worker read the frame) has passed before it starts is answered with `DEADLINE_EXCEEDED` and has no effect.

## 3. Methods

| Method | Payload | Result | Binary |
|---|---|---|---|
| `session.handshake` | `{client, protocol_versions: ["1.0"]}` | `{protocol_version, worker_version, capabilities[], limits{max_json, max_bin, tile_size, max_canvas, chunk_bytes, max_chunk, max_asset}, endianness: "little", simd, threads}` | — |
| `document.create` | `{name, width, height, background: "white" \| "transparent" \| [r,g,b,a]}` | snapshot | — |
| `document.duplicate` | `{document_id, name?}` (Image ▸ Duplicate; default name `<name> copy`) | snapshot of a new document with the source's current state (tiles shared copy-on-write) and a fresh history, journaled like a new document | — |
| `document.open_png` | `{name}` | snapshot | in: PNG bytes (small files only; the page uses `document.open` for every file) |
| `document.open` | `{name, asset_id}` | snapshot, plus `import_report` for PSD (§3.2) | — (the pixels come from a committed asset, PNG, JPEG or PSD/PSB, §3.1) |
| `document.snapshot` | `{document_id}` | snapshot | — |
| `document.close` | `{document_id}` | `{}` | — (also deletes the document's journal and tile pack, §7) |
| `journal.list` | `{}` | `{journals: [{journal_id, name, revision, width, height, time_ms, records, bytes, recoverable}]}` | — (journals of documents that are not open, e.g. left by a crashed worker, §7) |
| `document.recover` | `{journal_id}` | snapshot (new `document_id`) plus `recovery: {journal_id, restored_revision, records, discarded_bytes, tiles, history: "not restored"}` | — (§7) |
| `journal.discard` | `{journal_id}` | `{}` | — |
| `document.export_png` | `{document_id}` | `{width, height, bytes}` | out: PNG of the composite (≤ `max_bin`) |
| `document.export` | `{document_id, format: "png" \| "jpeg" \| "psd", quality?: 1..100 (default 90), name?}` | AssetRef plus `{width, height, format}`, plus `export_report` for PSD (§3.2) | — (read the bytes with `asset.read`, §3.1) |
| `asset.begin` | `{name?, mime?, size, chunk_bytes?}` | `{asset_id, chunk_bytes, chunks, lease_ms}` | — |
| `asset.chunk` | `{asset_id, offset, sha256?}` | `{asset_id, received, size}` | in: the chunk's bytes |
| `asset.commit` | `{asset_id, chunks_sha256?, sha256?}` | AssetRef | — |
| `asset.read` | `{asset_id, offset, length ≤ max_chunk}` | `{asset_id, offset, length, size}` | out: `length` bytes from `offset` |
| `asset.release` / `asset.abort` | `{asset_id}` | `{}` | — |
| `layer.read` | `{document_id, layer_id, rect{x,y,w,h}, level?: 0..4, channel?: "pixels" \| "shadow" \| "stroke" \| "fill"}` (`channel` reads a derived effect raster of §5.12 instead of the layer's pixels; one the layer does not have reads as transparent) | `{rect, stride, format: "rgba8", alpha: "straight", generation, level}` | out: RGBA8 rows of `rect ∩ canvas` (`rect` in the result is the clipped one; `stride = w*4`). With `level` L > 0, `rect` and the canvas are in level-L pixels (`ceil(width / 2^L)` × `ceil(height / 2^L)`) and each pixel is the box average of its 2^L × 2^L block inside the canvas: `a = round(Σa / n)`, `c = round(Σ(c·a) / Σa)` (premultiplied), `(0,0,0,0)` when `Σa = 0` |
| `composite.histogram` | `{document_id}` | `{r, g, b, l}`: four arrays of 256 counts over the level-0 composite (§6), pixels with alpha 0 skipped, `l = (299 R + 587 G + 114 B + 500) / 1000` | Composited in 512-row bands, binned in parallel 16-row chunks; the Histogram panel uses it instead of reading pixels |
| `composite.read` | `{document_id, rect, level?: 0..4}` | same as `layer.read` (without `generation`), plus `level` | out: RGBA8 composite (§6). At `level` L > 0, `rect` is in level-L pixels and each visible layer's level-L pixels (and enabled mask, `mask.read` level L) are composited, the same way the GPU display composites level-L pages. It is not a downscale of the level-0 composite. |
| `selection.read` | `{document_id, rect?}` | `{rect, stride, format: "r8", generation}` | out: 8-bit selection coverage rows of `rect ∩ canvas` (`stride = w`); no `rect` = the selection bounds; no selection → `rect` with `w = h = 0` and no bytes (§5.6) |
| `mask.read` | `{document_id, layer_id, rect?, level?: 0..4}` | `{rect, stride, format: "r8", generation, level}` | out: the layer mask's 8-bit values over `rect ∩ canvas` (`stride = w`), including the default value where nothing is stored; no `rect` = the whole canvas; no mask → `NOT_FOUND` (§5.8). `level` as for `layer.read`, value `round(Σm / n)` |
| `channel.read` | `{document_id, channel_id, rect?, level?: 0..4}` | `{rect, stride, format: "r8", generation, level}` | out: an alpha channel's 8-bit values (white = selected) over `rect ∩ canvas`, including its default where nothing is stored; read like `mask.read` (§5.15). Unknown id → `NOT_FOUND` |
| `layer.thumbnail` | `{document_id, layer_id, max: 64, channel?: "mask"}` | `{width, height}` | out: RGBA8, aspect-fit into `max × max`, box filtered |
| `edit.validate` | `{document_id, transaction}` | `{warnings[]}` or error | — |
| `edit.commit` | `{document_id, transaction}` | receipt | in: op binaries (see `image.place`). A transaction with `"amend": true` replaces the previous history step when that step has the same `label` and `origin` (a dialog previewing through commits): one undo then returns to the state before the first preview. The revision still advances and the journal records it as usual; the receipt has `amended: true\|false` |
| `edit.undo` / `edit.redo` | `{document_id, expected_revision}` | receipt | — |
| `history.list` | `{document_id}` | `{entries: [{transaction_id, label, revision, origin}], cursor, snapshots: [{index, name}]}` | — |
| `history.snapshot` | `{document_id, name?}` | like `history.list` (Photoshop's "Create new snapshot": keeps the current state, at most 64, not journaled) | — |
| `job.cancel` | `{job_id}` | `{cancelled: false}` (no long jobs yet) | — |
| `capabilities.list` | `{}` | `{methods[], ops[], blend_modes[]}` | — |

### 3.1 Assets (SPEC-07 data plane)

Files never travel in one request. The page streams them into the worker in chunks; the worker keeps each one as a file (an **asset**) and decodes or serves it from there. `AssetRef = {asset_id, name, mime, size, sha256}`; `sha256` is the SHA-256 of the whole file, computed by the worker.

Upload: `asset.begin {size, chunk_bytes}` → `asset.chunk` for every chunk (any order, any number in flight) → `asset.commit`. Then `document.open {asset_id}` or `image.place` with `args.asset_id`. Download: `document.export` → `asset.read` until `size` bytes → `asset.release`.

| Rule | Value |
|---|---|
| Chunk size | `chunk_bytes` between 64 KiB and `max_chunk` (16 MiB), default `chunk_bytes` (8 MiB). Chunk *i* starts at `i × chunk_bytes`; every chunk is exactly `chunk_bytes` long except the last. Another length or offset → `INVALID_ARGUMENT`. |
| Chunk checksum | `sha256` (hex) of the chunk's bytes, optional. A mismatch → `INTERRUPTED` (retryable): nothing is written, send the chunk again. A chunk sent twice with the same bytes is accepted again (a lost reply can be retried); with other bytes → `INVALID_ARGUMENT`. |
| Commit | Every chunk must have arrived, else `INVALID_ARGUMENT` naming the first missing offset. `chunks_sha256` (optional) is the SHA-256 of the concatenated raw 32-byte chunk digests in offset order, so the page can check the whole upload without hashing the file twice; `sha256` (optional) is the whole file. A mismatch of either → `INTERRUPTED`: upload the asset again. A committed asset is read-only. |
| Lease | An asset lives `lease_ms` (120 s) after its last use (`asset.*`, `document.open`, `image.place` with it); then it and its file are deleted and its id answers `NOT_FOUND`. `asset.release` deletes it at once; `asset.abort` is the same for an unfinished upload. |
| Budgets | One asset ≤ `max_asset` (4 GiB); at most 16 live assets and 8 GiB together; the disk must keep 256 MiB free after the upload. Otherwise `OUT_OF_BUDGET` at `asset.begin` (or at `document.export`). |
| Location | `<data-dir>/assets/<worker pid>/<asset_id>.part` while uploading, `.bin` once committed (fsync, then rename). The directory is removed when the worker exits; at start the worker removes the directories of worker pids that no longer run. Paths never appear on the wire (SPEC-08). |
| `image.place` | `args.asset_id` instead of a request binary: it must be the only binary op of the transaction and the request must carry no binary, else `INVALID_ARGUMENT`. |
| Formats | Decoding sniffs the bytes: PNG (signature) or JPEG (`FF D8 FF`); anything else → `INVALID_ARGUMENT`. Output is RGBA8 straight alpha, as everywhere. 16-bit PNG keeps the high byte; JPEG ignores EXIF orientation and has no CMYK. `document.export` JPEG has no alpha: the composite is flattened over white (`round((c·a + 255·(255 − a)) / 255)`), like Photoshop's Save As JPEG. |

**Snapshot** (Document IR, SPEC-01; `packages/contracts/document-ir.schema.json` plus product fields):

```json
{ "schema_version": "1.0", "document_id": "D1", "name": "Untitled-1", "revision": 3,
  "width": 1920, "height": 1080, "working_color_space": "srgb",
  "color": { "transfer": "srgb", "alpha_mode": "straight", "pixel_format": "rgba8", "blend_space": "srgb-nonlinear" },
  "nodes": [ { "id": "L1", "kind": "raster", "parent_id": null, "name": "Background", "visible": true,
               "opacity": 1, "blend_mode": "normal", "generation": 4, "bounds": {"x":0,"y":0,"w":1920,"h":1080} } ],
  "selection": null }
```

`selection` is `null` or `{"bounds": {x, y, w, h}, "generation": g}` (§5.6); `generation` increases whenever the selection changes (including undo/redo).

A raster node may carry `"mask": {"enabled": true, "default": 255, "generation": g}` (§5.8); absent = no mask. `nodes` is bottom-to-top. IDs are opaque strings issued by the worker (`L<n>` for layers, `D<n>` for documents) and never reused within a worker session. `generation` increases whenever the layer's pixels change. `bounds` is the bounding box of non-transparent pixels (empty layer: `w = h = 0`).

**Layer groups.** `kind` is `"raster"`, `"text"`, `"group"`, `"adjustment"` or `"shape"`. `parent_id` is `null` at the top level, otherwise the id of the enclosing group. The tree is stored in the flat bottom-to-top list: a group's node comes directly **above** its contents, and the contents (children and their subtrees) are contiguous right below it. Siblings keep their relative order. The worker checks this after every transaction; a violation is `INTERNAL_ERROR` and the transaction is not applied. A group node has no pixels and no mask. Its `bounds` is the union of the bounds of all the pixel layers inside it, and its `generation` does not change when its contents change. Its `blend_mode` is `"pass-through"` (the Photoshop default for new groups) or one of the §6 modes, which isolates the group (§6).

**Layer styles and fill.** Every node has `"fill"` (fill opacity 0..1, default 1): it scales the layer's own pixels but not its effects. A raster or text node may carry `"style"` (§5.12). Receipts list changed effect rasters as rects with `"channel": "shadow" | "stroke" | "fill"`.

**Adjustment layers.** A node with `"kind": "adjustment"` has no pixels (`bounds` is empty) and carries `"adjustment": {kind, ...params}` in the `adjust.apply` form of §5.7 (only the fields of its kind; `curves` also keeps its `points`). It adjusts everything composited below it within its group (§6). It is created with a reveal-all mask, which is painted, filled and adjusted like any layer mask (`channel: "mask"`); its opacity, blend mode and visibility work as for other layers.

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
                "rects": [ { "layer_id": "L2", "x": 100, "y": 80, "w": 64, "h": 64 } ], "selection": false },
  "snapshot": { } }
```

`structure: true` when layer order, names, visibility, opacity, blend mode or the layer set changed. `selection: true` when the document selection changed (the page then re-reads it with `selection.read`). `channels: true` when the alpha-channel list, a channel name or channel values changed; `channel_rects` lists `{channel_id, x, y, w, h}` per changed channel (§5.15). `rects` lists, per layer, the bounding rect of pixels that may have changed (so the page re-reads only those). `snapshot` is always included (it is small).

### 3.2 PSD / PSB

**Open.** `document.open` sniffs `8BPS`. It reads PSD (version 1) and PSB (version 2) in RGB or Grayscale at 8 or 16 bits per channel, with raw, RLE, ZIP and ZIP-with-prediction channels. Other modes or depths are refused with `INVALID_ARGUMENT` and a message that names them, as is a damaged or truncated file. Layer records become layers in the same order (the first record is the bottom layer):
- name (`luni` when present, otherwise the Pascal name read as MacRoman), position, pixels (cropped to the canvas), visibility;
- opacity = `opacity / 255` and fill = `fill / 255` (the `iOpa` block; 255 without one);
- blend mode (the 13 modes of §6; any other key becomes `normal`);
- user layer mask (channel −2: rect, default colour, disabled flag).

**Alpha channels and paths** (image resources): the composite's channels after the colour ones are named by resource 1045 (Unicode, NUL-terminated) or 1006 (Pascal, MacRoman); Photoshop names the merged transparency "Transparency" and resource 1053 gives it identifier 0. Those channels other than the transparency become alpha channels (§5.15) with their names; the rest of the composite is read as before. Path resources 2000–2997 become paths (§5.16) with the resource's name: 26-byte path records, subpath length records (0 closed, 3 open) followed by their knots (1/2, 4/5), each point (y, x) in 8.24 fixed point relative to the canvas.

Group records become group nodes (§3). A divider record (`lsct` 3) opens a group, and the folder record (`lsct` 1 or 2) that follows its children closes it and carries the group's name, visibility, opacity and blend key: `pass` → `"pass-through"`, any other key → that mode (unknown keys → `normal`, reported). A divider left open at the top is closed there and reported. Open/closed folder state is not kept. A PSD without layers opens as one `Background` layer from the composite image. 16-bit samples become `round(v · 255 / 65535)`.

**Export.** `document.export {format: "psd"}` writes a PSD, version 1, RGB 8-bit, with 4 channels and a negative layer count (the 4th composite channel is transparency). Each group is written as a divider record below its contents and a folder record (`lsct` 1, blend key `pass` for pass-through, its opacity and hidden flag) above them, as Photoshop does. Each other layer gets one record:
- rect = its pixel bounds ∩ canvas, channels −1, 0, 1, 2 (+ −2 for a mask), RLE compressed;
- blend key per §6, opacity `round(opacity · 255)`, the hidden flag;
- a MacRoman Pascal name plus `luni`.

Alpha channels (except Quick Mask) are written as composite channels after the 4th (transparency), RLE compressed, with resources 1006 and 1045 naming all extra channels ("Transparency" first, as Photoshop does) and 1053 giving identifiers 0, 1, 2, …; paths are written as resources 2000 + i named after the path, with a path fill rule record, an initial fill rule record, and per subpath its length record and knots (linked when the handles are opposite). Checked with psd-tools 1.11 (channels, names, decoded path records, composite alpha) and macOS ImageIO (composite alpha); not checked in Photoshop itself.

A mask is written with the rect of its stored tiles, its default colour and the disabled flag. The composite image is the §6 composite, **matted against white** like Photoshop's (`round((c·a + 255·(255 − a)) / 255)`, alpha in the 4th channel), and RLE compressed. Type layers are written as pixels. Opacity is stored in 8 bits, so a round trip rounds it to `k / 255`.

**Reports.** `import_report` and `export_report` are `{preserved: [string], degraded: [string], lost: [string]}` (STD-021): human-readable lines, each list capped at 40 with an "… and N more" line. Import reports these:
- degraded: unsupported group blend modes and unterminated groups, type layers, smart objects and fill layers kept as pixels, vector masks and clipping ignored, unsupported blend modes, cropped pixels, 16-bit and Grayscale conversion;
- adjustment layers (`levl` `curv` `brit`+`CgEd` `hue2` `blnc` `vibA` `expA` `mixr` `selc` `thrs` `post` `nvrt` `phfl` `blwh` `grdm`) become §5.7 adjustment layers; fill layers (`SoCo`, `GdFl`) become §5.17 fill layers; layer effects (`lfx2` / `lmfx`, single effects and the `*Multi` lists) become §5.12 styles. What maps only in part is degraded with the reason: per-channel Levels / Curves (only RGB is kept), Hue/Saturation Colorize and colour ranges, more than two gradient colour or opacity stops (end stops kept), a second effect of a kind, pattern overlay, gradient / pattern strokes, non-smooth bevel techniques, the effects master switch off, an effect scale other than 100 %;
- lost: Color Lookup and other adjustment kinds we do not have, unreadable blocks (with the reason).

Export reports type layers saved as pixels and a selection that is not saved. Fill opacity is read from and written to the `iOpa` block (it was folded into opacity before). Adjustment layers are written as layers without pixels carrying their block (Curves with both the points and the `Crv ` extra; Brightness/Contrast as `brit` plus the `CgEd` descriptor with `useLegacy: false`; Photo Filter version 2 with RGB components; Gradient Map with its two end stops; Desaturate as Hue/Saturation −100); Replace Color is not an adjustment layer in Photoshop and is lost. Fill layers keep their pixels and add `SoCo` / `GdFl`. Styles are written as `lfx2` (object effects version 0 + descriptor version 16) with the nine single effects, `present` = `enabled`, local angles (`uglg` false) and `layerConceals` true. Descriptors are read and written by `psd_descriptor.cpp` (Objc, VlLs, doub, UntF, long, comp, bool, TEXT, enum, type, tdta / alis), keeping item order. Checked with psd-tools 1.11 (`tools/psd-check.py layers`: 15 adjustment kinds, 2 fill kinds and 9 effects read back with the written values); not checked in Photoshop itself.

### 3.3 Color profiles (SPEC-04)

A document carries an ICC profile or none (untagged). The snapshot's `color.profile` is `{name, hash, tagged, srgb, to_srgb: [9], curves: [3]}`: `to_srgb` maps the document's linear RGB to linear sRGB (row-major), each curve is `{function, params}` (ICC `para`; a `curv` gamma becomes function 0) or `{table}` (ICC `curv`, 16-bit). `working_color_space` is `"srgb"` for sRGB documents and `"profile"` otherwise; `color.transfer` / `color.blend_space` become `"icc"` / `"document-nonlinear"` for non-sRGB documents (layers blend in the document's encoded values, as Photoshop does).

- Supported: RGB matrix/TRC profiles, v2 or v4 (`rXYZ` `gXYZ` `bXYZ` + `rTRC` `gTRC` `bTRC`, PCS XYZ). Gray, CMYK, Lab and lookup-table-only profiles are reported unsupported.
- `document.create {profile}`: a built-in key (`srgb` default, `display-p3`, `adobe-rgb`, `prophoto-rgb`) or `"none"`.
- `asset.profile {asset_id}` → `{embedded, supported?, reason?, name?, hash?, srgb?}` reads PNG `iCCP`, JPEG APP2 `ICC_PROFILE` or PSD resource 1039 without decoding the image.
- `document.open` / `document.open_png` take `profile_policy`: `keep` (default; the document uses the embedded profile), `convert` (pixels converted to sRGB, document tagged sRGB) or `discard` (untagged). The reply adds `profile_report {embedded, action: none|ignored|kept|converted|discarded, reason?}`. A file without a profile opens untagged.
- ops `image.assign_profile {profile: key | "none"}` (numbers unchanged) and `image.convert_profile {profile: key}` (pixel layers, fill / shape / text colours converted; adjustment parameters and style colours unchanged). Both are undoable and journaled (the record's `profile` carries the ICC bytes as hex).
- `image.place` converts the placed image from its embedded profile to the document's (untagged = sRGB).
- `document.export` embeds the document's profile (PNG `iCCP`, JPEG APP2, PSD 1039) unless `embed_profile: false`; `convert_srgb: true` (PNG/JPEG) converts the composite to sRGB and embeds sRGB. The reply's `profile` names what was embedded.
- `composite.read {to_srgb: true}` returns display values (document → sRGB); used by the CPU display and the Navigator.

Conversion: each channel is linearised by its curve (256-entry table), multiplied by `inverse(dst) · src` (D50 PCS colorants), and encoded by counting the 255 destination thresholds `dst.linear((k + 0.5) / 255)` at or below the value, i.e. rounding in the encoded domain. Relative colorimetric, clipped, no black point compensation.

## 4. Operations

| op | target | args | binary |
|---|---|---|---|
| `layer.create` | — | `{name, index?, fill?: [r,g,b,a]}` (index counts from the bottom of the flat list; default: above the top). The new layer joins the parent of the node directly below it, so inserting above a group's top child puts it inside that group, and above a group node puts it beside the group | — |
| `layer.delete` | layer | `{}` deletes the layer, or a group with everything inside it (deleting the last pixel layer → `INVALID_ARGUMENT`) | — |
| `layer.duplicate` | layer | `{name?}` copy placed directly above; a group is copied with its contents (new ids) | — |
| `layer.move` | layer or group | `{parent: id \| null, index}` moves the node and its contents into `parent` (a group; `null` = top level) at `index` among the parent's children, counted bottom to top after the node has been taken out (`index` = child count → top). Moving a group into itself or its own contents → `INVALID_ARGUMENT` | — |
| `layer.group` | layer or group | `{name?, empty?: false, with?: [layer ids]}` puts a new pass-through group directly above the target and moves the target into it (Layer > Group Layers). With `empty: true` the group is created empty, beside the target. `with` (several layers selected; the target is the topmost): those layers move into the group too, below the target, keeping their stacking order; one inside the target or inside another listed layer moves with it; listing a group that contains the target → `INVALID_ARGUMENT` | — |
| `shape.create` | — | `{shape: {kind: "rect" \| "rounded_rect" \| "ellipse" \| "polygon" \| "line", x, y, w, h, radius?, sides? (polygon 3..100, 5), star? (polygon 0..0.99, 0), weight? (line 0.1..10000, 1), fill: [r,g,b]}, name?, index?}` — a polygon has its first vertex at the top of the ellipse inscribed in the box, `sides` vertices evenly spaced (with `star > 0`, `2·sides` vertices alternating radius 1 and `1 − star`); a line runs from `(x, y)` to `(x + w, y + h)` (`w`, `h` may be negative for lines only) as a quad `weight` wide; both use the selection rasterizer with antialiasing new shape layer (§5.13), placed by the `layer.create` rule; default name Rectangle / Rounded Rectangle / Ellipse | — |
| `shape.update` | shape layer | `{shape}` replaces the geometry and fill and renders the pixels again (another kind of layer → `INVALID_ARGUMENT`) | — |
| `fill_layer.create` | — (document) | `{fill, name?, index?}` §5.17: a new fill layer (`kind: "fill"`); with a selection it gets a mask from it | — |
| `image.rotate` | — (document) | `{rotation: "cw90" \| "ccw90" \| "180" \| "flip_h" \| "flip_v"}` or `{rotation: "arbitrary", angle: −360..360, fill?: [r,g,b,a]}` §5.19 (Image > Image Rotation) | — |
| `layer.via_copy` | raster layer | `{cut?, fill?: [r,g,b,a], name?}` §5.18 (Layer via Copy / Cut) | — |
| `pixels.paste` | — (document) | `{rect: {x, y, w, h}, name?, index?, mask? "selection" \| "selection_inverse"}` + binary `w·h·4` straight RGBA8 §5.18 (Paste). With `mask` (Paste Into / Paste Outside) the new layer gets a layer mask from the selection (or its inverse) and the selection is dropped (kept for Reselect); without a selection → `INVALID_ARGUMENT` | — |
| `fill_layer.update` | fill layer | `{fill}` §5.17: replaces the spec and renders the pixels again (another kind of layer, or pixels locked → `INVALID_ARGUMENT`) | — |
| `layer.style.set` | raster or text layer | `{style: {drop_shadow?, stroke?, color_overlay?, outer_glow?, inner_shadow?, inner_glow?, satin?, gradient_overlay?, pattern_overlay?, bevel_emboss?} \| null}` replaces the layer style (§5.12; `null` removes it). Groups and adjustment layers → `UNSUPPORTED` | Pattern Overlay's pattern, `w · h · 4` RGBA8 (`pattern_overlay.binary_index`) |
| `layer.fill.set` | layer | `{fill}` 0..1, the fill opacity | — |
| `adjustment.create` | — | `{kind, ...params (§5.7), name?, index?}` new adjustment layer, placed by the `layer.create` rule, with a reveal-all mask (Layer > New Adjustment Layer). Default name = the kind | — |
| `adjustment.update` | adjustment layer | `{kind, ...params}` replaces the settings; `kind` must stay the same (otherwise, or on another kind of layer, `INVALID_ARGUMENT`); the receipt has `structure: true` | — |
| `layer.ungroup` | group | `{}` deletes the group node; its children move to its parent in place (not a group → `INVALID_ARGUMENT`) | — |
| `layer.rename` | layer | `{name}` | — |
| `layer.opacity.set` | layer | `{opacity}` 0..1 | — |
| `layer.visibility.set` | layer | `{visible}` | — |
| `layer.locks.set` | layer or group | `{transparent?, pixels?, position?, all?}` booleans; replaces all four locks (a missing one is off) §5.14 | — |
| `layer.blend.set` | layer | `{mode}` (§6); `"pass-through"` only for groups (otherwise `INVALID_ARGUMENT`) | — |
| `layer.reorder` | layer | `{index}` position in the flat list; a group moves with its contents, and the node takes the parent of the node it lands above (`layer.move` is the tree-aware form) | — |
| `layer.translate` | layer | `{dx, dy}` integers (at most canvas size + 32768); pixels moved outside the canvas are kept as the layer's hidden pixels (§5.3.2) and come back when moved in again; on a group, every pixel layer inside moves | — |
| `layer.merge` | layer or group (the topmost of those merged) | `{with?: [ids], background?: [r,g,b], name?}` Merge Layers / Merge Visible / Flatten Image: the target and the `with` layers (groups with their contents) are composited by themselves, in stack order, over transparent (or over `background`, then opaque); hidden ones drop out. The target becomes a plain visible raster layer (Normal, 100 %, no mask, style or text) holding the result, the others are deleted. A blend mode acts only on layers inside the merge, as in Photoshop. **Merge Group** (the target is a group and there is no `with` or `background`): the group's contents are composited without the group itself, and the result keeps the group's name, visibility and opacity, and its blend mode (pass-through becomes Normal), so an isolated group looks the same after the merge. The target not topmost, or a fully locked layer → `INVALID_ARGUMENT` | — |
| `layer.stamp` | layer or group (the new layer goes just above it, under the same parent) | `{with?: [ids], name? ("Layer")}` Stamp Visible / Stamp Layers: like `layer.merge` but the result is a new raster layer and every source layer is left as it was. Without `with` the whole document is composited (what is visible on screen); with `with` only the target and those layers (groups with their contents), and the target must be the topmost of them. Fails with INVALID_ARGUMENT when nothing visible is left. The new id is in `affected.created` | — |
| `layer.merge_down` | layer | `{keep? (false)}` composites the layer onto the one below with its opacity and blend mode, then deletes it; with `keep` (Stamp Down) the layer stays and its own locks do not block the merge. Groups, and a layer whose lower neighbour is not its sibling, → `UNSUPPORTED` | — |
| `stroke.apply` | layer | §5 | — |
| `fill.apply` | layer | `{color: [r,g,b,a], rect?}` (no `rect` = whole layer); normal source-over of the colour | — |
| `pixels.clear` | layer | `{rect?}` | — |
| `stroke.selection` | layer | `{width: 1..250, color: [r,g,b], location: "inside" \| "center" \| "outside", opacity?: 1}` (Edit > Stroke) §5.6.1 | — |
| `image.place` | — | `{name, x, y, index?, binary_index: 0}` or `{name, x, y, index?, asset_id}` (§3.1): new layer from a PNG or JPEG | PNG / JPEG, or none with `asset_id` |
| `history.snapshot.restore` | — (document) | `{index}`: the whole document becomes the snapshot's state, as one undoable step (Photoshop jumps without a step; here it is a step so the redo branch survives) | — |
| `document.comps.set` | — (document) | `{comps: [{name, layers: {…}, …}]}` (Window ▸ Layer Comps): replaces the document's layer comp list, at most 200 entries and 1 MiB of JSON; the worker keeps it as given (the page owns the meaning) and returns it as `comps` in the snapshot; journaled with the commit, restored by recovery, undoable | — |
| `history.fade` | layer | `{step, opacity: 0..1, mode?}` §5.20 (Edit ▸ Fade) | — |
| `fill.pattern` | layer | `{w, h: 1..4096, opacity?: 0..1, binary_index}` + binary `w·h·4` RGBA §5.1 (Edit ▸ Fill › Pattern) | — |
| `filter.liquify` | layer | `{gw, gh: 2..4096, binary_index}` + binary `gw·gh·2` float32 displacements §5.1 (Filter ▸ Liquify) | — |
| `fill.flood` | layer | `{x, y, color: [r,g,b,a], tolerance: 0..255, contiguous: true, sample: "layer" \| "composite", clip?}` §5.1 | — |
| `pixels.magic_erase` | layer | `{x, y, tolerance?: 0..255 (32), contiguous?: true, antialias?: true, opacity?: 0..1 (1), sample?: "layer" \| "composite"}` §5.1 (Magic Eraser) | — |
| `gradient.apply` | layer | `{kind: "linear" \| "radial" \| "angle" \| "reflected" \| "diamond", x0, y0, x1, y1, from: [r,g,b,a], to: [r,g,b,a], opacity: 0..1, clip?}` or the same with `stops: [{at, color: [r,g,b], mid?}], opacity_stops?: [{at, opacity, mid?}]` in place of `from` / `to` §5.2 | — |
| `canvas.resize` | — (document) | `{width, height, anchor: [ax, ay], fill?: [r,g,b,a]}` §5.3 | — |
| `canvas.crop` | — (document) | `{x, y, w, h, delete_cropped?: bool (true)}` integers, the kept rect in current canvas pixels §5.3.1; `delete_cropped: false` keeps what falls outside as hidden pixels (§5.3.2) | — |
| `canvas.reveal_all` | — (document) | `{fill?: [r,g,b,a]}`: grows the canvas to the union of the canvas and every layer's content including hidden pixels (Image ▸ Reveal All); `fill` paints the new area of the bottom layer | — |
| `canvas.trim` | — (document) | `{based_on: "transparent" \| "top_left" \| "bottom_right", top?, bottom?, left?, right? (booleans, default true)}`: composites the canvas, keeps the bounds of pixels with alpha > 0 (`transparent`) or whose RGBA differs from the top-left / bottom-right pixel, trims only the chosen sides, then crops as `canvas.crop`. Nothing to keep or nothing to trim → `INVALID_ARGUMENT` (no history step) | — |
| `image.resize` | — (document) | `{width, height, resample: "nearest" \| "bilinear" \| "bicubic"}` §5.4 | — |
| `layer.content_aware_scale` | raster layer | `{box: {x, y, w, h}, target: {x, y, w, h}}` §5.5.2 (Edit ▸ Content-Aware Scale; whole layer, no selection) | — |
| `layer.warp` | layer | `{points: 32 numbers, box: {x, y, w, h}}` §5.5.1 (Edit ▸ Transform ▸ Warp; whole layer, no selection) | — |
| `layer.transform` | layer | `{matrix: [a, b, c, d, e, f] \| [m0, …, m8], resample: "nearest" \| "bilinear" \| "bicubic", fill?: [r, g, b, a]}` §5.5 (with a selection: only the selected pixels, `fill` for the hole) | — |
| `selection.set` | — (document) | `{mode, shape, antialias: true, feather: 0}` §5.6 | — |
| `selection.wand` | layer | `{x, y, tolerance: 0..255, contiguous: true, sample: "layer" \| "composite", mode}` §5.6 | — |
| `selection.from_alpha` | layer | `{mode}` the layer's alpha as coverage (Cmd-click on a layer thumbnail) §5.6 | — |
| `selection.from_mask` | layer | `{mode}` the layer mask's values as coverage (Cmd-click on a mask thumbnail; Shift adds, Option subtracts, both intersect); the raw mask, without density / feather | — |
| `selection.invert` | — (document) | `{}` §5.6 | — |
| `selection.feather` | — (document) | `{radius}` px, 0 < radius ≤ 250 §5.6 | — |
| `selection.translate` | — (document) | `{dx, dy}` integers §5.6 | — |
| `selection.transform` | — (document) | `{matrix: [a, b, c, d, e, f], resample?: "nearest" \| "bilinear" \| "bicubic"}` (Select > Transform Selection; default `bilinear`): the selection resampled with the §5.5 matrix (outside → 0), pixels untouched; no selection → `INVALID_ARGUMENT`; nothing left on the canvas → no selection | — |
| `selection.clear` | — (document) | `{}` (Deselect); remembers the selection for `selection.reselect` | — |
| `selection.color_range` | layer (with `sample: "layer"`) | `{range?: "sampled" \| "highlights" \| "midtones" \| "shadows", colors?: [[r,g,b], …] (1–32, for sampled), fuzziness?: 0..200 (40), sample?: "composite" \| "layer", mode?}` (Select > Color Range) §5.6.2 | — |
| `selection.focus_area` | — | `{range? 0..100 (absent = auto), noise 0..100 (0), soften (true), mode}` Select ▸ Focus Area: the visible composite → luminance (× alpha), box-smoothed twice with radius `round(noise / 100 · 3)` when > 0; sharpness = \|4-neighbour Laplacian\| box-smoothed twice with `R = max(3, round(min(w, h) / 80))`, divided by its 99th percentile (≥ 1e-4) and clipped to 1. Threshold: Otsu on that map when `range` is absent, else `0.02 + 0.9 · (1 − range / 100)`. Coverage `clamp((s − t) / 0.1 + 0.5)`, smoothed with radius `max(1, R / 2)`, then a soft ramp `clamp((v − 0.5) · 4 + 0.5)` (`soften`) or a hard cut at 0.5; combined with the current selection by `mode`. Warns when nothing is selected |
| `selection.modify` | — (document) | `{kind: "expand" \| "contract" \| "border" \| "smooth", radius}` (Select > Modify; radius 1..500, border 1..200) §5.6.1 | — |
| `selection.reselect` | — (document) | `{}` (Select > Reselect): the selection the last `selection.clear` removed; none, or in Quick Mask mode → `INVALID_ARGUMENT` | — |
| `selection.load` | — (document) | `{channel_id, invert?: false, mode?: "replace"}` (Select > Load Selection) §5.15 | — |
| `channel.save` | — (document) | `{name?, channel_id?, mode?: "replace"}` (Select > Save Selection): a new alpha channel from the selection, or the selection combined into `channel_id` with `mode` §5.15 | — |
| `channel.rename` | — (document) | `{channel_id, name}` | — |
| `channel.delete` | — (document) | `{channel_id}` | — |
| `quickmask.enter` / `quickmask.exit` | — (document) | `{}` Quick Mask mode §5.15 | — |
| `path.set` | — (document) | `{path_id?, name?, subpaths}` §5.16: without `path_id` a new path (id `P<n>`, default name `Work Path`); with it, replaces the geometry (and the name if given) | — |
| `path.from_selection` | — (document) | `{tolerance?: 0.5..10 (2), name?}` (Make Work Path): a new path tracing the selection's 50 % boundary along pixel edges, fitted with cubic Béziers within `tolerance` px (Schneider's least-squares fitting with Newton reparameterization, split at the worst point with a centred tangent); turns over 60° between 4 px chords are exact corner anchors, nearly straight segments become lines, and a loop with no corner starts as 4 smooth anchors from the middle of its top edge (an ellipse gives Photoshop's 4); one closed subpath per boundary loop (at most 64). No selection → `INVALID_ARGUMENT` | — |
| `path.rename` / `path.delete` | — (document) | `{path_id, name}` / `{path_id}` | — |
| `selection.from_path` | — (document) | `{path_id, mode?: "replace", feather?: 0, antialias?: true}` (Make Selection / Cmd-Enter) §5.16 | — |
| `path.fill` | layer | `{path_id, color: [r,g,b,a]}` fills the path's area (the selection is not used) §5.16 | — |
| `adjust.apply` | layer | `{kind, …params, channel?}` §5.7 | — |
| `filter.apply` | layer | `{kind: "gaussian_blur" \| "unsharp_mask" \| "add_noise" \| "box_blur" \| "motion_blur" \| "high_pass" \| "minimum" \| "maximum" \| "emboss" \| "find_edges" \| "twirl" \| "pinch" \| "spherize" \| "polar" \| "ripple" \| "clouds" \| "difference_clouds" \| "mosaic" \| "solarize" \| "wave" \| "zigzag" \| "crystallize" \| "pointillize" \| "blur" \| "blur_more" \| "sharpen" \| "sharpen_more" \| "average" \| "median" \| "diffuse" \| "wind" \| "offset" \| "dust_scratches" \| "trace_contour" \| "tiles" \| "custom" \| "fibers" \| "despeckle" \| "hsb_hsl" \| "surface_blur" \| "shadows_highlights" \| "lens_flare" \| "tilt_shift" \| "iris_blur" \| "field_blur" \| "camera_raw" \| "smart_sharpen" \| "reduce_noise" \| "color_halftone" \| "oil_paint" \| "hdr_toning" \| "lens_correction" \| "cutout" \| "poster_edges" \| "glowing_edges" \| "photocopy" \| "grain" \| "ink_outlines" \| "radial_blur" \| "facet" \| "fragment" \| "mezzotint" \| "smart_blur" \| "glass" \| "ocean_ripple" \| "diffuse_glow" \| "color_lookup" \| "stamp" \| "torn_edges" \| "reticulation" \| "note_paper" \| "film_grain" \| "dry_brush" \| "plastic_wrap" \| "watercolor" \| "accented_edges" \| "dark_strokes" \| "spatter" \| "crosshatch" \| "stained_glass" \| "craquelure" \| "mosaic_tiles" \| "patchwork" \| "charcoal" \| "chalk_charcoal" \| "bas_relief" \| "chrome" \| "paint_daubs" \| "palette_knife" \| "sponge" \| "neon_glow" \| "graphic_pen" \| "halftone_pattern" \| "plaster" \| "water_paper" \| "conte_crayon" \| "angled_strokes" \| "sprayed_strokes" \| "sumi_e" \| "colored_pencil" \| "fresco" \| "rough_pastels" \| "smudge_stick" \| "underpainting" \| "texturizer" \| "lens_blur", radius?, amount?, threshold?, distribution?, monochromatic?, seed?, angle?, distance?, height?, mode?, wavelength?, foreground?, background?, cell?, amplitude?, type?, ridges?, style?}` §5.11; with `channel: "mask"` the filter runs on the layer mask (as an opaque grey image; the result's luminance becomes the mask) | — |
| `mask.add` | layer or group | `{from: "reveal_all" \| "hide_all" \| "selection" \| "selection_inverse"}` §5.8 | — |
| `mask.delete` | layer | `{}` | — |
| `mask.apply` | layer | `{}` multiplies the layer's alpha by the mask, then deletes the mask | — |
| `mask.enable` | layer | `{enabled}` | — |
| `mask.properties` | layer | `{density?: 0..1, feather?: 0..1000}` Photoshop's non-destructive mask Density and Feather: the stored mask is unchanged; composite, merge, `mask.apply` and `mask.read` use a display mask (feathered with the canvas edge extended, then `255 − density·(255 − v)`), rebuilt after each transaction; snapshot `mask.density` / `mask.feather` | — |
| `text.create` | — | `{name, text, rect, index?, binary_index: 0}` new text layer §5.10 | raw RGBA8 |
| `text.update` | text layer | `{text, rect, binary_index: 0}` §5.10 | raw RGBA8 |
| `layer.rasterize` | text layer | `{}` the layer becomes `raster`, its pixels unchanged | — |
| `pixels.move` | layer | `{dx, dy, fill?: [r,g,b,a]}` integers; moves the selected pixels §5.9 | — |
| `layer.matting` | raster layer | `{mode: "defringe" \| "remove_black" \| "remove_white", width? 1..200 (defringe, 1)}` Layer ▸ Matting. For pixels with 0 < alpha < 255: `remove_black` sets `c = c / a`, `remove_white` sets `c = (c − (1 − a)) / a` (clamped, alpha kept); `defringe` gives each such pixel the colour of the opaque (alpha 255) pixel reached first by an 8-connected breadth-first spread of at most `width` steps from all opaque pixels (alpha kept; pixels not reached are unchanged) | — |
| `image.apply` | raster layer | `{source_id: "merged" \| layer id, channel?: "rgb" \| "red" \| "green" \| "blue", invert?, mode? (blend mode, default multiply), opacity? 0..1}` Image ▸ Apply Image: the source is the level-0 composite or the layer's pixels; a single channel is copied to R, G and B; `invert` flips RGB; then it is merged onto the target like a layer (`merge_onto`: the source's alpha × `opacity`, the blend mode), limited by the selection | — |
| `adjust.match_color` | raster layer | `{source_id, luminance 1..200, intensity 1..200, fade? 0..100, neutralize?}` Image ▸ Adjustments ▸ Match Color with a layer of the same document as the source. Means and standard deviations of Y, Cb, Cr (BT.601, 8-bit scale) over pixels with alpha > 0 of both layers; each target pixel becomes `((v − m_t) · s_s / s_t + m_s)` per channel (`m_s` of Cb, Cr = 0 with `neutralize`), Y times `luminance / 100`, Cb and Cr times `intensity / 100`, back to RGB, mixed with the original by `1 − fade / 100` and the selection; alpha kept | — |
| `adjust.auto` | raster layer | `{mode: "tone" \| "contrast" \| "color" \| "equalize"}` Image ▸ Auto Tone / Auto Contrast / Auto Color, Adjustments ▸ Equalize; the worker computes the levels from the layer's histogram (within the selection) | — |
| `layer.clip.set` | layer | `{clipped}` Create / Release Clipping Mask: a clipped layer is clipped to the nearest unclipped layer below it; a group cannot be clipped (`UNSUPPORTED`) | — |
| `pixels.background_erase` | raster layer | `{dabs: [x, y, …], size, hardness, tolerance, sampling: "continuous" \| "once", limits: "contiguous" \| "discontiguous", protect?: [r, g, b]}` Background Eraser: erases pixels close to the sampled colour under each dab | — |
| `selection.grow` | — (document) | `{tolerance?: 0..255 (32), similar?: false, sample?: "layer" \| "composite" ("layer")}` Select ▸ Grow (`similar: false`, connected pixels) / Similar (`similar: true`, anywhere in the image) within `tolerance` of the selected colours; without a selection → `INVALID_ARGUMENT` | — |
| `selection.quick` | — (document) | `{size, dabs: [x, y, …], mode: "replace" \| "add" \| "subtract" \| "intersect", sample: "layer" \| "composite"}` Quick Selection: grows a region of similar colour along the dabs | — |

Ops that read or write a layer's pixels (`stroke.apply`, `fill.*`, `pixels.*`, `gradient.apply`, `adjust.apply`, `filter.apply`, `layer.transform`, and `selection.wand` / `selection.from_alpha` whatever their `sample`) on a group or an adjustment layer → `INVALID_ARGUMENT` (`"the target is a layer group, which has no pixels"` / `"... an adjustment layer ..."`; their `channel: "mask"` forms still work on an adjustment layer's mask), as does `mask.apply` on an adjustment layer or a group; `layer.merge_down` with an adjustment layer on either side, or onto a layer that has an enabled style, → `UNSUPPORTED`. Merging a styled layer down bakes its effects into the layer below (shadow, then its pixels at `opacity · fill` with the Color Overlay, then the stroke). `image.place` and `text.create` place the new layer by the `layer.create` rule.

Colours are 8-bit sRGB-encoded integers `0..255`; alpha in colours is `0..255` too. Rects are document pixels, `{x, y, w, h}`, clipped to the canvas. Several ops with binaries in one request: the binary is `u32 count | (u32 len | bytes) × count`; with one binary op the binary is just that PNG (`binary_index` 0).

## 5. Brush and eraser (`stroke.apply`)

```json
{ "tool": "brush" | "eraser", "color": [r,g,b], "size": 30, "hardness": 0.8, "opacity": 1, "flow": 1,
  "clip": {"x":…, "y":…, "w":…, "h":…} | null, "dabs": [x0, y0, x1, y1, …] }
```

The page generates the dab centres (document pixels, float) from pointer input and sends the same list it used for the live preview, so CPU and GPU results come from identical input. This is the CPU reference (golden) semantics; the WGSL path (`apps/editor-ui/src/gpu/`) must match it within ±1 per 8-bit channel.

**Per-dab shape** (optional `"dab_shapes": [s0, f0, a0, k0, s1, …]`, four numbers per dab; Photoshop's Shape Dynamics and Transfer): dab `i` uses radius `r · sᵢ` (`sᵢ` in 0.01..1, so the stroke's bounds never grow), its own hardness core from that radius, flow `flow · fᵢ` (0..1), tip angle `angle + aᵢ` degrees (−360..360) and roundness `roundness · kᵢ` (0.01..1). `[1, 1, 0, 1]` is the plain dab, bit for bit. Brush, eraser, tone, blur / sharpen, clone and history use it; healing and Smudge ignore it. The page draws its live preview from the same numbers (stamp shader binding 4).

**Brush tip** (optional `"angle": −360..360` degrees, `"roundness": 0.01..1`, default 0 / 1; Photoshop's Angle and Roundness): with `roundness < 1` the distance below is measured in the tip's frame, `u = dx cos a − dy sin a`, `v = (dx sin a + dy cos a) / roundness`, `d = √(u² + v²) / r` (an ellipse whose long axis lies `a` counter-clockwise from +x; `dx, dy` from the dab centre). Brush, eraser, clone, history, tone, blur / sharpen and the healing brushes use it; Smudge stays round. The page spaces dabs at Spacing × size × roundness (the tip's short axis).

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

**Clone Stamp** (`"tool": "clone"`, `"source": {"dx", "dy"}` integers, no `color`): the brush paints the target layer's own pixels as they were before the stroke, taken from `(x − dx, y − dy)` (transparent outside the canvas): with that source pixel `(C_s, A_s)`, `S' = S · A_s` and `A = S' + A_l (1 − S')`, `C = A > 0 ? (C_s S' + C_l A_l (1 − S')) / A : 0`. The page sends the offset from the painted point back to the Option-clicked source (fixed after the first stroke when Aligned). On a layer mask or alpha channel → `UNSUPPORTED`. The GPU preview samples the same layer texture at the offset, and the local bake copies the offset region beside the stroke region, so preview, bake and worker agree (in-app composite golden: max diff 0).

**Healing Brush** (`"tool": "heal"`, `"source"` as for the clone): over the stroke's bounding box plus a one-pixel ring, with `S` the coverage above, `d = T − Src` (straight colour of the layer before the stroke and of the source at the offset) is kept where `S = 0` and made harmonic where `S > 0` (∇²d = 0; red-black SOR, ω = 1.9, until no change exceeds 0.2/255, at most 4000 sweeps; the start is the same solve on a half-resolution grid, recursively down to 24 px, interpolated bilinearly — a coarse cell is free only when all four fine cells are, else fixed to the mean of its fixed cells); the healed colour `f = clamp(Src + d, 0, 1)` is mixed in as `C = T + (f − T) · S`, alpha `A = A_T + (A_Src − A_T) · S`. The page previews the stroke as the clone and shows the worker's result after release (as Photoshop does).

**Spot Healing Brush** (`"tool": "spot_heal"`, no source): the worker picks the source offset — of the 8 directions at `round(1.5 · size)` px (`(round(cos(k·45°)·d), round(sin(k·45°)·d))`), whose shifted box stays on the canvas, the one whose shifted one-pixel ring around the stroke box has the smallest squared RGBA difference to the target's ring — then heals as above. The page previews the stroke as translucent black (Photoshop's look) and shows the worker's result.

**Dodge / Burn / Sponge** (`"tool": "dodge" | "burn"` with `"range": "shadows" | "midtones" | "highlights"` (default midtones), or `"tool": "sponge"` with `"mode": "saturate" | "desaturate"`; no `color`; `opacity` is Photoshop's Exposure / Flow): for pixels with `A_l > 0`, with `l = 0.299 R + 0.587 G + 0.114 B` of the pixel, weight `w = (1 − l)²` / `4 l (1 − l)` / `l²` for shadows / midtones / highlights and `t = S · w`: dodge `C = C_l + (1 − C_l) t`, burn `C = C_l − C_l t`; sponge `C = clamp(l + (C_l − l)(1 ± S), 0, 1)` (+ saturate, − desaturate); alpha unchanged. These are this editor's definitions (Photoshop's exact tone curves are not published); on a mask or channel → `UNSUPPORTED`.

**Blur / Sharpen** (`"tool": "blur" | "sharpen"`; no `color`; `opacity` is Photoshop's Strength): `b` is the 5×5 binomial blur (`(1 4 6 4 1) / 16` each way, rows summed then weighted top to bottom) of the layer as it was before the stroke, on premultiplied colour `o = (C_l A_l, A_l)`, with pixels outside the canvas taken from the nearest edge pixel. The target is `t = b` (blur) or `t = (clamp(2 o_rgb − b_rgb, 0, t_a), t_a)` with `t_a = clamp(2 A_l − b_a, 0, 1)` (sharpen); the result is `r = o + (t − o) · S`, stored as `C = min(r_rgb / r_a, 1)`, `A = r_a` (all zero when `r_a = 0`). Pixels with `S = 0` stay bit-identical. A single pass, so a stroke blurs or sharpens by at most one kernel; on a mask or channel → `UNSUPPORTED`.

**History Brush** (`"tool": "history"`, `source_step`: a History step, 0 = the snapshot the document opened as, `n` = after the n-th entry, at most the current step; no `color`): paints like the Clone Stamp with no offset, from the target layer as it was at that step (the same layer id). A layer that did not exist then, or a different canvas size, → `INVALID_ARGUMENT` with Photoshop's message; a step past the current one → `INVALID_ARGUMENT`; on a mask or channel → `UNSUPPORTED`. `layer.read` takes the same `step` (pixels only; a missing layer reads transparent) so the page can preview the source; the page names that pseudo-layer `<id>@<step>@<entry id>`.

**Background Eraser** (`pixels.background_erase {dabs, size, hardness?, tolerance?: 0..255 (128), sampling?: "continuous" | "once", limits?: "contiguous" | "discontiguous", protect?: [r, g, b]}`): dabs run in order; each samples the colour under its centre from the layer as it was before the op (every dab, or only the first with `once`); in the dab's brush the pixels whose colour lies within `tolerance` per channel of it (and not within `tolerance` of `protect`) — those 4-connected to the centre through such pixels with `contiguous`, else all — lose alpha: `A · (1 − coverage)` (brush falloff, times the selection). Colours are kept. The page re-sends the growing stroke while dragging and amends one History step.

**Pencil** (`"tool": "pencil"`, `color` required): the brush with an aliased tip — a pixel's dab coverage is 1 when its centre lies inside the (rotated, squashed) tip and 0 otherwise; `hardness` is ignored. Everything else (flow, opacity, spacing, shape dynamics) is the brush's.

**Pattern Stamp** (`stroke.pattern`, a binary op: the `stroke.apply` arguments without `tool`, plus `w`, `h` 1..4096, `binary_index`, `aligned` (default true)): the binary is one `w × h × 4` pattern tile; the tile is repeated from the document origin (`aligned`) or from the first dab, and the stroke paints it like the Clone Stamp with offset 0 (brush coverage, opacity, flow, selection). Layer pixels only.

**Color Replacement** (`"tool": "color_replace"`, `color` = the paint colour; optional `mode` `"hue"` \| `"saturation"` \| `"color"` (default) \| `"luminosity"`, `sampling` `"continuous"` (default) \| `"once"` \| `"swatch"` with `sample: [r,g,b]`, `limits` `"contiguous"` (default) \| `"discontiguous"`, `tolerance` 0..100 (30)): dabs run in order over the layer before the stroke. Each dab has a sample colour (the pixel under its centre for `continuous`, under the first dab for `once`, `sample` for `swatch`); a pixel in the dab matches when `max(|ΔR|, |ΔG|, |ΔB|) ≤ tolerance · 2.55`, and with `contiguous` only matches 8-connected to the dab centre count. Coverage accumulates as `1 − Π(1 − a·match)` (`a` the brush dab value), times `opacity` and the selection; the pixel moves toward the W3C non-separable blend of the paint over it (`hue`: SetLum(SetSat(paint, Sat(base)), Lum(base)); `saturation`: SetLum(SetSat(base, Sat(paint)), Lum(base)); `color`: SetLum(paint, Lum(base)); `luminosity`: SetLum(base, Lum(paint))). Alpha is kept. Not on masks or channels.

**Smudge** (`"tool": "smudge"`, optional `"finger": true` with `color`; `opacity` is the per-dab pick-up rate `S`): unlike the other tools the dabs run in order. With `r` the brush radius, `R = ceil(r) + 1` and `D = 2R + 1`, dab `i` owns the box `D × D` from `(floor(cx_i) − R, floor(cy_i) − R)` intersected with the canvas, `clip` and the selection's bounds, and a buffer of `D × D` premultiplied colours is indexed by the offset in the box. The buffer starts as the first dab's box (zero outside it), or as `color` (opaque) with Finger Painting. For each dab and each pixel `c` of its box: `accum = accum · S + c · (1 − S)`, then with the brush coverage `s` (falloff × flow × selection) the pixel becomes `c + (accum − c) · s`, stored as straight 8-bit (`C = min(rgb / a, 1)`) before the next dab reads it. The page spaces smudge dabs at 5 % of the size and sends `S = Strength^(spacing / (size / 4))`, so a smear is as long per distance as at the usual 25 % spacing. On a mask or channel → `UNSUPPORTED`.

### 5.0 Content-Aware Fill (`fill.content_aware`)

`fill.content_aware {seed (0..2^31-1), patch? (3..15, odd, 7), context? (px around the selection, default max(64, the selection's larger side))}` on a raster layer replaces the selected pixels with texture synthesised from the unselected pixels around them (the selection's bounds plus `context` on each side). Needs a selection (`INVALID_ARGUMENT` otherwise) and paintable pixels; honours transparency lock. Coarse-to-fine PatchMatch (Wexler, Barnes): hole-aware 2x pyramid until the hole is two patches wide, distance = mean squared difference over the patch of RGBA and 1.5 x the luma gradients, an onion-peel start at the coarsest level, similarity-weighted voting (σ² = the 25th percentile of patch distances) and winner-take-all on the last pass. The result is mixed with the original by the selection coverage. The same `seed` gives the same pixels. The receipt's warnings report hole pixels, levels and worker time.

Each finer pyramid level starts its hole pixels from the coarser level's filled result (nearest of the 2×2 parent) before the carried matches are scored; a vote whose weights all underflow uses the unweighted mean of its candidates.

### 5.0a Patch and Red Eye (`patch.apply`, `red_eye.apply`)

`patch.apply {dx, dy (integers), mode: "source" (default) | "destination"}` on a raster layer needs a selection (else `INVALID_ARGUMENT`). It runs the Healing Brush solve of §5 with the selection `m / 255` as the coverage `S`: `source` heals the selected pixels from the area at `(x + dx, y + dy)` (Photoshop's Source: drag the selection onto good content); `destination` heals the selected content into the selection moved by `(dx, dy)` (the selection itself is unchanged; the page appends `selection.translate` in the same transaction, as Photoshop leaves the selection on the destination).

`red_eye.apply {x, y, pupil? (1..100, 50), darken? (1..100, 50)}`: with `redness = (R − max(G, B)) / R` for `R > 40` (else 0), the seed is the reddest pixel within `max(6, reach / 8)` px of `(x, y)` (`reach = clamp(min(W, H) / 6, 24, 400)`); if no pixel there exceeds 0.2 nothing changes and a warning is returned. The pupil is the 8-connected region from the seed, inside the `2·reach + 1` window, with `redness > (0.45 − 0.35 · pupil) · best / 0.8`; its 3×3 box average, scaled by each pixel's own redness, feathers the edge. Covered pixels move toward the grey `(G + B) / 2 · (1 − 0.85 · darken)` by that coverage (times the selection when there is one); alpha is kept.

### 5.1 Paint bucket (`fill.flood`)

Seed pixel `(x, y)` (integer document pixels; outside the canvas → `INVALID_ARGUMENT`). The reference colour is the seed pixel of the `sample` source (`layer`: the target layer; `composite`: the composite of all visible layers, §6). A pixel matches when `max(|R-Rs|, |G-Gs|, |B-Bs|, |A-As|) <= tolerance` (8-bit values, straight alpha) — Photoshop's per-channel tolerance. `contiguous: true` fills the 4-connected region of matching pixels containing the seed; `false` fills every matching pixel. Only pixels inside `clip` (if given) are tested and filled. Each filled pixel gets the colour composited source-over with alpha `color[3]/255` (same arithmetic as `fill.apply`). `affected.rects` is the bounding box of filled pixels.

**Magic Eraser** (`pixels.magic_erase`): the region `fill.flood` would fill from the seed (same tolerance and contiguity rules, `sample` as there) becomes the coverage `m` (1 inside); with `antialias` it is the mean of `m` over the 3×3 neighbourhood (edges clamped). Each pixel's alpha becomes `A · (1 − m · opacity · k)` (`k` the selection coverage), colours unchanged. A layer with transparent pixels locked → `INVALID_ARGUMENT`. On the Background the page first renames it `Layer 0` in the same transaction, as Photoshop converts it.

**Liquify** (`filter.liquify`): the binary is a displacement field of `gw × gh` nodes, row-major, two little-endian float32 per node (`dx, dy`, document pixels, finite, |v| ≤ 1e5). Node `(i, j)` sits at document point `(i · W / (gw − 1), j · H / (gh − 1))`, so the grid spans the whole canvas edge to edge. Each output pixel centre `p` takes the bilinearly interpolated displacement `d(p)` and samples the old layer at `p + d(p)` (backward mapping, premultiplied bilinear, transparent outside the canvas); pixels with |d| < 1e-4 are copied unchanged. The whole layer is replaced (no selection clip); alpha lock is honoured. A binary of the wrong size, a non-finite value, or a non-pixel layer → `INVALID_ARGUMENT`. The page builds the field in its Liquify dialog (one node per preview pixel corner) and sends it once on OK.

**Pattern fill** (`fill.pattern`): the binary is one pattern tile; pixel `(x, y)` takes tile pixel `(x mod w, y mod h)` (the pattern starts at the canvas origin, as Photoshop's default) and is composited Normal at `opacity` over the layer, through the selection when there is one (canvas otherwise). Patterns themselves are page-side presets (built-ins and Edit ▸ Define Pattern, which reads the composite inside a rectangular selection); the document stores only the filled pixels.

### 5.2 Gradient (`gradient.apply`)

For each pixel centre `p = (x+0.5, y+0.5)` inside `clip` (if given) and the canvas: `linear`: `t = clamp(dot(p - a, b - a) / |b - a|², 0, 1)`; `radial`: `t = clamp(|p - a| / |b - a|, 0, 1)`; `angle`: `t = ((atan2(-q_y, q_x) - atan2(-d_y, d_x)) mod 2π) / 2π`, a counterclockwise sweep on screen starting on the drag direction; `reflected`: `t = clamp(|dot(q, d)| / |d|², 0, 1)`; `diamond`: `t = clamp((|dot(q, d)| + |cross(q, d)|) / |d|², 0, 1)` (b is a corner) — with `a = (x0, y0)`, `b = (x1, y1)`, `q = p - a`, `d = b - a` (Photoshop's five gradient types); `|b - a| = 0` → `INVALID_ARGUMENT`. The gradient colour is `mix(from, to, t)` per channel in 8-bit sRGB-encoded straight alpha (as floats `v/255`), then composited source-over onto the layer with alpha `g_a * opacity`, using the brush formula of §5 with `S = g_a * opacity` and `C_b = g_rgb`. Store as in §5.

**Stops (Photoshop's Gradient Editor).** With `stops` (1..64 colour stops; `at` 0..1, `mid` 0.05..0.95, default 0.5) and optional `opacity_stops` (1..64; `opacity` 0..1; missing = opaque) the colour and the opacity are sampled separately: stops are sorted by `at` (stable); before the first / after the last stop the end value holds; between stops `a` and `b`, `u = (t − a.at) / (b.at − a.at)` is bent through `a.mid` (`u' = u / (2 mid)` below the midpoint, `0.5 + (u − mid) / (2 (1 − mid))` above) and the value is `a + (b − a) u'`. The worker tabulates this at 4096 points of `t` and takes the nearest entry (≤ 1 level off the exact value); `from` / `to` are then ignored. Without `stops` the two-colour formula above is used unchanged (byte-identical to earlier journals). On a mask or alpha channel the grey is `(299 r + 587 g + 114 b) / 1000` of the sampled colour.

### 5.3 Canvas size (`canvas.resize`)

New canvas `width × height` (1..16384). `anchor` is `[ax, ay]` with each in `{0, 0.5, 1}` (Photoshop's 3×3 anchor grid: 0 = left/top, 0.5 = centre, 1 = right/bottom). Every layer's pixels move by `dx = round((width - W) * ax)`, `dy = round((height - H) * ay)` (W, H the old size); pixels outside the new canvas are dropped. Newly exposed area is transparent, except on the bottom layer when `fill` is given (the page sends the background colour when the bottom layer is the opaque Background, as Photoshop does). The receipt has `structure: true` and full-canvas rects for every layer.

### 5.3.1 Crop (`canvas.crop`)

The rect is intersected with the canvas; empty → `INVALID_ARGUMENT`. The new canvas is `w × h`; every layer's pixels, every layer mask and the selection move by `(-x, -y)`; what falls outside is dropped (no resampling, bit-identical inside). Receipt as in §5.3. This is Photoshop's Crop tool with "Delete Cropped Pixels" on and no rotation.

### 5.3.2 Hidden pixels outside the canvas

A pixel layer keeps the pixels that lie outside the canvas, as Photoshop does: they are stored next to the canvas raster as a sparse raster with its own frame in document coordinates (the snapshot node gets `outside: {x, y, w, h}` and `content_bounds`, the layer's whole extent including the hidden part; `bounds` stays the on-canvas extent). They follow `layer.translate` (Move tool, nudge, align, distribute, comps), `layer.transform` (affine and perspective: the source is the whole content and the result is split again), `canvas.resize` (growing the canvas shows them; shrinking hides more), `canvas.crop` with `delete_cropped: false`, `canvas.reveal_all`, `image.resize` (scaled with the same resampling) and `image.rotate` (all rotations and flips). `canvas.crop` with the default `delete_cropped: true` and `canvas.trim` delete them. The journal stores them as tiles under `<layer id>~out` and recovery restores them; PSD export writes the whole content rect (negative or beyond-canvas coordinates) and PSD import keeps up to 32768 px beyond each canvas edge. Not carried: layer masks still drop what leaves the canvas; selections moved or transformed with their pixels drop what leaves the canvas; merging, rasterizing and converting to a smart object use the on-canvas pixels only.

### 5.4 Image size (`image.resize`)

Resamples every layer to `width × height` (1..16384). Sampling is in premultiplied alpha (straight colours are premultiplied before filtering and divided after, so transparent edges do not darken), at pixel centres: source coordinate `u = (x + 0.5) * W / width - 0.5`. `nearest`: the source pixel containing the sample point. `bilinear`: 2×2 tent, clamp to edge. `bicubic`: Catmull-Rom (a = -0.5) 4×4, clamp to edge, result clamped to 0..1. When downscaling by more than 2× in a direction, `bilinear` and `bicubic` widen the kernel by the scale factor (area-averaging) so the result does not alias. Round as in §5. Receipt as in §5.3.

### 5.5 Free transform (`layer.transform`)

`matrix` maps layer (source) document coordinates to destination document coordinates: `x' = a x + c y + e`, `y' = b x + d y + f` (the canvas 2D `setTransform` order). Each destination pixel centre `p' = (x' + 0.5, y' + 0.5)` inside the canvas is mapped back with the inverse matrix to `p`, and the source is sampled at `p - (0.5, 0.5)` with the §5.4 kernels in premultiplied alpha (outside the source canvas is transparent). When the transform shrinks by more than 2× along a source axis (per the matrix's singular values), `bilinear`/`bicubic` widen the kernel accordingly. Destination pixels whose source falls entirely outside the old layer become transparent; the layer is replaced by the result (pixels transformed off-canvas are dropped, as `layer.translate` does). A singular matrix (|det| < 1e-8) → `INVALID_ARGUMENT`. `affected.rects`: the union of the old layer bounds and the transformed bounds.


**Projective** (Edit ▸ Transform ▸ Distort / Perspective): `matrix` with 9 numbers is row-major, `x' = (m0 x + m1 y + m2) / w`, `y' = (m3 x + m4 y + m5) / w`, `w = m6 x + m7 y + m8` (`|det| < 1e-8` → `INVALID_ARGUMENT`). Each destination pixel centre goes back through the exact inverse; where its `w ≤ 0` (past the horizon) nothing is drawn. Sampling is the same kernel as above, but the minification widening is taken per 32-pixel block from the inverse map's Jacobian at the block centre (capped at 32×), so it matches the affine result for an affine matrix (within 1). A layer mask is resampled through the same map (bilinear; `value` outside). With a selection → `UNSUPPORTED` (only whole layers take a projective map); a shape layer must be rasterized first. The page sends 6 numbers whenever the box is still a parallelogram (Skew).

**With a selection** (Photoshop's Free Transform of selected pixels; not in Quick Mask mode, and not for a shape layer, whose geometry transforms as before): only the selected pixels move. The worker lifts `L · k` (the layer composited onto transparent through the selection, `k = m / 255`), removes them from the layer as `pixels.clear` does under the selection (or, with the optional `fill: [r, g, b, a]`, composites `fill` at coverage `k` — the page sends the background colour for the Background layer, as for `pixels.move`), resamples the lifted pixels with the matrix as above and composites them Normal over the layer. The selection is resampled with the same matrix and kernel (outside → 0); the layer's mask is not transformed. A whole-pixel translation (`a = d = 1`, `b = c = 0`, integer `e, f`) is `pixels.move` bit for bit. The lifted pixels all transparent → `INVALID_ARGUMENT` (`"the selected area is empty"`); the layer's transparent pixels locked → `INVALID_ARGUMENT`. `affected.rects`: the selection bounds before ∪ the transformed pixel bounds; `affected.selection` is set.

### 5.5.2 Content-Aware Scale (`layer.content_aware_scale`)

The layer's pixels inside `box` (within the canvas) are resized to `target.w × target.h` by seam carving and written at `target.x, target.y` (clipped to the canvas); the rest of `box` becomes transparent. Width first, then height on the transposed image. Each seam is the 8-connected top-to-bottom path of least cost, where a pixel costs its gradient energy (`|L(x+1) − L(x−1)| + |L(y+1) − L(y−1)|`, `L` = luminance × alpha + alpha / 4, edges repeated) plus the forward cost of the step into it (the new neighbour difference the removal would create). Shrinking removes one seam at a time; growing removes up to half the width on a copy, remembers the original columns, and doubles them (the new pixel is the mean of the column and its right neighbour), repeating until wide enough. No protection mask (v1). A selection → `INVALID_ARGUMENT`; target over 16384 × 4096 pixels → `OUT_OF_BUDGET`.

### 5.5.1 Warp (`layer.warp`)

`points` are the 16 control points `P(i, j)` of one bicubic Bézier patch, row-major (`j` down, `i` across), as `x, y` document coordinates (finite, |v| ≤ 1e6). The patch maps `(u, v) ∈ [0, 1]²` to `S(u, v) = Σ B_i(u) B_j(v) P(i, j)` with the cubic Bernstein basis; source point `(u, v)` is the layer point `(box.x + u · box.w, box.y + v · box.h)`. The identity patch puts `P(i, j)` at `(box.x + i · box.w / 3, box.y + j · box.h / 3)`.

For every canvas pixel centre `p` inside the control points' bounding box (+2 px) the worker solves `S(u, v) = p` by Newton's method (12 steps, converged when |S − p| < 1e-3 px): first from the previous pixel's solution in the row, then from `(½, ½)` and the nine starts `((1 + 2a) / 6, (1 + 2b) / 6)`, `a, b ∈ {0, 1, 2}` in row order; the first solution with `u, v` within one source pixel outside `[0, 1]` (`1 / box.w`, `1 / box.h`) wins. The pixel then takes the old layer at the source point (premultiplied bilinear, transparent outside the canvas), which gives a one-pixel antialiased edge; pixels with no solution become transparent, and a pixel whose alpha rounds to 0 is stored as `0, 0, 0, 0`. Pixels outside the canvas are dropped. Where the patch folds over itself the first solution found wins, which can differ from Photoshop's front-most fold. `box` must be inside the canvas (`INVALID_ARGUMENT` otherwise, also for a wrong point count or non-finite points); pixel and position locks refuse it like a transform. Layer masks are not warped (v1).

The page previews the same mapping on the GPU (filter shader kind 37, `warpSource`: the same starts without the previous-pixel guess, single precision); the HUD comparison after OK checks the preview against this op.

### 5.6 Selection

The document has at most one selection: an 8-bit coverage mask `m(x, y) ∈ 0..255` over the canvas (Photoshop's selection channel). It is part of the undoable document state: undo/redo restore it, and a transaction that changes it sets `affected.selection`. A selection whose coverage is 0 everywhere is stored as no selection (`snapshot.selection = null`).

**Masking.** While a selection exists, every pixel-writing op masks its effect with `k = m(x, y) / 255` (float): `stroke.apply` uses `S = M * opacity * k`; `gradient.apply` uses `S = g_a * opacity * k`; `fill.apply` and `fill.flood` composite with alpha `(color[3] / 255) * k`; `pixels.clear` sets `A = A_l * (1 - k)` (colour unchanged). The multiplications happen in that order in 32-bit float, so the WGSL preview (which samples the same mask as an `r8unorm` texture) matches within ±1. `k = 0` leaves pixels bit-identical. An explicit `clip` / `rect` argument still applies in addition. `fill.flood` finds its region (§5.1) on the whole canvas, ignoring the selection; only the write is masked. `pixels.clear` under a selection keeps the colour bytes (so select-all + clear gives `(C, 0)`, not `(0, 0, 0, 0)` as a clear without selection does; both are fully transparent). Layer ops that create or combine pixels (`layer.create` with `fill`, `layer.duplicate`, `layer.merge_down`, `image.place`) are not masked. `layer.translate`, `canvas.resize` and `image.resize` ignore the selection (the latter two keep it, remapped); `layer.transform` transforms only the selected pixels (§5.5).

**Shapes** (`selection.set`). `shape` is one of:

| `kind` | fields | coverage `c(p)` at pixel centre `p = (x + 0.5, y + 0.5)` |
|---|---|---|
| `rect` | `x, y, w, h` | `x, y, x+w, y+h` are rounded to integers first; `c = 1` inside, `0` outside (no antialiasing, as Photoshop's rectangular marquee) |
| `ellipse` | `x, y, w, h` (bounding box, float) | inside test `((px - cx) / rx)² + ((py - cy) / ry)² ≤ 1` |
| `polygon` | `points: [x0, y0, x1, y1, …]` (≥ 3 points, float, implicitly closed) | non-zero winding rule |
| `all` | — | `c = 1` everywhere |

With `antialias: true`, `ellipse` and `polygon` coverage is the fraction of the 4 × 4 sub-sample points `(x + (i + 0.5) / 4, y + (j + 0.5) / 4)` that are inside; otherwise only the centre is tested. `w ≤ 0`, `h ≤ 0` or fewer than 3 points → `INVALID_ARGUMENT`.

**Feather** (`feather > 0` on `selection.set`, or `selection.feather {radius}` on the existing selection): the shape's coverage (or the selection) is blurred by a separable Gaussian with `σ = radius / 2`, kernel radius `ceil(3σ)`, weights normalised, outside the canvas counting as 0 (unselected). Horizontal pass then vertical pass, float intermediate, rounded once at the end. `selection.feather` with no selection → `INVALID_ARGUMENT`.

**Combining** the new coverage `c` (0..1) with the existing selection `e = m / 255` (0 when there is none):

| `mode` | result |
|---|---|
| `replace` | `c` |
| `add` | `max(e, c)` |
| `subtract` | `min(e, 1 - c)` |
| `intersect` | `min(e, c)` |

Store `m = floor(clamp(v, 0, 1) * 255 + 0.5)`.

**Magic wand** (`selection.wand`): the pixel set of §5.1 (`fill.flood` matching with the same `tolerance`, `contiguous` and `sample`; the target layer is the `layer` sample source), as coverage 1, combined with `mode`. It ignores the existing selection when finding the region (Photoshop does too). **From alpha** (`selection.from_alpha`): `c = A_layer / 255`. **Invert**: `m' = 255 - m` (no selection → everything selected). **Translate**: the mask moves by integer `(dx, dy)`; what leaves the canvas is dropped.

`selection.read` returns the stored bytes, so the page shows and masks with exactly what the worker uses.


**Quick Selection** (`selection.quick {size, dabs: [x0, y0, …], mode, sample?}`, target = the layer to sample): the pixels under the brush (circles of diameter `size` at the dabs) are seeds; their colours, quantised to a 16³ grid and dilated by one cell, form the colour model; the region floods 4-connected from the seeds through pixels whose cell is in the model and whose edge strength (3×3 Sobel / 4, the strongest channel) is below 48 — over the whole canvas up to 4096², else within the stroke's box grown by max(4·size, 2048). The region (coverage 255) combines with the selection by `mode`. This is this editor's approximation of Photoshop's tool (which uses a graph cut); the page re-sends the growing stroke while dragging and amends one History step.

**Grow / Similar** (`selection.grow {tolerance?: 0..255 (32), similar?: false, sample?: "layer" | "composite"}`, target = the layer to sample; Photoshop's Select ▸ Grow / Similar with the Magic Wand's tolerance): the colours of the pixels selected with coverage ≥ 128 are marked in a 256³ table, which is dilated by `tolerance` along each channel (the Magic Wand's per-channel metric); a pixel qualifies when its colour is marked and its alpha lies within `tolerance` of the selected pixels' alpha range. Grow adds the qualifying pixels 4-connected to the selection, Similar adds all of them (coverage 255); no selection → `INVALID_ARGUMENT`.
### 5.6.1 Select > Modify and Edit > Stroke

With `a` the selection's coverage (0..1) and `d_out` / `d_in` the exact Euclidean distances from a pixel to the nearest pixel with `a ≥ 0.5` / `a < 0.5` (the layer-style transform, §5.12), computed over the selection bounds grown by `radius + 2` where pixels beyond the canvas copy the nearest canvas pixel (so a selection touching the canvas edge does not shrink from it: Photoshop's "Apply effect at canvas bounds" off):
- **expand** `r`: `max(a, clamp(r + 1 − d_out, 0, 1))` (round corners);
- **contract** `r`: `a ≥ 0.5 ? min(a, clamp(d_in − r, 0, 1)) : 0`;
- **border** `w`: `min(expand(w), 1 − contract(w))` — a band of about `2w` across the edge;
- **smooth** `r`: selected (255) where more than half of the `(2r+1)²` neighbourhood (clipped to the region) has `a ≥ 0.5`, otherwise 0.
An empty result leaves no selection (a warning). No selection → `INVALID_ARGUMENT`.

`stroke.selection` uses the layer-style stroke coverage (§5.12) with `a` in place of the layer's alpha: `inside` (`S` = width inside), `outside` (`S` outside), `center` (`S/2` on each side), times `opacity`, and source-overs `color` through it onto the layer (layer locks as in §5.14). No selection → `INVALID_ARGUMENT`.

### 5.6.1.1 Select and Mask (`selection.refine`)

`selection.refine {radius (0..250 px), smooth (0..100), feather (0..250 px), contrast (0..100 %), shift (−100..100 %), output: "selection" | "layer_mask"}` replaces the selection (or, with `layer_mask`, gives the target layer a mask from the result and deselects; a layer that already has a mask → `INVALID_ARGUMENT`). Steps, in order, over the selection's bounds plus a margin:

1. **Edge detection** (`radius > 0`): a pixel whose `radius` window is entirely selected (≥ 128) is foreground, entirely unselected is background, otherwise unknown. For an unknown pixel, `F` and `B` are the mean colours of the foreground / background pixels within `2 · radius` of it in the visible composite, and alpha = `clamp((I − B)·(F − B) / |F − B|²)` (no foreground nearby → 0, no background → 1, `|F − B|²` < 1e-4 → unchanged).
2. **Smooth**: Gaussian blur σ = `smooth / 100 · 4`, then contrast `1 + 2 · smooth / 100` around 0.5.
3. **Feather**: Gaussian blur σ = `feather`.
4. **Contrast**: `(a − 0.5) / (1 − contrast / 100) + 0.5`, clamped.
5. **Shift edge**: `a^g` with `g = 1 / (1 + shift / 50)` for positive shift (grow), `1 − shift / 50` for negative (shrink); only partially selected pixels move.

No selection → `INVALID_ARGUMENT`. The page previews by undoing its previous preview and applying again, so each preview starts from the original selection.

### 5.6.2 Select > Color Range

Per pixel of the composite (default) or of the target layer: **sampled** — `d` = the smallest Euclidean RGB distance (0..255 per channel) to the sampled colours, coverage `clamp((F − d) / (F / 2), 0, 1)` for fuzziness `F` (full within `F/2`, none from `F`; `F = 0` selects exact matches only); **highlights / midtones / shadows** — with `Y = (299 R + 587 G + 114 B) / 1000`: shadows `clamp((128 − Y) / 64, 0, 1)`, highlights `clamp((Y − 128) / 64, 0, 1)`, midtones `clamp(1 − (|Y − 128| − 32) / 32, 0, 1)`. The coverage is multiplied by the pixel's alpha, then combined with the selection by `mode`. Photoshop-like (its distance is perceptual, not RGB).

### 5.7 Adjustments (`adjust.apply`)

Destructive Image > Adjustments on the target layer's pixels. Colour channels are `c = v / 255` (straight alpha, sRGB-encoded, 32-bit float); alpha is never changed. Each kind maps `(r, g, b)` to `(r', g', b')`:

| `kind` | params | mapping |
|---|---|---|
| `invert` | — | `c' = 1 - c` |
| `desaturate` | — | `l = (max(r,g,b) + min(r,g,b)) / 2`; `r' = g' = b' = l` |
| `threshold` | `level: 1..255` | in 8-bit integers `Y = 299 R + 587 G + 114 B` (exact, so CPU and GPU agree at the boundary); `c' = (Y >= 1000 * level) ? 1 : 0` for all three channels |
| `levels` | `in_black: 0..253, in_white: 2..255 (> in_black + 1), gamma: 0.1..9.99, out_black: 0..255, out_white: 0..255` | per channel: `t = clamp((c - ib) / (iw - ib), 0, 1)`; `t = pow(t, 1 / gamma)`; `c' = ob + (ow - ob) * t` with `ib = in_black / 255` etc. (the composite RGB channel of Photoshop's Levels) |
| `hue_saturation` | `hue: -180..180, saturation: -100..100, lightness: -100..100` | §5.7.1 |
| `curves` | `lut: [256 integers 0..255]` (the page computes it from the curve's points), `points?: [[x, y], …]` (2–16 pairs 0..255, kept with an adjustment layer so the curve can be edited again; not used to compute) | per channel on the 8-bit value: `c' = lut[v] / 255` |
| `brightness_contrast` | `brightness: -150..150, contrast: -50..100` | `B = brightness / 255`, `K = contrast >= 0 ? 1 / (1 - contrast / 101) : 1 + contrast / 100`; `c' = clamp((c - 0.5) * K + 0.5 + B, 0, 1)` (clamped before the selection blend; Photoshop-like, not bit-identical) |
| `posterize` | `levels: 2..255` | integers: `t = (2 v (L - 1) + 255) div 510`, `v' = (2 t 255 + (L - 1)) div (2 (L - 1))` with `L = levels`; `c' = v' / 255` (`levels: 255` is not an exact identity: 127 → 128) |
| `exposure` | `exposure: -20..20` (stops), `offset: -0.5..0.5`, `gamma: 0.01..9.99` | per channel in linear light: `x = lin(c) * 2^exposure + offset`; `x = x <= 0 ? 0 : x^(1 / gamma)`; `c' = srgb(clamp(x, 0, 1))` with the sRGB transfer functions `lin` / `srgb` |
| `vibrance` | `vibrance: -100..100, saturation: -100..100` | HSL as §5.7.1: `s1 = clamp(s * (1 + saturation / 100), 0, 1)`; `s2 = clamp(s1 * (1 + vibrance / 100 * (1 - s1)), 0, 1)` (dull colours move most, greys stay); `(r', g', b') = rgb(h, s2, l)` |
| `color_balance` | `shadow_r, shadow_g, shadow_b, mid_r, mid_g, mid_b, high_r, high_g, high_b: -100..100` (`_r` cyan–red, `_g` magenta–green, `_b` yellow–blue), `preserve: 0 \| 1` (default 1) | `L8 = (max(R,G,B) + min(R,G,B) + 1) / 2` in 8-bit integers, `l = L8 / 255`; GIMP's range masks `ws = clamp((l - 0.333) / -0.25 + 0.5, 0, 1) * 0.7`, `wm = clamp((l - 0.333) / 0.25 + 0.5, 0, 1) * clamp((l - 0.667) / -0.25 + 0.5, 0, 1) * 0.7`, `wh = clamp((l - 0.667) / 0.25 + 0.5, 0, 1) * 0.7`; per channel `c' = clamp(c + (shadow * ws + mid * wm + high * wh) / 100, 0, 1)`; with `preserve`, the result's HSL lightness is set back to `(max + min) / 510` (Photoshop-like) |
| `black_white` | `reds, yellows, greens, cyans, blues, magentas: -200..300` (%; Photoshop's default 40, 60, 40, 60, 20, 80) | sort the channels into max / mid / min (ties: red, green, blue); `grey = min + (mid - min) * w(secondary) + (max - mid) * w(primary)` where the primary is the max channel's hue (reds / greens / blues) and the secondary the max and mid channels' (yellows = red+green, cyans = green+blue, magentas = red+blue), `w = percent / 100`; `r' = g' = b' = clamp(grey, 0, 1)` |
| `gradient_map` | `from_r, from_g, from_b, to_r, to_g, to_b: 0..255` (default black → white; the page swaps them for Reverse); optional `stops: [{at, color: [r,g,b], mid?}]` (1..64, §5.2 colour stops; the page keeps `from` / `to` equal to the end stops) | `y = (299 R + 587 G + 114 B) / 255000` in 8-bit integers; `c' = from + (to - from) * y` per channel. With `stops`: `c'` = the §5.2 stop colour at `t = y`, taken as the nearest of 4096 table entries (the same table and index on the GPU display, so the composite golden stays exact). PSD Gradient Map (`grdm`) keeps every colour stop and its midpoint both ways |
| `photo_filter` | `filter_r, filter_g, filter_b: 0..255` (default 236, 138, 0: Warming Filter (85)), `density: 1..100` (25), `preserve: 0 \| 1` (1) | `n = c + (c · f − c) · density / 100` per channel; with `preserve` the HSL lightness of `n` is replaced by the original's `(max + min) / 510` as in Color Balance. This editor's definition (Photoshop's is not published). |
| `channel_mixer` | `red_r, red_g, red_b, red_c, green_r, …, blue_c: −200..200` (%; default identity), `monochrome: 0 \| 1` | output channel `o = clamp(R · o_r + G · o_g + B · o_b + o_c, 0, 1)` (weights / 100, `R, G, B` in 0..1); with `monochrome` every output uses the red row (the page shows it as Gray, starting at 40 / 40 / 20). The page's shader reads the 12 weights from the LUT buffer. |
| `selective_color` | `<range>_<ink>: −100..100` (%, default 0) for ranges `reds, yellows, greens, cyans, blues, magentas, whites, neutrals, blacks` and inks `c, m, y, k`; `relative: 0 \| 1` (default 1) | with `max, mid, min` of `R, G, B` (ties go to red, then green), each range's weight: reds / greens / blues `max − mid` when that channel is the max; cyans / magentas / yellows `mid − min` when red / green / blue is the min; whites `2 (min − 0.5)` when min > 0.5; blacks `2 (0.5 − max)` when max < 0.5; neutrals `max(0, 1 − |max − 0.5| − |min − 0.5|)`. Per channel (`c` → R, `m` → G, `y` → B) the ink `i = 1 − v` becomes `clamp(i + Σ w · (ink + k) / 100 · (relative ? i : 1), 0, 1)`. A common approximation; Photoshop's own math is not published. The page's shader reads the 36 values from the LUT buffer. |
| `replace_color` | `color_r, color_g, color_b: 0..255` (the picked colour), `fuzziness: 0..200` (default 40), `hue: −180..180`, `saturation`, `lightness: −100..100` | weight `w` as Select > Color Range's sampled colours (§5.6) for the one colour, from the 8-bit pixel; the result is `v + (HS(v) − v) · w` with `HS` the `hue_saturation` formula above. Destructive only (`adjust.apply`), as in Photoshop. |

**Auto commands** (`adjust.auto {mode: "tone" | "contrast" | "color" | "equalize"}`, layer pixels only): a histogram per channel of the layer's pixels with alpha > 0 inside the selection (its bounds; any coverage > 0 counts), then a table per channel applied as `c' = round(c + (T[c] − c) · k)` (`k` the selection coverage, alpha unchanged). With the 0.1 % clip points `lo` / `hi` (Photoshop's default): **tone** stretches each channel from its own `lo..hi` to `0..255`; **contrast** uses one `lo..hi` from the three channels together (keeps the colour balance); **color** is **tone** plus a gamma per channel (clamped to 0.25..4) taking its stretched mean to the average of the three means; **equalize** maps every channel through the normalised cumulative histogram of all three channels. These are this editor's definitions of Photoshop's Auto Tone / Auto Contrast / Auto Color / Equalize.

**5.7.1 Hue/Saturation.** Convert to HSL (`max`, `min`, `l = (max + min) / 2`, `d = max - min`; `s = d == 0 ? 0 : d / (1 - |2l - 1|)`; `h` in degrees `0..360` by the standard hexcone formula, `h = 0` when `d == 0`). Then `h' = h + hue` wrapped into `0..360`; `S = saturation / 100`: `s' = clamp(s * (1 + S), 0, 1)` (greys stay grey); convert `(h', s', l)` back to RGB (standard HSL→RGB). Then lightness `L = lightness / 100`: `c'' = L >= 0 ? c' * (1 - L) + L : c' * (1 + L)`. This is Photoshop-like, not bit-identical to Photoshop (its algorithm is not published); differences are stated here so tests stay meaningful.

**Selection and store.** With `k` the selection coverage (§5.6; `k = 1` without a selection): `c_out = c + (c' - c) * k`, then store as in §5 (`floor(clamp(v, 0, 1) * 255 + 0.5)`). Pixels with `k == 0` and fully transparent pixels (`A == 0`) are left bit-identical. `affected.rects`: the layer bounds ∩ selection bounds. Parameter out of range → `INVALID_ARGUMENT`. The page's WGSL preview and its GPU bake follow the same formulas in the same order and must match within ±1.

### 5.8 Layer masks

A raster layer has at most one mask: 8-bit values `n(x, y) ∈ 0..255` over the canvas (Photoshop's layer mask; 255 reveals, 0 hides), stored like the selection (§5.6) with a per-mask `default` value for everything not stored (255 after `reveal_all`, 0 after `hide_all`; `selection` → default 0 and the selection's coverage; `selection_inverse` → default 255 and `255 - m`; `selection` / `selection_inverse` without a selection → like `reveal_all` / `hide_all`). `mask.add` on a layer that has a mask → `INVALID_ARGUMENT`. A **group** can have a mask too: it scales the group's result per pixel, `k = opacity · n/255` (an isolated group blends its result with coverage `k`; a pass-through group mixes it with the backdrop by `k`), so it hides everything inside the group at once; `layer.translate` on the group moves its mask with the contents, PSD keeps it on the folder record, and `layer.merge` (Merge Group) keeps it on the merged layer. Masks are part of the undoable state; a mask change bumps the node's `mask.generation`, puts the layer in `affected.objects` and its changed rect in `affected.rects` with `"channel": "mask"`.

**Compositing (§6).** With an enabled mask the layer's source alpha becomes `as = A_layer * (n / 255) * opacity` (in that order, float). A disabled mask is ignored. Export and `composite.read` follow the same rule.

**Editing the mask.** `stroke.apply`, `fill.apply`, `gradient.apply` and `adjust.apply` accept `"channel": "mask"` (default `"pixels"`). On the mask the colour becomes grey `g = (299 R + 587 G + 114 B) / 255000` (float from 8-bit integers; for `gradient.apply` the `from`/`to` colours are converted first and then mixed), the value is `c = n / 255`, and with the op's coverage `S` (§5, §5.2; `fill.apply`: `S = color[3] / 255`) the new value is `c' = c + (g - c) * S`. The `eraser` tool on the mask paints the given colour like `brush` (the page sends the background colour, as Photoshop does). `adjust.apply` on the mask treats `c` as the grey value of all three channels and stores the first channel of the result. The selection multiplies `S` (or the adjustment's blend) by `k` exactly as on pixels. Store as in §5.

**Mask follows its layer.** `layer.translate` moves the mask with the pixels (uncovered area gets `default`); `layer.transform` and `image.resize` resample it with the same matrix / kernel (one channel, no premultiplication; outside the source → `default`); `canvas.resize` shifts it like the pixels (new area = `default`); `layer.duplicate` copies it; `layer.merge_down` applies an enabled mask to the upper layer before merging (a disabled mask is dropped); `mask.apply` sets `A = A * n / 255` (stored as in §5, colour bytes unchanged; pixels with `n == 255` bit-identical) and removes the mask.

### 5.9 Moving selected pixels (`pixels.move`)

With a selection `k` (§5.6) on the target layer, integer offset `d = (dx, dy)`, and optional `fill` (the page sends the background colour when the target is the opaque bottom "Background" layer, as Photoshop does):

```
hole(p)  = fill ? mix_straight(L(p), fill, k(p)) : (C_L(p), A_L(p) * (1 - k(p)))
float(p) = (C_L(p - d), A_L(p - d) * k(p - d))           (outside the canvas → transparent)
out(p)   = float(p) source-over hole(p)                   (§5 brush formula with S = float alpha, C_b = float colour)
```

`mix_straight(L, F, k)`: alpha `A = A_L + (F_a - A_L) * k`, colour `C = A > 0 ? (C_L A_L (1 - k) + C_F F_a k) / A : 0`. The selection moves by `d` in the same transaction (as `selection.translate`). Without a selection → `INVALID_ARGUMENT` (the page uses `layer.translate`). The layer's mask, if any, is not moved (Photoshop moves only pixels when the mask is unlinked; v1 has no link toggle, so masks stay). `affected.rects`: the union of the selection bounds before and after. Store as in §5; pixels outside both bounds are bit-identical.

### 5.10 Text layers

A node with `"kind": "text"` carries `"text": {content, font, size, color: [r,g,b], x, y, align: "left" | "center" | "right", leading, antialias}` (`content` may contain `\n`; `size` and `leading` in document pixels; `x, y` is the anchor: the first baseline's left, centre or right point). The worker treats it as data: it does not shape or rasterize text. The page renders the text and sends the pixels: `rect` is `{x, y, w, h}` in document pixels and the binary is `w * h * 4` bytes of RGBA8 straight alpha, row-major (wrong size → `INVALID_ARGUMENT`). `text.create` makes a new layer whose pixels are the binary placed at `rect` (outside the canvas dropped; elsewhere transparent); `text.update` replaces the layer's text and all its pixels the same way. Both are undoable; the receipt has `structure: true` and the old ∪ new rects. Masks, opacity, blend modes, visibility, reorder, duplicate, translate (the anchor moves too), merge down (the result is `raster`) and compositing behave as for raster layers. Pixel-editing ops on a text layer (`stroke.apply`, `fill.*`, `gradient.apply`, `pixels.*`, `adjust.apply` on pixels, `layer.transform`) → `INVALID_ARGUMENT` with message `"rasterize the type layer first"`; the page offers `layer.rasterize` like Photoshop. `canvas.resize`/`canvas.crop` move the anchor; `image.resize` rasterizes text layers (v1).

Paragraph text (optional fields, page-rendered like the rest): `box: {w, h}` (1..1e6 document pixels) makes `x, y` the box's top-left; lines wrap at spaces inside `w` (a word longer than the box breaks between characters), the first baseline is `y + ascent`, `align` places each line inside the box, and pixels outside the box are clipped. `tracking` (−1000..10000, thousandths of an em) adds `tracking / 1000 · size` after every character. `justify: true` (with `box`) spreads every line except the last of each paragraph to the box width by widening its spaces (Photoshop's "Justify last left"). The worker validates these fields and stores them; it still never lays out text.

### 5.11 Filters (`filter.apply`)

Destructive Filter menu commands on the target layer's pixels.

| `kind` | params |
|---|---|
| `gaussian_blur` | `radius: 0.1..250` (px, Photoshop's Radius; σ = radius) |
| `unsharp_mask` | `radius: 0.1..250`, `amount: 0..5` (Photoshop's Amount / 100), `threshold: 0..255` integer, default 0 |
| `box_blur` | `radius: 1..2000` integer |
| `motion_blur` | `angle: −360..360` (degrees, counter-clockwise from +x), `distance: 1..2000` integer px |
| `add_noise` | `amount: 0.001..4` (Photoshop's Amount / 100), `distribution: "uniform" \| "gaussian"` (default uniform), `monochromatic` (false), `seed: 0..2³²−1` |
| `high_pass` | `radius: 0.1..250` |
| `minimum`, `maximum` | `radius: 1..500` integer (square) |
| `emboss` | `angle: −360..360` (the light's direction), `height: 1..10` integer px, `amount: 0.01..5` (Amount / 100) |
| `find_edges` | — |
| `twirl` | `angle: −999..999` (degrees at the centre) |
| `pinch`, `spherize` | `amount: −1..1` (Photoshop's Amount / 100) |
| `polar` | `mode: "rect_to_polar" \| "polar_to_rect"` (default `rect_to_polar`) |
| `mosaic` | `cell: 2..200` integer px |
| `crystallize` | `cell: 3..300` integer px |
| `blur`, `blur_more`, `sharpen`, `sharpen_more`, `average`, `despeckle` | — |
| `median` | `radius: 1..100` integer px |
| `hsb_hsl` | `mode: "hsb" \| "hsl"` (default hsb) |
| `custom` | `kernel`: 25 integers −999..999 (5 × 5, row-major, centre at index 12), `scale: 1..9999`, `offset: −9999..9999` |
| `tiles` | `count: 1..99` (tiles across the shorter side), `max_offset: 1..99` (%), `background: [r,g,b]` (required) |
| `trace_contour` | `level: 0..255`, `edge: "lower" \| "upper"` (default lower) |
| `dust_scratches` | `radius: 1..100` integer px, `threshold: 0..255` levels |
| `color_halftone` | `radius` 4..127 (Max. Radius, px), `channel1..3` screen angles in degrees (108, 162, 90). Per channel `c`: the cell size is `2·radius` in a grid rotated by the channel's angle; for each of the 3×3 cells around the pixel, `v` is the channel's box mean (radius `round(radius / 2)`) at the cell centre and the dot radius is `cell · (√(v / π) + 0.1429 v⁴)` (area ≈ `v`, touching the corners at `v = 1`); the channel is the largest antialiased coverage `clamp(r − d + 0.5, 0, 1)`. Alpha kept |
| `cutout`, `poster_edges`, `glowing_edges` | Filter Gallery effects. `cutout {levels 2..8 (4), simplicity 0..10 (4), fidelity 1..3 (2)}`: surface blur (threshold 40) of radius `round(0.4 · simplicity · (4 − fidelity))`, then each channel posterized to `levels`. `poster_edges {thickness 0..10 (2), intensity 0..10 (1), posterization 0..6 (2)}`: Gaussian 0.8, per-channel Sobel magnitude (÷4) widened by `thickness / 3` 3×3 max passes, normalised by its 99th percentile `p` (≥ 0.02); colour posterized to `2 + posterization` levels and darkened by `clamp((e / p − 0.3) · 0.4 · intensity, 0, 1)` with `e` the channel mean. `glowing_edges {width 1..14 (2), brightness 0..20 (6), smoothness 1..15 (5)}`: Gaussian `0.3 · smoothness`, the same Sobel widened by `width / 2` passes, each channel = `edge · brightness / 8 / p`. Alpha kept |
| `photocopy`, `grain`, `ink_outlines` | More Filter Gallery effects, same parameter table. `photocopy {detail 1..24 (7), darkness 1..50 (8)}`: Gaussian 0.8, luminance `Y`, local mean `m` from two box passes of radius `detail`; `d = max(0, m − Y)` normalised by its 99th percentile `q` (≥ 0.02); output grey `1 − clamp(d / q · darkness / 12, 0, 1)`. `grain {intensity 0..100 (40), contrast 0..100 (50)}`: no blur; per-pixel hashed noise `(u − 0.5) · intensity / 100 · 0.6` added to every channel, then `(v − 0.5) · (1 + contrast / 200) + 0.5`. `ink_outlines {stroke_length 1..50 (4), dark 0..50 (20), light 0..50 (10)}`: Gaussian 0.8, the Poster Edges Sobel widened by `stroke_length / 10` passes, `ink = clamp((e / p − 0.25) · dark / 25, 0, 1)`, each channel `(c + 0.3 · light / 50) · (1 − ink)`. Alpha kept |
| `glass`, `ocean_ripple`, `diffuse_glow` | Filter Gallery ▸ Distort, no pre-blur. Noise `N(p)` = (2 · value noise + value noise at twice the frequency) / 3 on hashed lattice values. `glass {distortion 0..20 (5), smoothness 1..15 (3), scaling 50..200 (100)}`: cell `(2 + 1.5 · smoothness) · scaling / 100` px; each pixel samples bilinearly at an offset of `(N₁ − 0.5, N₂ − 0.5) · 2 · 0.6 · distortion` px. `ocean_ripple {ripple_size 1..15 (9), ripple_magnitude 0..20 (9)}`: cell `1 + 1.2 · ripple_size` px; offset `sin(6π · (N − 0.5)) · 0.8 · ripple_magnitude` px per axis. `diffuse_glow {graininess 0..10 (6), glow_amount 0..20 (10), clear_amount 0..20 (15), background [r,g,b] (white)}`: with `t = clamp((Y − 0.9·c) / (1 − 0.9·c))`, `c = clear_amount / 20`, the glow `g = clamp(1.5 · glow_amount / 20 · smoothstep(t))` mixes the pixel towards `background`; a hashed fraction `graininess / 10 · g / 2` of pixels is darkened to 55 % (grain). Alpha kept |
| `stamp`, `torn_edges`, `reticulation`, `note_paper` | Filter Gallery ▸ Sketch; output `fg + (bg − fg) · p` per channel from `foreground` ([0,0,0]) and `background` ([255,255,255]), `Y` the luminance after the pre-blur. `stamp {light_dark_balance 0..50 (25), smoothness 1..50 (5)}`: Gaussian `0.3 · smoothness`, `p = clamp((Y − balance / 50) / 0.04 + 0.5)`. `torn_edges {image_balance 0..50 (25), smoothness 1..15 (11), contrast 1..25 (17)}`: Gaussian `0.4 · smoothness`, `p = clamp((Y + 0.25 · (N(0.35·xy) − 0.5) − balance / 50) · 0.8 · contrast + 0.5)` (N: the Glass noise). `reticulation {density 0..50 (12), foreground_level 0..50 (40), background_level 0..50 (5)}`: no blur, `p = 1 − clamp(((1 − Y)(0.5 + fg_level / 50) − 0.5 · bg_level / 50 + 1.2 · density / 50 · (u − 0.5) − 0.25) · 3 + 0.5)` with `u` per-pixel hashed noise. `note_paper {image_balance 0..50 (25), graininess 0..20 (10), relief 0..25 (11)}`: Gaussian 1.5, `p = T(x, y)` with `T = clamp((Y − balance / 50) / 0.06 + 0.5)`, plus `0.35 · relief / 25 · (T(x−1, y−1) − T(x+1, y+1)) + 0.2 · graininess / 20 · (u − 0.5)` added to every channel. Alpha kept |
| `charcoal`, `chalk_charcoal`, `bas_relief`, `chrome` | More Sketch effects; the first three use `foreground` / `background` like Stamp (`fg + (bg − fg) · p`), Chrome is grey. Streaks `S` are means of hashed values along a diagonal. `charcoal {thickness 1..7 (1), detail 0..5 (5), balance 0..100 (50)}`: Gaussian 1; `p = clamp((Y − balance / 100 − detail · E + 0.6 · (S − 0.5)) · 4 + 0.5)` with `E` the sum of central differences and `S` over `2 · (2 + thickness) + 1` px along ↗. `chalk_charcoal {charcoal_area 0..20 (6), chalk_area 0..20 (6), pressure 0..5 (1)}`: Gaussian 1; `p = 0.5` between `0.45 − charcoal_area / 40` and `0.55 + chalk_area / 40`, darker below (↗ streaks, ≤ 0.5) and lighter above (↘ streaks, ≥ 0.5), slope `4 · (0.3 + 0.1 · pressure)`. `bas_relief {detail 1..15 (13), smoothness 1..15 (3), light 0..7 (0)}`: Gaussian `0.5 · smoothness`, `p = clamp(0.5 + 0.6 · detail · (lx · ∂Y/∂x + ly · ∂Y/∂y))`; light index 0–7 = bottom, bottom left, left, top left, top, top right, right, bottom right with `(lx, ly)` = (0,1), (−1,1), (−1,0), (−1,−1), (0,−1), (1,−1), (1,0), (1,1). `chrome {detail 0..10 (4), smoothness 0..10 (7)}`: Gaussian `1 + 0.8 · smoothness`, grey `0.5 + 0.5 · sin(2π · Y · (1.5 + 0.35 · detail))`. Alpha kept |
| `graphic_pen`, `halftone_pattern`, `plaster`, `water_paper` | More Sketch effects; the first three use `foreground` / `background` (`fg + (bg − fg) · p`). Gaussian 0.6 except Plaster. `graphic_pen {stroke_length 1..15 (15), balance 0..100 (50), direction 0..3 (0: right diagonal, 1 horizontal, 2 left diagonal, 3 vertical)}`: `p = 1` when `Y + 0.9 · (S − 0.5) > balance / 100`, else 0, `S` the mean of hashed values over `2 · (1 + stroke_length) + 1` px along the chosen direction. `halftone_pattern {size 1..12 (1), contrast 0..50 (5), pattern 0..2 (0 dot, 1 circle, 2 line)}`: period `c = 2 + 2 · size` px, `p = clamp((d − 1.1 · √(1 − Y)) · (2 + 0.6 · contrast) + 0.5)`; `d` over half a period is the distance to the cell centre (dot), to the middle of the ring at distance `r mod c` from the canvas centre (circle) or to the middle of the row band (line). `plaster {image_balance 0..50 (20), smoothness 1..15 (2), light 0..7 (4 = top)}`: Gaussian `1 + 0.5 · smoothness`, `T = clamp((Y − balance / 50) / 0.08 + 0.5)`, `p = clamp(0.25 + 0.5 · T + 0.4 · (T(x+lx, y+ly) − T(x−lx, y−ly)))` with the Bas Relief light table. `water_paper {fiber_length 3..50 (15), brightness 0..100 (60), contrast 0..100 (80)}`: keeps the image colours; mean over `2 · ⌊fiber_length / 3⌋ + 1` px, vertically or horizontally per hashed 3 × 3 block, then `(v − 0.5) · (0.2 + contrast / 80) + 0.5 + (brightness − 50) / 200`. Alpha kept |
| `conte_crayon`, `angled_strokes`, `sprayed_strokes`, `sumi_e` | Gaussian 0.8 (Sumi-e `0.4 · stroke_width`). `conte_crayon {foreground_level 1..15 (11), background_level 1..15 (7)}` (Sketch, `foreground` / `background`): `p = 0.5 − (0.5 − Y) · fg_level / 15` below mid grey, `0.5 + (Y − 0.5) · bg_level / 15` above, plus a fixed canvas texture (−0.06 on every 6th row / column, ±0.03 hashed). `angled_strokes {direction_balance 0..100 (50), stroke_length 3..50 (15), sharpness 0..10 (3)}`: mean over `2 · ⌊length / 3⌋ + 1` px along ↗ where `Y > balance / 100`, ↘ otherwise, plus `0.06 · sharpness · (S − 0.5)`. `sprayed_strokes {stroke_length 0..20 (12), spray_radius 0..25 (7)}`: the ↗ mean over `2 · (1 + ⌊length / 3⌋) + 1` px along `direction` 0..3 (right diagonal, horizontal, left diagonal, vertical; default 0) around a point offset by up to `spray_radius` px per axis (hashed). `sumi_e {stroke_width 3..15 (10), stroke_pressure 0..15 (2), contrast 0..40 (16)}`: each channel `(v − 0.5) · (1 + contrast / 10) + 0.5 − 0.02 · pressure`. Alpha kept |
| `colored_pencil`, `fresco`, `rough_pastels`, `smudge_stick`, `underpainting`, `texturizer` | The last Artistic effects and Texture ▸ Texturizer. Canvas texture `W(s) = sin(2πx / 6s) · sin(2πy / 6s) + 0.6 · (u − 0.5)` (`u` hashed on `2s` px cells), relief `R(s) = (W at (x−1, y−1) − W at (x+1, y+1)) / 2`. `colored_pencil {pencil_width 1..24 (4), stroke_pressure 0..15 (8), paper_brightness 0..50 (25), background}`: hatch value = mean of hashes over `2 · ⌊width / 2⌋ + 1` steps along ↘; where it is below `(1 − Y)(0.4 + 0.04 · pressure) + 0.15` the pixel keeps its colour, else paper `background · paper_brightness / 50`. `fresco {brush_size, brush_detail, texture}` (as Dry Brush): surface blur `round(1 + 1.5 · size)`, posterize to `4 + 1.2 · detail` levels, `(v − 0.5) · 1.4 + 0.45` plus texture. `rough_pastels {stroke_length 0..40 (6), stroke_detail 1..20 (4), relief 0..50 (20)}`: ↘ mean over `2 · ⌊length / 4⌋ + 1` px, `+ (v − mean) · detail / 20 + 0.3 · relief / 50 · R(1)`. `smudge_stick {stroke_length 0..10 (2), highlight_area 0..20 (0), intensity 0..10 (10)}`: ↗ mean over `2 · (1 + length) + 1` px with Film Grain’s highlight glow. `underpainting {brush_size 0..40 (6), texture_coverage 0..40 (16), relief 0..50 (4)}`: Gaussian `0.5 · size`, `+ 0.6 · coverage / 40 · relief / 50 · R(1)`. `texturizer {scaling 50..200 (100), relief 0..50 (4), texture 0..3 (2)}`: `+ 0.6 · relief / 50 · R(scaling / 100)` with `W` per texture — 0 brick (16s × 8s bricks, alternate courses shifted half a brick, mortar ramp over 1.5 px, ±0.15 grain), 1 burlap (weave period 4s, ±0.6 noise), 2 canvas (as above), 3 sandstone (two octaves of value noise, cells 3s and 1.2s). The other effects always use canvas. Alpha kept |
| `film_grain`, `dry_brush`, `plastic_wrap`, `watercolor` | Filter Gallery ▸ Artistic. `film_grain {grain 0..20 (4), highlight_area 0..20 (0), intensity 0..10 (10)}`: no blur; `+ 0.5 · grain / 20 · (u − 0.5) · (1 − Y²)` per channel, then highlights above `1 − highlight_area / 40` pushed to white by `smoothstep · intensity / 10` (none when `highlight_area` is 0). `dry_brush {brush_size 0..10 (2), brush_detail 0..10 (8), texture 1..3 (1)}`: surface blur (threshold 40) of radius `round(1 + 1.5 · brush_size)`, posterized to `4 + 1.2 · brush_detail` levels, plus `0.06 · (texture − 1) · (u − 0.5)` on 2 × 2 cells. `plastic_wrap {highlight_strength 0..20 (15), detail 1..15 (9), smoothness 1..15 (7)}`: Gaussian `0.8 · smoothness`, the Poster Edges Sobel (no widening) normalised by its 99th percentile `e`; `shine = clamp((e − 0.6 · (1 − detail / 15)) · highlight_strength / 10)`, each channel `v + (1 − v) · shine`. `watercolor {brush_detail 1..14 (9), shadow_intensity 0..10 (1), texture 1..3 (1)}`: surface blur of radius `round(2 + 0.6 · (14 − brush_detail))`, each channel `v · (1 − clamp(e · (0.15 + 0.06 · shadow_intensity), 0, 0.8)) + 0.03 · texture · (u − 0.5)`. Alpha kept |
| `paint_daubs`, `palette_knife`, `sponge`, `neon_glow` | More Artistic effects. `paint_daubs {brush_size 1..50 (8), sharpness 0..40 (7), brush_type 0..5 (0)}`: surface blur (threshold 40) of radius `round(1 + brush_size / 3)`, then with `k = sharpness / 10`: simple `v + (v − mean₃ₓ₃) · k`; light / dark rough add / subtract `|u − 0.5| · 0.2 · k`; wide sharp uses `mean₅ₓ₅`; wide blurry `v + (mean₅ₓ₅ − v) · min(1, k)`; sparkle pushes 1.5 % of pixels (hashed) 70 % of the way to white. `palette_knife {stroke_size 1..50 (25), stroke_detail 1..3 (3), softness 0..10 (0)}`: surface blur of radius `round(1 + stroke_size / 4)`, posterized to `3 + 3 · stroke_detail` levels, `softness / 10` of the difference added back. `sponge {brush_size 0..10 (2), definition 0..25 (12), smoothness 1..15 (5)}`: Gaussian `0.3 · smoothness`; pits where two octaves of value noise (cell `2 + 1.5 · brush_size`) exceed 0.55 (`clamp((n − 0.55) · 6)`), each channel × `(1 − 0.6 · definition / 25 · pit)`. `neon_glow {glow_size −24..24 (5), glow_brightness 0..50 (15), color [r,g,b] ([37,116,255])}`: Gaussian 1, Poster Edges Sobel widened by `\|glow_size\| / 3` passes and normalised (`e ≤ 1`); each channel `0.35 · Y + color · clamp(e · glow_brightness / 15)`. Alpha kept |
| `accented_edges`, `dark_strokes`, `spatter`, `crosshatch` | Filter Gallery ▸ Brush Strokes. `accented_edges {edge_width 1..14 (2), edge_brightness 0..50 (38), smoothness 1..15 (5)}`: Gaussian `0.3 · smoothness`, Poster Edges Sobel widened by `edge_width / 2` passes and normalised (`e ≤ 1`); each channel `+ (edge_brightness − 25) / 25 · e`. `dark_strokes {balance 0..10 (5), black_intensity 0..10 (6), white_intensity 0..10 (2)}`: means over 7 px along ↘ and ↗; where the ↘ mean’s luminance is below `balance / 10` the ↘ mean × `(1 − 0.08 · black_intensity)`, else the ↗ mean pushed to white by `0.08 · white_intensity`. `spatter {spray_radius 0..25 (10), smoothness 1..15 (5)}`: Gaussian `0.2 · smoothness`; each pixel copies the one at an offset of `spray_radius · 2 · (0.6 u + 0.4 N − 0.5)` per axis (`N`: value noise with cell `1 + 0.6 · smoothness`). `crosshatch {stroke_length 3..50 (9), sharpness 0..20 (6), strength 1..3 (1)}`: mean of the ↘ and ↗ means over `2 · ⌊length / 2⌋ + 1` px plus `0.6 · sharpness / 20 · strength · (s − 0.5)`, `s` the mean of hashed streaks along both diagonals. Alpha kept |
| `stained_glass`, `craquelure`, `mosaic_tiles`, `patchwork` | Filter Gallery ▸ Texture, no pre-blur. Voronoi on a jittered grid (hashed seed per cell, 3 × 3 search) with nearest / second-nearest distances `F1`, `F2` in px and border distance `b = (F2 − F1) / 2`. `stained_glass {cell_size 2..50 (10), border_thickness 1..20 (4), light_intensity 0..10 (3), foreground [r,g,b] (black)}`: grid `1.6 · cell_size`; leading (`foreground`) where `b < border_thickness / 4`, else the pixel at the seed × `1 + light_intensity / 20 · max(0, 1 − F1 / cell)`. `craquelure {crack_spacing 2..100 (15), crack_depth 0..10 (6), crack_brightness 0..10 (9)}`: grid `crack_spacing`; `(v + 0.03 · (brightness − 5) + 0.15 · depth / 10 · (clamp(b / (cell / 2)) − 0.5)) · (1 − 0.8 · depth / 10 · clamp(1 − b / 1.5))`. `mosaic_tiles {tile_size 2..100 (12), grout_width 1..15 (3), lighten_grout 0..10 (9)}`: square tiles; the first `grout_width` rows / columns of each tile are grout `0.5 · Y + 0.06 · lighten_grout`, tiles keep the pixel ± 0.06 hashed per tile. `patchwork {square_size 0..10 (4), relief 0..25 (8)}`: squares of `2 + ⌊1.5 · square_size⌋` px filled with the pixel at the square centre, top / left edge `+ 0.3 · relief / 25`, bottom / right `−`. Alpha kept |
| `color_lookup` | `{size 2..65, table [size³ × 3 numbers, red fastest then green then blue, clamped to 0..1], domain_min? [r,g,b] ([0,0,0]), domain_max? [r,g,b] ([1,1,1])}` Image ▸ Adjustments ▸ Color Lookup: each channel value is mapped from the domain to `0..size−1` and the output is the trilinear mix of the 8 surrounding table entries (the `.cube` layout). Alpha kept; `INVALID_ARGUMENT` when the table length or domain does not fit |
| `radial_blur` | `{amount 1..100 (10), method "spin" \| "zoom" ("spin"), quality "draft" \| "good" \| "best" ("good"), center_x 0..1 (0.5), center_y 0..1 (0.5)}`. Centre `c` is a fraction of the canvas. Spin averages samples on the arc of `amount · 0.6°` centred on the pixel; Zoom averages samples on the segment from the pixel towards `c`, scale `1 → 1 − amount / 200`. Sample count `n = clamp(ceil(L · d), 1, cap)` with `L` the arc / segment length in pixels; draft `d = 0.25`, `cap = 24`, nearest sampling; good `0.5`, 64, bilinear; best `1`, 160, bilinear. Premultiplied, edges clamped |
| `lens_blur` | `{radius 0..100 (15), blades 3..8 (6), curvature 0..100 (0), rotation 0..360 (0), brightness 0..100 (0), threshold 0..255 (255), noise 0..100 (0), focal 0..255 (0), invert (false), depth "none" \| "transparency" \| "mask" ("none")}` Filter ▸ Blur ▸ Lens Blur. Iris = regular polygon with `blades` sides rotated by `rotation`, its edge blended towards the circle by `curvature / 100`; for each radius the iris is stored as one [left, right] span per row, and each pixel averages premultiplied colour over those spans from per-row prefix sums (cost ∝ radius). Pixels whose luminance ≥ `threshold / 255` count `1 + 4 · brightness / 100` times before averaging (specular highlights). Per-pixel radius = `radius` (depth none) or `round(radius · \|d − focal\| / 255)` with `d` the layer’s alpha (transparency) or its layer mask (mask; read in the op, `INVALID_ARGUMENT` without a mask), `255 − d` when `invert`. Noise adds `(u − 0.5) · noise / 400` per pixel. Smart filters use depth none |
| `facet`, `fragment`, `mezzotint` | Pixelate. `facet {}`: Kuwahara with four 3×3 quadrants around the pixel; the output is the RGBA mean of the quadrant whose luminance variance is smallest (flat areas clump, edges stay hard). `fragment {}`: premultiplied mean of the four copies at (±4, ±4), edges clamped. `mezzotint {type ("fine_dots") one of fine_dots, medium_dots, grainy_dots, coarse_dots, short_lines, medium_lines, long_lines, short_strokes, medium_strokes, long_strokes, seed (0)}`: each channel becomes 0 or 255 by comparing it with hashed noise; dots use 1 / 2 / 1 / 3 px noise blocks (grainy = mean of two hashes), lines hold one value along horizontal runs of 4 / 8 / 16 px with a random phase per row, strokes along ↘ diagonals of 4 / 8 / 16 steps. Alpha kept |
| `smart_blur` | `{radius 0.1..100 (3), threshold 0.1..100 (25), quality "low" \| "medium" \| "high" ("high"), mode "normal" \| "edge_only" \| "overlay_edge" ("normal")}`. Same sliding per-channel histograms as `surface_blur` over the square of half-size `round(radius)` (≥ 1), but every level within `±threshold` of the centre counts fully and the rest not at all; low / medium / high take every 3rd / 2nd / every row of the window. A pixel is an edge when its luminance differs from one of its four neighbours by more than `threshold`; `edge_only` writes white edges on black (no blur), `overlay_edge` writes them over the blurred result. Alpha kept |
| `lens_correction` | optional `distortion`, `red_cyan`, `blue_yellow`, `vignette` (−100..100, 0), `midpoint` 0..100 (50), `scale` 50..150 (100), `angle` −360..360 (0). With `q` the pixel centre relative to the canvas centre divided by the half-diagonal, rotated by −angle and divided by scale/100: each colour channel samples (bilinear, premultiplied, transparent outside the canvas) at `centre + q · (1 + 0.3 · distortion/100 · |q|²) · s_c · half-diagonal`, with `s_red = 1 + 0.01 · red_cyan/100`, `s_green = 1`, `s_blue = 1 + 0.01 · blue_yellow/100`; alpha follows green; RGB × `1 + vignette/100 · smoothstep(midpoint/100, 1, |q_unrotated|)` |
| `hdr_toning` | optional `radius` 1..500 (16), `strength` 0.1..4 (0.52), `gamma` 0.1..2 (1), `exposure` −5..5 (0), `detail` −100..300 (30), `shadow`, `highlight`, `vibrance` −100..100 (0), `saturation` −100..100 (20). Local adaptation on `log2` of linear luminance `L`: base = three box passes of radius `round(0.58 · radius)`, made edge-aware by `b = base + (logL − base)(1 − exp(−(logL − base)² / 2 strength²))`; out = `(b − key) / gamma + key + (logL − b)(1 + detail/100) + exposure` with `key` the mean log luminance; shadow / highlight lift `±0.5 s · 4L(1 − L)³` / `0.5 h · 4L²(1 − L)`; RGB (linear) scaled by the luminance ratio; then `vibrance` / `saturation` as `camera_raw`. Alpha kept |
| `oil_paint` | `stylization` 0.1..10, `cleanliness` 0..10, `shine` 0..10, `angle` −180..180 (−60). Gaussian pre-blur `0.3 · cleanliness`; Kuwahara: of the four box means (half-size `max(1, round(1.5 · stylization) / 2)`) centred at `(±half, ±half)` around the pixel, the one with the smallest luminance variance gives the colour; relief: the 3×3 mean of that luminance, central differences dotted with `(cos a, −sin a)`, times `1.5 · shine`, added to every channel. Alpha kept. No Scale / Bristle Detail |
| `smart_sharpen` | `amount` 0..500 (%), `radius` 0.1..64, `reduce_noise` 0..100, `remove` `"gaussian"` (default) \| `"lens"` \| `"motion"`, `angle` (motion only). Base `B` = the layer, first passed through `surface_blur` radius 2, threshold `2 + 0.3·reduce_noise` when `reduce_noise > 0`; `S` = `B` blurred by Gaussian `radius`, box `round(radius)` (lens) or motion `angle`, distance `2·radius`; out = `B + amount·(B − S)` per colour channel, clamped. Alpha kept |
| `reduce_noise` | `strength` 0..10, `preserve` 0..100, `color` 0..100, `sharpen` 0..100 (%). Splits into luminance Y and chroma Cb/Cr (BT.601). Y: `surface_blur` radius `round(1 + strength/2)`, threshold `max(2, 6·strength·(1 − preserve/100))`; then unsharp `Y + sharpen/100·(Y − gauss₁(Y))`. Cb/Cr: Gaussian `color/100 · 8` px. Recombined, alpha kept; all three at 0 is a no-op |
| `camera_raw` | optional `temperature`, `tint`, `contrast`, `highlights`, `shadows`, `whites`, `blacks`, `clarity`, `vibrance`, `saturation` (−100..100) and `exposure` (−5..5 EV); all 0 is a no-op. Per pixel, in order: white balance (R × (1 + 0.2 T + 0.075 G), G × (1 − 0.15 G), B × (1 − 0.2 T + 0.075 G), T and G as fractions); exposure in linear light (sRGB decode, × 2^EV, encode); contrast `0.5 + (v − 0.5)(1 + c)`; with luminance `L`: shadows `± 0.5 s (1 − L)²` toward white or black, highlights `± 0.5 h L²`, whites `0.35 w L⁴`, blacks `0.35 b (1 − L)⁴`; clarity `0.8 k (L − B) · 4L(1 − L)` with `B` the luminance blurred by max(8, min(W, H) / 40); finally saturation and vibrance scale the distance from luminance by `1 + s + v (1 − sat)`. Alpha kept. This editor's approximation of Camera Raw's Basic panel, not its pipeline |
| `field_blur` | `pins: [[x, y, blur 0..500], …]` (1..64). The blur at a pixel is the inverse-distance-squared mean of the pins' blur (`w = 1 / (d² + 1)`); the six levels of `tilt_shift` are scaled to the largest pin blur |
| `iris_blur` | `x, y` (centre), `angle` (degrees), `rx, ry` (ellipse radii, ≥ 1 px), `focus: 0..0.99` (sharp part as a fraction of the radii), `blur: 0..500` px. As `tilt_shift`, with `t = clamp((e − focus) / (1 − focus), 0, 1)` where `e` is the pixel's elliptical radius (`1` on the ellipse) |
| `tilt_shift` | `x, y` (a point on the centre line), `angle` (degrees, the line's direction), `focus` (width of the sharp band, px), `transition` (≥ 1 px), `blur: 0..500` px. Six versions of the layer are blurred with Gaussian radii `blur · k / 5`, `k = 0..5`; a pixel at distance `d` from the line takes `t = clamp((d − focus / 2) / transition, 0, 1)` and interpolates (premultiplied) between the two versions around `5t`; inside the band it is untouched. The selection mixes as for every filter |
| `lens_flare` | `x, y` (flare centre, document px), `brightness: 10..300` %, `lens: "zoom" \| "prime35" \| "prime105" \| "movie"`. With `s = hypot(W, H) / 4`, `d` the distance to the centre: core `exp(−(d / 0.06s)²)`, glow `0.45 exp(−(d / 0.35s)²)` tinted (1, 0.78, 0.55), halo `0.22 exp(−((d − 0.75s) / 0.035s)²)` tinted (0.55, 0.8, 1); ghosts at `centre + t · (image centre − centre)` with radius `r · s`, strength `k` and a smoothstep edge from 0.75 to 1 of the radius (tables in `filter_render.cpp`, the same in the WGSL preview); the Movie lens adds a horizontal streak. Everything times `brightness / 100`, clamped to 1 and screened onto the colour (`1 − (1 − c)(1 − f)`); alpha kept |
| `shadows_highlights` | `shadows_amount`, `shadows_tone`, `highlights_amount`, `highlights_tone`: 0..100 %, `shadows_radius`, `highlights_radius`: 0..250 px. `B` = luminance (0.299 R + 0.587 G + 0.114 B) Gaussian-blurred by the radius (the whole layer; edges by the Gaussian's own rule). Shadow weight `ws = e(1 − B / tone_s)`, highlight weight `wh = e((B − (1 − tone_h)) / tone_h)` with `e(t) = c(2 − c)`, `c = clamp(t, 0, 1)`. Per channel `v' = v^(1 / (1 + 4·amount_s·ws))`, then `v'' = 1 − (1 − v')^(1 / (1 + 4·amount_h·wh))`; alpha kept; the selection mixes as for every filter. An approximation of Photoshop's command, not a measured match |
| `surface_blur` | `radius: 1..100` integer px, `threshold: 2..255` levels. Per channel (straight values), over the `(2r+1)²` window with edge pixels repeated: `out = round(Σ w·a·v / Σ w·a)` with `w = max(0, 1 − |v − v₀| / (2.5 · threshold))`, `v₀` the pixel's own value and `a` each neighbour's alpha; alpha is kept, transparent pixels are left alone |
| `diffuse` | — |
| `offset` | `horizontal, vertical: −30000..30000` integer px (right / down), `undefined: "transparent" \| "repeat" \| "wrap"` (default wrap) |
| `wind` | `method: "wind" \| "blast"` (8 / 24 px streaks), `direction: "right" \| "left"` (where the wind comes from; default right) |
| `pointillize` | `cell: 3..300` integer px, `background: [r,g,b]` (required) |
| `wave` | `wavelength: 1..999`, `amplitude: 0..999` integer px, `type: "sine" \| "triangle" \| "square"` (default sine) |
| `zigzag` | `amount: −1..1` (Amount / 100), `ridges: 0..20` integer, `style: "around_center" \| "out_from_center" \| "pond_ripples"` (default pond_ripples) |
| `solarize` | — |
| `fibers` | `variance, strength: 1..64`, plus `seed`, `foreground`, `background` as Clouds |
| `clouds`, `difference_clouds` | `seed: 0..2³²−1`, `foreground: [r,g,b]`, `background: [r,g,b]` (required) |
| `ripple` | `amount: −2..2` (Amount / 100), `wavelength: 2..1000` integer px (Photoshop's Size: Small 8, Medium 16, Large 32) |

**Distort** (`twirl`, `pinch`, `spherize`, `polar`, `ripple`): an inverse map on the box `B` = selection bounds ∩ canvas (no selection: the canvas). For each pixel centre `p` in `B` the source point `s` is computed in float, then sampled bilinearly on premultiplied pixels at `s − 0.5` (edges clamped to the canvas), un-premultiplied, and mixed through the selection as above. With `c` the centre of `B`, `(hw, hh)` its half size, `u = (p.x − c.x)/hw`, `v = (p.y − c.y)/hh`, `d = √(u² + v²)`:
- Twirl (`d < 1`): rotate `(u, v)` by `angle · π/180 · (1 − d)²`.
- Pinch (`0 < d < 1`): scale `(u, v)` by `sin(π/2 · d)^(−amount)`.
- Spherize (`0 < d < 1`): scale by `d^e / d`, `e = 1 + amount` (amount ≥ 0) or `1 / (1 − amount)`.
- Polar, rect → polar: `t = atan2(u, −v) / 2π` (wrapped to 0..1), `s = (B.x + t · B.w, B.y + d · B.h)`; polar → rect: `t = (p.x − B.x)/B.w`, `r = (p.y − B.y)/B.h`, `s = c + (r · sin 2πt · hw, −r · cos 2πt · hh)`.
- Ripple (`λ` = wavelength, `A = amount · λ / 4`): `s = (p.x + A · sin(2π p.y / λ), p.y + A · sin(2π p.x / λ))`.
- Wave (`λ`, amplitude `A`): `s = (p.x + A · w(p.y / λ), p.y + A · w(p.x / λ))`, `w(t)` = `sin 2πt` (sine), `1 − 4 |fract(t + 1/4) − 1/2|` (triangle), `sign(sin 2πt)` with `sign(0) = 1` (square).
- ZigZag (`0 < d < 1`, `w = sin(2π · ridges · d) · (1 − d)`): out from centre scales `(u, v)` by `(d + 0.1 · amount · w) / d`; around centre rotates it by `amount · π/4 · w`; pond ripples does both, scaling first.

Pixels where the map leaves `p` in place are unchanged.

**Fibers**: Clouds' noise sum `N` (before its stretch) sampled at `((x + 0.5) · 8, (y + 0.5) · 2 / strength)`, `t = clamp((N − 0.5) · variance / 6 + 0.5, 0, 1)`, coloured like Clouds; preview within 1 level (golden max diff 1). **Mosaic**: square cells of `cell` px from the canvas origin; each becomes the premultiplied mean of all its pixels inside the canvas (alpha the mean coverage), written over the cells that touch the layer's pixels and mixed through the selection. The page's preview averages each cell from the coarsest pyramid level with at most 16 texels across it, so it is exact (in-app golden max diff 1) for cells up to 16 px and an approximation above. **Solarize**: each channel `v > 127` becomes `255 − v`, alpha unchanged (preview exact: max diff 0).

**Blur / Blur More**: binomial `[1 2 1]²/16` / `[1 4 6 4 1]²/256` on premultiplied pixels, edges repeated, over the layer's bounds grown by 1 / 2 px. **Sharpen / Sharpen More**: `p + a (p − B₃(p))` premultiplied with `a = 1 / 3`, alpha clamped to 0..1 and colour to 0..alpha, over the layer's bounds. **Despeckle**: Blur's 3 × 3 result, except where the luma (`0.299 R + 0.587 G + 0.114 B` of the bytes) Sobel magnitude / 4 is 16 or more, which keeps the pixel; preview exact. **Average**: the selection's coverage-weighted premultiplied mean (no selection: the canvas), written over the selection (or canvas). The page previews the four kernels exactly (in-app goldens max diff 0–1); Average has no preview.

**HSB/HSL**: from the bytes, `R = round(H/360 · 255)`, `G` = saturation (HSB: `(max − min)/max`; HSL: `(max − min)/(255 − |max + min − 255|)`) · 255, `B` = brightness `max` or lightness `(max + min)/2`; alpha unchanged; preview within 1 level. **Custom**: per colour channel `clamp(floor(Σ k · v / scale + offset + 0.5), 0, 255)` over the 5 × 5 straight bytes (edges repeated), alpha unchanged; preview exact. **Tiles**: tile size `s = max(1, ⌊min(w, h) / count⌋)`, tiles from the canvas origin; tile `(i, j)` moves by `lround((u · 2 − 1) · max_offset/100 · s)` per axis (`h = H(i + H(j + 0x7f4a7c15))`, `ux = (h >> 8)/2²⁴`, `uy = (H(h) >> 8)/2²⁴`); a pixel shows the last covering tile among the 3 × 3 around it (row, then column order), else the opaque background; preview exact. **Trace Contour**: per channel 0 where the byte crosses `level` against the right or lower neighbour (lower: the pixel `< level` and a neighbour `≥ level`; upper: the reverse), else 255; alpha unchanged, edges repeated; preview exact. **Dust & Scratches**: Median's value per channel, but only where it differs from the pixel's byte by more than `threshold` (else the byte stays); preview exact up to radius 5 like Median. **Median**: per channel (straight R, G, B and alpha bytes) the median — the `((2r+1)² − 1)/2 + 1`-th smallest — of the `(2r+1)²` square around the pixel, edges repeated, over the layer's bounds grown by `r`. The page's preview binary-searches the same median on the coarsest pyramid level where the window radius is at most 5 texels, so it is exact (in-app golden max diff 0) for radii up to 5.

**Offset**: every canvas pixel (within the selection) takes the pixel `(horizontal, vertical)` behind it; where that falls outside the canvas: transparent, the nearest edge pixel (repeat), or `((x mod w) + w) mod w` (wrap). Preview exact (in-app golden max diff 0). **Diffuse** (Photoshop's Normal mode): each pixel takes the pixel at offset `(h mod 3 − 1, ⌊h / 3⌋ mod 3 − 1)`, `h = H(x + H(y + 0x2545f491))`, edges repeated. **Wind**: per channel (and alpha) the largest of the pixel's byte and `v(x − d·k) − k · 255/(L + 1)` for `k = 1..L` (`d` = +1 from the left, −1 from the right), rounded; `L = round(len · (0.5 + u/2))` per row with `u = (H(y + 0x51ed270b) >> 8) / 2²⁴`, `len` 8 (wind) or 24 (blast). Both mixed through the selection; the page's previews are exact (in-app goldens max diff 0).

**Crystallize / Pointillize**: seeds on a jittered grid of `cell` px, one per grid cell `(i, j)` at `((i + jx), (j + jy)) · cell` with `h = H(i + H(j + 0x9e3779b9))`, `jx = (h >> 8) / 2²⁴`, `jy = (H(h) >> 8) / 2²⁴` (`H` the PCG hash of Add Noise, 32-bit wrapping; float math). Each pixel centre takes the nearest seed among the 3 × 3 grid cells around it. Crystallize: the colour (and alpha) of the pixel at `floor(seed)` (clamped to the canvas), over the layer's bounds grown by two cells. Pointillize: over the whole canvas, beyond `0.45 · cell` from the nearest seed the opaque `background`, within it the seed's colour composited over the background. Both mixed through the selection; the page's preview is exact (in-app goldens max diff 0).

**Clouds**: for each pixel `(x, y)`, `t = clamp(2 (N − 0.5) + 0.5, 0, 1)` with `N` the normalised sum of 8 octaves `o = 0..7` of value noise at `(x + 0.5, y + 0.5) / c_o`, `c_o = 256 / 2^o`, weight `2^−o`: the lattice value at integer `(i, j)` is `h(i + h(j + h(seed·8 + o))) >> 8) / 2²⁴` (`h` the PCG hash of Add Noise), interpolated with smoothstep `u² (3 − 2u)`; all in 32-bit float without fused multiply-add. The colour is `floor(bg + (fg − bg) · t + 0.5)` per channel, alpha 255, over the whole canvas (within the selection). **Difference Clouds**: `|pixel − clouds|` per channel on the layer's pixels, alpha unchanged. The page draws a new seed each time; its preview computes the same noise (in-app golden: max diff 1, none above 1). The page's preview evaluates the same map in the filter shader (in-app goldens on a 1200 × 800 image: max diff 1, none above 1; Ripple 0).

**Box Blur**: the blur above with a single box of radius `r` per direction (the mean over a `(2r+1)²` square, edges clamped), region grown by `r`. **Motion Blur**: the premultiplied mean over the integer offsets of a Bresenham line from `(−e_x, −e_y)` to `(e_x, e_y)`, `e_x = lround(distance/2 · cos θ)`, `e_y = lround(−distance/2 · sin θ)` (samples clamped to the canvas), un-premultiplied and stored like the blur; region grown by the largest offset. The page computes the same offset list and its preview is bit-identical at 100 % display level (in-app check: max diff 0).

**Add Noise**: on the layer bounds ∩ selection bounds, for pixels with alpha > 0: `o' = clamp(floor(o + n + 0.5), 0, 255)` per channel (alpha unchanged, mixed through the selection as above), with `n` from a hash so the page's preview is bit-identical: `h(v) = PCG(v)` (`s = v·747796405 + 2891336453; w = ((s >> ((s >> 28) + 4)) ^ s)·277803737; (w >> 22) ^ w`, 32-bit wrapping), `u(k) = (h(x + h(y + h(seed·16 + c·4 + k))) >> 8) / 2²⁴` (`c` the channel, 0 for all when monochromatic); uniform `n = (2u(0) − 1) · amount · 128`; gaussian `n = (u(0)+u(1)+u(2)+u(3) − 2) · √3 · amount · 64` (Irwin–Hall, so only adds and multiplies). The page draws a new seed each time the dialog opens.

**Blur** `B(p)`: separable, horizontal then vertical, on premultiplied 32-bit float `(c·a, a)` with `c = v / 255`; samples outside the canvas repeat the nearest edge pixel (clamp) in each pass.
- σ < 2: exact kernel over `t = -n..n`, `n = ceil(3σ)`, weights `exp(-t² / 2σ²)` normalised to sum 1.
- σ ≥ 2: three successive box blurs per direction (the W3C Filter Effects approximation): `d = floor(σ · 3 · √(2π) / 4 + 0.5)`; odd `d`: three boxes of `d` taps centred; even `d`: boxes covering `[-d/2, d/2 - 1]`, `[-(d/2 - 1), d/2]`, then `[-d/2, d/2]` (sizes `d`, `d`, `d + 1`). Within 2 levels of the exact Gaussian on average; Photoshop's own kernel is not published either.

The result is un-premultiplied and stored as in §5; a pixel whose stored alpha byte is 0 is stored as `(0, 0, 0, 0)`.

**Unsharp mask**: with `o` the original 8-bit colour, `b = floor(B_c · 255 + 0.5)` the blurred colour, `d = o - b` per channel: `o' = |d| >= threshold ? clamp(o + amount · d, 0, 255) : o`, stored rounded; alpha is unchanged.

**High Pass**: the unsharp-mask path with `o' = clamp(128 + d, 0, 255)` (mid grey plus the detail the blur removed), alpha unchanged. **Minimum / Maximum**: per channel the extreme over the `(2r+1)²` square (edges clamped), colours (straight) over the samples with alpha > 0 only and alpha over all samples; computed separably with the van Herk / Gil-Werman running extreme; Maximum grows the region by `r`. **Emboss**: with `L = 0.299 R + 0.587 G + 0.114 B` of the straight 8-bit colours and the offset `o = (round(h cos a), round(−h sin a))`, grey `clamp(floor(128 + amount · (L(p − o) − L(p + o)) + 0.5), 0, 255)` (the side facing the light is brighter), alpha unchanged. **Find Edges**: per channel the 3×3 Sobel gradient `g = √(gx² + gy²) / 4` of the 8-bit colours, `clamp(floor(255 − g + 0.5), 0, 255)`, alpha unchanged. Both work on the layer bounds, edges clamped. The page previews them exactly at 100 % zoom (Emboss and Find Edges on the quantized straight colours of the loaded layer, Minimum / Maximum with a separable extreme pass).

**Region and selection.** Gaussian blur works on the layer bounds grown by `ceil(3σ)` (blur spreads into transparent pixels), unsharp mask on the layer bounds; both ∩ canvas ∩ selection bounds. With selection coverage `k` the stored pixel is `mix_straight(original, filtered, k)` (§5.9), again `(0, 0, 0, 0)` when its alpha byte is 0; pixels with `k == 0` are bit-identical (colour bytes of transparent pixels included). Every band of output is computed from the layer as it was before the op (no output feeds back into later rows). `affected.rects`: that region. `channel: "mask"` → `UNSUPPORTED` (v1); text layers → `"rasterize the type layer first"` (§5.10); parameters out of range → `INVALID_ARGUMENT`.

**Page preview.** While the dialog is open the page previews on the GPU with the same passes as above (exact kernel below σ = 2, the same three boxes from σ = 2), on 32-bit float intermediates. At display level 0 with σ ≤ 8 it must match the worker within ±1 (checked by `e2e/filter-golden.sh`). At coarser display levels, or when σ / 2^level > 8, it blurs at a coarser level (at most 4) with σ scaled down and samples bilinearly. That is an approximation. On OK the page commits `filter.apply` and replaces the preview with the worker's pixels in the same frame; there is no local GPU bake.

### 5.12 Layer styles (`layer.style.set`)

`style` = `{drop_shadow?, stroke?, color_overlay?, outer_glow?, inner_shadow?, inner_glow?, satin?, gradient_overlay?, pattern_overlay?, bevel_emboss?}`; a present effect without `enabled` is enabled, a missing one is off; missing fields take Photoshop's defaults. Colours are `[r, g, b]` 0..255, opacities 0..1, `mode` a §6 blend mode, sizes in document pixels.

| effect | fields (default) |
|---|---|
| `drop_shadow` | `color` ([0,0,0]), `opacity` (0.75), `mode` (`multiply`), `angle` (120°, the direction the light comes from, −180..360), `distance` (5, 0..1000), `spread` (0 %, 0..100), `size` (5, 0..250) |
| `stroke` | `size` (3, 1..250), `position` (`outside` \| `inside` \| `center`), `color` ([0,0,0]), `opacity` (1), `mode` (`normal`) |
| `color_overlay` | `color` ([255,0,0]), `opacity` (1), `mode` (`normal`) |
| `outer_glow` | `color` ([255,255,190]), `opacity` (0.75), `mode` (`screen`), `spread` (0 %, 0..100), `size` (5, 0..250) |
| `inner_shadow` | `color` ([0,0,0]), `opacity` (0.75), `mode` (`multiply`), `angle` (120°), `distance` (5, 0..1000), `choke` (0 %, 0..100), `size` (5, 0..250) |
| `inner_glow` | `color` ([255,255,190]), `opacity` (0.75), `mode` (`screen`), `source` (`edge` \| `center`), `choke` (0 %, 0..100), `size` (5, 0..250) |
| `bevel_emboss` | `style` (`inner_bevel` \| `outer_bevel` \| `emboss` \| `pillow_emboss`), `depth` (100 %, 1..1000), `direction` (`up` \| `down`), `size` (5, 0..250), `soften` (0, 0..16), `angle` (120°), `altitude` (30°, 0..90), `highlight_color` ([255,255,255]), `highlight_mode` (`screen`), `highlight_opacity` (0.75), `shadow_color` ([0,0,0]), `shadow_mode` (`multiply`), `shadow_opacity` (0.75) |
| `gradient_overlay` | `from` ([0,0,0]), `to` ([255,255,255]), `from_opacity` / `to_opacity` (1 / 1, the end stops' opacity 0..1, interpolated like the colour), `opacity` (1), `mode` (`normal`), `style` (`linear` \| `radial`), `angle` (90°, −180..360), `scale` (100 %, 10..150), `reverse` (false); optional `stops` / `opacity_stops` (§5.2 stops), which replace `from`, `to`, `from_opacity`, `to_opacity` (the worker then sets those to the end stops) |

The worker derives the effects from the layer's alpha `A` multiplied by its enabled mask (`a = A · m / 255`), with `inside = a ≥ 0.5` and `d_out` / `d_in` the exact Euclidean distances from a pixel to the nearest inside / outside pixel:
- **stroke** coverage: outside part (size `S`; `S/2` for center) `= inside ? 1 − a : clamp(S − d_out + 1, 0, 1) · (1 − a)`; inside part `= inside ? clamp(S − d_in + 1, 0, 1) · a : 0`; the larger of the two. The stroke raster has the stroke colour and that coverage.
- **drop shadow**: the shape that casts it is `c = a + stroke · (1 − a)` (the stroke casts it too). A hard choke of `k = round(size · spread / 100)` px: `c' = max(c, clamp(k − d_out + 1, 0, 1))`; then a blur of `σ = (size − k) / 3` (none below 1 px), done as three box blurs per direction (widths from Kutskir's “boxes for Gauss”), which stays within 3 % of a true Gaussian at any size and costs the same per pixel whatever the size; then the result moves by `(round(−cos θ · distance), round(sin θ · distance))` and is multiplied by `1 − c` at its new place ("Layer Knocks Out Drop Shadow", Photoshop's default). Shadow colour, that coverage.
- **outer glow**: the drop shadow's shape `c` (layer + stroke), choked by `round(size · spread / 100)` px and blurred the same way, with no offset and no knockout; drawn behind the layer, after the shadow.
- **inner shadow**: `1 − a`, choked inwards by `round(size · choke / 100)` px (distance to the outside), blurred like the drop shadow (outside the effect region counted as 1), sampled at `(x − dx, y − dy)` with the shadow's offset, times `a`; drawn above the layer's pixels and below the stroke.
- **inner glow**: the inner shadow's edge term without the offset (`E` = `1 − a` choked by `round(size · choke / 100)` px and blurred with `σ = (size − choke) / 3`); coverage `E · a` for `source: "edge"`, `(1 − E) · a` for `"center"`; drawn above the layer's pixels and below the inner shadow (Photoshop's order).
- **bevel & emboss** (Photoshop's Smooth technique): with the signed distance `s = inside ? d_in − ½ : ½ − d_out` and `S = max(size, 1)`, the profile is `clamp(s / S, 0, 1)` (inner bevel), `clamp(1 + s / S, 0, 1)` (outer), `clamp(½ + s / S, 0, 1)` (emboss) or `min(|s|, S/2) / (S/2) − 1` (pillow: the edge sinks); height `H = profile · S · depth / 100` (negated for `down`), blurred with `σ = √((S/4)² + soften²)`. Normal `n = (−∂H/∂x, −∂H/∂y, 1)/|…|` (central differences), light `L = (cos α cos θ, −cos α sin θ, sin α)` (θ = angle, α = altitude), `shade = n · L`: highlight coverage `(shade − sin α) / (1 − sin α)` where `shade > sin α`, shadow coverage `(sin α − shade) / sin α` otherwise, each times the region (`a` for an inner bevel, `1 − a` for an outer one, 1 for emboss / pillow). Two rasters, highlight and shadow colour.
- Composite order per layer: drop shadow, outer glow, the layer (with Gradient Overlay, Color Overlay and Fill), inner glow, inner shadow, bevel shadow, bevel highlight, stroke; `layer.read` reads them with `channel: "shadow" | "glow" | "inner_glow" | "inner" | "bevel_shadow" | "bevel_highlight" | "stroke" | "fill"`, and `affected.rects` reports their changes with the same channel names.
- **gradient overlay** (before color overlay): the same recolouring with the gradient's colour at the pixel centre `p`, `G = from + (to − from) · t` (sRGB, no dithering), over the layer's bounds `b` (centre `c`, Photoshop's "Align with Layer"): linear `t = 0.5 + (p − c) · u / (2h)` with `u = (cos θ, −sin θ)` and `h = (|b.w · u.x| + |b.h · u.y|) / 2 · scale / 100`; radial `t = |p − c| / (max(b.w, b.h) / 2 · scale / 100)`; `t` clamped to 0..1, `1 − t` when `reverse`. The page's shader evaluates the same formula. Photoshop's gradient editor (more stops, transparency, angle-style / reflected / diamond gradients, dither) is not in v1, and its radial extent at 100 % is not verified against Photoshop.
- **color overlay**: the layer's pixels recoloured as over an opaque backdrop: `C' = C + (B(C, overlay) − C) · opacity`, alpha unchanged (quantised to 8 bits).

These rasters are cached with the layer and rebuilt only when its pixels, mask or style change; undo/redo reuse them. Photoshop-like, not bit-identical to Photoshop (its blur, choke and anti-aliasing differ in detail).


**Satin** (`satin: {enabled, color, opacity, mode (default multiply), angle (19), distance: 1..250 (11), size: 0..250 (14), invert (true)}`): with `o = (round(cos a · distance), round(−sin a · distance))`, `E(±o)` is the outside of the shape (`1 − alpha`, beyond the region 1) blurred like Inner Shadow's edge light with `size` and sampled moved by `±o`; the satin coverage is `|E(+o) − E(−o)|` (or `1 −` that with `invert`) times the layer's alpha, coloured with `color` and blended at `opacity` with `mode`. It composites after the overlays and before Inner Glow (Photoshop's order); `layer.read` channel `satin`.

**Pattern Overlay** (`pattern_overlay: {enabled, pattern_id, w, h: 0..4096, scale: 1..1000 (100), opacity (1), mode (normal), binary_index?}`): the pattern tiled from the document origin and resampled bilinearly at `scale` % (the same sampling as a pattern fill layer), with alpha = pattern alpha · the layer's alpha · mask. The pixels come as the op's binary (`binary_index`, exactly `w · h · 4` bytes, else `INVALID_ARGUMENT`); without one the layer's current pattern is kept when `pattern_id`, `w` and `h` match, and an enabled overlay with a new pattern and no pixels → `INVALID_ARGUMENT`. The snapshot carries the fields, not the pixels; the journal stores the pattern as tiles under `<layer id>~spat` and recovery reloads them. `layer.read` channel `pattern_overlay`. It composites after Gradient and Color Overlay and before Satin: Photoshop draws it below those two, which only matters when they are on at the same time. PSD import / export ignore it.
### 5.13 Shape layers (`shape.create`)

A node with `"kind": "shape"` carries `"shape": {kind, x, y, w, h, radius?, fill}` in document pixels (coordinates within ±1e6, sizes ≥ 0; `radius` only for `rounded_rect`, clamped to half the shorter side when drawn). Its pixels are rendered by the worker from that geometry: the fill colour with the shape's coverage as alpha — rectangles on whole pixels (as the selection rectangle, §5.6), ellipses and rounded rectangles anti-aliased with 4×4 samples (rounded corners as polygons of 4–32 segments per corner). Pixel-editing ops on a shape layer → `INVALID_ARGUMENT` (`"rasterize the shape layer first"`), and `layer.rasterize` turns it into a raster layer with the same pixels. The geometry follows the layer: `layer.translate` and `canvas.resize` / `canvas.crop` move it; `image.resize` scales it and renders it again (edges stay hard); `layer.transform` with an axis-aligned matrix (`b = c = 0`) scales / flips / moves it and renders again (`radius` scales by the smaller factor); a rotation or shear, or any transform of a shape layer with a mask, needs rasterizing first. Merging down onto a shape layer makes it raster. Masks, opacity, fill, blend modes, styles (§5.12), duplicate and groups work as for raster layers. PSD export writes shape layers as pixels (reported degraded).

### 5.14 Layer locks (`layer.locks.set`)

Every node carries `"locks": {transparent, pixels, position, all}` (Photoshop's four lock buttons). A group's locks apply to everything inside it. The worker refuses with `INVALID_ARGUMENT` and leaves the document unchanged (a refused op fails the whole request):

| lock | refused | still allowed |
|---|---|---|
| `transparent` | `stroke.apply` with the eraser, `pixels.clear`, `pixels.move`, `mask.apply` | painting, filling, gradients, adjustments, filters: they run as if every pixel with alpha > 0 were opaque, then each pixel keeps its alpha byte, and pixels with alpha 0 keep all four bytes (Photoshop's "Lock transparent pixels"; a filter may move colour but not coverage) |
| `pixels` | every op that changes the layer's pixels (`stroke.apply`, `fill.*`, `gradient.apply`, `pixels.*`, `adjust.apply`, `filter.apply`, `mask.apply`, `shape.update`, `text.update`), and `layer.merge_down` onto it | moving, transforming, opacity, blend, style, masks |
| `position` | `layer.translate`, `layer.transform`, `pixels.move`; on a group, also when any layer inside has its position locked | painting, everything else |
| `all` | all of the above, plus `layer.opacity.set` / `blend.set` / `fill.set` / `style.set`, `adjustment.update`, `layer.rasterize`, `layer.merge_down` of it, every `mask.*` op and the `channel: "mask"` forms | `layer.rename`, `layer.visibility.set`, `layer.locks.set`, `layer.delete`, `layer.reorder` / `move` / `group`, `layer.duplicate` (the copy keeps the locks), document ops (`canvas.*`, `image.resize`) |

Locks are part of history (undoable), the journal (recovered), and PSD (`lspf`: bit 0 transparency, bit 1 pixels, bit 2 position, bit 31 all).

### 5.15 Alpha channels and Quick Mask

The snapshot lists `"channels": [{id, name, default, generation, stored, quick_mask}]` (`stored`: the bounds of the stored tiles; outside them the value is `default`, as for a layer mask's `mask.stored`) (Channels panel order) and `"can_reselect"`. An alpha channel holds 8-bit coverage, white = selected, stored like a layer mask (tiles plus `default` for tiles not stored); `channel.read` reads it.

- `channel.save` without `channel_id` adds a channel (id `C<n>`, default name the first free `Alpha N`) holding the selection; with `channel_id`, `mode` combines the selection into that channel as `selection.set` combines shapes. No selection → `INVALID_ARGUMENT`.
- `selection.load` turns a channel into the selection (`invert` first, then `mode` against the current selection), exactly: loading what `channel.save` stored gives back the same bytes.
- **Quick Mask**: `quickmask.enter` moves the selection into a channel with id `"Q"`, name `Quick Mask` (no selection → everything selected, `default` 255), and clears the selection. `stroke.apply`, `fill.apply`, `gradient.apply` and `adjust.apply` paint any alpha channel with `{channel: "alpha", channel_id}` (still needing a valid `target_id`, which is not changed; layer locks do not apply), with the same values as on a layer mask (§5.8: grey of the colour; the eraser needs `color`), clipped by the selection if one was made meanwhile. `quickmask.exit` turns `Q` back into the selection (all zero → no selection) and removes it. While `Q` exists, `channel.save`, `selection.load`, `selection.reselect` and a second `quickmask.enter` → `INVALID_ARGUMENT`; `channel.rename` / `channel.delete` of `Q` too. Other ops with `channel: "alpha"` → `UNSUPPORTED`.
- `canvas.resize`, `canvas.crop` and `image.resize` move / scale the channels and the selection with the pixels (they forget the Reselect memory).
- Channels are part of history and the journal (recovered); PSD export does not write them yet (reported lost).

### 5.16 Paths (Pen tool, Paths panel)

The snapshot lists `"paths": [{id, name, subpaths}]` (Paths panel order); `affected.paths` is `true` when a path was added, removed, renamed or reshaped. `subpaths` = `[{closed, anchors: [[x, y, in_x, in_y, out_x, out_y], …]}]` (1–64 subpaths, 1–4096 anchors each, document pixels within ±1e6): each anchor with its incoming and outgoing Bezier handle (a corner has both equal to the anchor). Consecutive anchors are joined by the cubic `anchor_i, out_i, in_{i+1}, anchor_{i+1}` (and the last to the first when `closed`).

The path's area: every subpath is flattened (one segment per ~4 px of control polygon, 1–64 per curve; straight joins stay one segment), filled as a polygon (an open subpath as if closed; fewer than 3 points → nothing) with the selection rasterizer (§5.6, 4×4 samples when `antialias`), and the subpaths are united (Photoshop's "combine shapes"). `selection.from_path` combines that area with the selection by `mode`, then feathers; `path.fill` source-overs `color` through the area as coverage (with the layer locks of §5.14). Stroke Path is done by the page as `stroke.apply` dabs along the flattened path.

Paths are part of history and the journal (recovered). PSD export does not write them yet.

### 5.17 Fill layers (Layer > New Fill Layer)

`fill` = `{kind: "solid", color: [r, g, b]}` or `{kind: "gradient", from, to, from_opacity, to_opacity, stops?, opacity_stops?, style: "linear" | "radial", angle (90°), scale (100 %, 10..150), reverse}` (the §5.12 Gradient Overlay fields and formula, with the canvas as the bounds `b`). The layer's pixels are the fill over the whole canvas (alpha = the interpolated stop opacity, 255 for solid fills); its snapshot node has `kind: "fill"` and `fill_layer` (the spec), and the default names are "Color Fill" / "Gradient Fill". Canvas Size, Crop and Image Size render it again over the new canvas; `layer.translate` moves only its mask (the fill covers the canvas wherever it is). Pixel-editing ops refuse it with `"rasterize the fill layer first"`; `layer.rasterize` and merging into it turn it into a raster layer. Masks, opacity, Fill, blend modes, styles, groups, duplicate and recovery behave as for raster layers. PSD saves its pixels plus `SoCo` / `GdFl` (§3.2). Pattern fills are not in v1.

**Pattern fill** (`fill: {kind: "pattern", w, h: 1..4096, scale?: 1..1000 (%), binary_index?}`): the request's binary `binary_index` holds the tile as `w·h·4` straight RGBA. Pixel `(x, y)` samples the tile at `((x + ½) / s − ½, (y + ½) / s − ½)` with `s = scale / 100`, wrapping, premultiplied bilinear (at 100 % an exact copy), so the pattern starts at the canvas origin. `fill_layer.update` with the same `w, h` and no `binary_index` keeps the stored tile (a scale change sends no pixels); a new size needs a binary. The node shows `{kind: "pattern", w, h, scale}`; the tile is journaled as layer `"<id>~pat"` and recovery rebuilds it. Convert to Profile converts the tile; PSD export writes the layer as pixels and reports `pattern fill layer '<name>' saved as pixels`.

### 5.17.1 Smart objects (`layer.smart.convert`)

`layer.smart.convert` on a raster layer keeps its current pixels as the embedded *source* and gives the layer a source → canvas matrix (identity). The node then has `kind: "smart"` and `smart: {w, h, matrix: [9] (row-major projective), version}`. The layer's pixels are always the source rendered through the matrix (bicubic, at the canvas size), so transforms do not accumulate resampling:

- `layer.transform` (6 or 9 numbers; `resample` ignored) and `layer.translate` multiply the matrix and render again; content moved off the canvas returns when moved back; the layer mask is transformed as for raster layers;
- `image.resize`, `canvas.resize`, `canvas.crop`, `image.rotate` remap every smart layer's matrix the same way;
- pixel edits (paint, fill, adjustments applied to the layer …) fail with `"rasterize the smart object first"`; `layer.rasterize` turns it back into a raster layer, as do Merge Down and merging into it;
- filters become **smart filters** (§5.17.2);
- journal: the source tiles are recorded under the layer id `"<id>~src"`; recovery rebuilds the source from them and the node's `smart` fields;
- PSD export writes the rendered pixels and reports `smart object '<name>' saved as pixels`.

### 5.17.2 Smart filters

`filter.apply` on a smart layer validates the arguments as usual, then appends them (without `channel`) to the layer's filter list instead of changing pixels. The node shows the list as `smart.filters: [{args, enabled}]`, oldest first. The layer's pixels are always: source → matrix (§5.17.1) → every enabled filter in order, each computed on the whole canvas — the selection is ignored, both for clipping and for distort filters' centre box (Photoshop would add a filter mask; not supported). Because the chain is re-run from the source, transforming the smart object re-applies the filters after the transform, and disabling or deleting a filter restores the exact pixels without it.

| Op | Args | Effect |
|---|---|---|
| `layer.smart.filter.set` | `{index: -1..1000, enabled?: bool, args?: object}` | `enabled`: `index` −1 sets every filter. `args` (one filter only) replaces that filter's arguments after the same validation as `filter.apply`. An index past the last filter → `INVALID_ARGUMENT` |
| `layer.smart.filter.delete` | `{index: -1..1000}` | removes one filter, or all with −1 |

Unknown keys in filter arguments are ignored by the worker but kept in the list; the page stores its dialog state there as `ui: {dialog, slots}` so a smart filter can be reopened with its settings. Both need a smart target that is not fully locked (`INVALID_ARGUMENT` otherwise) and re-render the layer. The list is part of the node JSON, so the journal and recovery keep it like the matrix.

### 5.18 Layer via Copy / Cut, Paste

`layer.via_copy` puts the target's pixels under the selection (`L` composited onto transparent through the selection, i.e. alpha · `m/255`) on a new raster layer just above the target, in the same group, with Normal blending, full opacity, no mask or style. Without a selection it copies all the pixels. With `cut: true` (needs a selection) the target loses them as `pixels.clear` does under the selection, or, with `fill`, gets `fill` composited at the coverage (the page sends the background colour for the Background layer). Nothing under the selection → `INVALID_ARGUMENT` (`"the selected area is empty"`); text / shape / fill layers → the §5 "rasterize first" errors; Cut also needs paintable, unlocked pixels.

`pixels.paste` makes a new raster layer (placed by the `layer.create` rule) holding the binary at `rect` (outside the canvas dropped, with a warning when nothing is left); a binary of the wrong size → `INVALID_ARGUMENT`. The clipboard itself lives in the page (Edit > Copy reads `layer.read` or `composite.read` over the selection bounds and multiplies alpha by the selection), so it works across documents; there is no system clipboard exchange in v1.

### 5.19 Image rotation

**Arbitrary** (`rotation: "arbitrary"`, `angle` in degrees, positive = clockwise on screen): the canvas becomes the rotated bounding box, `W' = ceil(|W cos a| + |H sin a|)`, `H' = ceil(|W sin a| + |H cos a|)`, and every layer, layer mask, alpha channel and the selection go through the same affine map (rotation about the old centre, moved to the new centre), bicubic. With `fill` the bottom layer is composited over that colour, so its exposed corners take it (the page sends the background colour when the bottom layer is the Background, as for Canvas Size). Paths and smart-object matrices follow the map; type and shape layers become raster layers. A result over 16384 → `OUT_OF_BUDGET`.

`image.rotate` turns or flips the whole canvas losslessly: every pixel moves, none is resampled (a quarter turn swaps width and height; output pixel `(x', y')` takes source pixel `(y', H−1−x')` for `cw90`, `(W−1−y', x')` for `ccw90`, `(W−1−x', H−1−y')` for `180`, `(W−1−x', y')` / `(x', H−1−y')` for the flips). Layer pixels, layer masks, alpha channels and the selection move the same way; path anchors and handles map with the continuous form (`cw90`: `(x, y) → (H − y, x)`, …); shape layers keep their geometry (still axis-aligned) and render again; fill layers render again over the new canvas (a gradient fill keeps its angle); type layers become raster layers, as with `image.resize`. Undoable; receipt as in §5.3.

Paths also follow `canvas.crop` / `canvas.resize` (moved with the pixels) and `image.resize` (scaled); before this they stayed where they were.


### 5.20 Fade (`history.fade`)

Photoshop's Edit ▸ Fade: `step` names a History step (1 = the first entry, at most the current one) and the target layer must exist on both sides of it with the canvas unchanged (else `INVALID_ARGUMENT`). With `before` / `after` the layer's pixels before and after that step: Normal (default) sets the layer to the premultiplied mix `before + (after − before) · opacity` (so fading an erase half-erases it); another mode sets it to `after` blended over `before` with that mode at `opacity`. The pair is read from History each time, so a dialog can preview by committing with `amend` and every preview starts from the same two states.
## 6. Compositing (display and export)

Layers are composited bottom to top, starting from transparent, in straight-alpha values encoded in the document's profile (sRGB for most documents: `blend_space: "srgb-nonlinear"`, the Photoshop default; §3.3; declared in the snapshot so SPEC-04 M3's "declared space" holds). For a source pixel `(Cs, as)` with `as = A_layer * opacity` over the backdrop `(Cb, ab)`, per the W3C Compositing and Blending Level 1 formulas:

```
Cs' = (1 - ab) Cs + ab B(Cb, Cs)
ao  = as + ab (1 - as)
Co  = ao > 0 ? (as Cs' + ab Cb (1 - as)) / ao : 0
```

`B` for the supported modes: `normal` (Cs), `multiply`, `screen`, `overlay`, `darken`, `lighten`, `color-dodge`, `color-burn`, `hard-light`, `soft-light`, `difference`, `exclusion` (W3C definitions), and `linear-dodge` (`min(1, Cb + Cs)`). Hidden layers and layers with opacity 0 are skipped.

**Groups.** A hidden group, or one with opacity 0, skips everything inside it. Otherwise the group's contents are composited in order onto a group accumulator, and the result `(Cg, ag)` is combined with the backdrop `(Cb, ab)` that was current where the group starts:
- **isolated** (any §6 mode): the accumulator starts transparent, and `(Cg, ag · opacity)` is composited onto the backdrop with the group's mode by the formulas above;
- **pass-through**: the accumulator starts as a copy of the backdrop, so the children blend with the layers below the group directly. The group's opacity then mixes in premultiplied form: `ao = ab + (ag − ab) · o`, `Co = ao > 0 ? (Cb ab (1 − o) + Cg ag o) / ao : 0`. With `o = 1` this is exactly the children composited onto the backdrop.

Groups nest. The worker (`composite_program` in `layer_tree.cpp`) and the page (`displayProgram` in `core/layerTree.ts`, run by the WGSL composite with a stack of 8 levels) build the same program of layer, begin and end entries, so the display matches `composite.read` within ±1.

**Layer styles.** A styled layer contributes, in order: the drop shadow and outer glow rasters, the layer's own pixels with opacity `opacity · fill`, its mode and its mask, then the Gradient Overlay, the Color Overlay and the Pattern Overlay, then satin, inner glow, inner shadow, the bevel's shadow and highlight, and the stroke. Every effect is drawn with opacity `opacity · effect.opacity` and its own mode, without the mask, because masks already shaped it (§5.12). The overlays are the effect colour with alpha = the content's alpha · mask (· the gradient's stop opacity), so, as in Photoshop with "Blend Interior Effects as Group" off, they do not depend on Fill: a layer at Fill 0 % still shows its overlays. The GPU draws the overlays in the composite shader right after the content (float, no 8-bit step), matching within ±1.

**Adjustment layers.** At an adjustment layer the colour composited so far `(Cb, ab)` is quantised to 8 bits (`v = floor(clamp(Cb) · 255 + 0.5)`), mapped by its §5.7 adjustment to `f`, and blended back with the layer's mode at coverage `k = opacity · m(x, y) / 255` (`m` = its mask, 255 without one) as if the backdrop were opaque: `Co = Cb + (B(Cb, f) − Cb) · k`, `ao = ab`. Alpha never changes and transparent pixels stay transparent. Inside an isolated group it sees only the group's contents; in a pass-through group, everything below. The GPU computes the same steps; each adjustment matches within ±1, but a later adjustment multiplies an earlier one's ±1 by its slope (a steep curve over Hue/Saturation: measured 3).


**Clipping masks** (`layer.clip.set {clipped: bool}`; nodes carry `"clipped": true`; Photoshop's Layer ▸ Create / Release Clipping Mask): the nearest unclipped sibling below a run of clipped siblings is their base. The base and the run composite as an isolated group that blends onto what is below with the base's mode and opacity; inside it the base draws at Normal and 100 % (its fill and effects as usual), and every entry of a clipped layer (its pixels and effects; adjustment layers already keep alpha) blends source-atop: `C = blend(C_g, C_s)` mixed by `a_s` as over an opaque backdrop where the group has alpha, the group's alpha unchanged. A hidden base hides the run. Groups cannot be clipped (`UNSUPPORTED`); a group can be a base. PSD import and export keep the clipping flag. `layer.merge_down` of a clipped layer into its base applies the clip: the merge runs as over an opaque base and the base keeps its alpha.
## 7. Undo, history and journal

Each committed transaction is one history entry. Undo restores the exact pre-transaction pixels (copy-on-write tile snapshots) and structure; redo reapplies the stored result. A new commit after an undo drops the redo branch. `history.list` returns entries and the cursor (number of applied entries). Undo/redo also bump `revision` (the revision always increases; it is never reused). Undo receipts carry `affected` like commits.

The journal (SPEC-10) has two files per document in `<data-dir>/journal/`. `<data-dir>` comes from the worker's `--data-dir` argument; the Backend passes `ACDE_APP_DATA` or a temp directory, and a restarted worker gets the same one.
- `<document_id>.pack`: an append-only, content-addressed tile store. Each blob is `"DPK1" · kind (u8: 0 RGBA tile, 1 mask/selection tile) · sha256 (32 bytes) · length (u32 BE) · bytes`.
- `<document_id>.wal`: one JSON record per line, for create/open, every commit, undo and redo. A record holds the control JSON, the SHA-256 of every changed layer, mask and selection tile, canvas changes, and `nodes` (the layer list after the step).

For each step the worker first appends the tiles it has not stored yet to the pack and `fsync`s it. Then it appends the record and `fsync`s, and only then sends the receipt. A crash at any point therefore leaves either the complete old revision or the complete new one. A torn record has no trailing newline or doesn't parse; a torn blob fails its length or hash check. Orphan blobs from a crash between the two `fsync`s are harmless.

Document ids continue after the largest existing journal id, so a restarted worker never reuses a crashed worker's files. `document.close` deletes both files.

`document.recover {journal_id}` replays the complete records. It discards and truncates a torn tail, verifies the SHA-256 of every pack blob, and rebuilds layers, masks and the selection from the last record. If any referenced tile is missing it answers `INTERRUPTED` and leaves the files untouched. On success the document gets a new id, the files are renamed to it, and journaling continues on them. The revision is kept; the undo history is not.

The page calls `document.recover` for every open document when the backend restarts a crashed worker (it detects "worker exited" errors and `NOT_FOUND document …`). At startup it offers the documents from `journal.list` in a Recover Documents dialog. Journals written before the tile pack existed are listed with `recoverable: false`. Checkpoints and compaction (SPEC-10 MUST 2): after a commit / undo / redo, when the pack is ≥ 64 MiB and more than 3 × the live tile bytes, the worker writes a `kind: "checkpoint"` record (same shape as a document's first record: `snapshot` + all tiles / masks / channels / selection, plus `schema_version`, `revision` and a `manifest`) and compacts: a new WAL holding only the checkpoint and a new pack holding only live tiles are written to `.tmp` and fsynced, then the WAL is renamed before the pack (a crash in between leaves new WAL + old pack, which still recovers). Replay resets at any record with a `snapshot`, so recovery needs no special case. Measured: 1,000 strokes on 2048² → pack 66 MiB instead of 822 MiB, recovery 11 ms instead of 1,353 ms (`docs/native.md` §6.28).

## 8. Limits

Tile size 256 (internal storage, sparse: missing tile = transparent). Canvas up to 16384 × 16384. `max_json` 16 MiB, `max_bin` 256 MiB. The page keeps every HTTP request body ≤ 64 MiB (PLATFORM-BASELINE PC-IPC-01, G18); files and exports of any size go through assets (§3.1) in chunks of at most 16 MiB.

## 9. Clarifications (normative)

Where the text above is ambiguous, this is the rule (the worker implements it; `native.md` §9 has the reasoning).

| # | Section | Rule |
|---|---|---|
| 1 | §2 idempotency | Keys are global per worker session, not per method (native §9 #1). |
| 2 | §2 deadline | A request is expired when the elapsed time is ≥ `deadline_ms`; `deadline_ms: 0` always expires (native §9 #2). |
| 3 | §4 binaries | "One binary op → the binary is the payload itself" applies to every binary op; the payload is PNG for `image.place` and raw RGBA8 for `text.create` / `text.update`. |
| 4 | §5.1 | A seed outside `clip` fills nothing (warning, no error) (native §9 #22). |
| 5 | §5.3 | `round(v)` means `floor(v + 0.5)` (−1.5 → −1) (native §9 #27). |
| 6 | §5.5 | Kernel widening uses the row lengths of the inverse matrix (native §9 #34). |
| 7 | §5.6 | Masked ops: everything listed there, plus `adjust.apply` (§5.7 blend) and `pixels.move` (§5.9); layer ops that create pixels are not masked. |
| 8 | §5.6 | `selection.read` without a selection returns the current document `generation` (native §9 #39). |
| 9 | §5.7.1 | Hue is wrapped into `[0, 360)` (native §9 #56). |
| 10 | §5.7 levels | `t <= 0` gives `0` without calling `pow` (native §9 #58). |
| 11 | §5.8 | For `image.resize` the mask clamps to the edge like pixels; "outside → default" applies to `layer.transform` only (native §9 #74). |
| 12 | §5.7 posterize | `levels: 255` maps 127 to 128 by design of the integer formula (native §9 #80). |

## 10. How the page uses the protocol

Conventions the page relies on (moved here from code comments, 2026-11-23). They describe current behaviour; where they constrain the worker, the worker implements them.

**Reads**
- `layer.read` takes `step` (History Brush source: the layer as it was after that history step) and `channel` for effect rasters: `shadow`, `stroke`, `glow`, `inner`, `inner_glow`, `satin`, `pattern_overlay`, `bevel_highlight`, `bevel_shadow`; `channel: "outside"` with `{dx, dy}` returns the layer's hidden pixels moved by `(dx, dy)` and cut to the canvas (the Move tool's live preview of content coming back in). `channel: "outside"` with `fit: true` returns all hidden pixels scaled by `s = min(1, W/frame.w, H/frame.h)` into a canvas-sized image at (0, 0), so the page fetches once per drag and only moves the display transform. `channel: "mask_gray"` returns the layer mask (with density / feather) as an opaque grey image (Option-click mask view). Color Overlay and Gradient Overlay have no raster; the display computes them.
- The Quick Mask is the channel flagged `quick_mask`, id `"Q"`, read with `channel.read {channel_id: "Q"}`; it exists only while Quick Mask mode is on.
- `mask.stored` (and a channel's `stored`) is the rectangle where the worker keeps values; outside it the value is `default`.

**Receipts**
- `affected.rects[].channel` is absent (pixels) or `mask`, `fill`, or one of the effect channels above; alpha-channel changes come in `affected.channel_rects`.

**Edits**
- `layer.transform` sends 9 numbers (row-major 3 × 3) for a non-affine map and 6 for an affine one.
- Background Eraser and Quick Selection resend the whole stroke so far while dragging: the first call is a new step, later ones use `amend`.
- `stroke.apply`: with `cloneOffset: [dx, dy]` the painted pixel (x, y) copies the layer at (x − dx, y − dy); Smudge with `finger` starts from `color`; Dodge / Burn take `range`, Sponge takes `mode`; `lockAlpha` keeps each pixel's alpha.
- Magic Eraser on the Background layer first turns it into "Layer 0".
- A fill layer created with a selection is masked to the selection by the worker; `fill.pattern` sends the pattern tile's pixels with the op.
- `document.duplicate` copies the whole document.
- Auto Tone / Auto Contrast / Auto Color / Equalize (`adjust.auto`) are computed by the worker from the layer's histogram.
- Distort filters and the other filters with a bounded effect work inside the selection's bounds, or the whole canvas without a selection.

**Compositing (§6 additions)**
- A clipping group is the base layer plus the clipped siblings directly above it, composited as an isolated group with the base's blend mode and opacity; inside it the base draws at Normal and clipped layers draw source-atop.
- A group mask scales the group result's opacity per pixel.
- An adjustment layer adjusts the 8-bit composite so far, then blends it back at opacity × mask over an opaque backdrop; alpha is unchanged.

**Locks**
- The effective lock of a layer is its own or any containing group's; `all` implies the other three; a group's position lock covers every layer inside it.

