# UI Task — Sparse per-widget style override (T12)

Status: **DESIGN ONLY — reviewed before any code lands.** This document is
T12's whole deliverable. The task is explicit: *"Write the design first (in
`docs/`), get it reviewed before coding."* Nothing here is implemented, no
header changed, no widget changed, and the acceptance bar below is a
reviewed design rather than a green suite. Every fact in §2 was measured
against the tree at `264bf7804` (T11) rather than estimated.

The premise: `ws::ui` is a library, and an app must be able to restyle
**one widget** — or one *class* of widget — without forking. egui answered
this with `crates/egui/src/widget_style/mod.rs`: per-widget `ButtonStyle`,
`CheckboxStyle`, `TextEditStyle`, `SeparatorStyle`, a `WidgetState`, and a
`StyleProvider` keyed by class names. `ws::ui::gui`'s current answer is a
local `ChromeTheme` copy plus a field write (the idiom at
`widgets_basic.cpp:425`, "a local theme variant, never a mutation").

---

## 1. The problems, separated

The idiom bundles three distinct complaints, and they have different
fixes. A design that answers only one of them will be wrong for the
other two — which is why the task's own framing ("That copies a large
struct per override") is only a third of the story.

**(a) API vagueness.** "Copy the theme and write a field" is not a
contract. It says nothing about which fields are safe to write, what a
skin is supposed to override instead, how a caller finds out that it just
fought `apply_accent`'s derivation, or how an override interacts with
`scaled()`. There is no single place a reviewer can look.

**(b) Mechanical cost.** It is not free, but it is not what the task's
framing suggests either. Measured on MSVC /O2 x64:

    sizeof(ChromeTheme)      = 264 bytes
    trivially copyable       = yes      (it is an aggregate of literal types)
    alignof                  = 8

So the idiom today is a 264-byte trivially-copyable move, roughly 33
eight-byte stores, **on the stack** — never an allocation, never a
pointer chase. That matters for the alloc gate (`test_ui_alloc_gate`
counts only heap): the idiom is already invisible to it. The cost is real
but bounded, and §2.1 shows where it stops being negligible.

**(c) The consistency question, which is the real one.** `apply_accent`
derives `control_on`, `control_pressed`, `control_hovered` and
`control_disabled` from one accent so that the theme's checked pairs stay
checked. A caller that writes a face on a local copy has **silently
stepped outside that derivation**, and nothing tells it — not the
compiler, not a warning, and not `contrast_failures`, which the caller
never runs over the copy.

This is not a hypothetical about the future. The census (§2) finds **two
face writes in the tree today**, and they are the app's most consequential
skin: `ui_painters.hpp:47-48` re-skins the *primary action* by writing
`control_bg = theme.control_on` and `control_hovered = theme.accent_hover`.
That is precisely `apply_accent`'s pair, overwritten by hand, and nothing
checks it — the derivation it steps outside is the one thing in the theme
that was supposed to keep those two faces honest together. So the hole
already exists; the sparse override just makes it easier to fall into.
A design that closes it is worth more than saving 264 bytes, and closing
it first is worth more than either.

## 2. What the repo actually overrides — the census

A design should be shaped by the demand, not by egui's field list. So
before proposing anything, this counted every local `ChromeTheme` copy in
the tree (`git grep` at `264bf7804`) and every field written on one:

- **19 local `ChromeTheme` declarations** in real source — **18 in app
  code across six apps**, **1 in the library** (`widgets_basic.cpp:425`) —
  and **127 in test fixtures**. The fixture population is excluded from the
  field census below, and §2.1 of this note explains why that exclusion is
  the whole accuracy of the number.
- Of those 19, **six are not overrides at all** and separating them is
  most of the accuracy of this count: `bounce:584`, `playground:194` and
  `ui_gallery:1455` are an app's own theme member initialized from
  `kDefaultChrome`; `ui_style.hpp:200` is a *factory* (`accent_chrome`,
  which is the pattern this design generalizes); `shell_example:396` is a
  per-frame `scaled()` derivation; `circsim_editor/main.cpp:656` is the
  app assembling its own base theme, writing only equipment the factory
  cannot carry (`painters`, the three loaded font pointers).
