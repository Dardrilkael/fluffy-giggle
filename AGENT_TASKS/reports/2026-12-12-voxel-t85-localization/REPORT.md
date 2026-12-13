# T8.5 — localization and visual-pass integration

Date: 2026-12-12
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 8, T8.5
Status: implementation and complete Debug verification passed; native visual acceptance remains a separate gate

## Scope and ownership

Implemented app-private English and PT-BR localization for the voxel game's
HUD, title/pause/settings/inventory/crafting screens, item names, world browser,
world loader and session statuses. The selected language is persisted in the
versioned per-world session and can be changed immediately from Settings.

- `res/values/strings.xml` and `res/values-pt-rBR/strings.xml` contain **155
  UTF-8 strings per locale**. English is both the default and fallback.
- `tools/generate_voxel_strings.py` generates the C++ IDs/locale tables at build
  time. No XML parser or runtime resource dependency enters the app.
- `localization.hpp` provides locale selection, owned formatting for occasional
  statuses/dialogs, and nonallocating fixed-buffer formatting for paint paths.
- `item_localization.hpp` resolves presentation names without changing numeric
  gameplay item identity.
- `localized_font.{hpp,cpp}` extracts font-face composition from `renderer.cpp`
  and prepares all resource glyphs through the existing r2d lazy-bake API.
- `world_browser.cpp` captures locale at job submission for success, failure and
  native confirmation text. An owner-thread language switch cannot change an
  in-flight operation's result language.

All additions remain app-owned and use only `ws/...` public headers/targets.
The font implementation uses `ws::ui::r2d`; no OS font parser, FreeType/stb
header, Vulkan type or third-party public dependency was added.

## Resource and formatting contract

The generator rejects duplicate/invalid names, unsupported locales, unknown
translation keys and placeholder drift. Missing translations are emitted from
the English source. Reordered translations use positional printf placeholders;
argument types and formatting must match, and mixed positional styles,
duplicate/gapped positions, unsupported conversions and `*` width are rejected.
Python tests cover fallback, valid reordering and malformed/unsafe formats.

Translated sentences receive numeric values, names or one language-neutral
ingredient list. The UI does not compose grammar by concatenating translated
fragments. `text::format_to` supports both `std::array<char,N>` and `char[N]`
paint buffers. Every bounded result is NUL-terminated; if `snprintf` cuts a
multibyte character, only the incomplete final codepoint is removed. Tests pin a
buffer boundary inside `Ç` for both overload families.

The language control is hit-tested before sliders, cannot overlap the existing
slider rows at the supported test aspects, and remains inside its panel. The
crafting keycap display and actual input use one inverse mapping: F1/F2/F4–F12
select the first 11 recipes, F3 is diagnostics-only, and later recipes are
click-only.

## Glyph coverage and layout

`load_hud_font()` retains the existing 16 px dark-chrome r2d base face and adds
the first available platform face: Roboto on Android, Segoe UI/Arial on Windows,
and DejaVu Sans/Liberation Sans on other desktop platforms. Preparation requests
all strings in both locales through `font_request_text`, then drains
`font_bake_pending`. Runtime language switching repeats this idempotent path.

The integrated visual patch's decorative 5×7 pixel font supports ASCII only.
`draw_panel_header` now uses it only when the complete heading is representable;
`CONFIGURAÇÕES`, for example, uses the real face stack rather than losing its
accented characters. Supported ASCII headings retain their pixel treatment and
scale to the available width. Dynamic labels, buttons, settings/crafting footers
and other bounded fields use codepoint-aware ellipsizing rather than byte cuts.

The real-face test creates a valid headless base font, loads the production OS
face, bakes both resource tables and checks every shipped codepoint through
`Font::find_glyph`. It also proves a second request is already satisfied and
measures fitted footers against their width. This validates face/glyph coverage
and metrics, not native rasterization or rendered pixels.

## Requested visual patch integration

Applied `C:\Users\Gabri\Downloads\voxel-gui-visual-pass.patch` while T8.5 was
uncommitted. Direct/three-way `git apply` checks could not reconcile that state,
so the patch base, patched files and current files were merged in a scratch tree
and conflicts were resolved explicitly. No stash or unrelated-file rewrite was
used.

The resulting change retains the Slate & Moss palette, panel/button/slot
treatments, text shadows, pixel-art logo/item/tool icons, block bevels, hotbar,
crosshair/mining progress, held-item tag and diagnostics/recovery presentation.
Localized resources, language persistence/switching, safe formatting, glyph
preparation and F3 diagnostics behavior were restored where conflict resolution
favored the visual patch. C-array `format_to` overloads preserve the patch's
nonallocating paint-buffer style.

