# The drag-&-drop payload, and the two remaining debug checks — design (T15)

Status: **design only** (2026-12-06). Nothing in this document is
implemented. It exists so the next task has a decided shape rather than a
gap, and so the two places the design would need a *decision lifted* are
visible before anyone starts typing. T15's task text:

> - Debug: add `warn_if_rect_changes_id`-style check (same rect, different
>   id between frames) and an "unaligned to device pixels" highlight, **if
>   T8 proved useful**.
> - DnD: the "General drag-&-drop payload API" is already listed as a gap
>   in `libs/ui/CLAUDE.md`. egui's
>   `Response::dnd_set_drag_payload/dnd_hover_payload/dnd_release_payload`
>   use `Any`; do not copy that. Propose a payload of
>   `(type_tag, id, small fixed byte blob)` via the existing capture/layer
>   rules, and write the design doc. No implementation in this task.

## 0. The conditional's verdict: T8 DID prove useful

Both bullets of the debug half are gated on "if T8 proved useful", and the
evidence says it did, so both are in scope for this design:

- T8 landed as `80f107f57` with its cost contract pinned as observable
  state by `test_ui_debug_overlay.cpp` rather than asserted (off by
  default, owns nothing until enabled, one branch per `hit_test`, the
  per-frame clear a single NULL check).
- **A real consumer uses it.** `apps/playground/src/main.cpp:292` wires
  `gui_.set_debug_recording(menu_.debug_overlay())` and `:322` calls
  `draw_debug_overlay` at the toast stratum beside `draw_toasts`; the
  View menu's check (`menu_demo.cpp:89/144`) drives the switch. T8 is
  the answer to the playground's dead "debug overlay" menu item, which
  for several milestones toggled a bool nothing read — that debt is now
  actually paid.
- The machinery is the right substrate for the two new checks: the ring
  already records exactly `(id, rect)` per hit-test per frame
  (`debug_overlay.hpp:71-90`).

Neither check exists today. A repo-wide grep for `warn_if_rect`,
`rect_changes`, `changes_id`, `device_pixel`, `unaligned` and
`pixel_snap` under `libs/ui` returns nothing.

## Part 1 — the two debug checks

### 1a. `warn_if_rect_changes_id` — the id-instability check

