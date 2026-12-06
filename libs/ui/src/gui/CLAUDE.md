## ws::ui::gui widgets (src/gui/)
- widgets_detail.hpp: shared helpers + per-widget state structs (private).
  It also owns `kLabelScratchBytes` (128), the ONE spelling of the stack
  buffer every family hands `fit_text` - a label needing more truncates.
  It lives here rather than in widgets_basic.cpp's anonymous namespace
  because it is the SHARED contract of every family file that fits a
  label, and a second file must not quietly pick a smaller buffer.
  It also owns the T7 emission macro WS_GUI_NOTE_SEMANTICS and the
  detail::note_semantic overloads that fold a widget's own WidgetPaint
  into a SemanticState - see the semantics section below
- semantics.cpp: the T7 layer's out-of-line half - the four GuiContext
  bodies (set_semantics_enabled / semantics_enabled / push_semantic /
  semantics / clear_semantics_for_frame) plus the
  detail::semantic_overflow_warned flag. The public header
  include/ws/ui/gui/semantics.hpp holds the value types
  (SemanticNode / Role / SemanticState / SemanticFrame / SemanticView)
- widgets_buttons.cpp: button, checkbox, radio, toggle_switch
- widgets_basic.cpp: collapsing_header, selectable, text, separator, progress,
  spinner, progress_indeterminate, status_bar (+ fit_text)
- widgets_labels.cpp: the T13 opt-in focusable label - the ONE spelling of
  `text` that takes a GuiContext (`text(GuiContext&, LayoutCursor&, theme,
  label, width, focusable)`). It is its own file, not a sixth function in
  widgets_basic.cpp, because that file is 633 lines and the rule below caps
  a file at ~400; `text` itself does not move (the golden corpus pins its
  pixels). This file is the FOCUSABLE-AND-INERT pair: `register_focusable`
  makes the row Tab-reachable, no `state()` call makes it claim nothing the
  pointer offers, and the focus ring rides the same behind-body trick every
  citizen uses (ring_draw, then a `control_bg` face that masks its middle,
  then draw_label) - which is the one deviation from the plain label's
  draw, and it is gated on `is_focused`, so an app with no focusable labels
  draws exactly what it drew before and pays nothing
- debug_overlay.cpp: the T8 overlay's out-of-line half - the four
  GuiContext bodies (set_debug_recording / debug_recording /
  clear_debug_ring_for_frame / note_debug_ring), debug_ring's view, and
  draw_debug_overlay. NOTHING here is macro-gated and nothing runs unless
  asked: the four bodies are reachable only through the public switch and
  the per-frame clear, the draw only through its own call site. The
  detail::debug_ring_full_warned flag lives OUTSIDE this file's anonymous
  namespace - it is gui.h's detail seam reset_warn_once re-arms, the
  contract every other gui warn rides. The value types and the public
  entry point are in include/ws/ui/gui/debug_overlay.hpp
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
- widgets_menus.cpp: the menus' INTERACTION half - menu_bar,
  context_menu, the open chain (MenuState, close_chain_from,
  resolve_chain_level, deepest_open), the keyboard walk
  (next_walkable, run_menu_keyboard), lay_menu_chain, the public menu
  hover engine (menu_hover_step) and text_advance. 885 lines, still
  over the rule's letter - recorded, not fixed, by T10: the split that
  the rule exists to force has HAPPENED (the file's own item renderer
  moved out), and what is left is one interaction engine, not a pile.
  It also owns detail::menu_overflow_warned (externed by gui.h, the
  shared warn-once seam)