- That leaves **13 override sites** — copy a base, then write a field —
  carrying **15 field writes**, and that small number is the document's
  core finding:

| field | writes | what the callers use it for |
|-------|-------:|-----------------------------|
| `text` | 9 | a dimmed or secondary-quiet text rung — `side_panels.cpp:150` (`dimmed.text = gui::dim(theme.text, 0.7f)`), `:166` (`section.text = theme.text_secondary`), `chatter/main.cpp:522` |
| `font` | 4 | a body face swapped for the mono or strong face — `side_panels.cpp:2763` (`code_theme.font = ed.font_mono`), `chatter/main.cpp:525` (`sender_theme.font = &font_strong_`), the library's own `widgets_basic.cpp:426` |
| **faces** (`control_bg`, `control_hovered`) | **2** | the primary action, re-skinned accent-on-accent — `ui_painters.hpp:47-48` |
| everything else | 0 | |

**Two findings, and the second is the one that matters.**

1. **The demand is two fields plus one borrowed object, and a name
   mismatch the task's sketch hides.** Of the seven fields the task's
   pseudocode proposes
   (`face`, `face_hover`, `face_pressed`, `text`, `border`, `radius`,
   `border_width`), only **`text` has real callers (9)** — and no field of
   that name has any, because `ChromeTheme` spells the control faces
   `control_bg` / `control_hovered` / `control_pressed`. A reviewer reading
   the sketch would conclude the struct's face block is ready to ship; the
   census says those three names do not exist, and the two sites that do
   write a face write the ones under different names. Either the struct
   adopts `control_*` (and stops being a port of egui's names) or it keeps
   egui's names and needs a rename layer nobody asked for.
   That is not a reason to ship fewer fields for ever, but it is a reason
   not to *design* around the sketch, and a reason to be explicit with the
   reviewer about which parts are demand and which are proposal.
2. **`font` is a quarter of the demand and it is not a "style" at all in
   the task's sense.** The pseudocode `StyleOverride` has no font field.
   A design that ships only `{face, face_hover, face_pressed, text, border,
   radius, border_width}` answers *none* of the `font` quarter, and the
   `font` quarter cannot be expressed as a color or a float — it is a
   borrowed object, exactly like the theme's own four font pointers.

   The rest of §5 is shaped by this: the struct must carry a borrowed
   object alongside its value fields, which is a different shape from
   egui's per-widget style structs and is the reason this design is not
   simply a port of `widget_style/mod.rs`.

This also exposes a bug-shaped detail in the idiom worth recording: a
caller that writes `section.text = theme.text_secondary` gets a rung the
theme *checks* (3:1 against panel/control/bar), but a caller that writes
`dimmed.text = dim(theme.text, 0.7f)` has built a color **no contrast
pair checks**. Five of the nine `text` writes in real source do exactly
that (`results_panel.cpp:2765` at 0.45, `side_panels.cpp:150` at 0.7,
`results_panel.cpp:2715` borrowing `toast_warning`,
`side_panels.cpp:3040` dimming `danger`/`toast_warning`/`toast_info`, and
`side_panels.cpp:3067` calling `success_color`). §6 makes that
addressable instead of silent.

*(Census hygiene, which is the whole accuracy of the numbers above.
Including the 127 fixture copies would make it **60 writes** rather than
15 — and it would invert the finding rather than merely inflate it: the
fixtures write **40 `font` fields** (a `fonted`/`fontless` theme pair is
the standard fixture setup, and `test_ui_atoms` alone accounts for most of
them) against 4 in real code, so `font` would read as 73% of the demand
instead of 27%. Everything above is restricted to `apps/*/src` and
`libs/ui/src` — the code that actually runs. Two mistakes this census made
and corrected, recorded because the second one is the interesting failure
mode: the first draft counted *all* copies including fixtures and
underestimated `text`'s share in the other direction; and it classified a
base-theme initializer as an override, which is how it came to report
"zero face writes" while a re-skinned primary button sat two files over in
`ui_painters.hpp`. Both times the error came from grepping a syntax and
believing the count, rather than reading each hit to see what it was.)*

## 2.1 Where the mechanical cost stops being negligible

264 bytes is fine once. It is not fine **per widget per frame**, which is
what an immediate-mode gui does — a ten-row panel that wants a quiet
section header pays ten copies. That is the shape the task is right to
worry about, and it is why §5's recommendation is a *variant table* rather
than a per-call resolver: the copy count becomes the number of distinct
styles on screen, not the number of widgets.

## 3. The constraints, restated exactly

The task sets four; the repo adds four of its own. All eight hold for the
recommendation, and each is called out where it bites.

1. **No allocation.** Applies to the steady frame. (A theme copy is a
   stack move today, so this constrains the *resolver*, not the idiom.)
2. **No virtuals.** `ChromeTheme` is an aggregate of literal types and
   `kDefaultChrome` is `constexpr`; both must survive.
3. **Painters still receive `const ChromeTheme&`.** This is the hard one.
   `WidgetPainters`' rows all take `const ChromeTheme&` (frozen since T3's
   seam), and every composed widget calls `paint(theme, row, ...)`. So
   **whatever an override resolves to must BE a `ChromeTheme`** — not a
   view, not a proxy, not something convertible to one. A "lightweight
   view over the base theme" (the task's first proposal) cannot be passed
   where `const ChromeTheme&` is required without deriving from it, and
   deriving from it brings its own copy.
