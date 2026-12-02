<p align="center">
  <img src="docs/readme/poster.png" alt="Dopame Prism poster: the title in perspective behind a glass prism that splits a beam into a spectrum, four measured numbers on glass panels, made in Dopame Prism" width="100%">
</p>

<p align="center">
  <b>A professional, layered image editor for Dopame OS.</b><br>
  The GPU draws the preview, a C++ worker computes the result, and the two are checked against each other pixel by pixel.
</p>

<p align="center">
  <img src="https://img.shields.io/badge/platform-macOS%20%7C%20Linux-0b1328?style=flat-square&labelColor=070b16" alt="platform: macOS | Linux">
  <img src="https://img.shields.io/badge/C%2B%2B-17-38e4ff?style=flat-square&labelColor=070b16" alt="C++17">
  <img src="https://img.shields.io/badge/TypeScript-strict-38e4ff?style=flat-square&labelColor=070b16" alt="TypeScript">
  <img src="https://img.shields.io/badge/WebGPU-WGSL-8c63ff?style=flat-square&labelColor=070b16" alt="WebGPU">
  <img src="https://img.shields.io/badge/tests-636%20native%20%2B%20280%20page-38e4ff?style=flat-square&labelColor=070b16" alt="tests: 636 native + 280 page passing">
  <img src="https://img.shields.io/badge/license-proprietary-5f6f92?style=flat-square&labelColor=070b16" alt="license: proprietary">
</p>

<p align="center">
  <a href="#highlights">Highlights</a> ·
  <a href="#how-it-compares">How it compares</a> ·
  <a href="#architecture">Architecture</a> ·
  <a href="#quick-start">Quick start</a> ·
  <a href="#documentation">Docs</a> ·
  <a href="README.zh-CN.md">中文</a>
</p>

<p align="center"><sub>
  The poster above was made in Dopame Prism with keyboard and mouse input only.
  Layered source: <a href="docs/readme/poster/poster.psd.zip">poster.psd</a> (36 top-level groups and layers) ·
  <a href="docs/readme/poster/layers.jpg">the PSD reopened in the editor</a> ·
  <a href="#made-with-dopame-prism">how it was made</a>
</sub></p>

> Status: in development, private. Milestones are recorded up to M386 in [docs/milestones.md](docs/milestones.md). Every commit passes the 8-step `bun run check` gate.

## Highlights

Every clip below is a recording of the real editor running in the Dopame runtime (`acdev`, Apple M4, 16 GB). Input comes from `acdev input` only; frames are `acdev shot` screenshots.

<table>
  <tr>
    <td width="50%" valign="top">
      <b>Opacity drag on 60 layers</b><br>
      A 3840 × 2160 document with 60 layers. Dragging the top layer's opacity costs 8.5 ms of GPU time per frame (p50, this recording) because everything below the active layer is cached for the current view. With the cache off (<code>?prefix=0</code>) the same drag costs 155 ms per frame. The machine was shared with other jobs; M370 measured 5.6 ms on a quieter run.<br><br>
      <img src="docs/readme/layers-60.gif" alt="Dragging the opacity of the top layer in a 60-layer 4K document">
    </td>
    <td width="50%" valign="top">
      <b>Worker crash and recovery</b><br>
      Three strokes, then <code>kill -9</code> on the C++ worker from a terminal. The backend restarts it, the worker rebuilds the document from its journal, and the page shows it at its last step 2.4 s after the kill. Painting continues on the recovered document.<br><br>
      <img src="docs/readme/crash-recovery.gif" alt="Killing the editor worker mid-edit and recovering the document">
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <b>Opening a large PSD</b><br>
      An 8192 × 8192 PSD with 8 layers (1.55 GB file). Channels are decoded in 256-row strips straight into tiles; the worker's footprint peaks at 1.86 GB in this recording. Before strip decoding (M369), a file of the same size and layer count peaked at 5.3 GB.<br><br>
      <img src="docs/readme/big-psd.gif" alt="Opening an 8192 by 8192, 8-layer PSD with the worker memory shown">
    </td>
    <td width="50%" valign="top">
      <b>In-app pixel checks</b><br>
      Two strokes on the poster document; each GPU stroke preview is compared with the worker's result (max diff 0, then 1 of 255). Ctrl+Alt+G then compares the whole GPU composite with the worker's: 2,880,000 pixels, max diff 1, none above 1. Ctrl+Alt+Shift+P checks the prefix cache against a full recomposite: max diff 0.<br><br>
      <img src="docs/readme/pixel-check.gif" alt="Painting on the poster, then running the in-app GPU versus worker pixel checks">
    </td>
  </tr>
