# T8.6 — accessibility

Date: 2026-12-13
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 8, T8.6
Status: implementation and complete Debug verification passed; native accessibility acceptance remains a separate gate

## Scope and ownership

Implemented app-private accessibility behavior without adding a public ws API or
a third-party dependency:

- `accessibility.hpp` supplies the shared logical-UI camera and inverse pointer
  transform, clamped to 75–200%, plus reduced-motion crack presentation.
- `settings_menu.hpp` owns ten constrained controls, bounded visible-row
  scrolling, keyboard focus and one shared mutation path.
- `ui_theme.hpp` supplies standard/colorblind-safe palettes and WCAG-style
  relative-luminance/contrast calculations.
- `captions.hpp` mirrors positional session sounds through a fixed-capacity
  queue independent of the audio device.
- `input_mapper.hpp` adds press-edge toggle mining/sprint and modal keyboard
  intents, with scripted-input and modal-ownership isolation.
- `persistence/session_snapshot.cpp` stores every new setting while retaining
  old-save defaults and unknown nested fields.

The English and PT-BR resource tables now each contain **173 UTF-8 strings**.
The 18 additions per locale cover the new controls, their values, keyboard help
and eight complete positional break/place caption formats. Generation and the
shipped-table resource test passed with `Generated 173 strings for 2 locale(s):
en, pt_BR`.

## Behavior

Entry, settings, pause, inventory/crafting and the playing HUD use the same UI
scale for drawing and hit-testing; the 3D world stays in physical framebuffer
coordinates. Settings scroll buttons expose every row without requiring a
wheel. Tab/Down and Up move focus, Left/Right adjusts, and Enter/Space activates
non-slider controls. Language/font, palette and sensitivity side effects run
only after their values change.

The safe palette uses blue, yellow and light-coral accents for UI, target and
crack feedback. Outlines, shapes, labels, numeric durability and mining progress
remain, so information is not carried only by hue. Contrast tests cover the safe
roles against dark panels; this is not a claim of universal WCAG conformance.

Captions retain at most three rows for four seconds. Break/place events store
semantic direction and distance relative to the listener, coalesce nearby
repeats and drop only the oldest row at capacity. Localized formatting happens
when drawn. The queue is fed before/independently of audio playback, so a silent
or unavailable device does not remove the visual cue.

Reduced motion freezes decorative crack-stage advancement at zero and uses a
fixed mining accent while retaining the actual mining clock and progress bar.
Toggle mining and sprint use press edges and persistent latches; modal input or
disabling an option clears its latch. Scripted benchmark movement cannot mine
or place through raw mouse state.

All new JSON settings are optional when absent, but wrong types, nonfinite or
out-of-range scale values and unsupported palettes are rejected. Both migrated
and normal documents use the shared settings encoder. Existing unknown-field
preservation remains covered.

## Focused verification

Final focused command:

```powershell
. .\tools\dev-shell.ps1; cmake --build --preset debug --target test_voxel_session; if ($?) { ctest --preset debug -R "voxel_(session|session_persistence|localization|string_resources)$" --output-on-failure }
```

Result: **4/4 tests passed**, zero failed, in **6.64 seconds**:

- `voxel_string_resources`
- `voxel_localization`
- `voxel_session`
- `voxel_session_persistence`

The application and other focused targets had also compiled successfully before
this final test-only correction. An earlier run had one failed assertion in the
new scroll test: it expected an old row's screen position to be empty, but with
scroll 6 that position correctly resolves to visible control 9 (`toggle_sprint`).
The expectation was corrected; the production hit resolver was not changed.
The final `voxel_session` case passed with this correction.

Coverage includes UI camera/pointer transforms, scale clamping and nonfinite
values, reduced-motion mining semantics, compact header/footer clearance, all
keyboard-adjusted settings, focus wrapping and scroll clicks, toggle press
edges/reset/disable behavior, benchmark input isolation, menu intents, caption
direction/coalescing/expiry/unknown sounds/capacity, safe-palette contrast and
application/restoration, complete round trips, old-save defaults, strict field
validation, invalid live-value refusal and unknown-field retention.

## Complete Debug gate

Build commands, with no other build running:

```powershell
. .\tools\dev-shell.ps1; cmake --build --preset debug
. .\tools\dev-shell.ps1; cmake --build --preset debug -- -j1
```

Result: **passed**, including the voxel application and its changed test targets.
The final serial invocation confirmed `ninja: no work to do` against the tested
source tree.

Complete-suite command:

```powershell
. .\tools\dev-shell.ps1; ctest --preset debug --output-on-failure
```

Result: **2590/2590 tests passed**, zero failed, in **1134.07 seconds**.
`check_deps` passed in **18.68 seconds**. The total includes the 12 new
accessibility/persistence test cases. No tests were skipped or excluded from
this run.

## Documentation and exclusions

Updated `apps/CLAUDE.md`, voxel README, architecture, engine roadmap and the
production plan. `apps/voxel_game/textures.rar`, `test_terrain_gen.cpp` and
`tools/__pycache__/` are unrelated and remain untouched/uncommitted. Only
explicit implementation, test, documentation and report paths will be staged.
No terrain, meshing, simulation or upload performance change is claimed, so no
new performance baseline is supplied.

## Open acceptance and follow-ups

- No native high-scale rendered layout/readability review, caption/audible-output
  review, screen-reader session or accessibility user acceptance was performed.
  Headless geometry, contrast and scripted-input tests are not substitutes.
- Fixed-size entry/inventory/crafting panels can exceed very small logical
  frames at large scales. The compact settings panel handles its own rows, but
  complete high-scale usability of every screen is not claimed.
- Captions cover the current break/place sound vocabulary. Future ambience,
  music and mob cues need their own semantic events and localized captions.
- Reduced motion currently covers decorative crack-stage animation. Later water,
  weather and particle animation must consume an equivalent policy when added.
- Gamepad input, rebinding and complete gamepad-only GUI navigation remain T8.2;
  this task adds keyboard settings operation, not a gamepad implementation.
  Native screen-reader integration is not implemented.
- Pointer capture, the complete window/audio settings set and Android controls
  remain T8.1/T8.3/T8.4 respectively.
- Existing target-GPU, continuously moving ten-minute walk, one-hour save,
  interrupted-process, native input/audio/accessibility and long-soak acceptance
  gates remain open.

No network endpoint, telemetry, public relay, store action, legal/trademark
clearance or public release was used or claimed.