4. **`contrast_failures` must still be able to check overridden faces** —
   either a new checker entry point, or an explicit statement that
   overrides are the caller's responsibility. §6 does the first and
   records the second as a fallback.
5. *(repo)* **No third-party header under `libs/*/include/`.** A
   `StyleOverride` is `std::uint32_t`/`float`/pointer — trivially clean.
6. *(repo)* **New public APIs return `ws::core::Result`/`Status` where
   they can fail.** A theme overlay itself cannot fail, so it does not
   return one; the checker returns a plain vector, like
   `contrast_failures` does today. `ThemeData`'s persistence is the only
   part that would.
7. *(repo)* **Frozen painter signatures.** Nothing in §5 touches a row's
   type. This is a header-and-data change plus one accessor set.
8. *(repo)* **`scaled()` must stay honest.** Whatever the theme carries
   must survive `scaled(ui_scale)` with px scaled and switches carried.
   §5.4 shows why this rules out a pointer-to-override inside
   `ChromeTheme`.

## 4. Candidate shapes

### A. A helper that returns a lightweight view over the base theme

    StyledTheme v = themed(base, ov);   // "view"

A view cannot satisfy constraint 3: the painter rows take
`const ChromeTheme&` and a distinct view type is not one. Making it one
by inheritance (`struct StyledTheme : ChromeTheme`) is legal but is a
fortune-cookie trick: the base subobject still holds 264 bytes of data,
so the copy has not been avoided, and `contrast_failures(const
ChromeTheme&)` now silently accepts a `StyledTheme` where it cannot tell
what was overridden. **Rejected for constraint 3, and for hiding the
override from the checker.**

### B. A `ChromeTheme` field pointing at a caller-owned `StyleOverride`

    struct ChromeTheme { ... ; const StyleOverride* overrides = nullptr; };

This is what constraint 3's "same lifetime rule as `painters`" hints at,
and it is the shape the painters/fonts/strings pointers already use. It
fails in three places:

- **Every face read is an inline field read.** `ChromeTheme`'s whole
  contract is "widgets take a `const ChromeTheme&` and read it inline".
  Turning `control_bg` into a resolved value means turning ~28 field
  reads into ~28 conditional calls across ~20 widget files — the
  opposite of the current per-read cost, for a design whose win is
  copying less.
