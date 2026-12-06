# T14: platform accessibility adapters — design note

Status: **designed and implemented headless; the two platform adapters are
compile-verified only.** Read "What was and was not run" before believing any
sentence below describes behaviour on a device.

## The shape

T7 published a semantic layer (`ws::ui::gui::SemanticView`) — every widget's
role, id, bounds, label and value, once per frame, borrowed pointers, both
switches off by default. T13 made prose focusable. Neither made the gui
*reachable* by a consumer that cannot see the pixels: a screen reader, a
switch-access client, an automation driver.

T14 closes that gap in three pieces, deliberately unequal:

| Piece | Where | Why it is separate |
|---|---|---|
| **The dispatch** (`src/gui/a11y_dispatch.{hpp,cpp}`, `ws_ui_gui`) | platform-free core | The only piece that DECIDES what an action means. Headless, no COM/JNI, fully tested by `test_ui_a11y`. |
| **The adapters** (`src/platform/a11y_uia.cpp` Windows, `window_android.cpp` + `android/WsUiActivity.java`) | platform TUs | Translate their platform's vocabulary in and out. Thin; no policy. Cannot be built into a headless binary at all. |
| **The shell seam** (`App::install_accessibility`, `window.h`'s `install_accessibility`) | the shell | Wires 1 and 2 together once per app and drives them from `main_loop`. |

The dispatch is the part that matters, and it is the part that ships tested.
The adapters are deliberately "verified by compiling": a UIA provider can be
built on this machine (COM is in the Windows SDK the MSVC toolchain already
carries) but it cannot be *exercised* without a real screen reader attached to
a real window; the Android bridge cannot even be built outside an NDK
toolchain.

## The one rule: the adapter never sets gui state

A click is not `set_focus(id)` plus "pretend it activated". It is the same
pointer press and release a finger would make, written into the same
`ws::input::InputFrame` the platform layer fills from raw input, which the
shell hands `GuiContext::begin_frame`.

So hit-testing, capture, the click floor, settled hover, focus-by-press, the
disabled scopes and the modal veil apply to an accessibility activation
exactly as they apply to a real one. The one audited path is the only path,
and nothing in the gesture model grows a second door. The alternative — an
adapter calling into the context — would give the a11y branch rules the
pointer path never agreed to, and would make "did a screen reader just
activate the OK button" unanswerable by the same test that answers "did the
click".

`test_ui_a11y` proves this from the other side: a queued click aimed at a
DISABLED row does nothing, and one aimed at a row under the modal veil does
nothing. Neither case has any a11y-specific code in it. That is the point.

## Action dispatch

Four actions (`A11yAction`): `click`, `focus`, `set_value`, `set_text`. Each
is a tiny program over frames, one phase per frame, one action at a time, the
queue serialising them. That serialisation is the determinism story: two
actions in one burst compose in a fixed order, and a test replays the whole
sequence by advancing frames.

| Action | Frames | What the frames write |
|---|---|---|
| `click` | 2 | press at the row's centre; release there |
| `focus` | 2 | press at the row's centre; release **one pixel above the row** |
| `set_value` | 2 | press at `bounds.x + width * clamp(value)`; release there |
| `set_text` | 4 | press at the row's centre; release there; Ctrl+A held + `A` pressed; the codepoints |

### Why the focus action releases *outside* the row

This is the one non-obvious decision in the dispatch, and it is the reason the
focus action can be an input write at all.

A focus action must move the focus **without activating**. The tempting
spelling is the touch entry's `cancelled` flag — `touch_up(id, x, y,
cancelled=true)` reads exactly like "the OS aborted this, never a click", and
`ws::input` does carry the bit (`TouchPoint::cancelled`, documented as "the OS
aborted it (never a click)").

**It does not work, and the reason is worth recording because it looks like a
bug in `ws::input` rather than a design boundary:** `PointerView` has no
`cancelled` field, and `gather_pointers` does not forward one. The bit rides
`TouchReleasedEvent::cancelled` for the *application's* `on_event` — the
platform layer sets it, `window_android.cpp`'s `touch_end` comment says so
explicitly ("`cancelled` marks an OS-aborted gesture; the release edge still
fires and the gui release rules treat it like any release - inside clicks,
outside clears") — and the gui's release rules compute `part.clicked = inside`
with no cancelled test at all.

So on the wire today, **an OS-cancelled gesture clicks.** That is a real gap
in the gesture model (an Android palm-reject currently activates whatever the
finger was over), it is not this task's to close, and the honest thing is to
say so rather than to describe a mechanism that does not exist.

What the dispatch uses instead is a rule the gui already has and already
documents (`gui_context.cpp`, press-to-focus):

> *"a press on a focusable that slips off without clicking keeps the focus it
> took [at the edge]"*

So the focus action presses inside the row — `state()` latches the focus from
the press edge — and lifts one pixel above it, which is outside the row's
half-open rect and therefore not the row's own release. `part.clicked = inside`
is false, `track.active` clears, and the focus the press took stays. Same
audited path a finger that drifted off a row takes.

The release is *also* marked cancelled on the wire, because that is the honest
description of the gesture and the event layer and the ImGui bridge both read
it correctly. It just is not what suppresses the click.

### Why the touch table and not the mouse

`mouse_present` is the platform's statement that a real mouse exists, and it is
held state `next_frame()` keeps. Writing it true to deliver one synthetic click
would give a touch-only device a permanent hover that never clears, and the
lie would outlive the click. The touch table is where the rest of the gesture
model already lives, so an activation rides it and nothing else.

The press rides the primary-touch bridge along with it (`mouse_down[0]` /
`mouse_pressed[0]` mirror it, which `ws::input` tests), but `mouse_present`
stays false, so `gather_pointers` lists the mouse zero times and the gui sees
the activation exactly once. `test_ui_a11y` pins this.

### Why a fraction, and not a value

`A11yRequest::value` is a fraction of the node's bounds, not a numeric value,
because the semantic layer publishes no numeric range for a slider — it has no
field to put one in, and T14 does not change a shipped layer's public API to
add one. So the adapters report a slider's range as the normalized 0..1 (UIA's
`IRangeValueProvider` with minimum 0 / maximum 1; Android's `RANGE_INFO` the
same) and dispatch what they are given.

**This is the one place the adapter's answer is weaker than a native one's**: a
screen reader cannot read "37.5% of 0..100", only "38% along the track". It is
sufficient for set and for a coarse range report; unblocking the full answer
means adding a `range` field to `SemanticNode`, which is a T7-layer change with
its own review, not a T14 one.

### Why the request owns its bytes

`A11yRequest::text` is a fixed 512-byte array copied at queue time. Actions
arrive on an adapter's thread and may wait in the queue across frames, so
nothing borrowed may survive into the frame that consumes it, and the frame
thread must not touch a platform string. 512 is the same cap
`SemanticNode`'s arena answer uses; an adapter's string past it truncates and
the field reads short rather than crashing.

## Concurrency

Two threads touch this class, and the split is explicit:

- **The frame thread** owns the program counter (an `std::atomic<Phase>`, read
  lock-free by `busy()`), the running request, and every frame write. `apply()`
  takes the mutex for the *claim* alone — a request is moved out of the queue
  under the lock, and the lock is dropped before a single frame write. An
  earlier draft claimed unlocked while `queue()` locked; that was a real data
  race, caught by drawing the two call sites side by side.
- **Any adapter thread** may `queue()` (it locks) and may read the mirrored
  table through `lock()`, which returns a `std::lock_guard` so a whole walk is
  one locked section. A table observed in two locked halves can change between
  them, which is why the lock is exposed rather than hidden in each accessor.
- **The shell's frame loop** calls `publish(gui.semantics())` and
  `apply(gui.input())` once per frame. `publish` runs outside any gui frame, so
  the layer's table is the last frame's entirely settled one.

`busy()` is one relaxed atomic load, never a lock: a hint an adapter polls must
not block on the frame thread's mutex.

### The frame is the shell's accumulator

An activation spans frames, so it lands in the same `InputFrame` object the
platform reuses — `next_frame()` between frames, exactly as `App::main_loop`
drives it. This is not a detail: `touch_up(id, ...)` is a no-op for a contact
its frame never saw (`find_touch` returns -1), so a release written into a
fresh frame would find nothing and a press-shaped action would never complete.
The first version of `test_ui_a11y` built a fresh frame per phase and every lift
silently wrote nothing; the harness now keeps one `InputFrame` per program.

A lifted contact rides its release frame and only the *next* `next_frame()`
compacts it out. The suite advances past it accordingly.

### Determinism and the test hook

Nothing on the dispatch path reads a clock, a thread, or a device. `apply()` is
a pure function of (the queue, the program counter, the frame) — so a synthetic
activation is an `InputFrame` write, a headless test builds the same frame an
 adapter builds, feeds `begin_frame` with it, and asserts the widget answered.
That is `test_ui_a11y`'s whole second half, and it needs no window, no renderer
and no platform.

The frozen programs run at `dt_seconds = 0` on purpose: the strongest available
statement that an activation cannot be "too fast to land".

## The adapters

### Windows: UIA (`src/platform/a11y_uia.cpp`)

- `install_accessibility` subclasses the GLFW HWND (`SetWindowSubclass`) and
  calls `UiaReturnRawElementProvider` from the subclass proc, so UIA asks us
  for the tree when a client appears and never polls when one does not.
- A fixed pool of providers is stamped per `publish()`: one
  `IRawElementProviderSimple` + `IRawElementProviderFragment` +
  `IRawElementProviderFragmentRoot` per node, with the widget's `WidgetId` as
  the UIA runtime id (an index is not stable across frames; an id is the only
  thing a client can hold on to).
- Supported patterns: `IInvokeProvider` (click), `IRangeValueProvider` with
  minimum 0 / maximum 1 (set_value), `IValueProvider` on a text field
  (set_text), and fragment `SetFocus` (focus).
- Structure and focus changes raise `UiaRaiseAutomationEvent`, so a client does
  not re-walk the whole tree on every frame change.
- No Windows type appears in any public header: the pool, the subclass proc and
  the COM glue are file-local to that one TU.

### Android: AccessibilityNodeProvider

- `WsUiActivity.java` installs an `AccessibilityDelegate` whose
  `AccessibilityNodeProvider` answers per-node queries. `VirtualViewId` is the
  `WidgetId` hashed into the virtual-id space.
- Bounds are the node's own rect, which is framebuffer pixels; the delegate
  converts through the window's density (the same conversion the theme's
  `scaled()` uses) — `AccessibilityNodeInfo` wants screen pixels.
- `performAction` (`ACTION_CLICK`, `ACTION_FOCUS`, `ACTION_SET_PROGRESS` via
  the 0..1 range, `ACTION_SET_TEXT`) queues one `A11yRequest` through the JNI,
  which is the same pattern the IME bridge already uses.
- The Java base is packaged with every APK; an App Activity with extra Java
  behaviour subclasses `com.ws.ui.WsUiActivity`.

### The shell seam

`App::install_accessibility(gui::GuiContext&)` enables semantics on that
context, stores an `A11yBridge` (lazily allocated — an app that never installs
owns nothing) and forwards to the host, which is where the platform adapter
meets it. `main_loop` then, right after `gui_input_.next_frame()`:

```cpp
bridge_->apply(gui_input_);      // this frame's activations, before any widget
// ... gui_.begin_frame(gui_input_) etc ...
bridge_->publish(gui_.semantics());   // after end_frame: a settled whole frame
```

`apply` before `begin_frame` is the whole rule — an activation must be part of
the frame's own edges, not a mid-frame injection. `publish` after `end_frame`
is the mirror: the semantic table is complete and settled, so an adapter
answering an OS query sees one coherent frame rather than a half-built one.

## What was and was not run

**Run and asserted (910 assertions, `ctest -R ui_a11y`):**

- The dispatch's whole program: press/lift coordinates for all four actions,
  the focus action's outside-the-row release, the set_value clamp and its
  lift-lands-where-it-pressed contract, the four-phase set_text, the UTF-8
  decode and its truncated-sequence replacement, the queue's serialisation and
  its full-queue warn-once through gui.h's shared seam, `publish` copying
  labels into owned storage that survives the next frame, and an empty frame
  publishing an empty table.
- The same activations through real `GuiContext` frames and real widget calls:
  a click activates a button on its lift frame (and once), a focus moves the
  focus and activates nothing, a set_value snaps the slider to 0.75 across a
  120-px row, a set_text replaces the field's buffer, and both a DISABLED row
  and a row under the modal veil refuse an activation with no a11y-specific
  code involved.
- The interaction with an app's real input: a frame the platform populated with
  a contact, a held key and typed codepoints passes through an idle bridge
  byte-for-byte.

**Compile-verified only, never executed against a platform:**

- `src/platform/a11y_uia.cpp` — built by MSVC against the Windows SDK's
  `uiautomationcore` / `uiautomationcore.h`. No screen reader was attached, no
  HWND was subclassed at runtime, no UIA client queried the tree, no
  `UiaRaiseAutomationEvent` was observed. **No claim is made that the provider
  answers Narrator, NVDA or Inspect correctly.** The compile proves the COM
  spellings and the interface tables, nothing more.
- `window_android.cpp`'s node bridge and `WsUiActivity.java` — **not compiled
  at all** on this machine (no NDK / no Android SDK in the toolchain that built
  this). The Java is reviewed by eye against the IME bridge's existing pattern;
  the JNI spellings are unverified even at compile level.
- The `App::install_accessibility` seam itself is exercised by no test — it
  needs a window — but the two calls it forwards to are the ones the suite
  covers.

**Explicitly not tested anywhere, on any platform:** keyboard-only focus
navigation into the semantic tree (gamepad mapping is still open in the
workspace), MSAA, and any behaviour that requires a real assistive technology.

## Known limits

- `set_value` is a fraction of the node's bounds, not a numeric value — see
  above.
- An OS-cancelled release clicks today (the `PointerView` gap). The dispatch
  does not rely on it and works around it; the gesture model still has the bug.
- The UIA provider reports one flat fragment tree. Grouping/containers are not
  published (T7 publishes the containers' children and deliberately not the
  containers).
- The adapters report no live-region, no announcement channel, no
  `NotificationProcessing`. A toast is visible in the tree; it is not announced.
- 512 nodes and 8 KiB of label/value text per frame, matching `SemanticNode`'s
  own caps. A bigger frame truncates and warns once, never silently.