**What it catches.** A widget whose rect is *identical* frame-to-frame
but whose `WidgetId` *changed*. The id is 64-bit hashed from the id
stack's path of scope labels and indices (`id_stack.hpp:24-27`), and it
is stable "as long as the code path is" — so a rect that holds still
while its id moves is the signature of a path that stopped being stable:
an index that shifted under a list that reordered, a label the code
started deriving from something mutable, a scope that began nesting
differently. The symptom is silent and nasty — per-widget state
(`persistent_state`, the `ClickClock`, a text field's caret) re-homes to
a brand-new id each frame, so hover, focus and edit state flicker or
reset with no visible cause. It is the one bug class the gui cannot
answer by looking at itself, which is the same class T8 was built for.

**The proposed shape.** A second debug table beside the ring, off by
default and bought once at the first enable — the identical cost
contract, because it is the identical kind of data: a table a normal app
never looks at must not cost it.

- Entries: `{WidgetId id; Rect rect; std::uint32_t stamp;}` — the
  previous frame's (id, rect) pairs, keyed by *rect* this time, not by
  id. That inversion is the whole trick and it is why `HitCensus`
  cannot simply be reused: the census (`gui_context.hpp:1123-1134`) is
  a per-frame *id*-keyed open-addressing set, 512 slots, `note(id)` →
  `{inserted, duplicate, full}`. It answers "did this id hit-test twice
  this frame" and holds no rects and no memory across frames. A
  rect→id lookup is a different key, and "between frames" needs the
  stamp to mean *frame N−1* rather than *frame N*.
- **Query direction.** For each entry in THIS frame's ring, hash the
  rect against the previous frame's table. Same rect present, different
  id → the fact is true. The previous table is then overwritten by this
  frame's, one swap, no re-hash of history.
- **Tolerance is not optional.** Rects are floats; a layout that
  re-derives the same geometry through a different summation can differ
  in the last bits, and a bit-level compare would fire on frames that
  are stable for every practical purpose. So the comparison is
  *quantized*: compare the rect rounded to the same grid the device-pixel
  check (1b) uses. The two checks are one idea — **"is my geometry
  stable and on a pixel grid"** — and 1b supplies 1a's tolerance rather
  than being a separate feature. That is the reason to land them
  together.
- **Warn-once, never a per-frame flood.** The `warn_once` seam already
  exists and is the established idiom: `extern bool
  debug_ring_full_warned;` (`gui.h:22`) with `reset_warn_once()`
  re-arming it. A new `rect_id_warned` beside it, so the first
  instability prints and the frame count does not.
- **The honest limit.** This is a *debug* check, not a correctness
  guarantee: it can only see a rect that stayed put while its id moved.
  An id that changes *and* moves (a list item sliding one row down)
  changes its rect too, so it is invisible here — that case is not
  detectable from geometry alone and this design does not claim it.
  The check also only spans two frames, so a widget that appears and
  vanishes between them is not compared.

**Where it runs.** From the same one call site the ring uses — the
`note_debug_ring` path in `hit_test` — so it covers every widget and
every host-composed custom widget with no per-widget opt-in, which is
T8's whole argument for recording there rather than in the widgets.

### 1b. The "unaligned to device pixels" highlight

**The finding that shapes this half.** *The gui layer does not know the
device pixel ratio, and cannot be given it without a new seam.* Layout
runs entirely in ui units; the density move is the host's, applied as
`ChromeTheme::scaled(ui_scale_)` plus a matching font bake
(`theme.hpp:289-291`, and the playground does exactly this at
`main.cpp:231-234`). `GuiContext` has no scale member at all — a grep
for `scale` across `gui_context.hpp` returns nothing — and `ChromeTheme`
carries the *scaled metrics* rather than the *factor*, so the factor is
not recoverable from the theme either.

So the check is only answerable if the host tells the gui the ratio. The
proposal is one debug-scoped setter beside `set_debug_recording`:

```cpp
// Debug only. The device pixels per ui unit the host is presenting at
// (App::ui_scale(): 1.0 on an unscaled desktop, 2.75 on a phone).
// Default 0 = "not asked": the alignment highlight is not computed and
// not drawn. Read by nothing else in the gui.
void set_debug_pixel_scale(float scale);
```

**Why that default rather than 1.0.** A default of 1.0 would silently
claim "the device pixel is the ui unit", which is *wrong* on every
scaled host and would highlight correct geometry. Zero is the honest
default: it says nobody has told us, so we do not assert.

**What it draws.** An edge ribbon in a distinct theme face (the
overlay's own idiom: `draw_debug_overlay` already paints the accent
family for hot/active/focused, `debug_overlay.hpp:148-150`) around
every ring entry whose rect, quantized to the pixel grid, moves by more
than a sub-pixel sliver on any edge — i.e. a rect the renderer must
either blur or snap away from where the layout put it. Drawn from the
same `draw_debug_overlay` pass, so it costs nothing when the host never
calls the draw, exactly as today.

**Unverified and flagged.** Whether a given edge is *visibly* blurry
depends on the renderer's snapping, and this design does not assert a
threshold. The r2d renderer quantizes glyph snapping (`renderer2d.hpp:479-487`)
but the design has not established where quad edges snap or by how much,
so the "how far off counts as unaligned" constant is left for the
implementation to measure rather than guessed at here. That matches the
review's own instruction (§8) not to assert facts the review did not
establish.

## Part 2 — the drag-&-drop payload

### The gap, precisely

`libs/ui/CLAUDE.md:412` records it: DnD exists only inside the dock, and
apps cannot offer cross-widget drags (a palette → canvas drag is the
cited case). The dock's own tab drag, splitter drag and floating
tear-off are deliberately private — `TabDrag` and friends in
`shell.cpp:1559-1726` — and they stay private.

### The payload: `(type_tag, id, small fixed byte blob)`

```cpp
// What a drag carries. A value type with no pointer of its own, so it
// copies, compares and sits inline in the pointer track.
struct DragPayload {
    std::uint32_t type_tag = 0;              // what kind of thing this is
    WidgetId      source   = kInvalidWidgetId; // who started the drag
    std::array<std::byte, 16> blob{};        // the app's identifying bytes
};
```

- **`type_tag`** — an app-chosen constant, spelled with a small FourCC
  helper (`dnd_tag('W','I','R','E')`) so it reads in a debugger's watch
  window. There is **no registry**: the gui does not need to know the
  tags, a source and a target agree on a number the way they already
  agree on a label. A central registry would be global mutable state,
  which the ground rules forbid, and would also re-introduce a place for
  two apps' tags to collide.
- **`source`** — the `WidgetId` that called `begin_drag`. It is what
  lets a drop target refuse its own payload, and what lets a source
  recognise a drop it caused.
- **`blob` — 16 bytes, and that size is the design decision.** Sixteen
  bytes is the smallest power of two that covers both motivating cases:
  a palette item (one index, 4 bytes), a node-port pair (two
  `WidgetId`s, 16 bytes). It also holds a `vec4`, half a UUID, or an
  index+generation pair. **The payload identifies; it does not carry.**
  The app's actual data stays in the app's own table, keyed by the id or
  index in the blob — which is what keeps a *fixed* blob sufficient and
  is why there is no "large payload" variant to grow later. 32 bytes
  with padding, inline, no allocation.

### Why not egui's `Any`

The review's §8 rule is not to borrow from egui code that has not been
read, so this argues from the shape of the requirement rather than from
egui's implementation. A type-erased `Any` in C++ means `std::any` (or a
hand-rolled `void*` + type-id), and each of the properties the gui is
built on forbids one of its properties:

| The gui's contract | What `Any` does |
|---|---|
| No per-frame heap allocation in steady state | `std::any` heap-allocates anything past its small-string buffer, on every drag start |
| Fixed tables, caps that degrade loudly | an unbounded type-erased box, and a drop path that can fail to *construct* |
| Value types, inline storage, no lifetime contract | ownership of a type-erased object, with a lifetime contract the track would have to police |
| Deterministic, headless-testable | a payload whose contents depend on RTTI and on who registered the type |
| Comparable/printable for a debug overlay | opaque behind a type query |

A fixed inline blob is the opposite trade on purpose: it gives up
arbitrary payload *size* in exchange for the payload being a plain
comparable value, which is the only thing that can ride a per-pointer
track at zero steady-state cost and be asserted in a headless test
without a runtime type system. The 16-byte cap is not a limitation to
work around later; it is the constraint that makes the rest free.

### THE CRUX: why "the drop target is whatever is hot" is unavailable

This is the part of the design that is not obvious and is the reason the
doc exists, so it is stated before the API.

The hot claim is gated on the press owner:

```cpp
// gui_context.cpp:1220 — "capture as ever (only the press owner may be
// hot while a press is owned)"
if (inside && !track.cancelled && !blocked &&
    (track.active == kInvalidWidgetId || track.active == id) && ...)
```

A drag starts from a press, and the press owner is the drag *source*. So
for the whole duration of a drag, **the ordinary hot ladder cannot name
any widget other than the source** — deliberately. That rule is what
makes one physical tap click one widget, and what stops a drag from
lighting up every row it crosses. Any design that says "the target is
the hot widget under the pointer" is therefore wrong, and it is wrong
for a reason worth keeping.

Two ways out were considered:

**(a) Release the source's press claim when the drag arms.** Rejected.
`cancel_pointer` (`gui_context.cpp:880-899`) clears `active` *and* sets
`cancelled`, and `cancelled` blocks every gate until lift — so the
pointer would go inert for the rest of the drag and no target could
claim either. A narrower "drop the press, keep claiming" seam would fix
that, but it edits the per-pointer capture model, which the review's §9
"Do NOT change" list protects point-blank (#3: *the per-pointer
`PointerTrack` model: capture, the click floor, settled hover,
touch/mouse bridge, `cancel_pointer`*). It would also change drag
behaviour for every existing gesture, not just the new one.