- **`scaled()` cannot reach it.** `scaled()` returns by value and copies
  the pointer as-is (the `painters` rule). A `radius_control` override
  of 6 px would NOT scale to 12 px at ui_scale 2. That is a silent
  geometry bug, and it is the exact class of bug the repo has been bitten
  by before (the M10 `dim()` top-byte mistake; the T9 focus-snapshot
  dead zone).
- **It doubles the source of truth.** A widget reading `theme.control_bg`
  vs a skin reading `theme.overrides->control_bg` can disagree, and the
  frozen painter signature means both spellings stay live.

**Rejected.** The pointer-in-theme seam is right for *equipment* the theme
cannot own (a font, a painted look, a dictionary of words) and wrong for
*values* the theme already holds inline.

### C. Materialization at a named variant, not at a call site

Keep `ChromeTheme` a plain aggregate — no new member, no new indirection,
no accessor migration — and give the caller a way to build a small,
named, **resolved** theme from a sparse description:

    StyleOverride quiet{.text = dim(base.text, 0.7f)};  // sparse, sentinel-defaulted
    ChromeTheme v = themed(base, quiet);   // one 264-byte copy, at setup

The copy still exists, but it happens **where a variant is declared**, not
inside a widget call, so a frame with ten widgets wearing one style pays
one copy instead of ten. This satisfies constraint 3 by construction (a
resolved theme *is* a `ChromeTheme`), keeps the frozen rows untouched,
and gives `contrast_failures` a single honest place to look (§6).

**Recommended.** §5 is its shape.

## 5. The design

### 5.1 `StyleOverride` — sparse, POD, constexpr, stack-only

    // theme_override.hpp
    namespace ws::ui::gui {

    // The "field is not part of this override" sentinel. Defined as the
    // maximum uint32 rather than 0, because 0 IS a valid color
    // (fully transparent) and a caller must be able to ask for one.
    inline constexpr std::uint32_t kNoFace = 0xFFFFFFFFu;

    struct StyleOverride {
        // --- faces -------------------------------------------------
        // NAMED AFTER ChromeTheme's OWN FIELDS, deliberately. The task's
        // sketch spelled these `face`/`face_hover`/`face_pressed`, and no
        // field on ChromeTheme is called that (they are control_bg,
        // control_hovered, control_pressed). An override the caller already
        // knows how to write is the whole point, so the names follow the
        // theme rather than egui's vocabulary - one more reason this is
        // not a port of widget_style/mod.rs. Each is "the face this class
        // uses"; a sentinel means the base theme's own face carries.
        std::uint32_t control_bg     = kNoFace;  // the resting control face
        std::uint32_t control_hovered   = kNoFace;
        std::uint32_t control_pressed   = kNoFace;
        std::uint32_t text         = kNoFace;
        std::uint32_t border       = kNoFace;
        // --- metrics ------------------------------------------------
        // Negative means "not set", the rule already spelled by the
        // radius_* role fields in ChromeTheme and read through their
        // accessors. Reusing that sentinel is deliberate: one rule, not two.
        float radius      = -1.0f;
        float border_width = -1.0f;
        // --- faces that are loaded objects, not values ---------------
        // A quarter of the repo's real overrides (4 of the 15 field
        // writes) — and the half the task's pseudocode has no field
        // for. A raw Font* rather than a uint32: a sentinel
        // cannot express "no override" and "use the base's null"
        // without inventing a fake address, and the theme already
        // borrows these pointers.
        const r2d::Font* font         = nullptr;  // null = no override
        const r2d::Font* font_strong  = nullptr;
        const r2d::Font* font_small   = nullptr;
        const r2d::Font* font_mono    = nullptr;
    };
    }

Design notes:

- **Sentinel choice matters.** `kNoFace = 0xFFFFFFFF` rather than 0
  because alpha-0 is a legitimate override (a border-free frame). The
  negative-float convention for metrics is already the struct's own
  (`radius_control = -1.0f`, read through `control_radius()`), so a
  second sentinel rule would be the actual bug.