The final literal audit leaves only language-neutral numeric fields, keycaps,
the `VOXEL` product mark and `ws voxel` window title outside translation.
Underlying filesystem/parser details remain technical English suffixes, but the
world-browser failure sentence is localized in the submission locale. Other
loader/session failures likewise wrap their technical detail in translated
sentences. No image inspection or native visual acceptance was performed.

## Focused verification

Initial reconciled implementation and visual/localization regressions:

```powershell
. .\tools\dev-shell.ps1; cmake --build --preset debug --target voxel_game test_voxel_localization test_voxel_session test_voxel_session_persistence test_voxel_world_browser; if ($?) { ctest --preset debug --output-on-failure -R "voxel_(string_resources|localization|session|session_persistence|world_browser)$" }
```

Result: **5/5 tests passed**, zero failed, in **8.48 seconds**. The full
`voxel_game` executable compiled and linked.

After localizing browser failure presentation and extending its deterministic
locale test:

```powershell
. .\tools\dev-shell.ps1; cmake --build --preset debug --target test_voxel_world_browser test_voxel_localization; if ($?) { ctest --preset debug --output-on-failure -R "voxel_(string_resources|localization|world_browser)$" }
```

Result: **3/3 tests passed**, zero failed, in **3.21 seconds**. Resource
generation reported **155 strings for 2 locales**.

Final focused pass after bounding localized button captions:

```powershell
. .\tools\dev-shell.ps1; cmake --build --preset debug --target voxel_game test_voxel_localization test_voxel_session test_voxel_session_persistence test_voxel_world_browser -- -j1; if ($?) { ctest --preset debug --output-on-failure -R "voxel_(string_resources|localization|session|session_persistence|world_browser)$" }
```

Result: **5/5 tests passed**, zero failed, in **9.37 seconds**.

Coverage includes UTF-8 validity and fallback for every generated string,
placeholder parity/reordering, bounded formatting, accented-heading fallback,
real-face glyph availability and repeat preparation, footer fitting, settings
geometry/hit-testing, language round trips/migration, item names, recipe
keycaps, and deterministic browser success/failure locale stability. The
browser test blocks a real worker read with semaphores, changes the owner
locale, then releases the worker; it does not infer stability from timing.

## Complete Debug gate

Build command, run serially with no concurrent build:

```powershell
. .\tools\dev-shell.ps1; cmake --build --preset debug -- -j1
```

The first attempt compiled the changed targets but its final `voxel_game` link
hit transient `LNK1168: cannot open bin\voxel_game.exe for writing`. No
`voxel_game` process was present. Re-running the same serialized build completed
successfully, including `voxel_game`, `test_voxel_session`, `test_voxel_logic`
and `test_voxel_frame_gpu` links.

Full-suite command:

```powershell
ctest --preset debug --output-on-failure
```

First run: **2577/2578 tests passed** in **1177.14 seconds**; `check_deps`
passed in **5.05 seconds**, as did every voxel test. The sole failure was the
unrelated `ai_gen_trainer_smoke` interrupt/resume timing check: it expected
`completed_epochs: 2`, but the resumed trainer had already completed epoch 3.
The isolated rerun passed (**1/1**, zero failed, **3.70 seconds**) with
`ctest --preset debug --output-on-failure -R "^ai_gen_trainer_smoke$"`,
consistent with the interrupt arriving on the other side of an epoch boundary.
No trainer source was changed. The second complete-suite run against the
unchanged final source tree passed: **2578/2578 tests**, zero failed, in
**1189.52 seconds**. Its `check_deps` test passed in **6.85 seconds**.

## Documentation and exclusions

Updated `apps/CLAUDE.md`, voxel README, architecture, engine roadmap and the
production plan. `apps/voxel_game/textures.rar`, `test_terrain_gen.cpp` and
`tools/__pycache__/` are unrelated and remain untouched/uncommitted. Only
explicit implementation, test, documentation and report paths will be staged.
No performance-affecting terrain, meshing, simulation or upload change is
claimed; the visual work has no new benchmark evidence.

## Open acceptance and follow-ups

- No native English/PT-BR rendered-frame review, immediate language-switch
  session, accented glyph rasterization review or Slate & Moss visual acceptance
  was performed. Headless metrics, layout and glyph tests are not substitutes.
- No Android localized-font/device-matrix run was performed. Platform face paths
  are implemented, but only the available Windows face was exercised headlessly.
- Underlying filesystem/parser diagnostics intentionally remain technical detail;
  full translation of low-level library errors is not claimed.
- Rebinding, gamepad navigation, pointer capture, UI scaling, accessibility and
  the rest of Phase 8 remain separate tasks, not silently completed by T8.5.
- Existing target-GPU, continuously moving ten-minute walk, one-hour save,
  interrupted-process, native input/audio/accessibility and long-soak acceptance
  gates remain open.

No network endpoint, telemetry, public relay, store action, legal/trademark
clearance or public release was used or claimed.
