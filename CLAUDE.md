# ws - CLAUDE.md

C++20 monorepo: each `libs/<name>` builds a `ws::<name>` static library,
`apps/*` are the executables. One commit per phase on `main`, pushed to
origin as it lands.

## Commands
The debug/release presets are Ninja + MSVC and need the MSVC environment -
`tools/dev-shell.ps1` opens a shell with it loaded.

```
cmake --preset debug                   # configure (also: release, vs-debug,
                                        # vs-release, android)
cmake --build --preset debug           # build (--target <name> for one)
ctest --preset debug                   # all tests; -R <lib> for one lib
tools/package-android.ps1 -App <name>  # APK (default playground)
```

`check_deps` runs with the suites (it is `tools/check_deps.ps1`): the one
workspace rule below, enforced as a test.

## The one workspace rule: dependencies never leak into apps
- Apps include only `ws/...` headers and link only `ws::` targets.
- Every third-party target is linked PRIVATE by the ws_* library that wraps
  it; no third-party header may appear under any `libs/*/include/`.
- When a lib needs more of a third-party library than it wraps today, it
  grows a thin ws-layer wrapper (ws::ui does this in `widgets.hpp`,
  ws::math in its own headers) - it never re-exports third-party types.
- The one exception: tl::expected, the std::expected backport backing
  `ws::core::Result` - linked PUBLIC from ws::core because Result is the
  public API, and named ONLY inside `ws/core/result.hpp`
  (`libs/core/CLAUDE.md` spells out the carve-out).

## Error handling
- Public APIs return `ws::core::Result<T>` or `Status`; no exceptions across
  lib boundaries.
- Each lib defines its own error enum and converts to `ws::core::Error` at
  its public boundary - core never knows lib-specific codes.
- Audio callbacks and render loops must not allocate to report errors: use
  empty/short messages there.
- `assert.hpp` is for programmer errors only (debug builds, aborts); Result
  is for runtime failures.

## Layout
One line each - the per-tree CLAUDE.md files carry the detail:

- `libs/core` - logging + asserts + the shared error/result types.
- `libs/math` - dense `Matrix<T>` + LU and ws-owned fixed-size vecmath.
- `libs/ai_gen` - dense, convolutional, token-embedding and parallel
  image+text networks; MSE/classification, SGD/Adam, exact stoppable/resumable
  TrainingSession checkpoints and versioned WSAIGEN model files. Pure std +
  core publicly, ws::math PRIVATE; its JSON/CSV desktop CLI is
  `ai_gen_trainer` (the app alone links ws::settings for JSON).
- `libs/input` - the input family promoted out of ui (stage 3a): the
  GLFW-free event types + the `InputFrame` snapshot (touch/mouse -> one
  pointer list). Pure CPU, core-only; ws::ui's platform TUs are the only
  writers of an InputFrame.
- `libs/world` - the generic chunk-storage vocabulary (voxel plan phase 2):
  chunk/block coordinates with floor-division helpers (so positions west of
  x=0 land in the right chunk), the sparse `ChunkDirectory`, revisions and
  dirty flags for async passes, and the explicit chunk-lifecycle transition
  table. The fixed-dimension `ChunkedGrid3D` moved out of ws::gameplay in
  T2.1 and remains for its one-release compatibility alias. Header-only,
  core-only, no gameplay knowledge - see `libs/world/CLAUDE.md`.
- `libs/gfx` - the Vulkan device layer promoted out of ui (stage 3b):
  loader/instance, surface-via-callback, device/queue selection, the VMA
  allocator, the swapchain and frame sync, and (phase C) the
  buffer/image/shader-module helpers ui's renderer draws through - no
  vma target or vk_mem_alloc.h include remains under libs/ui. Public API
  is opaque handles (dispatchable as void*, non-dispatchable as uint64_t
  - they are pointers only on 64-bit ABIs); volk/vma stay PRIVATE and ui
  (the only consumer) is the unwrap point.
- `libs/ui` - app shell (GLFW/Vulkan/ImGui/ImPlot, all private) + the
  widget/renderer/gui drawing APIs, the stage-14 canvas layer and the
  stage-15 ws::ui::shell (AppShell: dock/panels/documents, the reusable
  app skeleton - see libs/ui/src/shell/CLAUDE.md).
- `libs/audio` - WAV decode + OpenAL Soft playback behind a Result-only API.
- `libs/net` - event loop, framed TCP, UDP, LAN discovery.
- `libs/physics` - 2D + 3D physics behind one API (Box2D/Jolt, private).
- `libs/jobs` - the headless job system: a Result-shaped pool with
  priorities, cooperative cancellation and completions marshalled to the
  owner thread; ws::ui's App drains it once per frame.
- `libs/settings` - the headless settings store: a typed schema with
  constraints, layered sources with provenance, change observers, and
  JSON persistence through a minimal FileSystem seam.
- `libs/platform` - the headless platform-services lib: standard
  locations (supplied roots win over the OS truth), lexical path
  helpers, the debounced file watch, the recent-files MRU (pinned,
  pruned, persisted), the autosave crash-recovery pair (marker file,
  recover/discard), the file dialogs (open/save/folder, scripted
  fake for tests and the gallery), the clipboard (text/typed
  payload/image), the message boxes (scripted fake), the
  window-title composer and the single-instance grab over the
  settings FileSystem + json seams - stage 12's complete story: the
  headless halves here, the drag-drop event, the cursor/title window
  seams and the gallery's platform page over in ws::ui.
- `libs/app` - the headless app-framework services (nextplan stage 13):
  the command registry (id/label/category, enabled/checked predicates,
  dispatch by id), then shortcut resolution (chords, two-step
  sequences, contexts, conflict detection, user rebinding through the
  settings seams) and the undo stack - the headless halves of stage
  13; the menu/toolbar builders, the command palette and the keymap
  editor that view them live in ws::ui.
- `libs/spice` - the headless SPICE circuit simulator: netlist parser,
  elaboration, MNA over the ws::math sparse-LU facade (linked PRIVATE),
  the .op/.dc/.tran/.ac analyses and the compact-device family (R/C/L/
  sources through the diode/BJT/MOSFET M4 devices). The contract is
  `libs/spice/DESIGN.md` - sections cited as §n.m throughout the code.
- `libs/circsim` - the schematic side of the circsim app: the data model
  (parts/junctions/wires/labels, ids never reused), the `.csim` JSON
  format (unknown fields preserved, tolerant load, atomic writes through
  the settings FileSystem), graph-based net building (reference edges +
  exact-position coincidence; crossings never connect), ERC, the
  ws::spice deck export with its back-map, and the stage-2 `.csym`
  symbol library (typed param specs ERC validates, drawing primitives
  + bounds for the editor, layered over the built-ins - later
  definitions win; `-S` on the CLI, `symbols` lists/dumps the effective
  table) - ws::spice is the only simulator it ever talks to. Its CLI is
  `apps/circsim_cli`.
- `apps/*` - the executables.

## Read when
- Touching `libs/<name>/` - read `libs/<name>/CLAUDE.md` (that lib's rules,
  API surface and tests). Gui internals: `libs/ui/src/gui/CLAUDE.md`.
- Touching `apps/` - read `apps/CLAUDE.md` (what each app is, what it
  demonstrates, APK packaging).
- Adding a third-party dependency anywhere - re-read the workspace rule
  above; `tools/check_deps.ps1` lists the signatures the test catches.
- Wanting the fuller pre-restructure layout text -
  `docs/claude-md-archive.md` (a snapshot, not the living docs).