- **No `std::uint64_t` masks, no `std::bitset`, no enum class per
  field.** A sentinel-defaulted POD keeps the struct `constexpr`-friendly,
  trivially copyable, and aggregate-initializable with designated
  initializers — `StyleOverride{.control_bg = theme.danger}`, which is the
  spelling a caller reads, and reads exactly like the idiom it replaces.
- **Trivially copyable, so it can live in a caller's static storage or a
  fixed array beside its variants without any allocation machinery.**
  Measured on MSVC /O2 x64: **64 bytes** (five uint32 + two float = 28,
  padded to 32 for the pointer block, then four pointers). Trivially
  copyable, an aggregate, standard-layout — so it stays usable in a
  `constexpr` variant table and `static_assert`-able.
- **The font fields are NOT part of the "style" `StyleOverride`** in the
  sense the task meant, but they have to be, because they are a quarter of
  the repo's real overrides and the pseudocode's seven value fields cover
  none of them. §5.3 handles the resulting JSON question.

### 5.2 `themed()` — the one resolver

    // Returns a resolved theme: the base, with the override's set fields
    // applied. Pure, allocation-free, and safe to call at any time.
    [[nodiscard]] constexpr ChromeTheme themed(const ChromeTheme& base,
                                               const StyleOverride& ov);

It is `constexpr` because both inputs are literal types — a static
variant table can be built at compile time the way `kDefaultChrome` is.
`constexpr` also means it can be `static_assert`ed, which is the cheapest
possible contract.

What it does, field by field: for each face, `ov.control_bg != kNoFace ?
ov.control_bg : base.control_bg` (and likewise for `control_hovered`,
`control_pressed`, `text`, `border`); for each metric, `ov.radius >= 0.0f
? ov.radius : base.radius_control()` — note it writes the *resolved
accessor value*, not the raw sentinel, so a variant built from a theme
whose `radius_control` was itself -1 inherits `corner_radius` correctly
and later `scaled()` sees a real number, not a sentinel. That is the one
place the sentinel has to be "consumed", and consuming it here is what
makes §5.4 work.

Same-name convention means `themed()` reads as a per-field spine — one
`?:` per field, in declaration order — which is also why the struct can
never add a field that `themed()` does not cover: a new field with no
`?:` would silently never apply, so the two must be edited together, and
the `static_assert` set in §7.2 is what catches it.

### 5.3 The variant table — where the copy count is actually saved

The resolver is the API; the *pattern* is what makes it cheap. A caller
declares its variants once and indexes them:

    // In the app's setup:
    const ChromeTheme quiet   = themed(base, StyleOverride{.text = dim(base.text, 0.7f)});
    const ChromeTheme section = themed(base, StyleOverride{.text = base.text_secondary});
    const ChromeTheme code    = themed(base, StyleOverride{.font = font_mono_});
    // The one face override the repo has, converted (ui_painters.hpp:46-49):
    const ChromeTheme primary = themed(base, StyleOverride{
        .control_bg = base.control_on, .control_hovered = base.accent_hover,
        .text = base.text_on_accent});

    // Per frame — no copy, no resolution, just a choice:
    gui::text_wrapped(layout, section, title);

For the repo's 15 existing field writes across its 13 override sites (12 in
app code, across two apps — `chatter` and `circsim_editor` — plus the
library's own), this is a mechanical, pixel-identical rewrite, with one
exception worth naming because it is the reason the design exists at all:
`ui_painters.hpp:46-49` writes three fields today and is the repo's only
face override, so converting it is not just fewer copies — it moves the one
unchecked pair in the tree into something `override_failures` can read.
For a caller with genuinely dynamic variants (priorities, severity), the
resolver is still per-call and still only one copy — which is the same
cost the idiom pays today, never more.

**A named-variant helper for the common case.** Most callers do not want
a table; they want "the theme, but this row is quiet". One thimble:

    // A borrow-scoped override: the override's own storage is the
    // caller's, and the returned theme borrows nothing from it.
    [[nodiscard]] constexpr ChromeTheme quiet_text(const ChromeTheme& base);