</table>

## How it compares

[PhotoCraft](https://github.com/storytold/photocraft) (Rust + egui, MIT / Apache-2.0) is the most complete open-source Photoshop-style editor we know of. We read its source area by area at commit `e22facf45` (we did not build or run it).

Where PhotoCraft leads: it is about six times our size (901k lines of Rust, 15,454 tests), has all 68 tools, CMYK / Lab / 32-bit documents, an MCP server and CLI, and wasm plugins. We do not have these yet, or have only part of them.

Where we are ahead:

| | Dopame Prism | PhotoCraft |
|---|---|---|
| Edits | Atomic transactions with an `expected_revision` guard; idempotent | Op / Transaction is in the design docs, not in the code; `command_batch` is not atomic and has no revision guard |
| Preview vs result | GPU preview and worker result compared pixel by pixel (golden ≤ 1); a C++ reference for every WGSL operator | Two compositors kept in step by a "keep them in sync" comment; some features fall back to the CPU for the whole canvas |
| Crash recovery | Journal fsync on every step (`F_FULLFSYNC` at checkpoints); reopens at the last step | Undo keeps a full `Arc<Document>` per step; no equivalent on-disk journal |
| Interaction (measured) | 3840 × 2160, 60 layers, dragging the top layer's opacity: 5.6 ms GPU per frame, independent of layer count | Its own scorecard: 3 of 84 performance scenarios within budget; property edits p95 423–535 ms against a 10–25 ms budget |
| Memory | 8192² × 8-layer PSD opens at a 1.8 GB peak (was 5.3 GB) | — |
| Layering | 8 page layers, dependency direction and cycles checked per file | Checked per crate only; `engine-core` is 188k lines, `ui-egui` 279k |
| Docs | `check-docs` fails the build if a documented source path is missing | 33 of 114 documented source paths no longer exist; rates itself "about 45 % usable for real work" |

The numbers come from different machines and workloads; read them as orders of magnitude. We also took a lot from PhotoCraft: the Quick Selection model and constants and the Magnetic Lasso edge features and live wire are ported from it (see [NOTICE](NOTICE)), and several of our gates and test methods follow its lead.

## Architecture

<p align="center">
  <img src="docs/readme/architecture.svg" alt="Dopame Prism architecture: page, app backend and C++ worker on the Dopame runtime" width="100%">
</p>

Three processes, one job each:

1. **Page** (React 19 + TypeScript, V8 inside the Dopame runtime). The Photoshop-style UI and a WebGPU viewport (WGSL compositing, strokes, display). Without a GPU it falls back to a CPU display. Per-frame feedback such as brush strokes and drag previews stays on the GPU and never leaves the process.
2. **App backend** (Bun). Starts and supervises the worker and forwards `/rpc` frames. An `/agent/*` entry is reserved and returns 501 until Dopame OS ships its agent interface.
3. **editor-worker** (C++17). The only owner of the document. Every change is an atomic transaction with `expected_revision`, written to a journal that is fsynced on every step. Every WGSL operator has a CPU reference here.

One edit: the page draws a preview on the GPU, sends the op to the worker on release, the worker computes it in a transaction, logs it and returns the changed rectangles, and the page swaps in the worker's pixels in one frame. Golden tests and `e2e/parity.ts` compare the two results.

When the editor hits a platform limit, the fix goes into the runtime repositories (libacde-next, acdev-next, blitz), not into a workaround in the editor. Module notes: [docs/architecture.md](docs/architecture.md).

## Features

| Area | What works |
|---|---|
| Interface | Photoshop layout and shortcuts; 4 UI brightness themes and 3 font sizes; spring-loaded tools (hold a tool key ≥ 300 ms); menus, dropdowns and context menus work from the keyboard (F10 / ⌃F2); the canvas can be zoomed and panned while a dialog is open |
| Painting | Brush (pressure, shape dynamics, scattering, dual brush, texture, colour dynamics, wet edges), eraser, clone stamp, healing, spot healing with content-aware fill, Remove tool, gradient (Perceptual / Linear / Classic), paint bucket; 27 blend modes; `.abr` brush import (sampled tips) |
| Selection | Marquee, lasso, magnetic lasso with a sub-pixel live wire, Quick Selection (graph cut), Object Selection and Select Subject (GrabCut), Select and Mask (refine edge, smart radius, decontaminate colours) |
| Layers | Groups, masks, clipping, adjustment layers (per-channel curves and levels, hue / saturation with 6 ranges…), Blend If, layer styles (contours, noise, gradient and pattern strokes, 5 gradient styles, up to 10 instances of 5 effects), smart objects, artboards (clipped, with backgrounds, export to PNG, PSD round trip) |
| Shapes and paths | Rectangle, rounded rectangle, ellipse, triangle (corner radius), polygon, line, custom shape; Pen and Curvature Pen |
| Type | Shaped in the worker with HarfBuzz + FreeType; per-character styles; CJK line breaking; Vertical Type and Vertical Type Mask (HarfBuzz vertical shaping, tate-chū-yoko, upright roman); PSD type layers round-trip, vertical included |
| Files | PSD / PSB read and write (unknown blocks written back unchanged; smart objects, type and layer styles round-trip), streamed strip decoding; ⌘S writes back to the file the document came from; PNG, JPEG (EXIF orientation); PDF export |
| Colour | CMYK soft proofing: View ▸ Proof Setup with the system's CMYK profiles, Proof Colors (⌘Y) through a 33³ LUT built by Little CMS in the worker, Gamut Warning (⇧⌘Y); the same LUT on the GPU and CPU displays |
| Display | WebGPU viewport with 256² pages streamed by view, a viewport prefix cache and sharp bilinear sampling; the CPU display repaints only what changed and draws without clip layers |

Not yet: CMYK / Lab / 32-bit document modes (soft proofing exists, the modes do not), knockout, an agent interface (MCP / CLI).

## Quick start

Requirements: macOS (Apple Silicon) or Linux; Clang ≥ 20 or GCC, CMake, Ninja, HarfBuzz, FreeType, fontconfig, zlib; [Bun](https://bun.sh); the Dopame runtime's developer tool `acdev` (built from `Akira-TL/acdev-next`).

```bash
tools/build-native.sh   # build the worker, run the native tests → public/bin/<os>-<arch>/editor-worker
bun install
bun run dev             # open the editor in acdev (expects acdev at ../build/acdev-o22; edit package.json for yours)
```

Upgrading from the old app id `dopame-ps`: the first start of `dopame-prism` moves `~/.local/share/acde/apps/dopame-ps` (journals, recovery) into the new app dir and copies the old preferences, presets and actions ([docs/page.md](docs/page.md) §21). If it reports that it left the old dir alone, quit the editor and run `mv ~/.local/share/acde/apps/dopame-ps/* ~/.local/share/acde/apps/dopame-prism/`.

The editor runs only in the Dopame runtime, not in a browser: the page uses `acde:` system modules (files, pickers) and the runtime's WebGPU and 2D canvas.

## Repository layout

| Path | Contents |
|---|---|
| `apps/editor-ui/` | Page: React + TypeScript, WebGPU viewport and WGSL (`src/render/gpu/`); layering rules in [AGENTS.md](AGENTS.md) |
| `apps/editor-backend/` | App backend: worker supervisor, `/rpc` frame proxy |
| `native/` | C++17 worker: document graph, transactions, undo, tiles, operators, codecs, type; tests in `native/tests/` |
| `SPEC/` | Product specs: ARCH-EDIT-001, SPEC-01–13, PLATFORM-BASELINE, kernel contracts |
| `docs/` | Design notes and measurements (see [Documentation](#documentation)) |
| `e2e/` | End-to-end checks that drive the real editor through `acdev` (GPU / worker parity, runtime smoke) |
| `tools/` | Build, gates, performance and measurement scripts |

## Quality gates

- `bun run check` runs 8 steps: tsc → layer check → design tokens and contrast → page unit tests → native build and tests → docs source paths → op table against the worker → PSD composites against their merged images (psd-tools corpus, a floor that may only rise). It must pass before every commit.
- `bun run perf` compares 24 benchmark scenarios with a baseline (digests must match, nothing may get slower) under a load guard.
- `e2e/parity.ts` compares GPU and worker composites in the running editor, including the prefix-cache self-check.
- Rules ([AGENTS.md](AGENTS.md)): no comments in code, explanations go into `docs/`; tests are never weakened to pass a check; moving code and changing behaviour go in separate commits; pixels never travel in JSON.

## Roadmap

From the PhotoCraft comparison matrix (`docs/research/photocraft/README.md` §4 in the workspace), in the order we plan to do them:

| Next | Item |
|---|---|
| Agent interface | Headless `apps/editor-cli` with an MCP shell mapped 1:1 to validate / preview / commit / undo; `capabilities.list` with JSON Schema; declared read and write roots; principal and approval recorded in the journal |
| Colour | LUT-based ICC profiles (CMYK soft proofing shipped in M378) |
| Features | Knockout, Photomerge with feature matching and multi-band blending, WebP |
| Engine | One command registry for menus, macros, search and agents; prefix cache inside groups; parser fuzzing and journal replay tests |
| Extensions | wasm plugin ABI v1 in a page-side worker, with cancellation |

## Documentation

| Document | What it covers |
|---|---|
| [docs/architecture.md](docs/architecture.md) | Module map |
| [docs/protocol.md](docs/protocol.md) | Wire protocol between page and worker (normative) |
| [docs/native.md](docs/native.md) | Worker internals: document, transactions, operators, codecs |
| [docs/gpu.md](docs/gpu.md) | WebGPU display: paging, compositing, prefix cache, golden checks |
| [docs/page.md](docs/page.md) | Page invariants: session, layer tree, UI |
| [docs/commands.md](docs/commands.md) | Every user command, Photoshop behaviour vs ours |
| [docs/milestones.md](docs/milestones.md) | What each milestone did and how it was measured |

## Made with Dopame Prism

The poster at the top was made in the editor by scripted keyboard, mouse and pen input through `acdev input`. The scene was built from an empty 2400 × 1200 document; the title, the panels and the credit were then reworked over several passes on the saved PSD. The only imported images are three crops of the editor's own UI (Curves, Layers, histogram) and the Dopame logo (an SVG, placed). What it uses:

- One camera: the horizon is at y = 600 with vanishing points at (2900, 600) and (−841, 600). The floor grid, the title, the prism, the glass panels and the UI cards are all fitted to it with Edit ▸ Transform ▸ Distort, corners computed from the two vanishing points
- Title: type rasterized and distorted into perspective; a solid extrusion of 32 copies stepped toward the vanishing point, darkened with Brightness/Contrast as they recede, then merged; Gradient Overlay on the face, a clipped colour layer on "PRISM", and a 2 px rim from Select ▸ Modify ▸ Border
- Glass panels: rounded rectangles (Select ▸ Modify ▸ Smooth), frosted with Copy Merged, Paste in Place, Gaussian Blur and Add Noise clipped to the glass, a Bevel & Emboss rim, a sheen gradient, a drop shadow, and floor reflections (Flip Vertical, Distort, gradient layer mask)
- Light: perceptual gradients, large soft brushes, Gaussian and Motion Blur for bloom and god rays, blend modes (Screen, Linear Dodge, Color, Soft Light, Multiply), offset red / cyan copies for chromatic aberration
- The "powered by Dopame" credit: the Dopame logo via Place Embedded and a lightning chain drawn with pressure-tapered brush strokes, a white core and two glow layers
- 36 top-level groups and layers, finished with a Soft Light colour grade

Source: [docs/readme/poster/poster.psd.zip](docs/readme/poster/poster.psd.zip) (the PSD is 60.4 MB, so it is zipped). [The PSD reopened in Dopame Prism](docs/readme/poster/layers.jpg).

The Chinese README uses [docs/readme/poster.zh-CN.png](docs/readme/poster.zh-CN.png), the same PSD with the kicker and panel labels retyped in PingFang SC. [docs/readme/social-preview.png](docs/readme/social-preview.png) (1280 × 640) is the PSD after Image Size; GitHub does not read it from the repository, so it is uploaded in the repository settings (Settings ▸ General ▸ Social preview).

## License

Private project, all rights reserved (`package.json`: `UNLICENSED`). Third-party material and ported code are listed in [NOTICE](NOTICE).
