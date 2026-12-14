# Selective voxel visual-pass integration

Date: 2026-12-13
Source: `C:\Users\Gabri\Downloads\voxel-gui-visual-pass (1).patch`
Status: selective implementation and complete Debug verification passed; native visual acceptance remains open

## Scope and integration policy

Integrated the useful visual/readability improvements without replacing the
completed T8.5 localization or T8.6 accessibility work. This is not wholesale
patch application and does not mark T8.7 complete. All changes are app-private;
no public ws API, third-party dependency, network behavior or telemetry was
added.

The full patch did not apply cleanly after T8.6. The HUD subset applied
directly; compatible menu/theme hunks were applied with rejects and the
conflicting pieces were merged manually. Test hunks were added to the current
file without duplicating includes or removing accessibility tests.

## Integrated improvements

- Placeable blocks draw isometric inventory/hotbar icons using the mesher's
  `(block, face)` atlas table: top face 0 and side face 2. The non-placeable
  iron-ore item explicitly uses the iron-ore block appearance; crafted items
  retain hand-built pixel art.
- Coal has real pixel art, stack counts share an outlined painter, hotbar slots
  show their 1–9 bindings, and plate/selection treatments improve separation.
- Held-item names appear on slot/item changes, hold for 2.6 seconds and normally
  fade over 0.8 seconds. The mining crosshair warms with actual progress while
  retaining the functional progress bar.
- The title scene adds decorative clouds, sun glow, snow caps, haze and
  deterministic ground details. Frames, headings, buttons, slots, progress bars,
  tooltips and generation status receive the selected visual treatments.
- Crafting shortages show `have/need`, recipe readiness has a decorative glow,
  and the three existing sliders show their default-value ticks. The ticks were
  adapted to the current generic ten-control scrolled settings renderer rather
  than restoring the patch's older three-slider layout.
- Existing generated English/PT-BR resources, localized item names, keyboard
  focus/scrolling, palette behavior, captions, toggle actions and persistence
  remain authoritative. No translated sentence is assembled from fragments.

## Reduced-motion integration

The patch's unconditional wall-clock animation was not imported unchanged.
`ui_theme.hpp` now owns an app-global, owner-thread-only decorative animation
policy beside the palette policy. Startup, session adoption and live settings
changes call `apply_reduced_motion`.

With Reduced motion enabled, `animation_seconds()` returns zero and `pulse()`
returns zero. Title cloud drift, sun/logo/generation pulses, button hover pulse,
selected slot/hotbar pulse and recipe-ready glow therefore hold a static pose.
The held-item tag remains visible at full alpha instead of fading, and an active
mining crosshair uses a fixed gold accent instead of a color transition.
Existing crack-stage freezing and fixed mining progress color remain intact.
Mining time, block edits and the functional progress display are unchanged.

## Focused verification

Final focused command:

```powershell
. .\tools\dev-shell.ps1; cmake --build --preset debug --target test_voxel_session; if ($?) { ctest --preset debug -R "voxel_(session|session_persistence|localization|string_resources)$" --output-on-failure }
```

Result: **4/4 tests passed**, zero failed, in **6.19 seconds**:

- `voxel_string_resources`
- `voxel_localization`
- `voxel_session`
- `voxel_session_persistence`

The focused application/test build also passed:

```powershell
. .\tools\dev-shell.ps1; cmake --build --preset debug --target test_voxel_session voxel_game
```

Four test cases cover atlas-derived icon selection and bounds, alpha-only
clamped fading, Reduced-motion clock/pulse behavior and symmetric in-box
isometric geometry. An initial test expectation for `pulse_at(0.25, 1 Hz)` was
corrected to the actual quarter-cycle value 0.5; the peak assertion is at 0.5
seconds. Production animation code was not changed for that correction. MSVC
also rejected `constexpr pulse_at` because `std::cos` is not constant-evaluated
there; the helper is correctly `inline`.

## Complete Debug gate

Complete build command, with no concurrent build:

```powershell
. .\tools\dev-shell.ps1; cmake --build --preset debug
```

Result: **passed**. A final serial check with
`. .\tools\dev-shell.ps1; cmake --build --preset debug -- -j1` reported
`ninja: no work to do` against the tested source tree.

Complete-suite command:

```powershell
. .\tools\dev-shell.ps1; ctest --preset debug --output-on-failure
```

Initial result: **2593/2594 tests passed**, one failed, in **1058.02 seconds**.
`check_deps` passed in **7.21 seconds**. All voxel suites, including the four
new visual-policy cases, passed.

The only failure was `ai_gen_trainer_smoke`, outside the changed files. Its
interrupt check expected a resume after two epochs, but the run had already
completed all five epochs (`status: completed`, `completed_epochs: 5`). The
isolated rerun command was:

```powershell
. .\tools\dev-shell.ps1; ctest --preset debug -R "^ai_gen_trainer_smoke$" --output-on-failure
```

Result: **1/1 passed**, zero failed, in **4.52 seconds**. This confirmed the
observed failure was transient timing in that smoke scenario, not a voxel
regression. The initial full-suite nonzero result is retained here rather than
being represented as a clean full-suite pass.

The same complete-suite command was then rerun against the unchanged source
tree. Final result: **2594/2594 tests passed**, zero failed, in **1240.12
seconds**. `check_deps` passed in **6.59 seconds**. No tests were skipped or
excluded from this final run.

## Documentation, exclusions and open acceptance

Updated `apps/CLAUDE.md`, voxel README, architecture, engine roadmap and the
production plan without checking off T8.7. `apps/voxel_game/textures.rar`,
`test_terrain_gen.cpp` and `tools/__pycache__/` are unrelated and remain
untouched/uncommitted. Only explicit implementation, test, documentation and
report paths will be staged.

No image inspection or native rendered acceptance was performed. Native visual
readability, animation comfort, English/PT-BR review, high-scale layout, audible
output/captions, screen-reader behavior, controller feel and user acceptance
remain open. Fixed-size panels can still exceed very small logical frames at
large scales. T8.7's streamed menu world, real job-count loading progress,
splash/transitions, contextual tooltips and transactional inventory stack
drag/drop remain unimplemented by this integration. Existing target-GPU,
walking/save soak, device-matrix and release acceptance gates also remain open.

No terrain, meshing, simulation or upload performance change is claimed, so no
new performance baseline is supplied. No network endpoint, telemetry, public
relay, store action, legal/trademark clearance or public release was used or
claimed.