`themed()` covers everything; the thimbles are convenience, not API
surface. They should NOT be added unless the census shows the same
override recurring — and the census (§2) shows `text = text_secondary`
exactly twice, which is the case for one of them but a thin one.

### 5.4 What `scaled()` does, and why it now works

Nothing. A variant is a `ChromeTheme`, so `variant.scaled(app_scale)`
just works — including a radius the override set, because `themed()`
already consumed the sentinel and left a real number behind. (This is the
concrete reason §4B is rejected: a pointer at the override would have
left the sentinel raw and `scaled()` would have carried `-1.0f` into a
pixel.)

One rule to record: **scale the variant, not the override.** An app that
builds a variant at ui_scale 1 and then scales it is correct; an app that
tries to scale a `StyleOverride` has to define what `radius` means at a
different density, and the answer is "call `themed()` again" — which is
the resolver's job, not the override's.

### 5.5 What this does NOT do

- **No per-widget `Style` structs.** No `ButtonStyle`/`CheckboxStyle`
  parallel to egui's `widget_style/mod.rs`. Those are a second source of
  truth for a set of fields the stock theme already centralizes, and the
  census says faces have one caller. A per-widget style set is the
  right answer to a demand this repo does not have.
- **No class-name provider.** egui's `StyleProvider` is a lookup by
  string class, which needs a map (allocation or a fixed table with a
  name compare) on every read. The variant table above is the same
  capability with the lookup moved to where it is free — the call site.
- **No change to any painter row, any frozen signature, or any widget.**
  The whole design is one new header, one resolver, and call-site edits.
- **No theme JSON, not yet.** A `StyleOverride` in `ThemeData` would need
  a schema and migrations, and §2 says the demand is in app code, not
  theme files. Recorded as the follow-on, below.

## 6. The contrast question — the part that actually matters

Constraint 4 gives two options. Both are worth something, so the design
does the first and records the second.

**(i) A checker entry point.** `contrast_failures` today reads the theme's
own faces and checks them. Add the overload that checks a variant:

    // The pairs a StyleOverride can affect, checked against the base
    // theme's backgrounds. Empty = the variant is as honest as its base.
    [[nodiscard]] std::vector<ContrastFailure> override_failures(
        const ChromeTheme& base, const StyleOverride& ov);

It reuses the existing pair table's structure (the same `Pair` array and
the same `contrast_ratio`) and adds the pairs the override actually
touches:

- `ov.control_bg` against `panel_bg` / `control_bg` at **3:1** — the
  WCAG 1.4.11 "identify the component" ratio, exactly the class
  `control_on` is checked in. A caller who paints one button green has
  moved a state-carrying face and owes the same ratio.
- `ov.control_hovered` / `ov.control_pressed` are **exempt**, like every
  hover rung in this theme: the pointer is the indicator.
- `ov.text` against `panel_bg` / `control_bg` at **4.5:1** if it is body
  text, and at **3:1** if it is a hint — which means the caller must say
  which. That is expressible without a new parameter, because
  `text_secondary`'s and `text_muted`'s own classes are already
  documented: **the checker compares the override's text against the
  ratio the base's own rung of the same role clears**, so an override
  spelled as `text_secondary` is held to 3:1 and one spelled as a body
  `text` is held to 4.5. The caller picks the role by which base face it
  borrows from, which is a spelling it already understands.