**(b) A drag-mode target ladder that borrows the existing precedence.**
Proposed. It runs *only while a drag is in flight*, *only over widgets
that opted in*, and reuses the same precedence arithmetic the hot ladder
already uses (a strictly higher stratum beats a lower one whatever the
record order; within one stratum the later widget wins). Because it is
gated on a gesture mode that does not exist in a frame without a drag,
it cannot perturb any non-drag frame — the existing rules are
byte-identical in every frame the gui draws today, which is what §9 is
actually protecting. The source keeps its press claim, so it is never
stolen mid-drag (the same rule `active_fresh` already encodes: a carried
drag is capture and is never stolen, not even by a modal opening).

Note what the dock does today: it does *not* use a gui ladder at all.
`shell.cpp:1663` resolves the re-dock target with its own
`dock_hit(resolved, ptr.x, ptr.y, kDockDropBandPx)` over its own
geometry, and the tear-off case is resolved at release from the same
call. That is the reason the gap exists in `CLAUDE.md` — every app
hand-rolls this. This design generalises the answer rather than
copying the dock.

### Where it rides

`PointerTrack` grows **by appending only** — the idiom T9 already
established on `WidgetPaint` ("THE STRUCT GROWS BY APPENDING ONLY"), and
precedented inside `PointerTrack` itself by the scroll arm
(`gui_context.hpp:919-924`):

```cpp
// The scroll-arm claim ... Rides inside the track so the claim carries
// with the pointer - no separate lifecycle to keep honest.
const void* scroll_arm = nullptr;
std::uint32_t scroll_arm_layer = 0;
```

That comment is the specification for the DnD storage. A drag is
per-pointer (two fingers can drag two things), starts at the press,
carries to the release, and dies with the pointer — so it is a payload
plus a layer beside `scroll_arm`, not a registry and not a per-widget
side table. A widget that vanishes mid-drag cannot orphan it, because
it lives in the track rather than in the widget.

### The proposed API

```cpp
namespace ws::ui::gui {

// --- the source: once the drag has ARMED (past the theme's
// drag_threshold), every frame until the release. Re-calling with a new
// payload replaces the one in flight; the arm is the app's, exactly as
// the dock's tab drag arms at its own kTabDragPx.
void begin_drag(WidgetId source, std::uint32_t type_tag, DragPayload blob);

// Is a drag in flight on this pointer? (mouse-spelled default, as
// is_hot/is_active are.)
[[nodiscard]] bool drag_active(ws::input::PointerId pointer
                                = ws::input::kMousePointerId) const;

// The payload in flight, or nullptr. Null-safe like the debug ring's
// view: no drag is a null pointer, never a default-constructed lie.
[[nodiscard]] const DragPayload* drag_payload(ws::input::PointerId pointer
                                              = ws::input::kMousePointerId) const;

// --- the target: a drop zone calls this EVERY frame it draws, for the
// tag or tags it accepts. Opt-in, and the opt-in is what builds the
// candidate set the drag-mode ladder resolves over. Answers whether the
// in-flight drag is CURRENTLY over this widget at an acceptable stratum
// — the preview a drop zone highlights.
[[nodiscard]] DragHover accept_drag(WidgetId target, std::uint32_t type_tag);

// The drop itself: the payload that landed on `target` this frame, or an
// empty result. Answered on the RELEASE frame only, scoped by id as
// is_hot/is_active are, so a drop lands on exactly one widget.
[[nodiscard]] DragDrop drop_result(WidgetId target);
}
```

`DragHover` / `DragDrop` are small value structs (`bool over;`
`bool dropped; WidgetId source; std::uint32_t type_tag; DragPayload
payload;`) — the "answered by value, scoped by id" idiom every gui
accessor already uses. `drop_result` returning the payload *by value*
is the review's own spelling (`drop_result()` returning the payload) and
costs a 32-byte copy once per drop, which is not a steady-state cost.

### Escape, and the cancel path

