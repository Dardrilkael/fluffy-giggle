## ws::ui::gui widgets (src/gui/)
- widgets_detail.hpp: shared helpers + per-widget state structs (private)
- widgets_buttons.cpp: button, checkbox, radio, toggle_switch
- widgets_basic.cpp: collapsing_header, selectable, text, separator, progress,
  spinner, progress_indeterminate, status_bar (+ fit_text)
- widgets_atoms.cpp: the atom row's out-of-line halves (T6) - AtomRow::push
  (the 8-atom clamp, warn-once) and paint_atoms_at, the one walk every
  `*_draw_atoms` entry point ends at. Neither is a widget; the public
  include/ws/ui/gui/atoms.hpp holds the row's value type and its measure,
  which stay pure
- widgets_sliders.cpp: slider_float/int, drag_float
- widgets_tree.cpp: tree_node, the flat visible-row hierarchy primitive
  (caller-owned preorder rows, selection and branch expansion)
- widgets_num_input.cpp: input_float/input_int - the typed numeric
  rows over text_input's machinery (the pure parse/format pair, the
  commit edges, the property grid's own mapping)
- widgets_panels.cpp: tab_bar, panel
- widgets_scroll.cpp: scroll panel (+ drag/thumb state)
- widgets_overlays.cpp: popup, tooltip, modal
- widgets_dialogs.cpp: modal_dialog (the stock button sets over begin_modal)
- widgets_menus.cpp: menu_bar, context_menu (+ the shared item renderer/chain)
- widgets_toasts.cpp: the Toasts store + draw_toasts (the toast stratum)
- widgets_jobs.cpp: the ws::jobs bridge's out-of-line half - the JobProgress
  mirror's store and the job_view state-to-view mapping (the row and toast
  templates stay in job_progress.hpp with their JobHandle<T> parameter)
- widgets_combo.cpp / widgets_text_input.cpp / widgets_table.cpp
- widgets_text_editor.cpp: the multi-line editor - text_input's rules
  over lines (the vertical walk with its goal column, the 2D pointer
  placement, the wheel scroll, the caret-follow; the keyboard itself
  is the shared text_field_keys in widgets_detail.hpp)
- text_edit_core.cpp: the reusable editing ENGINE's out-of-line half -
  the undo/redo history behind text_edit_core.hpp (the public header
  also holds EditBuffer/TextInputState, the word walk and the line
  walk; pure value types, not widgets, so the widget-file rule does
  not apply)
- command_views.cpp / command_palette.cpp / command_keymap.cpp: the
  ws::app bridge (stage 13 phase 4) - the shared hint + menu builder +
  toolbar; the palette's fuzzy scorer/ranker + the modal over them; and
  the keymap editor with its Record capture. One widget family, one
  file; the bridge's shared header is include/ws/ui/gui/command_views.hpp
- theme_color.cpp / theme_data.cpp: the stage-10 theme data half - the
  OKLCH/WCAG color math + accent derivation, and the ThemeData document
  around ChromeTheme. Pure value types, not widgets; the widget-file rule
  below does not apply.
- theme_json.cpp: the stage-10 persistence half - read_theme/write_theme
  (the settings json/migrations seam) and ThemeFile (load, atomic save,
  the byte-compare hot-reload poller with its injected clock). Same
  value-type purity, no widgets.
Rule: one widget family per file; never add a widget to a file already over ~400 lines.

## The behavior/draw split - complete map (the ui-skin plan's P0 audit)

Every stateful family is two public halves: `<widget>_behavior` (the
interaction and citizenship ladder, answering a paint-ready result that
folds WidgetPaint; draws nothing) and `<widget>_draw` (the stock look;
no GuiContext, recomputing its own label fits). The composed widget is
their thin fold; a custom look drives the behavior and paints its own
pixels over the answer. The pairs:

- button, checkbox, radio, toggle_switch (widgets_buttons.cpp)
- collapsing_header, selectable (widgets_basic.cpp)
- tree_node (widgets_tree.cpp)
- slider (shared by slider_float/slider_int), drag_float
  (widgets_sliders.cpp)
- spinner, progress_indeterminate (widgets_basic.cpp)
- tab (widgets_panels.cpp - the strip loops the per-tab pair)
- combo (the ROW pair; the dropdown stays the composed widget's own
  half - a custom combo lays its list through place_popup/begin_popup)
