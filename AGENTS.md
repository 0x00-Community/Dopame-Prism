# Dopame Prism editor

The Photoshop-class image editor specified in `SPEC/` (ARCH-EDIT-001 v1.3.2, SPEC-01–13, PLATFORM-BASELINE). Third-party (3P) Dopame app: page + App Backend + C++17 native worker (ARCH §2.1 mode A). Platform facts come only from PLATFORM-BASELINE; if this repo needs a platform change, the change is made in `../os/` (see `../docs/os/README.md`), never worked around silently.

## Layout (ARCH §6.2)

| Path | Layer | What |
|---|---|---|
| `apps/editor-ui/` | S7 / S5-GPU | React 19 + TypeScript page, layered as below; WebGPU viewport and WGSL operators in `src/render/gpu/` |
| `apps/editor-backend/` | S1 / S6 | App Backend in two layers: `core/` is runtime-neutral (routing, `/rpc` frame proxy, frame codec, approval stamp, worker supervisor, agent gateway entry, disabled) and reaches the host only through `BackendHost` in `core/host.ts`; the Bun adapter (`server.ts`, the manifest entry, `worker.ts`, `locate.ts`, `legacy.ts`) spawns the worker and serves the core (docs/architecture.md §3) |
| `native/` | S2–S5 | C++17 worker: document graph, transactions, undo, tile store, CPU operators (golden references), image codecs (PNG, JPEG, GIF, TIFF, BMP), PSD (PSB read only), ICC colour profiles and soft proofing, text shaping and rasterising (HarfBuzz, FreeType), journal and recovery; seven static libraries plus the header-only `model/` (docs/native.md §1) |
| `packages/contracts/` | — | Early JSON schemas, not kept in step with the worker (not normative). `docs/protocol.md` is the normative wire description. The op names live in two places: the op table in `native/src/document/ops/` and `apps/editor-ui/src/model/ops.ts`. The page compares them with `capabilities.list` at startup (`session/protocol.ts`). |
| `public/bin/<os>-<arch>/editor-worker` | — | Built worker, copied into the package (SPEC-13 M4) |
| `e2e/` | — | End-to-end checks driven through `acdev` (`input`, `shot`, `eval`); shared client in `e2e/lib/` (see below) |
| `tools/` | — | Build, profiling, measurement and gate scripts; shared helpers in `tools/lib/` |
| `docs/` | — | Design notes, protocol, measurements |

### Page source layers (`apps/editor-ui/src`)

A file may import from its own directory tree and from any lower layer, never upward or sideways, and no two modules may import each other at run time (`bun tools/check-layers.ts`, also `bun run check:layers`; type-only imports count for the layer rule).

| Rank | Directory | What lives there |
|---|---|---|
| 0 | `model/` | Pure data and maths: wire types (`wire/`, re-exported by `types.ts`), wire op table (`ops.ts`), colour, gradients, paths, layer tree, display contract (`display.ts`), Filter Gallery table (`filterGallery.ts`), geometry (`geometry/`: affine, projective, warp, puppet, perspective warp) |
| 1 | `platform/`, `formats/` | Runtime services (`rpc`, `perf`, `dispose`, `prefs`, golden diff, the `ViewportPort` that the viewport injects in `viewport.ts`); file formats that need no document (`pdf`: JPEG in a PDF wrapper, `abr`: Photoshop brush files, `fileNames`: extensions and safe names, `bytes`: byte concatenation) |
| 2 | `paint/` | Page-side stroke maths: dabs, symmetry, dual brush, colour dynamics, brush texture, text rasterising, vector coverage |
| 3 | `render/`, `session/` | GPU display engine (`render/gpu`) and CPU fallback (`render/cpu`); one open document talking to the worker (`session/session.ts`, with its commit queue, preview, display program, history, thumbnails, channel view, receipt, reads and verify parts beside it), view-less temporary documents (`session/tempDoc.ts`), asset channel, protocol check |
| 4 | `state/` | Application store, its fields and defaults by slice (`slices/`), its value types (`types.ts`), presets persisted in `localStorage` (`presets/`), dialog memory |
| 5 | `actions/` | Every user command (menus, shortcuts, panels and macros call the same functions), in folders by function: `core/` (shared internals, guards, modal registry, active document, view), `document/`, `export/`, `layers/`, `select/`, `paint/`, `image/`, `filters/`, `transform/`, `automate/`; `actions/index.ts` is the public barrel |
| 6 | `ui/` | React: `app/` (shell, menus with one file per top-level menu in `app/menus/`, tool table, shortcuts), `viewport/`, `overlays/`, `panels/`, `dialogs/` (in folders by menu), `options/` (options bar; one component per tool or tool group in `options/tools/`), `tools/` (one descriptor per tool: gesture, options component, settings keys, label, icon, shortcut, cursor, right-click menu group; docs/page.md §26), `widgets/` (shared controls), `hooks/` |
| 7 | `main.tsx` | Entry |