A drag in flight must be cancellable, and Escape is the obvious chord —
which means it must arbitrate against `claim_esc`
(`gui_context.hpp:330`) rather than be a second Escape owner. Proposed:
a widget that is mid-drag calls `claim_esc` like any popup, and the
`end_frame` resolution gives the drag the win when one is in flight,
because a drag is the more specific gesture (the same precedence logic
the layer steal already encodes). Escape cancels the drag and *does not*
also close the popup under it. **Flagged as unverified**: the exact
ordering against the existing Escape resolution is the one behaviour
this design has not traced end to end, and the implementation should
measure it rather than trust this paragraph.

### The cost contract

Same shape as the ring, and pinned the same way — as observable state,
not as a promise:

- no drag in flight → zero work. The pointer is never armed, so no
  ladder runs; the only per-frame cost is the `active`/`scroll_arm`
  sibling check the track already does.
- a drag in flight → one payload copy at the arm, one target resolution
  per frame per *opting-in* widget. No allocation: the payload is
  inline in the track.
- the append-only `PointerTrack` growth is three words, in a struct
  that is already inline array storage sized by
  `InputFrame::kMaxPointers`.

Behavior/draw split, held: the gui owns the *state* (is a drag in
flight, over what, what landed where) and never the *picture*. The drag
ghost is the app's, drawn from `drag_payload()` in the app's own
behavior half — the gui does not grow a `drag_ghost_draw`, because a
ghost is a look and this lib does not choose looks.

### Tests a follow-up would add (not in T15)

- The ring: an id that moves while its rect holds is caught; an id that
  holds is not; two frames of the same geometry stay quiet after the
  first warn (warn-once re-arms only through `reset_warn_once`).
- The alignment highlight: off by default (`set_debug_pixel_scale(0)`
  draws nothing, and the overlay's early-out before it moves the layer
  still holds); a rect one half-pixel off the grid is flagged; a
  whole-pixel rect is not.
- The payload: a full drag from `begin_drag` through `accept_drag`'s
  hover to `drop_result` on release, driven with explicit `dt_seconds`
  frames and explicit pointer snaps through the r2d stub — the same
  deterministic discipline as the rest of the suite.
- The negative cases that matter most: a drop with **no** accepting
  widget lands nowhere; two simultaneous pointers drag two payloads
  without crossing; a source that vanishes mid-drag drops nothing
  rather than dangling; a tag nobody accepts never matches.
- The allocation gate (`test_ui_alloc_gate`) gets a lane: one drag from
  arm through release allocates nothing in steady state.

## What this deliberately does NOT do

- **No implementation.** T15 is the doc. No header, no source, no test,
  no CMake change.
- **No `Any`, no type erasure, no RTTI, no heap.**
- **No change to the dock's private DnD.** `TabDrag`, the splitter drag
  and the tear-off stay exactly as private as they are.
- **No change to the per-pointer capture model.** §9 #3 is not lifted
  here; the design was shaped specifically to avoid lifting it, and the
  one variant that would have needed it is recorded above as rejected.
- **No global payload registry, no tag authority.** Tags are a contract
  between a source and a target, the way labels already are.
- **No drag ghost, no auto-scroll, no reorder animation, no
  cross-window (OS-level) drag.** Those are app decisions or later
  stages.
- **No claim that any of the debug checks is a correctness guarantee.**
  1a sees only a stationary rect with a moving id; 1b's threshold is
  explicitly unmeasured.

## Decisions this needs signed off before implementation

1. **The 16-byte blob.** If a motivating real case needs more, the cap
   moves before the code does — not after, because growing it later
   changes the payload's size in the track.
2. **`set_debug_pixel_scale` as the only new non-debug seam.** It exists
   because the gui otherwise cannot answer 1b. If a future stage wants
   the ratio for real layout (not just debugging), that is a different
   and larger decision.
3. **Escape precedence for an in-flight drag**, which this design has
   proposed but not traced.

## Follow-up work this unblocks

The `libs/ui/CLAUDE.md:412` future-widget row closes when a follow-up
task implements the payload; the two debug checks close the debug-half
of the same row set. Neither is part of T15.