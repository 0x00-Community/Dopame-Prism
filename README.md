<p align="center">
  <img src="docs/readme/poster.png" alt="Dopame Prism poster: the title in perspective behind a glass prism that splits a beam into a spectrum, four measured numbers on glass panels, made in Dopame Prism" width="100%">
</p>

<h1 align="center">Dopame Prism</h1>

<p align="center">
  A layered image editor for Dopame OS.<br>
  The GPU draws the preview, a C++ worker computes the result, and the editor checks one against the other pixel by pixel.
</p>

<p align="center">
  <img src="https://img.shields.io/badge/platform-macOS%20%7C%20Linux-0b1328?style=flat-square&labelColor=070b16" alt="platform: macOS | Linux">
  <img src="https://img.shields.io/badge/C%2B%2B-17-38e4ff?style=flat-square&labelColor=070b16" alt="C++17">
  <img src="https://img.shields.io/badge/TypeScript-strict-38e4ff?style=flat-square&labelColor=070b16" alt="TypeScript strict">
  <img src="https://img.shields.io/badge/WebGPU-WGSL-8c63ff?style=flat-square&labelColor=070b16" alt="WebGPU and WGSL">
  <img src="https://img.shields.io/badge/tests-994%20native%20%2B%20637%20page-38e4ff?style=flat-square&labelColor=070b16" alt="tests: 994 native and 637 page tests passing">
  <img src="https://img.shields.io/badge/license-proprietary-5f6f92?style=flat-square&labelColor=070b16" alt="license: proprietary">
</p>

<p align="center">
  <a href="#highlights">Highlights</a> ·
  <a href="#how-it-compares">How it compares</a> ·
  <a href="#architecture">Architecture</a> ·
  <a href="#quick-start">Quick start</a> ·
  <a href="#repository-layout">Layout</a> ·
  <a href="#documentation">Docs</a> ·
  <a href="README.zh-CN.md">中文</a>
</p>

<p align="center"><sub>
  The poster above was made in Dopame Prism with keyboard and mouse input only.
  Its layered source <a href="https://wwaou.lanzouv.com/ics1o4i7418d">poster.psd</a> can be downloaded from Lanzou Cloud with the password 5240, and <a href="#made-with-dopame-prism">Made with Dopame Prism</a> describes how it was built.
</sub></p>

> Status: in development. Milestones up to M437 are recorded in [docs/milestones.md](docs/milestones.md). Every commit passes the 11-step `bun run check` gate.

## Highlights

Every clip is a recording of the real editor running in the Dopame runtime (`acdev`) on an Apple M4 with 16 GB. Input came only from `acdev input`, and every frame is an `acdev shot` screenshot.

<table>
  <tr>
    <td width="50%" valign="bottom">
      <b>Layer styles, edited live</b><br>
      <sub>A gradient stroke and an outer glow on the poster title. Each change reaches the screen 43 ms (p50) after the dialog sends it.</sub><br><br>
      <img src="docs/readme/layer-style.gif" width="100%" alt="Adding a spectrum gradient stroke and a cyan outer glow to the poster title in the Layer Style dialog">
    </td>
    <td width="50%" valign="bottom">
      <b>In-app pixel checks</b><br>
      <sub>The GPU composite of the poster is compared with the worker's on 2,880,000 pixels. The largest difference is 1 of 255.</sub><br><br>
      <img src="docs/readme/pixel-check.gif" width="100%" alt="Painting on the v6.4 poster, then running the in-app GPU versus worker pixel checks">
    </td>
  </tr>
  <tr>
    <td width="50%" valign="bottom">
      <b>Opacity drag on 60 layers</b><br>
      <sub>Dragging the top layer of a 3840 × 2160 document costs 8.5 ms of GPU time per frame. Without the prefix cache it costs 155 ms.</sub><br><br>
      <img src="docs/readme/layers-60.gif" width="100%" alt="Dragging the opacity of the top layer in a 60-layer 4K document">
    </td>
    <td width="50%" valign="bottom">
      <b>Worker crash and recovery</b><br>
      <sub>The C++ worker is killed with <code>kill -9</code> after three strokes. The document is back at its last step 2.4 s later.</sub><br><br>
      <img src="docs/readme/crash-recovery.gif" width="100%" alt="Killing the editor worker mid-edit and recovering the document">
    </td>
  </tr>
  <tr>
    <td width="50%" valign="bottom">
      <b>Opening a large PSD</b><br>
      <sub>An 8192 × 8192 PSD with 8 layers opens at a worker peak of 1.86 GB. The document was on screen 12.0 s after Open, while other jobs kept the load average of the machine near 13.</sub><br><br>
      <img src="docs/readme/big-psd.gif" width="100%" alt="Opening an 8192 by 8192, 8-layer PSD with the worker memory shown">
    </td>
    <td width="50%" valign="bottom">
      <b>Iris Blur with a live preview</b><br>
      <sub>An Iris Blur keeps the prism sharp in a 1200 × 675 crop of the poster while the blur rises from 15 to 90 px. The C++ worker computed each preview in 118 to 236 ms.</sub><br><br>
      <img src="docs/readme/iris-blur.gif" width="100%" alt="Moving the Iris Blur focus onto the prism in a crop of the poster and raising the blur from 15 to 90 px">
    </td>
  </tr>