## Conventions

- Same rules as the Dopame repos (libacde / acdev `AGENTS.md`): **no comments in code** (TypeScript, C++, WGSL); explanations go into `docs/`. Exceptions: licence lines, tool directives (`/// <reference>`, `@ts-expect-error`, `// clang-format off`).
- TypeScript: strict (`noUncheckedIndexedAccess`), ES modules, no semicolons, single quotes, 2-space indent, lines ≤ 160. Only standard web APIs and `acde:` modules on the page; no globals.
- The backend core (`apps/editor-backend/core/`) must run both on Bun and in the acdev 2.0 backend isolate: Web APIs only (`Uint8Array`, `DataView`, `TextEncoder`, `Request`, `Response`, timers without `unref`), no `Buffer`, `process` or `node:` / `bun:` modules; anything the host provides goes through `BackendHost`, and host-specific code lives in an adapter.
- C++17 only (no C++20), `-Wall -Wextra -Werror`, no exceptions crossing the worker's frame loop (errors become protocol error codes), no `std::` types across any future plugin C ABI (SPEC-11). `.clang-format` at the root (LLVM base, 120 columns).
- Every WGSL operator has a C++ CPU reference with a golden test (SPEC-05 M3, ARCH §9). Per-frame feedback (brush, drag previews) never crosses a process boundary (ADR-004).
- Pixels never travel in JSON (SPEC-03 M1). Every write goes through a transaction with `expected_revision` (SPEC-02).
- Mutable state lives in a named context (ARCH ADR-012: Application, Workspace, Document, Tool Session, Render, Test; layer caches keyed by document id + layer id + revision). Module scope, namespace scope and function-local `static` hold immutable data only; the exceptions are listed in docs/state-inventory.md and only shrink. A layer id is never a cross-document key on its own (Image > Duplicate copies layer ids). docs/media-kernel.md §9 maps each context to existing objects.
- Measurements state the runtime binary (`build/bin/acdev-*` name), Backend JS runtime (Bun/Node) and machine; targets and measurements are kept apart (SPEC-12 M5).
- Commits: English, Conventional Commits, lines ≤ 72, body says why and what was verified / not verified.

## Build and run

```bash
tools/build-native.sh                      # CMake + Ninja → public/bin/darwin-arm64/editor-worker, runs native tests
bun install                                # once
../build/acdev-o40 dev --verbose           # default (bun run dev): acdev d93379c3 (last 1.x CLI with dev) + the runtime fixes landed on libacde main, linked against the V8 its Cargo.lock asks for; see ../docs/os/o40-reload-v8-fatal.md
../build/acdev-o36 dev --verbose           # same sources (bun run dev:o36), but mislinked against V8 15.8: aborts on any uncaught error or unhandled rejection; see ../docs/os/o36-upstream-landing.md
../build/acdev-o22 dev --verbose           # fallback (bun run dev:o22): the O22/O23 runtime; see ../docs/os/o23-editor-on-new-runtime.md
bun run dev:e2e                            # session for e2e scripts: ACDE_SIZE=1280x800 and ACDE_STORAGE= (screen pinned, storage in memory)
```

End-to-end scripts that place pointer input relative to the canvas (`e2e/runtime-smoke.ts`, `e2e/determinism.ts`) call `requireScreen()` and refuse a page that is not 1280 × 800. Without `ACDE_SIZE` the OS sizes the host window, so the page height changes between sessions and the same script paints other document pixels (docs/page.md §31).

## Gate and working rules

