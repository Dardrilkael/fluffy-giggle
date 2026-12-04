# Baseline: `ctest --preset debug -R ui` before the gui task list (T0)

Recorded 2026-12-04, DEBUG preset, MSVC x64, from `build/debug`
(ninja). This is the reference every later task in the T0-T15 list
compares against; a task's commit body states the delta against it.

## Numbers

- Configured with the existing `build/debug` (incremental build; 556
  edges because the whole workspace relinked - the last 10 are the app
  executables, irrelevant here). Build exit code 0, no warnings treated
  as errors on the ui targets.
- `ctest --test-dir build/debug -R "^ui" --output-on-failure`:
  - **609 tests, 607 passed, 2 failed, 0 skipped.**
  - **Total 166.02 s wall clock** (the machine was also linking the app
    executables in parallel for most of it, so this is an upper bound).
  - The two failures are ONE doctest case, seen twice: the suite-level
    entry `ui_num_input` and the per-case discovery entry
    `ui_num_input.property_grid: ...`.

## The known failure (pre-existing, committed code)

`libs/ui/tests/test_ui_num_input.cpp` ~L1523, the property-grid
steady-frame allocation gate:

    property_grid: a steady frame allocates NOTHING - the schema walk,
    the enum choice lists and the idle text re-sync ride the cache

Deterministic when run in isolation, three CHECK groups failing:

- `frame1_count == frame2_count` (15 vs 16) and
  `frame2_count == frame3_count` (16 vs 14) - the per-frame allocation
  COUNT grows then shrinks.
- `frame1_bytes == frame2_bytes` (2480 vs 5120) and
  `frame2_bytes == frame3_bytes` (5120 vs 224) - the per-frame
  allocation BYTES do the same.
- `frame1_bytes <= 256` (2480) - the small-steady-frame cap.
- The rebind half: `rebind1_count == rebind2_count` (4 vs 3),
  `rebind1_bytes == rebind2_bytes` (2304 vs 48), `rebind1_bytes <= 64`
  (2304).

The counts do NOT settle to a constant: frame 1 allocates 2480 B,
frame 2 allocates 5120 B, frame 3 allocates 224 B. That is a genuine
per-frame allocation in the property-grid path the num-input gate was
built to catch (the enum choice lists, the walk cache, or the idle text
re-sync), not a test artifact - the first frame is NOT the expensive
one, so it is not a warm-up gap. `git status` over `libs/ui` is clean
and `git diff HEAD` over the test and `property_grid.cpp` is empty, so
the failure is in committed code and predates this task list.

Under the full `-R ^ui` run the same case reports slightly different
values (16/14, 12966 B) than it does in isolation (15/16/14, 2480/5120/
224 B) - doctest's own machinery, the earlier cases in the same binary
and the parallel ctest run all perturb the heap. The direction of every
CHECK is the same, and the isolated run is the reproducible one.

Not caused by, and not blocking, the T1 allocation-gate work: T1 gates
the plain widget set (button, checkbox, radio, toggle_switch,
slider_float, drag_float, selectable, collapsing_header, tab_bar,
button_row_flow, text/text_wrapped/heading, combo, text_input,
text_editor, scroll panel, popup, tooltip, modal, table, menus) in its
OWN binary, and this failure lives in the property-grid path
`test_ui_num_input` covers. T4 measures `persistent_state`, which is a
separate mechanism.

## Golden reference for the later visual tasks

The r2d stub (`tests/ui_gui_stub.hpp`, `extern StubDraws stub`) records
`quad_log`, `rounded_log`, `text_log`, `texts`, `quads`, `rounded`,
`outlines`, `shadows`, `lines`, `last_*` for every draw, in draw order.
T3's and T5's byte-identical requirements are asserted against it:
`stub.reset()`, run the frame, compare. Nothing was recorded in this
task - T3 commits its own snapshots as test data; the point here is the
seam is free and in draw order, with no renderer and no window.

## What was NOT verified

- No Android build or device run (the preset list includes `android`,
  which this baseline does not touch).
- No GPU tests (`test_ui_mesh_gpu` needs `-DWS_UI_GPU_TESTS=ON` and a
  Vulkan device; it is not in the `-R ^ui` set above).
- The 20 non-ui suites were not run here.
- Nothing in the T0-T15 list has been implemented yet; the ui source
  tree is byte-identical to `HEAD`.