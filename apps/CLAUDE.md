# apps - CLAUDE.md

The executables. Every app includes only `ws/...` headers and links only
`ws::` targets (the workspace rule, root CLAUDE.md); the per-app
CMakeLists only wire ws libraries together.

- `apps/playground` - smoke-test app for the shell.
- `apps/wavplayer` - headless ws::audio smoke app (desktop console app):
  plays a synthesized arpeggio (or the wav passed as argv[1]) on the
  default device.
- `apps/netdemo` - headless ws::net example: one EventLoop running framed
  TCP over loopback, a UDP round trip and LAN discovery, then an explicit
  teardown with loop work still in flight.
- `apps/netchat` - terminal chat over ws::net: running copies find each
  other via LAN + loopback discovery beats (the smaller listen port
  dials, one framed TCP connection per pair); lines typed in one terminal
  print in all the others.
- `apps/chatter` - netchat's protocol behind a gui (built for Android,
  runs on desktop too): the same discovery beats and HELLO/SAY frames, so
  phones and terminals share one chat; the face is the WhatsApp look
  (teal header, warm paper feed, bubble rows with tails, timestamps and
  delivery ticks, a TODAY chip, a scrolling feed that pins to the newest
  line and a "new messages" chip when lifted) and input is a real text
  field + round send button - the ui lib's ime-rect seam opens the soft
  keyboard on Android (v1's tap-phrase palette existed because that seam
  did not).
- `apps/bench_physics` - headless ws::physics throughput bench (desktop
  console app): steps a falling-boxes scene and prints per-tick wall-clock
  cost while awake and after sleep, per dimension and thread config.
- `apps/bounce` - the three-lib composition example (windowed app, desktop
  and Android; its APK is `tools/package-android.ps1 -App bounce`):
  a ws::physics2d pit of clickable boxes/circles drawn through ws::ui with
  render interpolation, a ws-gui panel, and ws::audio thuds whose pitch and
  gain follow each impact's speed. On the phone the gravity sensor steers
  the pit (tilt to tumble; a dedicated NDK sensor thread feeds
  `set_gravity`, which wakes the sleepers for you).