- `ov.border` is exempt (decorative, `border`'s own class).
- `ov.font` cannot fail a color check; not checked.

**(ii) The documented fallback, which is what ships first if (i) is
deferred:** a paragraph in `theme_override.hpp` saying an override is the
caller's responsibility and that the checker exists for the theme, not for
variants. That is a real answer — egui per-widget styles are unchecked too
— but it leaves the repo's five hand-rolled `text` colors and its two
face writes nothing validates, so (i) is the recommendation.

**(iii) The observation that makes this worth doing.** Five of the repo's
nine `text` writes produce a color no check covers — `dim(theme.text,
0.7f)`, `dim(theme.text, 0.45f)`, `dim(theme.toast_warning, 0.95f)`,
`dim(theme.danger|toast_warning|toast_info, 0.95f)` and
`style::success_color(...)` — and the two face writes write the one pair
`apply_accent` is supposed to own. Routing them through `themed()` gives
them an override that `override_failures` can see. That is a strict
improvement over the idiom *before* anyone saves a single byte of copying,
and it is the reason §6 is not optional even for a reviewer who thinks the
copy saving is negligible.

## 7. Verification plan (no code in this task)

The task's acceptance is a reviewed design. What the follow-on
implementation would have to prove, listed here so the reviewer can
approve or reject it as a whole:

1. `sizeof(StyleOverride)` is a compile-time constant and a
   `static_assert` pins it (64 bytes on MSVC x64 today), so a "small"
   struct cannot quietly grow.
2. `themed()` is `constexpr`: a `static_assert(themed(kDefaultChrome,
   StyleOverride{}) == kDefaultChrome)` — the identity — plus a case per
   field, asserting that an unset field carries the base's *resolved*
   value rather than the sentinel.
3. `override_failures` returns empty for every variant the repo actually
   wants to build (the 13 real override sites become the test corpus,
   including the two face writes) and returns a failure for a
   deliberately bad one.
4. The alloc gate is unaffected: a variant table built at setup, and a
   frame that resolves an override per call, both stay at zero steady
   allocations — the variant table lives in caller/static storage, never
   per frame.
5. **The pixel gate.** Every converted app-tier site is pinned
   byte-identical first, as the T6 refactor was (`test_ui_gui_golden`,
   `test_ui.cpp`'s `identical(stock, split)` memcmps). A conversion that
   moves one pixel is a bug in the conversion, not an improvement.
6. No painter signature changes: `test_ui_modifiers`' frozen-signature
   half (11 `static_assert`s over the shipped `*_draw` functions) is
   re-run unchanged, because a design that touched a row would break it.

## 8. Open questions for the reviewer

- **Does the font block belong in `StyleOverride`?** It is a quarter of the
  real overrides (4 of the 15 field writes) and it is not a "face", so
  including it makes the struct half face and half equipment. The
  alternative is a separate `StyleFonts` — but that is two structs for one
  call site.
  Recommendation: one struct, with the font block clearly separated and
  documented as borrowed objects, because the alternative doubles the API
  for the caller's convenience rather than its own.
- **`override_failures`' role-spelling heuristic.** Deciding "is this
  override's text a hint or body text" by which base face it borrows is
  clever, and clever is a maintenance cost. The honest alternative is an
  explicit `text_role` field. Recommendation: keep the heuristic, and add
  the explicit field only if a caller needs both roles in one override.
- **Should a variant be its own type?** Giving it a distinct name
  (`StyleVariant`) would make it greppable at call sites and let a future
  debug overlay colour-code it — at the cost of a type that is
  implicitly convertible everywhere a theme is. Recommendation: no
  type; `ChromeTheme` is the type, and grep finds the *idiom* by its
  declaration sites instead.
- **The face block's size.** Ship all of
  `control_bg`/`control_hovered`/`control_pressed`
  (they are nearly free and they answer the constraint the task actually
  wrote), or ship only the one the census uses plus `text` and grow on
  demand? Note what the census changed here: the first draft said "almost
  no callers" and recommended the small block, and it was wrong — the repo
  writes two faces today, so "grow on demand" means "grow the day the
  primary button's pressed rung wants an override". Recommendation: ship
  the full block, because a half-override struct that cannot express a
  pressed rung invites exactly the silent breakage the task is trying to
  prevent — and because the census has already demonstrated once that
  "no caller" can be a counting error rather than a fact.

## 9. Acceptance

- This document exists under `docs/`, is committed, and has been
  **read and accepted by the user** before any header is written.
- No code, no test, and no `CLAUDE.md` rulebook entry landed with this
  task. The rulebook entry is part of the implementation task, not the
  design task — writing it now would document an API nobody has approved.