`bun run check` (`tools/check.ts`) runs, in order, and stops at the first failure: `tsc --noEmit` (then again for the backend core with `tools/tsconfig.backend-core.json`, which loads no Node or Bun types, so `process`, `Buffer` and `node:` modules do not resolve there), `tools/check-layers.ts` (files in `apps/editor-backend/core/` import only other core files, never `node:`, `bun:`, a package or an adapter; core tests may also import `node:test` and `node:assert/strict`; besides the layer order: `ui/` imports commands only through `actions/index.ts`, exceptions in `BARREL_BYPASS`, empty since M397; `ui/` imports only types from `render/` and `session/`, exceptions in `UI_VALUE_IMPORTS`), `tools/check-rules.ts` (TypeScript files at most 600 lines, longer ones capped at their size in `LONG_FILES`; page code touches `localStorage` only in `platform/storage.ts`, the rest counted per file in `STORAGE_SITES`; no `/Users/` paths anywhere in `e2e/` or `tools/`; e2e scripts do not define their own `cli` / `page` helpers), `tools/check-native-json.ts` (no native source or header below `document/`, that is under `base`, `model`, `operators`, `assets`, `text`, `color`, `scheduler` or `host` in `native/include/editor/` and `native/src/`, may reach `third_party/json.hpp` through its includes, directly or through other headers; the exceptions in `JSON_FILES` are the `Json` alias and the PSD descriptor internals; the same holds for the native tests in those directories under `native/tests/` and for `native/bench/`, except the wire, service and bench files in `TEST_JSON_FILES`, docs/native.md §6.92; tests in `document/`, `service/`, `support/` and `fuzz/` test the document layer and above and may use JSON), `tools/check-exports.ts` (an export that no non-test file other than its own uses fails, except the documented test references in `TEST_REFERENCES`; it also prints how many exports are used only in their own file), `tools/check-tokens.ts`, `bun test ./apps/editor-ui/src ./apps/editor-backend` (unit tests of pure modules: `*.test.ts` next to the code, written with `node:test` and `node:assert/strict` so `tsc` checks them with `@types/node`; `check-layers` holds them to the layer rules and forbids non-test files from importing them; zero tests found fails), the native build plus `native/build/editor_tests`, `tools/check-docs.ts` (every repo source path named in `docs/*.md` except `milestones.md`, and in this file, must exist; `page.md`, `gpu.md`, `commands.md` and `architecture.md` are also checked for `src/`-relative page paths), and `tools/check-ops.ts` (spawns the built worker and compares `capabilities.list` with the op table in `apps/editor-ui/src/model/ops.ts` and the blend mode indices). `--no-native` skips the native steps only when `native/build` does not exist, and says so.

- Run the gate (`bun run check`) before every commit, and say in the commit body that it passed.
- `bun run perf` (`tools/perf-gate.ts`, not part of `bun run check` because it depends on machine load) compares `editor-bench --gate` with `native/bench/baseline.json`: output digests must match and no case may be slower than its tolerance; run it after changing operators, the compositor, PSD or the journal. `bun run perf --update` refuses while the load is above 1 per core. `e2e/parity.ts` checks GPU against worker composites in the running editor (docs/gpu.md §8.1).
- Do not delete, weaken or skip tests to make a check pass. A check that compares 0 items or is skipped counts as failed.
- After two different failed fixes of the same failing check, stop and report instead of trying a third.
- Moving code and changing behaviour go in separate commits.
- Allowlists and exception lists (for example `FORBIDDEN`, `BARREL_BYPASS` and `UI_VALUE_IMPORTS` in `check-layers.ts`, `LONG_FILES` and `STORAGE_SITES` in `check-rules.ts`, `TEST_REFERENCES` in `check-exports.ts`, `JSON_FILES` and `TEST_JSON_FILES` in `check-native-json.ts`, `BUILD_OUTPUTS` and `HISTORY` in `check-docs.ts`) only shrink. The checks fail on entries that no longer match anything, so remove an entry in the change that fixes it.
- e2e scripts and tools share code instead of carrying copies: `e2e/lib/acdev.ts` (the `Acdev` client: `cli`, `page`, `input`, `press`, `click`, `drag`, `shot`, `choose`, `console` / `consoleLines` / `lastSeq`, `modal`, `screen` / `requireScreen` against `E2E_SCREEN`; `until`, `sleep`; the CLI path from `ACDEV_CLI` or `../build/acdev-o40` next to the repository, the app id from `ACDEV_WEB` or `acde.config.jsonc`), `e2e/lib/dom.ts` (DOM query expressions, one active-tab selector), `e2e/lib/ui.ts` (`EditorUi`: settling after load, the Recover Documents dialog, menus, tools, the canvas rectangle), `tools/lib/worker.ts` (`WorkerClient`, the worker stdio client; it uses the frame codec in `apps/editor-backend/core/frames.ts`, which stays the only implementation: scripts may import from `apps/`, the apps never import from `tools/` or `e2e/`), `tools/lib/png.ts` (`encodePng`) and `apps/editor-ui/src/model/pixelDiff.ts` (`pixelDiff`, the one pixel difference pass that `GoldenDiff`, `diffStats`, `e2e/parity-cases.ts` and `tools/proof-check.ts` use).
- Partial or unsupported features are reported as such in the UI and in results, never as success.