- `apps/ui_gallery` - the ws::ui::gui widget set's acceptance view (windowed
  app, desktop and Android; its APK is `tools/package-android.ps1 -App
  ui_gallery`): one screen with every widget family on it - a menu bar and
  a right-click/long-press context menu on the chrome strip, a scrolling
  page of sections (theme - the stage 10 story: the dark/light switch
  with the live OS answer and an adopt button, the accent picker whose
  derived faces wear immediately, font-px and scale sliders that re-bake
  the font (a size change is a new font), the growing font stacking faces
  live with lazy glyphs landing per frame, a swatch grid of every chrome
  token, and a live contrast readout; buttons, choices, sliders, text,
  lists, a table, tabs, a live job row - the ws::jobs bridge: a counting
  worker under a progress bar with a cancel button, a failure that posts
  the error toast, all completions landing on the main thread between
  frames - the overlays, the disabled scope, custom look - the stage 11
  story: one slider value and one text buffer, each drawn three ways: the
  composed widgets, a custom paint over the stock behavior, and a widget
  the app owns outright off the raw state() seam), the skins page (the
  ui-skin plan's P7 acceptance: the SAME widget board under three looks
  side by side - stock dark, stock light, and one custom flat/square
  skin built from a token override plus a painters table replacing three
  rows, no fork of the library; the behaviors read identical under every
  look), and the platform
  page (the stage-12 story: the native file dialogs and the recovery
  ask each running on a ws::jobs worker - they block while the user
  decides - with every answer marshalled back through the frame
  drain; the recent-files MRU with pin/unpin, persisted through the
  settings seams; the clipboard round trip over text, a typed payload
  and a 2x2 image; the file-drop log fed by ws::input's
  FileDroppedEvent; the autosave crash-recovery pair whose startup
  probe asks its yes/no through the native message box, with the
  manual recover/discard pair as the fallback; the window title
  composed live through ws::platform::window_title and handed to the
  OS by ws::ui's set_title, echoed as a line so Android - whose host
  no-ops the seam - sees the composition too; the cursor-shape
  radios over ws::ui's set_cursor; and the single-instance grab +
  open-with argv parse in the desktop main), the commands page
  (the stage-13 story: one ws::app command registry driving a
  generated menu bar, a toolbar and the Ctrl+Shift+P palette - the
  hints are the live bindings, so a rebind renames every column at
  once; the chords resolve through the shortcut resolver before the
  frame begins and stand down while any overlay owns the keyboard;
  the keymap editor rebinds the live table over the persisted keymap
  file, so a rebind survives a restart and reset restores the
  declared chords; and an undo demo whose every edit - typing, an
  append, a clear - is a command pushed on the ws::app undo stack
  through a revert-then-push funnel that keeps the stack the sole
  executor, a typing run coalescing into one step, the Undo/Redo
  labels host-composed from the step names, the dirty flag and the
  save point), all five modal-dialog
  button sets, the toast store's whole story, and a status bar the page
  keeps clear of. No assets: the font is the system face resolved at the
  platform boundary (like playground's), so Windows and Android build it
  from one source unchanged.
- `apps/ai_gen_trainer` - the ws::ai_gen desktop CLI: train dense, CNN, text
  and parallel image+text models from strict JSON architectures and headerless
  typed CSV; save WSAIGEN inference models plus exact WSAICKPT resume state;
  stop after batches or gracefully on Ctrl+C/Ctrl+Break, inspect predictions,
  and resume with all optimizer/RNG/cursor state. Dense `--layers` +
  `--activations` remains compatible; `--architecture` selects multimodal JSON
  (parsed through ws::settings only in this app), `resume` takes architecture
  and optimizer settings from the checkpoint, and class predictions return IDs
  or probabilities. See its README/examples for the schema, NCHW/token/class
  column order, additional-epoch semantics and atomicity limits. No
  world-generation behavior.
- `apps/spice` - the ws::spice CLI (desktop console app): the thin
  parse -> simulate -> write shell over the public API (`run`/`check`
  subcommands, `-o -`, `--format raw`, `--keep-going`,
  `--strict-meas`, `--werror`); argv, file I/O and exit codes only.
- `apps/spice_example` - the smallest possible ws::spice embedding
  (desktop console app): a hardcoded RC-transient deck through
  read_deck -> build_deck_ast -> run_deck, the v(out) column and the
  .meas result printed to stdout - the C++ front door in 15 lines.
- `apps/circsim_cli` - the ws::circsim front door (desktop console
  app): `run file.csim` loads a schematic, exports it to a ws::spice deck and
  runs it (--analysis overrides, CSV/JSON out), `erc` lints the
  schematic (floating pins, V loops, I cutsets, bad params...),
  `netlist` prints the exported deck, and `symbols` lists the effective
  symbol table (--json dumps it whole; --svg DIR renders every symbol
  through ws::circsim's render seam - one SVG per key plus a contact
  sheet with pin markers, the stage-17 headless render and the
  before/after harness for the symbol redesign). `-S lib.csym`
  (repeatable, later wins) layers .csym symbol libraries over the
  built-ins for every subcommand. argv, file I/O and exit codes only.
- `apps/circsim_editor` - the ws::circsim stage-3/4/5 editor (windowed,
  desktop and Android; its APK is `tools/package-android.ps1 -App
  circsim_editor`): the schematic capture app built ONLY from AppShell
  over libs/circsim - six panels (the Schematic canvas through ws::ui's
  canvas layer: place/move/rotate/mirror parts with every edit an undo
  command, wire routing with the ortho constraint, net labels; the
  canvas floor and dot grid ride the canvas layer's stage-16 grid
  system - one GridSpec (Schematic::grid as the base) shared by the
  pixel-snapped draw and the snap, the x5 level ladder fading its
  minors so zooming never pops a mark, the lattice brightening ~150ms
  while a tool is engaged, snap feedback (a ring on the wire tool's
  pin/junction target, an accent dot on the landing intersection) and
  Shift as the coarse major-lattice snap for placements, part drags
  and labels - wires, pins and junctions always snap fine; the canvas
  paints ws::circsim's reported silent joins as auto-junction dots
  (stage 18: pins a wire's path picked up mid-route, wire vertices
  T-riding another wire - the same dot the authored junctions wear,
  Editor::auto_junction_dots caching one build_nets per edit against
  Schematic::version(), never per frame - the dots now carry each
  join's net id and Editor::net_cache shares that one build with the
  wire coloring); the canvas is INTERACTIVE after a run: the wire-color
  mode toggle (top-right, canvas-drawn) picks Plain / Nets / Voltage -
  Nets hashes each net's NAME onto the shared series wheel (the same
  eight the Results plot wears; ground is a fixed slate), Voltage maps
  the last run's node voltages through a sqrt-spread blue-gray-red
  ramp with a legend (and honest fallbacks: no reading, no run, a
  stale run - the plain ink, never a false zero), and the LED symbol
  glows: its i(<element>) probe column (ws::spice's terminal-current
  save) maps through a 20 mA-full sqrt brightness into three halo
  discs under the strokes in the part's `color` param, eased ~120 ms
  so a light reads as a light; the S/W switch symbols' blades animate
  the same way - `overlay_switch` walks the device's own hysteresis
  law over the control column (v(c+) - v(c-) for an S, i(<vs>) for a
  W; thresholds from the directives' .model card else the built-in
  library) from row 0 to the playhead, and the blade eases open
  <-> closed onto the mate contact (~120 ms, instant with motion
  off, resting open with no run - the static picture every static
  surface draws); a .tran or .dc run grows a transport
  strip (bottom center: play/pause, a scrub bar, the axis's own
  format_eng readout - seconds for a .tran, "V1 = 3.4V" for a swept
  .dc source) whose playhead the voltages and glows follow - a
  delivery parks it at the run's end (the settled state), one press
  sweeps the whole run across the canvas in ~4 s, looping (the
  playhead's units are the sweep table's own axis; a frequency table
  never drives the clock - its log decade grid would lie under a
  linear track, so the Results transport row binds to the same one
  table the canvas strip does);
  the panel's canvas transform composes the exact inverse of its w2s
  (viewport center, zoom with the y flip, -center), so the world
  lands on the same pixels the grid marks at every pan/zoom; the
  Palette over `symbols()` with fitted mini previews and the fuzzy
  word-start search ("res" and "rstr" both arm the resistor; a
  mid-word letter never opens a match, so "res" leaves the sources
  alone); the palette's five fixed shelves are Passive / Sources /
  Semiconductors / Switches / Power (stage 24 grew Switches for the
  S/W symbols and sent E/F/G/H/B to Sources and T/K/xfmr to Passive -
  `palette_category` maps by SPICE letter, a `.csym`'s own `category`
  field still wins - the grouping/search lives in ws::circsim/palette
  since the stage-11 lib extraction, the panel is the drawing over
  it); the Select tool's GROUP edit: a press on empty space arms
  the box-select (the drag sweeps a dashed veil, the release lands
  every part/wire/junction/label it holds - Shift extends instead of
  replacing; a plain click on empty space still clears, the degenerate
  box holds nothing), Shift+click toggles one entity into the set,
  dragging any member moves the whole set by one grid-snapped delta
  (relative geometry never distorts) as ONE undo step with the
  attached ortho wires re-routed, Ctrl+C/V/D copy/paste/duplicate on
  the panel rung (a focused text field keeps its own chords), the
  clipboard crossing documents with fresh minted ids, renumbered
  refs (R1 pasted beside R1 becomes R2), lattice-aligned offsets and
  boundary wires carried as minted junction stubs, and Delete takes
  the set as one step (junctions die with their wires, the lone
  rule); the Probe tool (P): a click on a wire, junction, pin or
  label toggles that net's v(net) curve in Results, a click on a
  part BODY toggles its i(element) current - the Results panel
  switches to the table carrying the signal, the legend's checkbox
  state and the pulse answer with it (the Results panel's own
  visibility flags, driven from the canvas); the Properties panel as a three-tab strip - the selection's
  rows, the Netlist view, the Simulation setup (the analysis list - op,
  dc, tran, ac, noise, each with its own field rows; the run temperature
  row (blank = SPICE's 27°C, exported as .options temp=); and the
  directives editor, always reachable instead of hidden behind an
  empty selection);
  the Problems list over Diags with select-and-zoom through
  libs/circsim's locate seam; the Netlist view; the Results panel - the
  stage-4 plot over ws::spice's tables: one analysis at a time through
  ws::circsim's headless axis math (nice 1/2/5 ticks, SI engineering
  labels, min/max decimation for long sweeps), per-signal visibility
  with live legend readouts, a hover crosshair with per-series markers,
  .op tables and .meas as value rows, the .four harmonics table under
  the measurements (.tran/.op views only - the directives block authors
  the card, `.four 1k 9 v(out)`; a .op run answers the DC component
  alone, a failed series reads like a failed measurement), and CSV/JSON
  export through the writers ws::spice already owns, plus the header's
  Auto re-run checkbox (the live edit loop: Circuit menu > Auto-Run,
  persisted as circuit.auto_run - when armed, every edit - an undo
  push, an undo, a redo; one listener fires for all three - re-arms a
  settled window (0.5s default, the Simulation tab's "Auto re-run >
  Settle window" row tunes it 0.1-2s as circuit.auto_run_settle, a
  real setting with a reject range so a hand-edited 0 is refused; a
  change never re-times a countdown already running); when it expires
  the app re-submits the simulate job, an edit while a run is in
  flight arms one pending re-run that the delivery re-submits, so the
  loop converges on the LAST edit never an intermediate one; a focused
  Properties field pauses the countdown (the field's own commit re-arms
  from zero), and a stale run under auto says "re-running" where the
  manual face says "Ctrl+Enter re-runs" - the working loop is visible:
  the header's accent dot BREATHES (alpha eased over a ~1.4s period,
  live.pulse_t, fed from the same clock the policy rides) with a
  "running"/"1 run pending" badge beside the Auto checkbox, and a
  Discard button (plus Circuit menu > Discard Pending Run) drops the
  queued re-run without disarming auto - the in-flight run is the
  status bar's Cancel, never a queue edit; Editor::run_in_flight is
  the app's mirror of run_job_.busy() the panels read; the policy core
  is Editor::LiveRun, a headless monotonic clock the app feeds, so the
  whole loop is unit tested in tests/test_live_run.cpp); stage 5+ the
  sound effects: four PROCEDURAL cues (sound.hpp's synth - the
  playground's arpeggio rule, no asset files) - the edit tick (every
  edit commit, one swallow of a burst via a 0.12s cooldown), the
  run-done chime (a delivery with results, 0.8s cooldown so a
  converging loop stays polite), the run-failed buzz (a delivery
  without), and the error ding (ERROR toasts only - warnings stay
  silent, a ding per advisory is a nag); the cooldown policy is
  Editor::Sound (the LiveRun shape again: injected clock, per-cue
  windows, mutable so the const toast path can fire), the device is
  the app's SoundHost (the ONE ws::audio engine, loaded at setup,
  silent warn on a machine with no audio - the same graceful silence
  the headless suites run under), Circuit menu > Sound Effects +
  Low/Medium/High volume chords persist sound.enabled / sound.volume
  (0..1, live at every play, no re-synthesis); tests/test_sound.cpp
  is the headless gate (synth bounds, click-free ends, distinct cues,
  the WAV round-trip, the cooldown cadence); stage 5 gives the plot its hands -
  the wheel zooms both axes toward the cursor (the plot's own wheel
  claim beats the enclosing scroll panel's), a left-drag rubber band
  zooms to the box with a live dx/dy readout, dragging an axis strip
  stretches that axis alone, the middle/space drag pans, a double-click
  resets, a right-click cancels and restores the press-time view - the
  manual window rides ws::circsim's clamp/zoom/pan math and can never
  leave the data, and the decimation slices to the visible x window),
  stage 8 pins the panel's per-frame work to what it depends on (the
  frame-budget caches in ResultsCache, keyed by a run_id every delivery
  bumps): per-signal constants - the finite envelopes the y fit reads,
  the 40-bucket sparkline envelopes, the spine flags - are walked once
  per (run, table), the series decimations once per (x window, pixel
  budget) so an idle frame maps cached keep lists instead of re-scanning
  every column, and the axisless tables ride
  ws::circsim::decimate_minmax_index - the same min/max envelope the
  sorted sweeps always had, where the stage-7 code pushed every sample
  every frame (48 signals x 20k rows: ~9x an idle frame, opt-in perf
  smoke behind CIRCSIM_PLOT_PERF=1 in the panel suite; the wraps rode
  it too until stage 9 gave them the family below),
  and stage 9 redraws the WRAPPED axis as the family it is: a .step
  run lands as one table whose inner axis repeats once per step
  point (the scr_trigger_vfmm shape - 24 passes x 1103 rows), and one
  polyline over it chords every reset into a lines-between-vertices
  mess (the by-index fallback's ~12 vertices a pass did not help).
  split_axis_runs splits the axis into its monotone passes (a falling
  .dc pass included, drawn reversed), the fit takes the union
  envelope, and the series loop overlays every pass on the shared
  window - one stroke per pass per signal, broken at the resets,
  each decimated to the pixel budget and cached per (x window,
  budget) like the sorted path always was; a sorted axis is simply
  the one-run family, so the two paths are one,
  the .csim document type
  (autosave/crash recovery/session ride the shell), and the
  simulate job over `run_schematic`. The shell toolbar rides the
  icon-and-tooltip spelling: the chrome actions (New/Open/Save/
  Undo/Redo/Delete/Rotate/Mirror/Wire/ERC) wear the built-in icon
  set's standard glyphs through `set_toolbar_icons`, every button
  carries a label+chord tooltip (the live binding, the menus' own
  hint text), and Simulate keeps its text button - the one act that
  deserves the word - beside the second text button, Export PNG
  (circuit.export_png: the Circuit menu's row too, the same
  render_schematic_png the CLI's png subcommand serves, written
  beside the document under the results exports' stem rule and
  toasted through the same pair). Redo's chords are the standard pair, Ctrl+Y
  declared (the hints spell it) with Ctrl+Shift+Z bound as the alias (a status row with cancel, a
  summary toast, the run's mapped problems in the Problems panel, the
  tables delivered to the Results panel). The panel's draw is gated
  headless by `tests/test_results_panel.cpp` through the Editor's
  plot_canvas seam (a CommandListCanvas asserting the plot geometry),
  the gestures among it, and the Schematic panel's camera mapping by
  `tests/test_canvas_panel.cpp` through the canvas_panel_canvas seam
  (every element's recorded geometry equals its w2s answer - the grid
  marks, the snap feedback and the picks speak the same mapping). The
  bare editor keys (R/M/W/L/P/F/Del/Esc and the Ctrl+C/V/D clipboard
  trio) bind on the shortcut resolver's
  panel rung - the Schematic panel's own scope, kept out of focused
  text fields by the resolver's text rule. Windows is the shipped
  desktop (native dialogs, single instance); a posix dev box builds and
  runs it under X with dejavu/liberation font fallbacks and the
  Unavailable* dialog refusals - the `ae60fd2` story.
- `apps/shell_example` - the ws::ui::shell acceptance app (windowed,
  desktop): a text-and-plot "scratchpad" built ONLY from AppShell - the
  host registers a .txt document type (whole-content undo commands, the
  dirty flag riding the undo save point), an Editor panel and a Plot
  panel (a JobSystem job computing a damped sine, listed in the status
  bar with its bar and a cancel button), a few commands
  (undo/redo/clear/about/replot) beside the shell's own File/Window set,
  and the settings schema (shell.theme, plot.points, plot.amplitude)
  the shell's built-in settings panel renders. Everything else - menus,
  the automatic Window menu, toolbar, docking with draggable splitters,
  palette, toasts, recents, autosave/crash recovery, session restore,
  the ordered shutdown - is the shell's.


## voxel_game RGBA terrain import

`apps/voxel_game/src/terrain_mapping.hpp` is the game-owned mapping between
`ws::rgba_terrain_core` generic voxel/material/biome IDs and the game's
`Block` and `Biome` enums, shared by direct generation and bounded import.
Do not move this mapping into the reusable terrain library. Normal Play uses
`ProductionTerrainGenerator` to sample a typed 16x16 chunk plus its derived
seven-cell halo (30x30, clipped at finite-plan edges) from a finite 4096x4096
production plan; signed game X/Z is `[-2048,2047]`. One validated sampled-column
cache feeds six pure ordered passes: sampled terrain/climate, biome surface,
caves, ores, decorations/structures, then fluid fill. Ore and decoration rules
are compiled data tables; region-seeded features write only their result
chunk's cells, so shared structures are independent of job order. Chunks and
preview metadata carry generator version 2 and content version 1; persistence
migration policy remains Phase 3. T2.7 pins exact output across 20 seeded
request orders at each of 1, 2, 4 and default workers, cold/pre-warmed and
copied samplers, cancellation/retry and World eviction/reload. T2.5 selects
128-high columns with two independently meshed 16x64x16 sections: generation/eviction stay
column-granular, while mesh jobs, GPU meshes, culling and edit propagation use
signed vertical section addresses.
The bounded PNG importer remains 256x256x64 and fills the upper section with
air. Normal Play performs no PNG work. A 256x256 centered PNG preview is
an optional export of that same plan, not the source for continuous world
streaming.

T3.1/T3.2 add the app-owned `persistence/chunk_codec.*` VXCH v1 codec and
`persistence/region_store.*` VXRG v1 sparse 32x32-chunk regions, with stable
wire contracts in `libs/world/FORMAT.md`. Explicit little-endian fields, CRC-32,
first-appearance palettes/bit-packed indices and measured-wins-only RLE preserve
blocks plus biome/feature metadata without native owner state, meshes or
lighting. Region saves use only `ws::settings::FileSystem`, validate every old
record, copy untouched VXCH bytes and atomically replace the complete file;
failed writes preserve the previous valid region. T3.3's
`persistence/saved_chunk_source.*` connects saved-first reads to normal Play's
existing bounded streamer jobs under `saves/seed-<seed>/regions`; only a genuine
miss generates unconditionally. Sources without a recovery handler reject
corrupt/incompatible saves without overwriting them; production's T3.5 handler
quarantines the original and regenerates recoverable damage instead. I/O
failures are never healed. Generator/content versions must match 2/1; there is
no implicit migration.
App-owned edit/saved revisions survive generic dirty-flag coalescing and prevent
a stale successful save from clearing a newer edit. Generated and loaded chunks
are save-clean. T3.4's `persistence/chunk_saver.*` connects normal Play to a
dedicated one-thread job pool: immutable owner-thread snapshots (eight per
batch), independent completion integration (two per update), five-second
autosave, a nonblocking pause drain and a blocking orderly-exit flush. All
FileSystem, directory and `ws::platform::Autosave` calls stay on that worker.
Recovery content precedes its marker, region/session commits precede cleanup,
and exact-revision completion keeps newer edits dirty. T3.6's versioned session
JSON stores the complete player pose, all inventory stacks/tool wear, hotbar,
game time, settings, world name/creation timestamp and seed/generator/content
identity. `ws::settings::Migrations` explicitly upgrades identity-only v1;
unknown root/nested fields survive, while malformed/newer/incompatible files
fail without overwrite. Startup adopts the session before streaming/saving,
streams the saved position's collision neighborhood and restores its exact pose
only when resident and clear; failure permanently falls back to safe spawn.
Clean chunks still permit periodic session commits and orderly exit captures a
fresh final snapshot. T3.5 recovery serializes
behind the same disk pool, validates the complete replacement, atomically
quarantines to a fresh `.corrupt[.n]` path, activates and reloads before returning
an owned durable chunk. The streamer never rereads after that handler, avoiding a
same-region replacement race. Healthy siblings survive; malformed directories
salvage no untrusted offsets. Activation failure attempts rollback, and the
separate renames still need real process-interruption acceptance. One bounded
owner-thread HUD/log notice coalesces incidents. Native edit/quit/relaunch,
interrupted-process, visual-notice and one-hour save acceptance remain open.

T3.7's `persistence/world_manifest.*` and `world_browser.*` add the atomic
`saves/worlds.json` catalog and the title-screen world manager. Positive stable
IDs own `worlds/<16-digit-id>` paths independently of display names; legacy
`seed-<seed>` directories can be imported without moving or rewriting them.
Names are trimmed, nonempty, at most 64 UTF-8 bytes and unique under ASCII case
folding; IDs, names and relative paths cannot collide. Unknown root/entry JSON
fields survive saves, corrupt/newer manifests fail without replacing visible or
durable state, and last-played order is timestamp-descending then ID-ascending.
A separate one-thread job pool serializes browser operations and native delete
confirmation, returning owned snapshots to the render thread. Play completes
`mark_played` before the save service exists, preventing concurrent manifest
writers. That save worker reloads/merges the manifest and records prospective
session/recovery/region/temp destinations before data writes, plus quarantine
paths after recovery. Delete removes only recorded files through FileSystem;
missing files are harmless, failures retain the entry, and unrecorded legacy,
sibling and unrelated files are never recursively discovered or removed.
Android's unavailable confirmation refuses deletion without changing the world.
Native world-management interaction and the one-hour save capture remain open.

T8.5 adds the app-private generated UTF-8 EN/PT-BR string table
(`res/values*/strings.xml` + `tools/generate_voxel_strings.py`), safe positional
formatting, session-persisted immediate language switching and submission-locale
world-browser results. `localized_font.*` composes the existing r2d face with a
platform UI face and prepares every resource through lazy glyph baking; accented
headings bypass the decorative ASCII pixel font, and long labels/footers use
UTF-8-aware fitting. The Slate & Moss visual-pass patch is integrated with those
behaviors. F3 remains diagnostics-only; recipes use F1/F2/F4–F12, then clicks.
Native rendered visual/language-switch acceptance remains open.

T8.6 adds app-private 75–200% logical-UI scaling with inverse pointer mapping,
a colorblind-safe UI/target/crack palette, a bounded three-row/four-second
localized positional-caption queue fed independently of the audio device,
reduced decorative crack motion, and press-edge toggle mining/sprint. Ten
persisted settings rows have bounded scrolling plus Tab/Up/Down, Left/Right and
Enter/Space operation. New session fields are optional for old saves but strict
when present; unknown fields still survive. Contrast, geometry, caption, latch,
keyboard and persistence behavior is headlessly tested. Gamepad/rebinding stays
T8.2; native screen-reader, high-scale fixed-panel layout, audible/caption and
user acceptance remain open.

A selective visual-patch follow-up adds atlas-derived isometric block icons,
outlined counts/hotbar labels, held-item and crafting readouts, default slider
ticks and decorative title/menu/HUD polish. Its app-private animation clock and
pulse policy honor Reduced motion at startup, session adoption and live setting
changes; localization, the ten-row settings renderer and accessibility behavior
remain authoritative. Native visual/animation-comfort review and T8.7's streamed
menu world, real loading progress, transitions and stack drag/drop remain open.

T4.1's rendering baseline is `benchmark-results/voxel-t41/`, produced by
`apps/voxel_game/benchmarks/capture_scale.ps1` and `summarize_scale.py` without
renderer changes or image inspection. Three standard 23-second runs per
distance cover 128/256/512; only the 512 scene remains streaming throughout
that protocol. Three extended 83-second runs settle it after measured second
59: 7,988 draws, 682,388 triangles, 13.583/18.721/6.587 ms update/wall/GPU p95
and 870.117 MiB peak private process memory on the Radeon R7 200/i3-9100F
reference host. GPU timestamps cover the completed renderer command buffer,
not individual render passes. The declared 1080p/60 FPS, 2020-or-newer 6 GB
GTX 1660 / RX 5600-class target and its frame/hitch gates remain open.

T4.2 adds r3d's packed terrain family: exactly 12-byte `VoxelVertex` (three
chunk-local `u16` positions, two byte UV repeats, tile/face/AO/light), 32-bit
indices, typed `VoxelMesh` handles and create/destroy/draw APIs. Registry entries
and commands carry explicit generic/voxel identity; generic 32-byte `Vertex3D`
and its crack/target-overlay callers are unchanged. Packed main/no-depth-write/
shadow pipelines share generic materials, lighting and replay ordering. The
owner-thread packing conversion and draw translation share `section_render_min`
(the minimum render-space corner): every local axis is `value-minimum`, and the
shaders reconstruct `minimum+local` without another reflection. This preserves
the mesher's `(x,-y,-z)` positions and winding. Vulkan sees RGBA16 position+UV
and RGBA8 surface integer attributes within the same 12-byte stride. The packed shadow
pipeline is deferred until a packed caster is submitted, keeping its old-AMD
compiler fault out of shadows-off startup; shadow-enabled acceptance on that
reference driver remains unproven. Terrain buffers stay
host-visible, one allocation per section/tile mesh; render-class batching and
device-local suballocation remain T4.3/T4.4. Twelve accepted Release captures
from one corrected build reduced settled-512 identical-topology upload bytes by
52.63% and peak private process memory from 870.117 to 719.391 MiB. Settled
update/wall/GPU p95 is 14.007/19.138/6.954 ms versus T4.1's
13.583/18.721/6.587 ms; the 5.57% GPU p95 regression is outside its tight
same-build noise band and remains a documented reference-host cost. The
standard 512 capture is still a streaming transient. Complete measurements,
CPU conversion costs, startup/conversion fixes and anomalies are in
`benchmark-results/voxel-t42/` and its task report; declared-target acceptance
remains open.

