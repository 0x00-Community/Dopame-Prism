# Dopame PS editor

The Photoshop-class image editor specified by `../Dopame-PS/SPEC` (ARCH-EDIT-001 v1.2.2, SPEC-01–13, PLATFORM-BASELINE). Third-party (3P) Dopame app: page + App Backend + C++17 native worker (ARCH §2.1 mode A). Platform facts come only from PLATFORM-BASELINE; if this repo needs a platform change, the change is made in `../os/` (see `../docs/os/README.md`), never worked around silently.

## Layout (ARCH §6.2)

| Path | Layer | What |
|---|---|---|
| `apps/editor-ui/` | S7 / S5-GPU | React 19 + TypeScript page; WebGPU viewport and WGSL operators in `src/gpu/` |
| `apps/editor-backend/` | S1 / S6 | Bun/Node backend: spawns and supervises the worker, `/rpc` frame proxy, agent gateway entry (disabled) |
| `native/` | S2–S5 | C++17 worker: document graph, transactions, undo, tile store, CPU operators (golden references), PNG codec |
| `packages/contracts/` | — | Early JSON schemas, not kept in step with the worker (not normative). `docs/protocol.md` is the normative wire description. The op names live in two places: the op table in `native/src/document/ops/` and `apps/editor-ui/src/core/ops.ts`. The page compares them with `capabilities.list` at startup (`core/protocol.ts`). |
| `public/bin/<os>-<arch>/editor-worker` | — | Built worker, copied into the package (SPEC-13 M4) |
| `e2e/` | — | End-to-end checks driven through `acdev` (`input`, `shot`, `eval`) |
| `tools/` | — | Build, profiling and measurement scripts |
| `docs/` | — | Design notes, protocol, measurements |

## Conventions

- Same rules as the Dopame repos (libacde / acdev `AGENTS.md`): **no comments in code** (TypeScript, C++, WGSL); explanations go into `docs/`. Exceptions: licence lines, tool directives (`/// <reference>`, `@ts-expect-error`, `// clang-format off`).
- TypeScript: strict (`noUncheckedIndexedAccess`), ES modules, no semicolons, single quotes, 2-space indent, lines ≤ 160. Only standard web APIs and `acde:` modules on the page; no globals.
- C++17 only (no C++20), `-Wall -Wextra -Werror`, no exceptions crossing the worker's frame loop (errors become protocol error codes), no `std::` types across any future plugin C ABI (SPEC-11). `.clang-format` at the root (LLVM base, 120 columns).
- Every WGSL operator has a C++ CPU reference with a golden test (SPEC-05 M3, ARCH §9). Per-frame feedback (brush, drag previews) never crosses a process boundary (ADR-004).
- Pixels never travel in JSON (SPEC-03 M1). Every write goes through a transaction with `expected_revision` (SPEC-02).
- Measurements state the runtime binary (`build/bin/acdev-*` name), Backend JS runtime (Bun/Node) and machine; targets and measurements are kept apart (SPEC-12 M5).
- Commits: English, Conventional Commits, lines ≤ 72, body says why and what was verified / not verified.

## Build and run

```bash
tools/build-native.sh                      # CMake + Ninja → public/bin/darwin-arm64/editor-worker, runs native tests
bun install                                # once
../build/acdev-os dev --verbose            # patched runtime (../os); ../build/acdev-main for upstream main
```