- text_input (+ EditBuffer/TextInputState/is_insertable public in
  text_edit_core.hpp - the reusable engine header both fields and any
  custom field share; the behavior's filter parameter is the seam a
  constrained field narrows its charset through, vertical_keys the
  seam a field with its own Up/Down meaning opts out of Home/End)
- text_editor (the multi-line family: TextEditorState/TextEditorResult
  public, the behavior's vertical walk over the shared keyboard
  cluster)
- input_float (one draw and one state for both ladders; NumInputState,
  the numeric filters, input_parse_float/input_parse_int and
  input_format_float travel public with it) - widgets_num_input.cpp
- the scroll halves: scroll_drag_behavior / scroll_thumb_behavior /
  scrollbar_draw, with ScrollState/ScrollDragState public
- panel_draw, popup_frame_draw (every floating window's chrome - the
  overlay scopes and toast_draw call it at their bounds),
  popup_placement / place_popup
- menu_item_draw / menu_item_separator_draw / menu_title_draw (the
  chain and bar own the interaction - MenuState stays private; the
  rows' looks ride MenuGeometry + MenuItemPaint/MenuTitlePaint)
- table_header_draw / table_row_draw (the composed table owns the
  geometry resolution and the grid walk; the looks ride TableGeometry
  + TableRowPaint)
- toast_draw (the chrome + severity band; the scope and rows stay the
  composed draw_toasts' half)
- the statics (text, separator, progress, status_bar) are draw-only
  and unpaired - chrome, not citizens.

The painters table (the P3 seam, WidgetPainters in
include/ws/ui/gui/painters.hpp) routes the composed widgets through
exactly these draw signatures, one fn-pointer row each; nullptr =
stock. A painter receives the behavior's answer (state/focus/hit),
the rect, the theme and the row's data; it draws ONLY - no context,
no state change, no allocation - and may compose (a skin's row may
call any stock draw).

## The skin pass's own halves (P5-P7, on top of the map above)

- `painters.hpp` also carries the ICON mapping: one extra row,
  `icon_of(theme, Icon) -> r2d::Sprite` (a LOOKUP, not a draw; the
  theme rides because a Sprite is font-bound), folded by
  `icon_sprite_of` - stock answers the theme font's own glyph out of
  the private-use set every bake carries (0xE000+ seventeen procedural
  shapes - the seven chrome markers plus the toolbar ten app actions
  cover, see src/text/font.h's icon half; `Font::find_glyph` is the
  carried-only resolution). Sentinel sprite = draw the pre-icon square.
- The r2d layered pair lives in the renderer, not here:
  `draw_rounded_outline` (exactly 2 quads - outer color + inner face
  inset by the stroke; src-over cannot punch a hole, so `face` is the
  caller's surface) and `draw_shadow` (the documented 4-layer stack).
  The stock adoption: panel_chrome/popup_frame_draw draw the border as
  the outline at the role radii + border_width, popups/toasts/menus
  shadow only when the theme's shadow tokens say so (the clip escapes
  open on `shadow_bounds`), ring_draw expands by `focus_ring_width`,
  the toggle track and scrollbar thumb read the pill role.
- `snap_v`/`snap_rect` (widgets_detail.hpp): the stock painters' static
  rects snap to whole device pixels; behavior rects and ANIMATED values
  never do.
- ButtonStyle { secondary, primary, ghost, danger } rides ButtonResult
  (the painter row's signature stays frozen); faces resolve through the
  tokens - the danger family derives in apply_accent and is checked
  like control_on (face 3:1 both backgrounds, the on-accent label on
  the face and its pressed rung, hover exempt).

## The steady-state allocation caps (the T1 gate's three families)

Three widget families reached their geometry through a per-frame heap
allocation. T3 removed all three; each now carries a fixed inline
capacity with a warn-once clamp, and the warn-once flags follow the
existing seam in `gui.h` (reset by `GuiContext::reset_warn_once()`, so a
test sees the warning once per test too):

- `button_row_flow` (widgets_buttons.cpp): the packing pass reserved
  `std::vector<Rect>`; it is now `std::array<Rect, kMaxFlowCells>` with
  `kMaxFlowCells = 64`. A wider row draws only its first 64 cells and
  warns once (`detail::flow_overflow_warned`). The cells' rects are
  still computed line by line BEFORE any button draws - the cursor's
  line bookkeeping needs every line reserved up front - and each cell is
  rewound onto its line with `same_line()`.
- `tab_bar`'s WRAP path (widgets_panels.cpp): `std::vector<int>`
  line-breaks plus `std::vector<float>` floors are now an inline
  `float floors[kMaxWrapTabs]` and a `std::uint32_t opens_line` bitmask
  (bit i set = tab i opens a new line), with `kMaxWrapTabs = 32` - the
  same 32 that makes the bitmask structural rather than a magic number.
  A wrapping strip past 32 tabs warns once
  (`detail::tab_overflow_warned`) and drops the rest. The caps live
  INSIDE the `if (wrap)` branch: the fixed-pitch path keeps no packing
  state at all, so it stays unbounded. Membership is now O(1) bit math
  instead of `std::find` over a vector.
- `text_wrapped` (widgets_basic.cpp): the greedy walk collected its line
  breaks in a `std::vector<std::string_view>`; it now walks the SAME
  view twice - pass 0 counts the lines, pass 1 emits them - so the count
  is the answer and no break list is ever stored. Each emitted line is
  copied into the `kLabelScratchBytes` scratch, fitted and drawn per
  line, with the label's own fit budget unchanged.

The measure all of them share is `Font::measure_text(std::string_view)`
- a bounded walk: `font::utf8_next(const char*&, const char*)` reads no
byte past the view's end, and the unbounded 1-arg form forwards to it
with a null bound so the two spellings cannot drift. A label cut by
`label_display` is a slice of the caller's buffer, so it measures in
place - no `std::string` per label per frame. T5 collected that one
spelling (plus the wrap walk and the flow packings) into
`include/ws/ui/gui/measure.hpp`; see below.

`libs/ui/tests/test_ui_gui_golden.cpp` pins what these three draw
(stub-recorded text, rounded quads, plain quads and lines, read off the
stub after T3), so a later rewrite (T5's measure.hpp, T6's AtomRow) has a
byte-exact target instead of "it looked the same".

## measure.hpp: the shared measurement layer (T5)

`include/ws/ui/gui/measure.hpp` is the pure arithmetic the
layout-bearing widgets share. Before T5 the same rules were spelled
four times over: the font-or-per-byte measure appeared inline in
tab_bar's wrap path, in text_wrapped's walk, in fit_text's truncation
pass and in the menus' `text_advance`; the greedy word walk was
text_wrapped's private copy; and the two flow packings were private to
button_row_flow and tab_bar. Four spellings of one rule is four places
it can drift, and these are the rules a golden test only catches after
the pixels have moved.

What lives there, and who now walks it:

- `measure_text_line(std::string_view, const ChromeTheme&)` - the
  advance of one line: the theme font's honest measure, or the v1
  per-BYTE estimate when the theme has no font (an empty view measures
  0 either way, and a fontless theme never enters the font). All five
  former spellings route through it: tab_bar's floors,
  text_wrapped's fit test, fit_text's whole-display and per-prefix
  truncation measures, and menus' `text_advance` (whose null guard
  stays at the call site - a C string can be null, a view cannot be).
- `count_wrapped_lines` / `each_wrapped_line` - the greedy word walk
  as a count and as a VISITOR. The visitor is what keeps the no-break-list rule:
  text_wrapped counts and draws in ONE walk now (the
  caller reads the count back after it returns, so the old two-pass
  shape bought nothing over passing a drawing visitor), and the count
  it hands back is the number of times the visitor was called - the
  same walk, two answers, so they cannot disagree.
- `plan_flow` (uniform floors: `per_line`, `lines`, `each_on_line`)
  and `plan_wrap` (variable floors: the `opens_line` bits, `lines`,
  `widest`, `pitch`) - button_row_flow and tab_bar's wrap path.
  **Two packers, not one**: the button row is uniform, so its breaks
  come from a closed form; the tab strip's floors are each tab's own
  label measure, so its breaks come from a greedy walk. A mode flag
  would lie about the arithmetic, and the closed form is not safely
  replacable by the walk either - see the note in the header.

ARITHMETIC IS FROZEN, deliberately, and `test_ui_gui_golden.cpp` is
the arbiter: float addition is not associative, so the same sum in
another order can differ in the last bit, and the last bit is a pixel.
`plan_flow`'s doc comment records why its closed form stays even
though the greedy walk reaches the same answer algebraically.

Where a family's call shape was private it stays private:
`button_row_flow` still reserves every cell's rect before it draws any
button (the cursor's line bookkeeping needs the whole grid up front),
and tab_bar's cap still lives INSIDE its `if (wrap)` branch - the
fixed-pitch path packs nothing, so it stays unbounded.

`libs/ui/tests/test_ui_measure.cpp` tests the header as the pure
arithmetic it is: no GuiContext, no layout cursor, no draw, no r2d
stub - just the real font bake, the one symbol `measure_text_line`
calls into. Its expectations use a synthetic 10-px-per-glyph font so
an expected number is arithmetic (a 5-character label measures 50),
and one case pins the exact arithmetic the three families carry
individually (the button floor, the closable tab floor, the wrap's
budget-to-lines mapping).

## atoms.hpp: the atom row (T6)

`include/ws/ui/gui/atoms.hpp` is the row a label is ONE case of: an
ordered, fixed-capacity run of text / icon / gap atoms a painter can
measure and walk. It exists because the three stock painters each
spelled "fit a label into a box and draw it" privately, and because a
future item row (a menu entry, a list cell) is icon + label + hint
rather than a label. One spelling, exercised today by the three stock
painters, instead of a new path sitting dead until then.

- `Atom{kind, icon, text, width}` - `width` is the atom's own extent for
  `gap` and `icon` (the square's side); a `text` atom's extent is always
  its measure, so `width` is ignored there.
- `AtomRow{kMaxAtoms = 8, atoms, count, spacing, push}` - inline storage
  (8 x 24 bytes), so a row never allocates and a caller wanting more
  composes several. `spacing` is the gap BETWEEN two atoms of the row;
  a `gap` atom is an extra slot, not the inter-atom spacing. `push` is
  out-of-line (widgets_atoms.cpp) because it clamps and reports: a ninth
  atom is dropped, not written over an eighth, and named once
  (`detail::atom_overflow_warned`, the gui.h warn-once seam).
- `measure_atoms(row, theme)` - pure: the sum of the per-atom extents
  (text rides `measure_text_line(label_display(a.text), theme)`, so a
  `##` cut is measured rather than the whole label) plus
  `spacing * (count - 1)`.

The walk itself, `paint_atoms_at(row, place, theme, scratch,
scratch_bytes)`, is private (widgets_detail.hpp declares it,
widgets_atoms.cpp defines it, because it needs the private `draw_label`).
`AtomPlacement` carries TWO widths on purpose: `box_width` is what the
row aligns INSIDE (centered or left), `budget` is what it must FIT. All
three callers have different numbers for the two - a button centers in
the room its icon leaves but truncates against that room minus the
face's padding - which is why one width would have been a bug.

**THE SHRINK RULE: at most ONE ellipsis, on the LAST text atom only.**
Everything else keeps its natural width and never calls `fit_text`, so
at most one atom ever writes the caller's scratch. That is what makes a
single shared buffer safe for a whole row, and what makes a row's
truncation legible (one "...", not one per atom). A row with no text
atom (icons and gaps only) never shrinks; a negative budget shrinks and
the residual clamps at 0, which is `fit_text`'s own "nothing drawable"
answer. Two text atoms can never both shrink.

The walk is TWO passes: pass 0 measures and makes at most ONE fit call
(keeping only its advance, to know what to center on); pass 1 paints
left to right, fitting each text atom at its own room and consuming the
`LabelFit` through `draw_label` IMMEDIATELY - before the next atom can
touch the scratch. The double call for the shrink target is safe because
`fit_text` is deterministic, and nothing painted after the last TEXT
atom (icons/gaps only) writes the scratch.

**THE IDENTITY ARGUMENT (why this moved no pixel).** `measure_atoms`
measures a text atom with the same function over the same bytes
`fit_text` measures its `whole` with, so for every `budget >= whole`
`fit_text` answers `{text, whole}` with the caller's own bytes - exactly
what the old direct `fit_text(label, budget)` answered. The shrink case
passes the identical budget the painter passed before. That is
byte-identity by construction, and `test_ui.cpp`'s `identical(stock,
split)` memcmps, `test_ui_gui_golden.cpp`'s pasted values,
`test_ui_tree.cpp`'s absolute quad pins and `test_ui_painters.cpp`'s row
checks are the proof, not the intent.

**`*_draw_atoms`, NOT overloads - a recorded deviation.** The task asked
for overloads. It cannot be done here: `paint()`
(widgets_detail.hpp:35-46) takes its stock draw as a DEDUCED template
parameter pinned by `static_assert(std::is_same_v<Row, Stock>)`, so an
overload set has no target type at its five call sites
(widgets_buttons.cpp:40 and :122, widgets_basic.cpp:239,
widgets_panels.cpp:200, command_views.cpp:255) and each would need an
explicit `static_cast` to the row's exact function type. Distinctly
named entry points avoid all five and follow the repo's own idiom
(`menu_item_draw`, `toast_draw`, `scrollbar_draw`, `panel_draw`). No
frozen signature changed and no painter row was added, which is what
the ground rules protect; the label-only `*_draw` becomes a thin
wrapper building a one-text-atom row, so `&button_draw` at those five
sites and in `kStockPainters` resolves exactly as it does today.

Per-family notes on the three that route through it:
`button_draw_atoms` keeps the icon block INLINE (its
`min(corner_radius, height*0.5f)` / `side` / `used` arithmetic is
button-specific and frozen, and `draw_icon`'s own centering is a
different shape - routing it would be a second spelling);
`selectable_draw_atoms` left-aligns at `rect.x + check_inset` with
`box_width = 0`; `tab_draw_atoms` centers in `rect.width`. tab_bar's
closable pre-fit (widgets_panels.cpp:185-199) is untouched - it still
truncates before calling `tab_draw`, and the wrapper then walks one
already-truncated text atom, which is the single-atom case again.

`libs/ui/tests/test_ui_atoms.cpp` pins the new path directly:
`measure_atoms`'s arithmetic (including a marker-cut label), the
one-atom identity for all three painters on both themes, the shrink rule
(one "...", on the last text atom, the first kept whole), the capacity
clamp, and a multi-atom row's gap reservation and centering. Its
placement cases run on the FONTLESS theme on purpose: without a font a
label paints as a plain quad whose x the stub records per draw, so a
row's cursor is observable directly - on the flat face a label is a text
draw whose log carries the string but only the LAST draw's origin.

## The persistent-state slot lookup (T4: measured, then built)

`persistent_state<T>(id)` resolves its side table by TYPE. T4 measured
that resolution before touching it - the allocation gate could not
justify the change on its own, because neither shape allocates once warm
and the old one looked free. It was not. MSVC /O2, isolated, over the
gui's real 17 state types and 48 widget ids, 64 lookups a frame:

    naming the type (typeid + hash_code)   ~22 ns/call
    map<type_index>::find                  ~41 ns/call
    per-type static slot + array index      ~4 ns/call

MSVC's type identity is an unhashed name string walked by `before()`'s
strcmp, so a `std::map<std::type_index, ...>` paid ~41 ns per call where
a dense slot index pays ~4 - and `animate_toward` calls this for EVERY
animated widget on EVERY frame. The saving is ~37 ns/call (~2.4 us a
64-call frame), which is why this was worth doing once the measurement
said so; it is NOT a cold path.

The shape now: each `T` draws one slot from a process-global counter the
first time it asks (`GuiContext::next_state_slot()`, a static in a
single TU), the tables live in a dense `std::vector` indexed by it, and
`<map>`/`<typeindex>` are gone from `gui_context.hpp`. The steady path is
a guard check, an array index, and the same
`unordered_map<WidgetId, Entry>` as before - the id-keyed half, which is
the part that actually scales with widget count, is untouched.

Two things to keep straight if you touch this: the slot is per TYPE and
process-global, while the VALUE stays per (context, id) and never becomes
a static - the whole point of the side table, unchanged; and the three
passes that walk the tables (`clear_persistent_state` both spellings and
`sweep_persistent_state`) now skip null slots, because a slot nobody
touched is a null in a dense vector rather than an absent map key.

`test_ui_alloc_gate.cpp`'s `gate: the persistent-state slot lookup
allocates nothing` lane pins the one thing the change could plausibly
break: 24 distinct types touched every frame, warm and counted alike, so
the tables vector settles during warm-up and a mid-frame resize - or a
table constructed inside the counted window - would show as a block.