T4.3 replaces per-tile terrain ownership with one mesh per nonempty
opaque/cutout/liquid class per section (at most three). The mesher keys greedy
masks by class and tile and stamps every vertex with its exact tile. One
embedded 16-column sheet combines the 64-pixel tiles with four-pixel replicated
gutters; HUD icons retain the individual tile images. `voxel_atlas` material
metadata selects the cell, while continuous-UV LOD calculation and a
gutter-derived LOD ceiling prevent seam derivatives and cross-tile mip bleed.
Opaque writes depth, cutout then liquid depth-test without depth writes, and
alpha classes use far-to-near order plus section/mesh/source tie-breakers. Both
chunked and bindless GPU readback cover mixed tiles, repeated UVs, actual world
geometry and the three-draw section budget. Twelve accepted Release captures
reduce settled-512 draws 65.70% and update/wall p95 12.03%/24.36%, with GPU p95
+0.26%. They also retain substantial settled 128/256 update/wall/GPU regressions
and a transient-512 GPU regression: the small-scene GPU cost is consistent with
added atlas fragment work, but whole-command-buffer timestamps prove no stage
attribution, and the 256 update-tail cause remains unresolved. Complete numbers
and anomalies are in `benchmark-results/voxel-t43/`; those measurements predate
T4.4's storage and upload-policy change.