</table>

The layer style number comes from the 12 edits in that recording. It is the time from sending the edit to the worker until the changed pixels are uploaded to the GPU, and the debounce of the dialog is not included. The worker's own share was 17 ms (p50). The opacity drag was recorded while other jobs shared the machine, and M370 measured 5.6 ms per frame on a quieter run. The Iris Blur times are the worker's own time per preview, measured while other jobs kept the load average of the machine near 40.

## How it compares

[PhotoCraft](https://github.com/storytold/photocraft) (Rust and egui, MIT or Apache-2.0) is the most complete open-source Photoshop-style editor we know of. We read its source area by area at commit `e22facf45`. We did not build or run it.

PhotoCraft leads in breadth. The table below lists where it is ahead of us today.

| Area | Dopame Prism | PhotoCraft |
|---|---|---|
| Code size | About one sixth of PhotoCraft | 901k lines of Rust |
| Tests | 994 native and 637 page tests | 15,454 tests |
| Document modes | RGB documents, with CMYK only as soft proofing | CMYK, Lab and 32-bit documents |
| Automation | No agent interface yet | MCP server and CLI |
| Extensions | No plugin interface yet | wasm plugins |

We are ahead in how an edit is made safe and how the result is checked.

| Area | Dopame Prism | PhotoCraft |
|---|---|---|
| Edit model | Every edit is an atomic transaction | `command_batch` is not atomic |
| Concurrent edits | Every transaction carries `expected_revision` | No revision guard |
| Preview and result | GPU preview and worker result are compared pixel by pixel | Two compositors are kept in step by a code comment |
| Operator reference | Every WGSL operator has a C++ reference with a golden test | Some features fall back to the CPU for the whole canvas |
| Crash recovery | The journal is fsynced on every step | Undo keeps a full `Arc<Document>` per step, with no journal on disk |
| Interaction | 60 layers at 3840 × 2160 cost 5.6 ms of GPU time per frame | Its own scorecard has 3 of 84 performance scenarios within budget |
| Memory | An 8192² PSD with 8 layers opens at a 1.8 GB peak | Not published |
| Layering | 8 page layers, checked per file | Checked per crate, and `engine-core` alone has 188k lines |
| Documentation | `check-docs` fails when a documented source path is missing | 33 of 114 documented source paths no longer exist |

The two columns come from different machines and workloads, so they compare orders of magnitude only. We also learned a lot from PhotoCraft. The Quick Selection model and the Magnetic Lasso edge features are ported from it (see [NOTICE](NOTICE)), and several of our gates follow its lead.

## Architecture

<picture>
  <source media="(prefers-color-scheme: light)" srcset="docs/readme/architecture-light.svg">
  <img src="docs/readme/architecture.svg" width="100%" alt="Dopame Prism architecture: the page isolate inside the Dopame runtime, the app backend and the C++ worker, with their modules and the channels between them">
</picture>

The editor runs as three processes. The page is React 19 and TypeScript inside the runtime's V8 isolate, and it draws the viewport with WebGPU. The app backend is a Bun process that starts the worker, restarts it after a crash and forwards `/rpc` frames. The editor-worker is a C++17 process and the only owner of the document.

One edit goes through all three. The page draws the preview on the GPU while the pointer moves, and it sends the operation to the worker when the pointer is released. The worker applies it in a transaction, writes it to the journal and returns the changed rectangles in a receipt. The page then replaces its preview with the worker's pixels in a single frame, and golden tests and `e2e/parity.ts` compare the two.

Inside each process the modules form layers that may only depend downwards. The page has eight ranks from `ui/` down to `model/`, and `tools/check-layers.ts` checks every import. The worker builds each layer as its own static library, and a link check fails the build when a lower library calls a higher one. When the editor reaches a limit of the platform, the fix goes into the runtime repositories (libacde, acdev and blitz) rather than into a workaround here. [docs/architecture.md](docs/architecture.md) draws the processes, their modules and the main flows level by level.

## Features

| Area | What works |
|---|---|
| Interface | Photoshop layout and shortcuts, 4 UI brightness themes, 3 font sizes, spring-loaded tools, keyboard access to every menu |
| Painting | Brush with pressure, dynamics, dual brush and texture, eraser, clone stamp, healing, spot healing, Remove tool, perceptual gradients, paint bucket, 27 blend modes, `.abr` import |
| Selection | Marquee, lasso, magnetic lasso, Quick Selection, Object Selection, Select Subject, Select and Mask |
| Layers | Groups, masks, clipping, adjustment layers, Blend If, layer styles with up to 10 instances of 5 effects, smart objects, artboards |
| Shapes and paths | Rectangle, rounded rectangle, ellipse, triangle, polygon, line, custom shape, Pen, Curvature Pen |
| Type | HarfBuzz and FreeType shaping in the worker, per-character styles, CJK line breaking, vertical type, type on a path and inside a shape |
| Files | PSD and PSB read and write, PNG, JPEG, PDF export, ⌘S back to the source file |
| Automate | Photomerge with feature matching, six layouts, graph-cut seams and multi-band blending; Merge to HDR Pro as exposure fusion into an 8-bit image, Load Files into Stack, Batch, Contact Sheet II |
| Colour | CMYK soft proofing through a 33³ Little CMS LUT, Gamut Warning |
| Display | WebGPU viewport streamed in 256² pages, a viewport prefix cache, a CPU display for machines without a GPU |

The editor does not have CMYK, Lab or 32-bit document modes yet, and it has no knockout and no agent interface.

A 16-bit document stores 16 bits per channel in its layer pixels, and fills, gradients, adjustments, Gaussian and Box Blur, Fade, Merge Down and Merge Layers compute at 16 bits or in floating point. Brushes, the other filters, transforms, Image Size and Convert to Profile still compute at 8 bits on the high byte, masks and alpha channels are 8-bit, and the screen shows 8 bits. Such a step in a 16-bit document carries an 8-bit mark in History and in the status bar, the mark survives a restart, and open and save reports name every narrowing. Exports keep 16 bits through resizing, matting and conversion to sRGB in PNG, TIFF, Netpbm and Raw, and Export As and Save a Copy say the depth and profile the file will get before writing. [docs/precision.md](docs/precision.md) lists the precision of every operator, compositing path and file format; its operator table is generated from the worker's declarations.

## Quick start

You need macOS on Apple Silicon or Linux, Clang 20 or newer or GCC, CMake, Ninja, HarfBuzz, FreeType, fontconfig, zlib and [Bun](https://bun.sh). You also need `acdev`, the developer tool of the Dopame runtime, from the 1.x line of `0x00-Community/acdev` (the last release with `acdev dev`) with the runtime fixes that landed on libacde main, including O42 file identity: Save As and exports learn whether the chosen file is the document's own file from the runtime's `isSameEntry`, so an older runtime does not warn when you pick the opened file again.

```bash
tools/build-native.sh   # builds the worker, runs the native tests, copies it to public/bin/<os>-<arch>/
bun install
bun run dev             # opens the editor in acdev (expects ../build/acdev-o44; edit package.json for yours)
```

The editor runs only in the Dopame runtime and not in a browser, because the page uses the runtime's `acde:` system modules for files and pickers. A data directory left by the old app id `dopame-ps` is moved into `dopame-prism` on the first start, as [docs/page.md](docs/page.md) §21 describes.

## Repository layout

| Path | Contents |
|---|---|
| `apps/editor-ui/src/ui/` | React interface: `app/` with one file per menu in `app/menus/`, `dialogs/` in folders by menu, `panels/`, `viewport/` |
| `apps/editor-ui/src/actions/` | Every user command, in 10 folders from `core/` to `automate/` |
| `apps/editor-ui/src/state/` | Application store, split into `slices/` |
| `apps/editor-ui/src/session/` | One open document and its receipt, history, verify and thumbnail parts |
| `apps/editor-ui/src/render/` | WebGPU display engine in `gpu/` and the CPU display in `cpu/` |
| `apps/editor-ui/src/model/` | Pure data and maths, with the wire types in `wire/` |
| `apps/editor-backend/` | Worker supervisor and `/rpc` frame proxy |
| `native/src/worker/` | Request loop and the protocol methods in `methods/` |
| `native/src/document/` | Document model with `kernel/`, `ops/`, `args/` and `psd/` |
| `native/src/operators/` | CPU operators in 8 folders such as `paint/`, `filter/` and `style/` |
| `native/src/assets/` | Image codecs, the PSD byte layer and the journal store |
| `native/src/text/`, `native/src/color/` | Type layout and ICC colour |
| `native/include/editor/model/` | Header-only document data types |
| `native/tests/` | Native unit and end-to-end tests |
| `e2e/` | Checks that drive the running editor through `acdev` |
| `tools/` | Build, gate and measurement scripts |
| `docs/`, `SPEC/` | Design notes, measurements and product specs |

## Quality gates

`bun run check` must pass before every commit. It runs these 12 steps in order, stops at the first failure, and ends with a summary of each step and of the registered, run, skipped and failed tests. A skipped test or a missing PSD corpus is not a pass.

| Step | Check |
|---|---|
| 1 | `tsc --noEmit` |
| 2 | Page layer order and import rules |
| 3 | File length, storage, path and module-state rules |
| 4 | Worker code below `document/` never reaches the JSON library |
| 5 | No new mutable namespace-scope or static state in the worker |
| 6 | Unused exports |
| 7 | Design tokens and contrast |
| 8 | Page and backend unit tests |
| 9 | Native build and `editor_tests` |
| 10 | Every source path named in `docs/` exists |
| 11 | The page's op table matches the worker, and the precision matrix in docs/precision.md matches the worker's declarations |
| 12 | Per-file PSD delivery checks: open, save, previews, layer tree and re-render of every corpus file match their recorded results |

`bun run perf` compares 24 benchmark scenarios with a baseline. Their output digests must match, and no scenario may get slower. `e2e/parity.ts` compares GPU and worker composites in the running editor. The working rules in [AGENTS.md](AGENTS.md) keep comments out of the code, never weaken a test to pass a check, and keep moving code and changing behaviour in separate commits.

## Roadmap

| Next | Item |
|---|---|
| Agent interface | A headless `apps/editor-cli` with an MCP shell mapped to validate, preview, commit and undo |
| Colour | LUT-based ICC profiles |
| Features | Knockout, WebP |
| Engine | One command registry for menus, macros, search and agents |
| Extensions | A wasm plugin ABI in a page-side worker |

## Documentation

| Document | What it covers |
|---|---|
| [docs/architecture.md](docs/architecture.md) | Architecture: processes, modules and the main flows |
| [docs/protocol.md](docs/protocol.md) | Wire protocol between page and worker |
| [docs/native.md](docs/native.md) | Worker internals |
| [docs/gpu.md](docs/gpu.md) | WebGPU display |
| [docs/page.md](docs/page.md) | Page invariants and source folders |
| [docs/commands.md](docs/commands.md) | Every user command compared with Photoshop |
| [docs/media-kernel.md](docs/media-kernel.md) | Media kernel phase 1: image-side contracts, state ownership, staged plan (Chinese) |
| [docs/milestones.md](docs/milestones.md) | What each milestone did and how it was measured |

## Made with Dopame Prism

<p align="center">
  <b>Making an earlier version of the poster (v4, before the rename)</b><br><br>
  <img src="docs/readme/make-poster.gif" width="100%" alt="Timelapse of the earlier v4 poster being made in the editor, from an empty document to the exported PNG">
</p>

The timelapse shows the v4 poster being built from an empty 2400 × 1200 document, with 28 minutes 57 seconds of scripted input compressed into 17 seconds. That poster still carries the old product name, and it was later reworked into the one at the top.

The poster at the top was made in the editor by scripted keyboard, mouse and pen input through `acdev input`. The scene started from an empty 2400 × 1200 document, and the title, the panels and the credit were reworked over several passes on the saved PSD. The only imported images are three crops of the editor's own UI and the Dopame logo.

Everything sits in one perspective. The horizon is at y = 600 with vanishing points at (2900, 600) and (−841, 600), and the floor grid, the title, the prism and the glass panels were fitted to it with Edit ▸ Transform ▸ Distort. The title's depth is 32 copies stepped toward the vanishing point and darkened as they recede. The glass panels are frosted with Copy Merged, Gaussian Blur and Add Noise clipped to the glass, and the light uses perceptual gradients, Motion Blur and Screen and Linear Dodge blending. The finished file has 36 top-level groups and layers.

The layered source is a 60.4 MB PSD, so it is not kept in the repository. It can be downloaded as a zip from [Lanzou Cloud](https://wwaou.lanzouv.com/ics1o4i7418d) with the password 5240, and [layers.jpg](docs/readme/poster/layers.jpg) shows it reopened in the editor. The Chinese README uses [poster.zh-CN.png](docs/readme/poster.zh-CN.png), the same PSD with the labels retyped in PingFang SC. [social-preview.png](docs/readme/social-preview.png) is uploaded in the repository settings, because GitHub does not read it from the repository. The architecture figures are generated by `tools/readme-architecture.py`.

## License

All rights are reserved (`package.json` says `UNLICENSED`). Third-party material and ported code are listed in [NOTICE](NOTICE).