- widgets_menu_items.cpp: the menus' LOOK half (T10's split) -
  menu_item_separator_draw, menu_item_draw, menu_title_draw and the
  private draw_mnemonic_underline. It is its own file, not a tail on
  widgets_menus.cpp, because that file was 1130 lines against the
  ~400-line rule and the item rows were the half T10 goes on to put on
  an AtomRow. The chain hands it MenuGeometry (the columns it laid) and
  MenuItemPaint/MenuTitlePaint (the answers it folded); it holds no
  state and reads no input. The gutter art and the submenu marker stay
  INLINE at their sites, recorded there: a caller-supplied
  r2d::Sprite is not an Icon (so the icon atom cannot carry it) and the
  marker needs a rotated-quad fallback plus an open-dependent color,
  which is not one row's single color. The label and the shortcut hint
  ARE one AtomRow (T10): a text atom fitted to the label column's
  budget, a GROW, and a second text atom fitted to the shortcut
  column's width - so the label's LEFT edge and the hint's RIGHT edge
  are the two sides of the grow's spend, wherever either truncates.
  THE PUSH ORDER IS THE WHOLE TRICK and it is not symmetric: the grow
  sits BETWEEN the two labels, because a trailing grow leaves the hint
  drawn tight against the label and the right-aligned column un-drawn.
  Each atom carries its own `budget` and `color` for the same reason -
  the hint fades one step further (the theme's disabled alpha on top)
  and a single placement pair cannot say both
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
  rows' looks ride MenuGeometry + MenuItemPaint/MenuTitlePaint).
  menu_item_draw's label+hint pair is the ONE row that walks an
  AtomRow with a grow in it (T10); the gutter art and the submenu
  marker stay inline at their sites with their reasons recorded
  there
- table_header_draw / table_row_draw (the composed table owns the
  geometry resolution and the grid walk; the looks ride TableGeometry
  + TableRowPaint)
- toast_draw (the chrome + severity band; the scope and rows stay the
  composed draw_toasts' half)
- the statics (text, separator, progress, status_bar) are draw-only
  and unpaired - chrome, not citizens. T13's opt-in
  `text(GuiContext&, ...)` overload is not on this map either: it
  registers the focus (the citizenship ladder's first rung) but has no
  behavior/draw pair of its own, because it does not want one - the
  whole point is that it is INERT, so there is no interaction half to
  split off. Its focused look is the focused bare row
  (`selected_list_face_of`'s `control_bg`), not a new face.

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
  its measure, so `width` is ignored there. For `grow` (T10) `width` is
  read as a MINIMUM, not an extent - see below.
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
  `spacing * (count - 1)`. A `grow` contributes its MINIMUM there and
  nothing else: the leftover it takes is a property of the budget it is
  drawn into, which the pure half must not and does not know, so a host
  sizing a container to a row gets the row's floor.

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

### the grow atom and the per-atom knobs (T10)

`AtomKind::grow` is the row that spends a row's leftover width. It has
no extent of its own beyond its minimum, and its arrival changes the
walk's shape in three ways, each pinned by a case in
`test_ui_atoms.cpp`:

1. **A grow row never takes the row-level shrink.** The shrink lands on
   the LAST text atom; in the row the grow exists for, that is the
   shortcut hint - whose column already carries its own budget and whose
   loss would be the least legible. A grow row ellipsizing its tail
   would truncate the hint rather than spend slack it has.
2. **Its drawn width is resolved ONCE, up front** - the budget less the
   PREFIX's planned extents less the SUFFIX's planned extents, the
   inter-atom spacing on both sides accounted, floored at the atom's own
   minimum. Computed at the walk's start rather than at the cursor so a
   second grow (inert, by the first-wins rule) leaves the first one's
   number alone.
3. **With a grow present the row's extent is the budget whenever the row
   fits**, so a left-aligned row pushes its tail to the box's right edge
   and a centered one stays put.

`planned` is the number that makes this work, and it is why pass 0 keeps
TWO measure arrays. `natural` is an atom's whole measure (what a
no-budget atom asks for, and the row's floor). `planned` is what the
atom will actually DRAW - the same number, or the fitted advance when
the atom carries its own budget and that budget cut it. Only a grow row
fills `planned` with fitted numbers (one advance-only `fit_text` per
budgeted text atom, the same trick the shrink path uses), because only a
grow row reads a SUFFIX's planned extent to size itself: subtract the
natural measure instead and the row comes up short of its right edge by
exactly the truncation, on every row that truncates.

The two knobs that come with it are OPT-IN and inert by default -
`Atom::budget` (0 = "take the row's") and `Atom::color` (0 = "wear the
placement's"). They exist for one row: a menu item's label and hint have
two colors (the hint fades one step further) and two rooms (the label
column and the shortcut column), and one row-level pair cannot say
either thing. A row that spells neither reads exactly as it did before
T10 - which is what `test_ui_atoms.cpp`'s one-atom identity cases prove
on all three stock painters.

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

## semantics.hpp: the semantic annotation layer (T7)

`include/ws/ui/gui/semantics.hpp` publishes what every widget on
screen IS, for a consumer that cannot see the pixels - a screen
reader, an automation driver, a test asserting "the dialog offered OK
and Cancel". Widgets already carry everything such a consumer needs
(an id, bounds, a state, a label); this layer publishes it as a flat
per-frame list instead of leaving it to be re-derived.

**TWO SWITCHES, BOTH OFF BY DEFAULT, and they are not redundant:**

- `WS_UI_SEMANTICS` (compile-time, `option(WS_UI_SEMANTICS ... OFF)` in
  libs/ui/CMakeLists.txt, applied to `ws_ui_gui`) decides whether the
  EMISSION is compiled in at all. Off, every widget's annotation call
  expands to `((void)0)` - no branch, no store, no memory, nothing to
  measure. That is the whole point of a compile flag: an app shipping
  no a11y consumer pays literally zero for the layer. It is verifiable
  rather than asserted: in a default build, ZERO of the widget object
  files in ws_ui_gui reference `push_semantic` at all (only
  semantics.cpp.obj, the always-compiled machinery, does) - the
  emission is compiled out, not switched off at runtime. The switch is
  BUILD-WIDE rather than per-target: it guards emission sites inside
  the gui archive, so the consumer TU and the widget TUs must agree,
  and an app links a library built one way against headers read either
  way (it guards ONLY the call sites - never a data member, never a
  signature).
- `GuiContext::set_semantics_enabled(bool)` (runtime) decides whether
  a context that HAS the machinery compiled in publishes this frame.
  It lets one app drive the gui twice - a context that annotates for
  the screen reader, one that does not - and lets an app flip
  annotation on for a screenshot or a test run.

The storage is LAZY: a context that never enables it holds a null
`unique_ptr` and nothing else, so turning the compile switch off costs
no memory either. The table is 512 nodes of inline storage in ONE
allocation taken at the first enable - never per frame - so an
annotation frame allocates nothing, the same rule the widget set
rides. `push_semantic` returns -1 when the layer is off, the table is
null, or the cap is reached (a dropped push past the cap also sets
`overflowed`, and warns once through `detail::semantic_overflow_warned`,
the gui.h seam `reset_warn_once` re-arms).

`SemanticView` (from `GuiContext::semantics()`) is a pointer + a count
over the frame's nodes, range-for-able, null-and-zero when empty -
never dangling. `begin_frame` clears the table.

### The emission: a macro at the composed widget's fold line

`WS_GUI_NOTE_SEMANTICS(...)` in widgets_detail.hpp is a MACRO, not an
`inline` no-op function, because an empty inline function still makes
its arguments evaluate - and the nodes borrow a label and a value,
which means the hoisted locals that feed them would still be
constructed. `((void)0)` at the call site is the only spelling that
compiles away completely.

The push sits at the COMPOSED widget's fold line - one line before
`paint(...)` - and NOT inside `<widget>_behavior`. That is a recorded
deviation from the task's "one node per `<widget>_behavior`": a
`RowLayout` is only `{WidgetId id; Rect rect;}`, so the behavior half
carries no label, and half the nodes need one. Putting the push at the
fold keeps the P0 behavior/draw split contract intact (the behavior
still draws nothing and stays free of a context it did not have) while
reaching the label the composed widget does have. The three sites
whose paint struct is not a `WidgetPaint` (the table row's
`TableRowPaint`) use the explicit-`SemanticState` overload directly.

`detail::note_semantic` folds a `WidgetPaint` into the state bits a
screen reader cares about - `focused` from the paint's focus flag,
`disabled` from `WidgetState::Disabled` - plus an `extra` mask at the
call site for what the widget knows beyond its paint (`checked`,
`selected`, `expanded`, `busy`). The composed widget's own state is
the source of truth in every case: the layer ANNOTATES the behavior,
it never re-derives it.

### What is published, and what is not

Published (31 sites across 15 files): button, check_box,
radio_button, toggle_switch (widgets_buttons), collapsing_header and
selectable (widgets_basic, plus spinner / progress_indeterminate as
busy progress bars), slider and drag_value (widgets_sliders), tree_item
(widgets_tree), input_float / input_int as one spin_box role with the
field's own edit-buffer text as the value (widgets_num_input), tab and the strip's close
button, panel and the panel region (widgets_panels), scroll_view
(widgets_scroll), popup / tooltip / dialog (widgets_overlays), menu and
menu_item (widgets_menus - the item's RAW label, mnemonic ampersands
and all, since the adapter strips the "&x" spelling itself exactly as
the draw does), toast (widgets_toasts), combo_box with the chosen
item's text as the value (widgets_combo), text_input and text_area
with the live buffer as the value (widgets_text_input /
widgets_text_editor), table + table_row (widgets_table, the row's name
its first cell), and chart (widgets_plot).

NOT published: the containers whose children push their own nodes
(`command_toolbar`, `keymap_editor`, `property_grid`) and the statics
with no `GuiContext` (`separator` / `progress` / `status_bar`).
`text` is the T13 exception: the frozen four-argument spelling
`text(LayoutCursor&, ...)` publishes nothing (it has no context to
publish through), while the opt-in
`text(GuiContext&, LayoutCursor&, ..., label, width, focusable)`
overload in widgets_labels.cpp publishes one `Role::label` node for
each call that passes `focusable = true` - a screen reader being able
to reach prose was the point of the task, and an opt-in is the only
honest way to get there without renumbering the existing `text`.

### Borrow rules (the contract a consumer reads)

- `label` and `value` are BORROWED `const char*`s: the widget's own
  label pointer and its own buffer, valid at least until the next
  `begin_frame`. A consumer that needs them longer copies.
- `bounds` is the widget's plain, unclipped layout rect - the same
  rect layout handed it, NOT the hit-clipped bounds. A consumer that
  wants what the pointer can reach intersects with the hit clip.
- One node per widget call per frame is the caller's contract, and it
  holds because a composed widget runs once per frame. There is no
  dedup: a scan per push would make the layer quadratic in the row
  count for a mistake it cannot fix.
- New `Role` values are additive (append, never renumber): an adapter
  switches over them with a default that skips what it does not know.
  Three roles and one state bit are declared and NOT yet published, on
  purpose: `link` (a navigating row), `status` (the status bar), `group`
  (a visual grouping), and `readonly` (a field that shows but takes no
  keys). `label` was T13's and is now published by the opt-in
  `text(GuiContext&, ...)` overload; it was the first of the
  deliberately-spelled-but-unused set to be claimed.
  They cost nothing - the enum is a value type - and they name the
  next tasks rather than leaving a future one to renumber.

WHAT THIS LAYER IS NOT: it is not a platform adapter. Windows UIA,
Android's AccessibilityNodeProvider and AT-SPI are separate platform
TUs that READ this list and re-publish it (T14). The header is
deliberately platform-free - value types and one flat list, no COM,
no JNI, no window - which is what keeps `test_ui_semantics` linkable
headless and the workspace rule intact.

`libs/ui/tests/test_ui_semantics.cpp` has two halves: the MACHINERY
cases (the frame table, the lazy allocation, the per-frame reset, the
512 cap and its overflow flag, the state-bit helpers, the warn-once
seam) run in EVERY configuration through the public `push_semantic` /
`semantics` API; the EMISSION cases (a button's node at its own row,
a check box's `checked` bit, a disabled scope's `disabled` bit, the
borrowed label, one node per frame) are `#if WS_UI_SEMANTICS`, so
they compile only in a build configured with the switch - which is
the same configuration the widget TUs were built in, since the switch
is build-wide.

## debug_overlay.hpp: the hit census (T8)

What the hit-testing actually DID this frame, drawn over everything so
a developer can see it while the app runs. It exists for the questions
the widget set cannot answer by looking at it - "why did the wrong row
click", "where is my pointer actually landing", "what did the clip
eat", "which widget has focus" - and it is the answer the playground's
dead "debug overlay" menu item was already asking for (it toggled a bool
nothing read; the View menu's check now drives the real switch, and
main.cpp draws the overlay at the toast stratum beside draw_toasts).

**TWO HALVES, and the split is deliberate.**

- The RING (`GuiContext::debug_ring`, `DebugRingView`) records what
  hit_test did: one entry per widget hit-test per frame, in hit-test
  order. It is OFF by default behind `set_debug_recording`; off, the
  recording path is one branch that is never taken and the context
  owns no table at all - the same lazy-storage rule semantics.hpp
  rides, because the same rule applies: a table a normal app never
  looks at must not cost it. The table is a fixed 512-entry block
  bought ONCE at the first enable, so turning the overlay on does not
  make the frame a load-bearing allocator either.
- The DRAW (`draw_debug_overlay`) paints the recorded frame, and runs
  only when the host calls it. That call is what holds a shipping app
  at zero: no recording, no call, nothing on screen.

**THE COST CONTRACT, and it is the point of the task.** "Recording in
hit_test is a few stores per widget. It's off by default, and the
overlay only draws when you turn it on, so cost applies only while
debugging." Each clause is pinned by `test_ui_debug_overlay.cpp`, as
observable state rather than as a promise:

- "a few stores per widget" - the recording branch writes an id, a
  rect and three bools and nothing else; no lookup, no formatting,
  no allocation.
- "off by default" - a fresh context records nothing, owns nothing
  (`debug_ring_.entries == nullptr`), and the ring view is null.
- "cost applies only while debugging" - the per-frame clear
  (`clear_debug_ring_for_frame`, called from begin_frame) is ONE NULL
  CHECK when off, and `note_debug_ring` is one null check on top.
- "the overlay only draws when you turn it on" - with the ring empty
  and no focus and no clip, `draw_debug_overlay` returns BEFORE it
  moves the layer: no lines, no quads, no `layer_sets`, nothing.
- turning it back OFF frees the table (`debug_ring_.reset()`), rather
  than leaving a 512-entry block alive for a view nobody asks for.
- the focus and clip facts are NOT behind the switch - they cost the
  host nothing to ask for, so `draw_debug_overlay` paints them even
  with recording off (and then draws nothing at all if there is
  neither).

**WHY hit_test, and not the widgets.** hit_test is the ONE path every
widget in the set takes, so recording there covers every widget - and
any custom widget a host composes - with one call site, instead of
forty opt-ins that drift the moment someone adds a widget and forgets.
The three live states are resolved through the public accessors
(`is_hot`/`is_active`) over EVERY pointer slot, because "any finger
holds one" is the question an overlay is asked; a two-finger frame
must not show whichever finger happened to land in slot zero.
`focused` is not a claim at all - it is the keyboard's resting hot,
carried across frames.

**WHAT IS RECORDED, and what is not.** The entry carries the rect its
claims ran against - the padded bounds intersected with the innermost
hit clip, which is the question an overlay is usually asked. One thing
to know walking it: `intersect_rects` is a plain max/min, NOT a clamp,
so a row scrolled entirely clear of its viewport lands in the ring
with a NEGATIVE height - the arithmetic form of "no overlap" that
every claim tests and the draw guards on. Test the area, not one axis.
A widget inside a disabled scope is NOT recorded: it never reaches
hit_test (`state()` short-circuits before it, the M10 rule that a
locked widget claims nothing). That is correct rather than
incomplete - the overlay shows what the pointer can reach, and a
disabled row is not that. The hit-clip and focus rects are not
per-widget, so they are drawn from GuiContext's live accessors
(`current_hit_clip`, `focused_bounds`) instead of from the ring.

**THE DRAW.** Four ribbons per rect through `r2d::draw_line`, with NO
face colour - `r2d::draw_rounded_outline` is a pair whose inner quad
masks the middle in the surface colour, and an overlay draws over
whatever is already there; masking each widget's middle would erase the
screen it is annotating. The rect snaps first (the stock painters'
alignment): a fractional row must not smear its box across a pixel
boundary. Colour priority is the same transient-first order the widget
faces use - active, then focused, then hot, then idle - so the loudest
state a row is in is the colour it wears, and the palette is the
theme's own faces so a skin carries the overlay rather than the
overlay inventing colours a skin cannot correct. It draws at
`Layer::toast` through `gui.begin_layer`/`end_layer`, so it
participates in the one layer concept instead of sorting by hand and a
modal cannot cover it; because `end_layer` restores the enclosing
stratum, the honest reading of where it drew is the stub's MAX layer,
not its last. No text: formatting an id would allocate, and the
theme's font may be null.

**THE CAP degrades loudly, not silently.** Past 512 the tail is
dropped, `DebugRing::overflowed` is set, and one warn rides gui.h's
`detail::debug_ring_full_warned` seam (reset_warn_once re-arms it).
Growing the table would put an allocation back inside the debug path,
which is the one thing the fixed capacity exists to prevent; a
512-widget frame loses the tail of the picture rather than the frame.

**WHERE IT RUNS IN AN APP.** At the toast stratum, AFTER the panels
have hit-tested and BEFORE `end_frame` - the census is only complete
once every widget has run, which is a whole-frame fact, not a panel
one. The recording switch has to be set at the START of the frame:
`note_debug_ring` is a guarded branch on a pointer the switch buys, so
enabling after the fact would record nothing, and disabling mid-frame
would free the table the entries point into. main.cpp does exactly
that ordering, with the reasons recorded at the call site.

**PLATFORM-FREE by construction** - the header includes only
id_stack.hpp, rect.hpp and theme.hpp and forward-declares
GuiContext, so `test_ui_debug_overlay` links headless like every gui
suite and the workspace rule is untouched. No COMPILE switch either
(unlike T7's build-wide `WS_UI_SEMANTICS`): the number that matters
here is a disabled layer's cost, a runtime bool is the cheapest
possible answer, and there is no emission to strip - the whole layer
is one call site the host already owns.

## WidgetPaint's gesture edges (T9)

`WidgetPaint` answers what a row IS; T9 appends the answer to "what
just CHANGED" - seven members, all defaulted inert, all appended in
one place so a painter row's signature never moved (a painter takes
`(const Rect&, const XResult&, ...)` and `XResult` derives from
`WidgetPaint`, so appending is the one edit that breaks no row).

**THE STRUCT GROWS BY APPENDING ONLY.** The order of the four
original members is frozen; T9's seven came after them, in one task,
rather than dribbled in, and the header says so. A skin that spells
its result field-by-field in the old order keeps compiling and keeps
drawing exactly what it drew - `test_ui_gesture.cpp`'s second case
pins that by building one.

The seven, and who fills them:

- `focus_gained` / `focus_lost` - the focus edge pair, filled for
  EVERY widget at the one fold site (`begin_widget_paint`) because
  that is the one place every widget in the set opens its paint,
  a custom one included.
- `double_clicked` - filled by `fold_double_click`, the composed
  widget's fold beside `fold_hover_t`, so only the citizens that
  opt into the fold carry the clock.
- `drag_started` / `drag_stopped` / `drag_dx` / `drag_dy` - shipped
  SURFACE-ONLY, deliberately: a producer needs per-pointer gesture
  memory that `HitTest` does not have, and T9 is the additive task.
  A test pins them inert so nobody reads an empty field as a live
  one.

**WHY AN EDGE IS A FLAG AND NOT A SNAPSHOT** - the one real design
lesson in this task, and it was found by a failing test rather than
by thinking it through first. A snapshot of `focused_` taken at
`begin_frame` looks like the honest "before": it agrees with the
focus a widget reads for the in-frame moves (a press claim latches
inside `state()`, which runs before the read). It is silently WRONG
for every deferred mover, which is most of them: Tab and the spatial
arrows resolve at `end_frame`, and so does the press-elsewhere clear,
and by then no widget is running. The landing lands in the dead zone
between the widget phase and the resolve, so the next frame's
begin_frame snapshot reads the NEW value and the new value agrees with
it - the transition is gone before anyone could observe it.

So the edge is stamped at the WRITE instead, through
`GuiContext::note_focus_move`, the single private writer every mover
of the focus goes through (a press claim, the press-elsewhere clear,
Tab, the arrows, the veil's drop and restore, `set_focus`). It
records the pre-move id and a "it moved" fact, `end_frame` clears the
fact at the HEAD of its focus section - before the resolve runs, so a
move made by the resolve survives into the next frame and rides
exactly one frame past a move the widgets already saw - and the two
public predicates read it. The arbitration is untouched: `note_focus_move`
decides nothing about WHEN the focus moves, it only makes the move
observable. A no-op write (re-claiming the focus already held) stamps
nothing, which is what keeps a held drag from re-announcing.

**THE FOLD SITE IS THE BEHAVIOR, NOT THE WIDGET.** The pair is read
at `begin_widget_paint` after `state()`, which is what lets a press
that takes the focus report its arrival on the SAME frame it
happened rather than the next one - a look reacting to focus
arriving cannot wait. The deferred movers report on the frame the row
actually runs in instead.

**THE CLOCK, and why it is not hover-gated.** `fold_double_click`
holds a `ClickClock` per widget in the ordinary side table
(`persistent_state<ClickClock>`), so it needs no new state machinery
and evicts with the rest. A press starts the clock; a second press
inside `theme.double_click_time` AND within `theme.drag_threshold`
in pixels reports the pair; a third press opens the NEXT pair rather
than reporting a triple (the pair is the vocabulary, not a counter).

Three deliberate choices, each recorded because each is surprising:

- it is reported on the press frame, while `clicked` still says false
  (the release has not happened yet), so a look that wants a
  double-click-only reaction reads `double_clicked` and one that wants
  both gets both;
- the aging is NOT gated on hover or on the pressed state. An early
  draft gated it on `hit.hovered || state == Pressed`, which would let
  a press, a long excursion off the row and a later return read as a
  pair however long the excursion took - a window measured in
  "frames spent over the row" is not a window measured in seconds.
- a disabled row takes no gesture at all: the guard is the fold's
  first line, and the test drives a press on a dead row to prove
  neither edge nor pair can rise there.

`ChromeTheme::double_click_time` (0.3 s) is the metric, and its pixel
half is `drag_threshold` on purpose - that is already the "did the
cursor really come back" number, and a second tolerance would only
let the two disagree. It is a timing, so `scaled()` carries it
as-is rather than multiplying it by the UI scale (the same rule the
other timings follow).

`test_ui_gesture.cpp` is the suite, in four halves: the surface (a
hand-built paint, an old aggregate initializer, the metric, the JSON
round trip, `scaled`), the focus edges through real frames (every
mover of the focus driven), the pair clock (the window is the
theme's metric, the pixel tolerance is `drag_threshold`, a press on
another row, a spent pair, a long idle) and the drag bits staying
inert. Its link line is `test_ui_atoms`'s.

## The modifier vocabulary: `open` and `selected` (T11)

Two words, eleven structs, and the seven that had to be brought up to the
four that already spelled them. `selected` asks "this row is the chosen
one" and `open` asks "this row is expanded" - the vocabulary block above
`ButtonResult` in `widgets.hpp` spells out exactly which struct carries
which, and what the CHECK family (checkbox, radio, toggle_switch) does
under `selected`: "is this option the chosen one" and "is it checked"
are one question asked by two looks, so a check box in a settings list
answers with the same bit a list row does.

Which struct got which bit first is history, not design. Four carried one
from the start - `TreeNodeResult` (`open` AND `selected`), `TableRowPaint`
(`selected`), `MenuItemPaint` (`child_open`) and `MenuTitlePaint`
(`open`) - and their painter signatures never had a trailing parameter
to begin with. That is the target shape. Seven grew up passing their
modifier as a trailing bool instead (checkbox, radio, toggle_switch,
collapsing_header, selectable, tab, combo), and T11 ADDED their bit
rather than gaining a parameter.

THE RULE THAT MADE IT SAFE, and the one to re-read before touching any of
these signatures: a painter row's signature is FROZEN. The seven that
grew up with a trailing parameter STILL pass it - the parameter was not
removed, and no row changed shape. What landed is the bit INSIDE the
result, filled by the composed widget from the very expression it passes
as that parameter:

    result.selected = value;           // checkbox_draw(..., value)
    result.selected = (value == this_option);   // radio_draw(..., ...)
    result.selected = i == active;     // tab_draw(..., i == active)

One fact, two spellings, one source, so they cannot disagree. A skin
reads `result.selected` / `result.open` for ANY of the eleven and gets
the answer the stock row's parameter gives; a skin written against the
parameter keeps compiling and keeps drawing, because both are still
passed. `MenuItemPaint` stays spelled `child_open` - it was the struct's
own name from the start, renaming it would break every skin that already
reads it, and the semantics are already the same.

ONE DELIBERATE EXCLUSION: `combo`'s selected INDEX stays a parameter. It
is the row's data, not a modifier bit - `result.open` is the modifier and
the int is which entry the popup should mark.

TWO THINGS THE SUITE PINS THAT ARE EASY TO GET WRONG:
- A click is the RELEASE's edge, not the press's. A press frame reports
  `pressed`; `clicked` (and so a behavior's `toggled`/`moved`) fires on
  the frame the press lifts inside the row. Any case asserting a toggle
  spends three frames on it: register, press, release. `test_ui_modifiers`
  states this at its `lift_at` helper, because a suite that presses and
  asserts on the same frame proves nothing at all.
- The bit is the CALLER'S STATE, not a gesture and not an edge. A
  disabled row still carries it - a locked combo whose popup the caller
  left open reports `open`, exactly as it did through the parameter
  before T11 - and the bit never needs a frame of its own to "build up".

THE SUITE (`tests/test_ui_modifiers.cpp`, `test_ui_modifiers`) has four
halves. THE VOCABULARY asserts every bit defaults inert on a hand-built
value with no frame at all, including the four reference spellings, and
that a struct which is not one of the eleven carries neither word. THE
FROZEN SIGNATURE spells each painter's type out in full - trailing
parameter included - and `static_assert`s that the shipped `*_draw`
function still IS that type, since removing a parameter can only be
caught at compile time. THE BITS ARE FILLED runs each of the seven
through real frames, composing the two shipped halves in the order the
composed widget composes them. THE SEAM installs a real painter row over
a real theme and drives a real frame through it, asserting what the SKIN
read - the point of the task, not a check on it.

A NOTE ON THE SKIN FIXTURE: a theme carrying a skin must be built in
place. `ChromeTheme::painters` points at its own neighbouring table, so a
helper that returns one by value hands back a theme pointing at storage
the copy left behind - it reads as null, the stock row draws, and the
seam half fails for a reason that has nothing to do with the code under
test. `Skinned` is therefore a non-copyable struct constructed in the
test's own scope.