T4.4 adds Vulkan-free `ws::gfx::BufferArena`: stable IDs suballocate generic and
packed meshes from large device-local blocks, with separate vertex/index byte
offsets, reusable fenced staging and same-queue copies. r3d retires
suballocations after frames in flight; compaction relocates into fresh blocks,
updates main/shadow bindings and retires old whole buffers separately. The app
replaces its two-result upload rule with 1 MiB/update, 4 MiB bounded carry and
eight results/update (one oversized first result makes progress); stale results
cost an integration slot but zero upload bytes. Terminal results remain cached
in address-keyed mesher entries until admitted, and every replacement class
must succeed before old geometry is destroyed. Deterministic failure injection
proves a failed second class preserves the old section and a later retry
commits. CPU suites cover carry/saturation/caching/idle behavior; real-GPU
suites cover growth, staged offsets, compaction and retirement in both tiers.
Twelve accepted Release captures retain 2,740 settled-512 draws and GPU p95
+0.26%, but update/wall p95 regresses 42.20%/34.68%; 128 update/wall and
transient-512 update/wall also regress. The causes are unresolved, not inferred
from whole-buffer timestamps. Full data is in `benchmark-results/voxel-t44/`;
declared-target and external acceptance remain open.

T4.5 bakes four-corner AO from each visible face's exterior side/diagonal
probes (`BlockDef::occludes`) and preserves CPU AO/reserved-light bytes through
the unchanged packed vertex layout. The one-cell snapshot halo is sufficient.
Complete AO/light signatures join class/tile greedy keys: nonuniform source
faces stay 1x1, equal uniform signatures merge and flat AO3/light0 planes keep
exact old geometry. Edits dirty the deterministic deduplicated resident
sections in their 27-cell neighborhood, covering diagonal and vertical seams;
unloaded neighbors mesh on load. Packed shaders alone interpolate AO in the
existing location-0 normal varying's `w` component and scale albedo light by
`0.45 + 0.55 * AO/3`, leaving AO3 unchanged, highlights separate and light inert
until Phase 5. Generic meshes retain their old interface and behavior.
Standalone packed references can share the generic gutter-derived LOD ceiling.
Headless tests cover known occlusion, corner halos, exact flat/golden merging
and edit dependencies; numeric real-GPU readback covers AO0-AO3 and reserved
light in both tiers, while the AO-aware packed atlas/standalone world comparison
remains within one channel LSB. Final Release captures retain 2,740 settled-512
draws but AO-aware geometry raises triangles from 682,486 to 1,404,392 and GPU
p95 from 6.990 to 9.528 ms (+36.31%); startup common-region packed bytes rise
112.07% and meshing time 24.16%. All >5% p95 regressions, transient/memory
limits and the resolved separate-varying device-loss investigation are in
`benchmark-results/voxel-t45/`. Khronos validation, native visual review and
declared-target acceptance remain open.

T4.6 retains section-frustum culling and adds snapshot-derived non-occluding
component/face connectivity on mesh workers. The owner flood preserves
independent entry-face visits, uses one-section worker scratch plus retained
frame queue/epochs, and conservatively reopens all frustum-visible geometry
for pending neighbors, blocked cameras or disabled mode; exposed surfaces skip
the flood. Geometry, map-owned metadata and stable mesh links commit together
after successful upload, with link retirement before unload erases nodes.
Headless and both-tier Vulkan tests cover visible/leaky/enclosed/tunnel cases,
exact sealed pixels and pending fallback. Final standard/settled A/B captures
show sealed 128/256 p95 wins and settled 512 wall/GPU wins, but transient
sealed update p95 and terrain CPU tails regress; every p95/p99 delta and two
rejected extended `VkResult -4` attempts are documented. One-draw sealed-auto
still spends 0.874 ms tail draw submission against 10.856 ms update, so no
indirect draws were added. See `benchmark-results/voxel-t46/`; declared-target,
native, moving/edit, per-pass, long-soak and device-matrix acceptance remain
open.

A normal desktop launch opens the title screen with no terrain world
generated or loaded. **Play World** pre-warms shared sampler hydrology in the
background, selects a deterministic safe spawn from final generated content
without requiring a resident World, installs direct chunk streaming and waits
for the plan-clipped 3x3 spawn collision neighborhood; it does not require or
import a preview. Movement treats unloaded, below-world and out-of-plan cells
as solid, while interaction rays leave unloaded cells non-targetable. The
`walk_bench.hpp` driver and `benchmarks/capture_walk.ps1` capture wall-time
frame/queue/position/memory evidence (120 seconds by default); the separate
ten-minute continuous-moving and target-GPU acceptance gates remain open.
The menu can separately generate or load the optional PNG + metadata preview. The
`WS_VOXEL_TERRAIN_PNG` and `WS_VOXEL_TERRAIN_META` environment variables
remain explicit bounded-import/developer inputs; PNG + metadata are
authoritative for that import, while `WS_VOXEL_TERRAIN_VOXELS` is optional
validation only.

The adapter preflights the full source before replacing world data. It
preserves X/Z coordinates, per-column biome and feature flags, and accepts
only fully occupied solid/water voxels and empty air because the current
game block model has no partial-density representation. Unknown material,
biome, kind or density values are rejected explicitly.
