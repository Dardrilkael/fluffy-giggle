# Font Rendering Review & Fix Plan

Repository: `Dardrilkael/fluffy-giggle`, branch `main`, commit `bdc422a` (2026-12-04, "ui/gui: T3 the three steady-state widget allocations are gone").

## 0. Scope and method

**Read in full or in the relevant parts:**
`libs/ui/src/text/{font.h,font.cpp,atlas_packer.*,default_font*.{h,cpp}}`,
`libs/ui/include/ws/ui/renderer2d.hpp` (Font, FontBakeOptions, font_* API),
`libs/ui/src/render/renderer2d.cpp` (`draw_text`, `publish_baked_font`, `font_bake_pending`, `find_sprite_rect`),
`libs/ui/src/render/shaders/batch.frag`, texture/sampler/mip code in `renderer2d_device.cpp`,
`libs/ui/include/ws/ui/gui/text_cluster.hpp`, `libs/ui/assets/fonts/README.md`, and font call sites in `apps/`.

**Not done:** I did not build the project, run the tests, or look at rendered output (the build is Ninja + MSVC, and this environment is Linux). Every finding below is from reading code. Items marked **[verify]** are inferences that need a quick check or a profiler run before you act on them. Performance claims are structural (counts, sizes, allocation patterns), not measured.

**Constraint to respect throughout (from the repo's `CLAUDE.md`):** third-party libraries are linked PRIVATE by a `ws::*` lib, and no third-party header may appear under `libs/*/include/`. `check_deps` enforces this as a test. Every proposal below keeps FreeType / HarfBuzz / msdfgen / SheenBidi behind `libs/ui/src/text/`.

---

## 1. How it works today (summary)

- **Rasterizer:** `stb_truetype` only. No hinting. Optional home-grown "blue zone" vertical warp (`fit_vertical`) that snaps baseline, x-height and cap-height to whole pixel rows.
- **Model:** a `Font` is one (face, pixel size). New size = new bake. ASCII 32..126 is baked eagerly into a fixed array `glyphs_[96]` (95 glyphs plus a synthesized "tofu" box). Everything else lives in a lazily filled `unordered_map<uint32_t, Glyph>` inside a shared `FontExtra`.
- **Fallback:** `font_add_face(font, path, priority)` stacks extra TTF files. Resolution is per codepoint (`FaceBake::carries` -> `stbtt_FindGlyphIndex`).
- **Lazy bake:** the app must call `font_request_text()` and then `font_bake_pending(font, cap)` each frame. Each call that bakes anything packs a fresh set of pages (power-of-two page sized to the batch, min 64x64) and uploads them as new textures.
- **Atlas:** RGBA8 (white RGB + coverage in alpha). Shelf packer, 1 px gutter, one-shot (`pack()` cannot add to an existing page). Every texture gets a full mip chain via blits; sampler is trilinear.
- **Drawing:** `draw_text` walks UTF-8, looks up a glyph per codepoint, resolves its UV rect per glyph (`find_sprite_rect`), and records one quad (4 vertices x 40 B = 160 B) per visible glyph. At zoom 1 / rotation 0 each glyph quad origin is rounded to a whole pixel while the pen keeps fractional advances.
- **Contrast:** the fragment shader applies a luminance-dependent `pow(cov, 1/gamma) * boost` to coverage. Blending is in UNORM (not linear) space.
- **SDF mode:** `stbtt_GetCodepointSDF` at the font's own pixel size, plus a "stretch interior" hack, rebuilt analytically with `fwidth` in the shader.
- **Icons:** 17 procedural analytic icons baked into every font's pages in the Private Use Area (U+E000..).
- **Editing side:** `text_cluster.hpp` has its own UTF-8 decoder and a *curated* grapheme-cluster table (not full UAX #29). Rendering does not use it.

This is a coherent, well-documented, well-tested (17 test cases in `test_ui_font.cpp`) design for Latin UI chrome. The weaknesses are almost all about what happens outside that sweet spot: non-ASCII text, many sizes/fonts, large scripts, zoom, and memory over time.

---

## 2. Findings

Severity: **H** = visible bug or unbounded cost, **M** = real limitation or waste, **L** = polish.

### 2.1 Unicode correctness

| ID | Sev | Finding | Evidence |
|----|-----|---------|----------|
| U1 | H | **Invisible format characters draw as tofu boxes.** ZWJ (U+200D), ZWSP (U+200B), variation selectors (U+FE0F), LRM/RLM, BOM, soft hyphen etc. are not carried by the bundled subsets, so `resolve()` returns null and `Font::glyph()` returns the fallback box (advance 0.6 em). Any emoji sequence, any text from a web/Office paste, and any bidi-marked string shows boxes. | `Font::glyph()` fallback branch (`font.cpp` ~L47-56); subset ranges in `assets/fonts/README.md` |
| U2 | H | **Lazy bake is opt-in and causes layout pop-in.** Nothing in `draw_text`, `measure_text`, or the gui widgets requests missing glyphs. Only `shell_example` (on document change) and `ui_gallery` (a fixed demo line) call `font_request_text`. A plain `é` in a label shows tofu forever unless the app remembers to request it. When the bake does land, `measure_text` changes (tofu advance 0.6 em -> real advance), so layout shifts a frame or more later. Grep found no `font_request_text` call in `circsim_editor` although it calls `font_bake_pending`; **[verify]** whether it requests elsewhere. | `renderer2d.cpp` `draw_text`; `apps/*` grep |
| U3 | M | **Two UTF-8 decoders with different policies.** Renderer `utf8_next` accepts overlong 2/3-byte forms and surrogate halves ("anything that decodes cleanly is taken as-is"); gui `utf8_decode` rejects them. Measure/draw and caret/edit can disagree on the same malformed bytes. Also a truncated multi-byte sequence yields one U+FFFD *per remaining byte* instead of one per maximal subpart (WHATWG/Unicode recommendation), so one bad sequence can show several boxes. | `font.cpp` `utf8_next`; `text_cluster.hpp` comment |
| U4 | M | **No combining-mark placement.** Marks are drawn as standalone glyphs at `pen + offset_x` with their own advance; without GPOS mark-to-base anchors they land beside or off the base for any base/mark pair that is not precomposed. Editing is cluster-aware but rendering is not. | `draw_text` loop; `README` says GPOS layout features are kept in the subset but never read |
| U5 | M | **No shaping, no bidi, no line breaking.** No kerning, ligatures, `locl` language forms, Arabic joining, Indic reordering, Thai/Khmer, or RTL. Word wrap is space-only (documented in `widgets_basic.cpp`), so CJK without spaces cannot wrap except by the overflow rule. Public header states "there is no kerning". | `renderer2d.hpp` Font comment; `widgets_basic.cpp` ~L320 |
| U6 | M | **Han unification / regional forms.** Only face index 0 of a collection is ever opened (`stbtt_GetFontOffsetForIndex(...,0)`), and there is no language tag. A Noto CJK TTC will always give one regional variant. | `bake_file`, `load_face` |
| U7 | M | **No color glyphs** (emoji COLR/CBDT/sbix). stb_truetype does not read them; pages are alpha-only by convention. | design |
| U8 | L | **PUA heuristic for icons is by codepoint range.** `is_icon = cp in E000..F8FF` forces the plain sprite path (no contrast) for *any* PUA glyph, including real PUA glyphs from a stacked face (Nerd Font, vendor logos). | `draw_text` |
| U9 | L | **Fallback granularity is per codepoint**, not per cluster/run, so a base from face A can get a mark from face B. | `FontExtra::resolve` |

### 2.2 Visual quality

| ID | Sev | Finding | Evidence |
|----|-----|---------|----------|
| V1 | M | **Default bakes are un-hinted.** `fit_vertical` defaults to `false`. Only the `dark_chrome()` / `light_chrome()` presets enable it, so `load_default_font(16)` with default options has the "gray half-covered x-height row" the code comment itself describes. | `FontBakeOptions` defaults |
| V2 | M | **Under `shader_contrast` (the default), `dark_chrome()` and `light_chrome()` bake identically.** Gamma/boost are ignored there and both presets set the same `oversample_x`/`fit_vertical`. Apps that "re-bake on theme flip" (ui_gallery `bake_options_for(dark)`) do wasted work. The tuning constants (1.6/1.05/1.1) are also hard-coded in `batch.frag` and silently decoupled from the options struct. | `batch.frag` `text_coverage`; presets |
| V3 | M | **Fractional pen + integer glyph snap = uneven rhythm.** Each glyph's quad origin is rounded independently while advances stay fractional, and `oversample_x` bakes exactly one sub-pixel phase per glyph. Gaps between letters vary by up to +/-0.5 px depending on where the pen falls. The usual fixes are hinted integer advances, or cached sub-pixel variants (Skia/DirectWrite/FreeType-based engines). | `draw_text` snap; `rasterize_glyph` phase logic |
| V4 | M | **Mip chain on glyph pages, 1 px gutter.** Every page gets a full mip chain and a trilinear sampler. A 1 px gutter protects mip 0 only; at mip N neighbouring glyphs bleed within 2^N px. Any non-snapped draw (fractional DPI scale, zoomed camera with a bitmap font) can sample a bled mip. Snapped 1:1 UI text probably stays on mip 0 **[verify]**. | `renderer2d_device.cpp` mip blit; `atlas_packer.h` `kGutter` |
| V5 | H | **SDF source resolution equals the display size.** `rasterize_sdf_glyph` uses the font's own `scale`, so a 16 px "canvas label" font has a 16 px field. Zooming in 4x reconstructs corners from 16 px of data: rounded corners, lost hairlines. The "interior stretch" hack and range 4 compensate for symptoms, not the cause. stb's single-channel SDF also cannot keep sharp corners at any resolution. | `rasterize_sdf_glyph` |
| V6 | M | **Blending in non-linear space with an ad-hoc luminance curve.** Reasonable and common, but `pow()` runs per fragment on every glyph fragment, and the curve is a function of vertex color only; it could be evaluated per vertex or via a small LUT. | `batch.frag` |
| V7 | L | **Grayscale AA only** (no LCD/subpixel). Acceptable on HiDPI; noticeable on 1080p desktops. | design |
| V8 | L | **Tofu box is cap-height tall, advance 0.6 em, in every font**, including mono (where it should equal the cell width) and in SDF mode. | `bake_info` tofu |

### 2.3 Performance

| ID | Sev | Finding | Evidence |
|----|-----|---------|----------|
| P1 | H | **Every lazy batch creates new GPU textures.** `font_bake_pending` packs each batch into a *fresh* page (64x64 minimum) and uploads it as a new texture with a full mip blit chain, and each new page consumes a texture slot. Apps call it with `cap = 8` per frame. A CJK document therefore creates many tiny textures. In the non-bindless tier a draw chunk can reference at most `kMaxTexturesPerChunk = 32` textures, so text drawn from many small pages forces **batch/chunk breaks**. | `font_bake_pending`; `batch_core.h` L35; callers in `apps/circsim_editor` |
| P2 | M | **Alpha-only data stored as RGBA8.** 4x GPU memory and upload bandwidth (and +33% for mips) for single-channel coverage/SDF data. The white RGB is only there so glyph pages share the sprite path. | `atlas_packer.cpp` `pack`; shader comment |
| P3 | M | **Per-glyph work in `draw_text`:** `unordered_map::find` for every codepoint >= 127; `find_sprite_rect` (3-4 dependent loads) per glyph; 160 B of vertex data per glyph (`Vertex` is 40 B, `static_assert`ed). **[verify]** with a profiler; likely fine for chrome, may matter for code editors and large tables. | `draw_text`; `batch_core.h` L86-92 |
| P4 | M | **No measurement/layout cache.** `measure_text` is called from ~50 sites in gui code and walks the string every time. Audit caret placement and hit-testing for prefix re-measurement (O(n^2) on long lines) **[verify]**. | `widgets_*.cpp` |
| P5 | L | **Repeated cmap lookups:** `font_request_text` -> `resolve`; `font_bake_pending` -> `resolve` again; `bake_face_glyph` -> `carries`; `rasterize_glyph` -> `stbtt_FindGlyphIndex` again; `make_vertical_fit` does 2 more per glyph. 4-6 lookups per glyph. | `font.cpp` |
| P6 | L | **Per-glyph transient allocations** (`over` buffer, RGBA buffer, vertex copy for the fit path). Fine for 8 glyphs/frame, wasteful for a bulk bake of thousands. | `rasterize_glyph`, `fitted_render` |

### 2.4 Memory

| ID | Sev | Finding | Evidence |
|----|-----|---------|----------|
| M1 | H | **Font file bytes are duplicated per `Font`.** `load_face` reads the whole file into a `std::vector` owned by that font's `FaceBake`. `circsim_editor` stacks the same `kExtraFontPath` onto four fonts (`font_`, `font_mono_`, `font_canvas_`, ...), so a 10-20 MB CJK file costs 40-80 MB resident, and each additional *size* of any of them costs another copy. | `load_face`; `apps/circsim_editor/src/main.cpp` L719-751 |
| M2 | H | **Lazy glyphs and pages never evict, and font pages are never freed.** The glyph map only grows; I found no path that destroys a font's atlas pages when the `Font` dies (only `destroy_texture` for ordinary textures, which fonts do not call). Re-baking on theme or UI-scale change leaves the old pages alive **[verify the Font destructor and page lifetime]**. Browsing large CJK text grows GPU memory without bound. | `font_bake_pending`; `Font` has no teardown for pages |
| M3 | M | **GPU memory for lazy pages is wasteful:** RGBA8 (P2), min 64x64 pages for 1-8 glyphs, mip chains on all of them. | `suggest_page_size` |
| M4 | L | **Embedded fonts are 1.4 MB of generated `.cpp` text** (hex arrays) and the subsets keep `--layout-features='*'` (GPOS/GSUB) that nothing reads today. Compile time and binary size cost with no current benefit (it becomes useful once shaping lands). | `default_font_*.cpp`, README |

### 2.5 Scalability / architecture

| ID | Sev | Finding | Evidence |
|----|-----|---------|----------|
| S1 | H | **A `Font` is (face, size) and owns everything.** There is no shared `Face` object, no per-size cache, no runtime scaling. HiDPI/UI-scale changes, per-monitor DPI, zoomable editors and "many sizes of the same face" all multiply M1 and M2. | `Font` / `FontExtra` design |
| S2 | M | **Glyphs are keyed by codepoint, not glyph ID.** That makes shaping impossible (ligatures, contextual forms, `locl` variants have no codepoint). Required change for HarfBuzz. | `FontExtra::glyphs` |
| S3 | M | **Metrics tied to rasterization.** An advance is only known after the glyph is baked, which is the root of U2's layout pop-in. Advances (and bearings) can be read from `hmtx` immediately and cheaply. | `bake_face_glyph` |
| S4 | M | **Rasterizer is stb_truetype:** no hinting, partial CFF, no CFF2, no variable fonts, no color tables, no collection index selection, and its SDF is brute force and single-channel. | stb limitations |
| S5 | L | **Public API is locked to ASCII-inline layout** (`kBakedCount = 95`, `glyphs_[96]` as a public class member array). Changing the storage will touch the public header; plan an ABI-neutral cut. | `renderer2d.hpp` Font |

---

## 3. What the reference libraries do that this code does not

| Concern | This repo (today) | FreeType | HarfBuzz | Dear ImGui | msdfgen / msdf-atlas-gen |
|---|---|---|---|---|---|
| Rasterizer | stb_truetype, no hinting, custom vertical warp | Full hinter (TrueType bytecode, CFF, **auto-hinter**), `FT_LOAD_TARGET_LIGHT`, LCD filtering, `FT_Outline_Embolden`, variable fonts, color glyphs (COLR/CBDT/sbix), built-in SDF renderer (2.11+) | none (not a rasterizer) | Uses stb_truetype by default; optional `imgui_freetype` backend with hinting/LCD options | none for bitmaps |
| Shaping | none | none (only legacy `kern` table via `FT_Get_Kerning`; no GPOS) | **GSUB/GPOS, clusters, script/language, features (`liga`, `kern`, `locl`), mark attachment**, glyph advances/offsets | none (no shaping; basic advance sum) | none |
| Keys | codepoint | glyph index | glyph index (+ cluster) | codepoint (+ font source) | glyph index / codepoint |
| Atlas | one-shot shelf packer, new texture per batch, RGBA8, mips | n/a | n/a | One **incrementally growing** atlas with a rect packer; recent versions (1.92+) bake glyphs **on demand**, support dynamic font size, and use **single-channel (Alpha8)** textures with partial texture-update requests | msdf-atlas-gen packs a static charset; no runtime growth |
| Face / size model | one Font per (face, size) | `FT_Face` (shared) + `FT_Size` per size | `hb_face_t` (shared, refcounted, can mmap) + `hb_font_t` per scale | `ImFontConfig` / `ImFont` with per-size baked glyph sets (1.92+) | n/a |
| Scalable text | stb SDF at display size | SDF renderer at any size | n/a | SDF not built in | **MSDF / MTSDF** keep sharp corners at 24-48 px source resolution |
| Unicode extras | UTF-8 decode, curated cluster table | n/a | needs external bidi (SheenBidi/FriBidi/ICU) and line breaker (libunibreak/ICU) | glyph ranges (pre-1.92), no bidi | n/a |

(ImGui feature statements are for the 1.92 series; confirm against the version this repo vendors before copying designs.)

**Take-aways for this codebase**

1. **FreeType** is the right replacement for stb_truetype *if* you want hinted bitmaps, color emoji, variable fonts, CFF2 or collection selection. Its auto-hinter in light mode (vertical only) is the proven version of what `fit_vertical` approximates. It is not required for any shaping work.
2. **HarfBuzz** is the only practical path to correct Latin kerning/ligatures, combining marks, Arabic/Indic/Thai, and regional (`locl`) forms. It forces glyph-ID keyed caches (S2).
3. **ImGui's** relevant lessons are architectural: one growing single-channel atlas, glyphs baked on demand during layout, texture sub-rect updates, and a clear "font source vs baked size" split. Those address P1, P2, M1, M2, S1 directly. The repo already links ImGui privately in the app shell; it is useful as a reference, but its text stack should not be exposed (workspace rule).
4. **msdfgen** helps only the zoomable canvas-label path (V5). For 1:1 UI chrome, hinted bitmaps beat any SDF. msdfgen needs outlines, so it pairs with FreeType (or its own ext loader).

---

## 4. Target architecture

```
libs/ui/src/text/
  face_cache.{h,cpp}      FaceHandle: refcounted, mmap'd (or shared bytes) font file,
                          keyed by canonical path/embedded id + face index. One per file.
  face_size.{h,cpp}       FaceSize: (FaceHandle, pixel size, options) -> scaled metrics,
                          rasterizer state. One per (face, size).
  glyph_cache.{h,cpp}     Glyph table keyed by (face id, glyph id, size class, subpixel phase).
                          LRU eviction; metrics available WITHOUT raster.
  glyph_atlas.{h,cpp}     ONE growing R8 atlas per (format: coverage | sdf | color).
                          Incremental shelf/skyline allocator, dirty rects, sub-region upload,
                          no mips for coverage pages, page-count cap with compaction/eviction.
  utf8.{h,cpp}            ONE decoder (WHATWG-conformant), shared by render and gui.
  itemize.{h,cpp}         Default-ignorable stripping, script/lang/bidi runs, fallback runs.
  shaper.{h,cpp}          Interface: shape(run) -> glyph ids, advances, offsets, clusters.
                          Backends: SimpleShaper (current behavior), HarfBuzzShaper.
  raster_stb.cpp / raster_freetype.cpp   Rasterizer backends behind one interface.
```

`r2d::Font` stays the public handle but becomes a thin view: (FaceSize set + fallback chain + options). `draw_text` / `measure_text` keep their signatures, so the gui does not change. Third-party headers stay in `src/text/*.cpp` only.

---

## 5. Phased plan

Each phase is independently shippable and ordered so that early phases remove the worst pain with the least risk. Each has a self-contained prompt you can hand to a coding agent or a teammate. All prompts assume: C++20, MSVC/Clang, `ws::` namespaces, `Result`/`Status` error style, no third-party types in public headers, and every change covered by tests in `libs/ui/tests/`.

### Phase 0: Quick wins (1-2 days, low risk)

Fixes: U1, U3, U8, V2, V8, P5 (partly), M4 (partly).

```text
You are working in the C++20 monorepo Dardrilkael/fluffy-giggle, library libs/ui.
Read CLAUDE.md and libs/ui/CLAUDE.md first; obey the "dependencies never leak" rule.

Make these small, test-backed fixes to the text pipeline (libs/ui/src/text, renderer2d.cpp):

1. Default-ignorable code points. In Font::glyph()/draw_text/measure_text, code points with
   Unicode property Default_Ignorable_Code_Point (U+00AD, U+034F, U+061C, U+115F-1160,
   U+17B4-17B5, U+180B-180F, U+200B-200F, U+202A-202E, U+2060-206F, U+3164, U+FE00-FE0F,
   U+FEFF, U+FFA0, U+1BCA0-1BCA3, U+1D173-1D17A, U+E0000-E0FFF) must draw nothing and advance 0,
   NOT the tofu box. Implement as a small sorted range table + binary search in a new
   src/text/unicode_props.{h,cpp}. Keep the fast path for ASCII untouched.
   Tests: ZWJ, VS16, ZWSP, BOM, LRM render no quad and add 0 to measure_text.

2. One UTF-8 decoder. Create src/text/utf8.{h,cpp} implementing the WHATWG decoding algorithm
   (reject overlongs, surrogates, > U+10FFFF; replace each *maximal subpart* of an ill-formed
   sequence with ONE U+FFFD). Make font::utf8_next (bounded and unbounded forms) and
   gui::utf8_decode both call it. Preserve existing public signatures and the NUL-ends-the-walk
   rule. Add the Unicode conformance vectors for ill-formed sequences (from the Unicode standard,
   Table 3-8 / 3-9 "maximal subpart") as tests, and a test that render-side and gui-side
   decoders agree on every vector.

3. Icon routing by origin, not by range. Replace `is_icon = cp in E000..F8FF` in draw_text with
   a per-Glyph flag set when the glyph came from bake_stock_icons; PUA glyphs from stacked
   faces then use the normal text path.

4. Presets. Under shader_contrast, dark_chrome()/light_chrome() currently bake identically.
   Either (a) make them identical on purpose and document it, removing the re-bake-on-theme-flip
   in apps/ui_gallery, or (b) move the 1.6/1.05/1.1 constants out of batch.frag into a push
   constant / uniform fed from FontBakeOptions so the options actually drive the shader.
   Pick (b) only if it is under ~50 lines of renderer change; otherwise (a). Add a comment in
   FontBakeOptions describing which fields are live under shader_contrast.

5. Tofu sizing. Make the fallback box's advance equal to the face's space advance for monospace
   faces (all ASCII advances equal), keep 0.6em otherwise. Same in SDF mode.

6. Cut duplicate cmap lookups: cache the glyph index once per codepoint in the lazy-bake path
   (font_request_text -> font_bake_pending -> bake_face_glyph -> rasterize_glyph ->
   make_vertical_fit) by passing it down instead of calling stbtt_FindGlyphIndex repeatedly.

Acceptance: all existing tests in libs/ui/tests pass unchanged (apart from intentionally
updated tofu expectations), new tests added, check_deps passes, no public header gains a
third-party include.
```

### Phase 1: Metrics-first glyphs and automatic requests (2-4 days)

Fixes: U2, S3, partly P3/P4.

```text
Goal: draw_text and measure_text must never show a layout shift or a permanent tofu for
characters a stacked face carries, and apps must not need to call font_request_text manually.

1. Split metrics from raster. Add to FontExtra a metrics-only record per codepoint
   { advance, has_bitmap_pending } obtained synchronously from the face's hmtx
   (stbtt_GetCodepointHMetrics) the first time a codepoint misses. Font::glyph() returns a
   Glyph whose advance is already the REAL advance while its sprite is still Sprite{}.
   measure_text therefore no longer changes when the bitmap lands. The tofu box is only used
   when no face carries the codepoint.

2. Auto-request. In Renderer2D::draw_text, when a codepoint >= 127 resolves to a carrying face
   but has no baked sprite, enqueue it into the font's pending queue (dedup via the existing
   pending_set). Add an end-of-frame hook (App frame end, before present) that calls
   font_bake_pending for every live font with a per-frame budget in microseconds, not just a
   glyph count. Keep font_request_text/font_bake_pending public and working for existing apps
   (they become optional optimizations: prewarm).

3. Ensure Latin-1 and Latin Extended-A in the stock fonts are covered by the *first* batch:
   at load_default_font time, pre-request U+00A0..U+017F and common punctuation so accented
   UI strings never flicker.

4. Cache uv rects in Font::Glyph at bake time (u0,v0,u1,v1 floats) so draw_text does not call
   find_sprite_rect per glyph; keep the page-id validity check (cheap compare against a
   page-generation counter) to preserve the stale-handle protection that find_sprite_rect gives.

5. Add a per-Font string width cache for measure_text (small open-addressed table keyed by
   hash of the byte span, cleared when the glyph table changes epoch). Audit
   widgets_text_input.cpp / widgets_text_editor.cpp for prefix re-measurement and replace with
   a single pass that records cumulative advances per cluster.

Tests: headless (no renderer) measure_text is identical before/after a bake; a draw of "é"
in frame 1 and frame 3 yields identical pen positions for every following glyph; cache hit
rate test; no per-frame heap allocation in steady state (the repo has test_ui_alloc_gate.cpp,
extend it).
```

### Phase 2: One growing atlas, R8, no mips for coverage (1 week)

Fixes: P1, P2, M3, V4, partly M2.

```text
Replace "fresh page per lazy batch" with a persistent, incrementally growing glyph atlas.

Design:
- glyph_atlas.{h,cpp}: one atlas per pixel format class: coverage (R8_UNORM), sdf (R8_UNORM),
  color (RGBA8, reserved for later). Page size 1024 or 2048; add pages only when a page
  is full; cap total pages and trigger eviction (Phase 3) before exceeding the cap.
- Allocator: skyline or shelf with free-list per shelf, supports allocate(w,h) and free(rect).
  Keep the existing 1 px edge-duplicating gutter; use 2 px when a page will be minified.
- Upload: track per-page dirty rect; upload only the dirty sub-rect via a staging buffer
  (vkCmdCopyBufferToImage) once per frame, not one texture + mip blit per batch.
- No mip chain for coverage and sdf pages (sampler with minLod=maxLod=0 or a separate
  non-mip sampler), which also removes the glyph-bleed risk in V4. Keep mips only for the
  sprite/icon atlas if it is ever minified.
- Sampling: sample .r from R8 pages. Update batch.frag text paths accordingly (the plain
  sprite path stays RGBA). Icons stay on RGBA sprite pages (do NOT bake them into the glyph
  atlas; give them their own small RGBA page set owned by the font publisher).
- Drop the "page 0 = failed upload" sentinel in favor of an explicit AtlasPageId.

Constraints: non-bindless tier has 32 textures per chunk (kMaxTexturesPerChunk), so the glyph
atlas must keep the number of coverage pages small (target <= 4 for a typical session) so text
does not break batches. Keep batch/texture-slot logic in batch_core unchanged.

Tests: allocator unit tests (fragmentation, free/reuse, full page spill), upload dirty-rect
tests with the existing renderer stub (tests/ui_gui_r2d_stub.cpp), golden image test for the
default fonts at 13/14/16 px to prove pixel-identical (or documented-delta) output vs current
RGBA path, and a GPU-memory accounting test: 5,000 lazily baked CJK glyphs must use
<= 25% of today's bytes.
```

### Phase 3: Shared faces, per-size caches, eviction (1 week)

Fixes: M1, M2, S1, S5.

```text
Refactor ownership so a font FILE is loaded once and a FONT SIZE is cheap.

1. face_cache: FaceHandle (shared_ptr) owns the bytes (memory-mapped on desktop via
   platform lib, read into a vector on Android) and the stbtt_fontinfo/FT_Face. Keyed by
   (canonical path or embedded id, face index). font_add_face(font, path, prio) obtains the
   handle from the cache instead of reading the file again.
2. FaceSize: per (FaceHandle, pixel_height, options) scaled metrics and rasterizer state.
   FontExtra holds FaceSize entries, not FaceBake with embedded bytes. Remove FaceBake's
   owned byte vector.
3. Glyph cache with LRU eviction by atlas pressure: when the atlas hits its cap, evict
   least-recently-drawn glyphs (store last_used_frame in the cache entry, updated in
   draw_text only when it changed to avoid a write per glyph per frame), free their atlas
   rects, and mark them re-bakeable. Pinned set: ASCII bake and icons never evict.
4. Font lifetime: when the last Font handle referencing a FontExtra dies, release its glyph
   rects back to the atlas (add a deleter on the shared_ptr<FontExtra> that posts to the
   renderer's retire queue so in-flight frames stay valid, mirroring how destroy_texture
   handles retirement).
5. Public API: keep Font copy-shares semantics, load_font/load_default_font/font_add_face
   signatures. Add (additive only) r2d::font_with_size(const Font&, float px) returning a Font
   that shares faces but has its own size cache, so DPI/zoom changes do not reload files.
   Do not change the glyphs_[96] public member in this phase; hide it behind accessors if
   needed in a follow-up (S5).

Tests: loading the same face onto 4 fonts allocates the file once (measure via a counting
FileSystem seam or a test allocator hook); resize cycle (16 -> 20 -> 16 px x 100) does not
grow GPU memory beyond a bound; eviction test bakes 20,000 distinct CJK codepoints under a
small atlas cap and asserts bounded pages and correct re-bake on reuse.
```

### Phase 4: Itemization, bidi and line breaking (1-2 weeks)

Fixes: U4 (partly), U5 (bidi, wrapping), U9, U6 (language tags).

```text
Introduce a text pipeline between "string" and "glyph quads" without changing the public
draw_text/measure_text API:

string -> normalize (optional NFC) -> split on default-ignorables -> bidi runs ->
script/language runs -> fallback-face runs -> (shaper) -> positioned glyph list.

1. Bidi: add SheenBidi (small, permissively licensed, C) as a PRIVATE dependency of ws::ui
   (vendored under cmake/third_party like the other deps; update check_deps expectations if
   needed). Implement UAX #9 paragraph levels and visual reordering of runs. Add a
   `TextDirection` hint to a new overload draw_text(..., const TextStyle&) where TextStyle
   {direction = auto|ltr|rtl, language = "" } so existing callers are unaffected.
2. Script itemization: use Unicode script property (small generated table in
   unicode_props.cpp) to split runs; Common/Inherited take the previous run's script.
3. Fallback by run, not by codepoint: choose the first face that carries ALL characters of
   a cluster; split only when none does.
4. Line breaking: replace the space-only word wrap in gui/widgets_basic.cpp with UAX #14
   break opportunities (add libunibreak PRIVATE, or generate the line-break class table).
   Keep the "never break mid-word unless a word exceeds the line" rule for space-delimited
   text; allow CJK ideograph breaks.
5. Cluster boundaries: unify text_cluster.hpp's curated table with a generated UAX #29
   Grapheme_Cluster_Break table (generation script under tools/, output committed), and
   use the same clusters in rendering (for mark placement) and editing.

Tests: UAX #9 BidiCharacterTest.txt subset, UAX #14 LineBreakTest subset, UAX #29
GraphemeBreakTest.txt, mixed Hebrew/English measure/draw parity, Han text wrapping.
```

### Phase 5: HarfBuzz shaping (1-2 weeks, after Phases 3 and 4)

Fixes: U4, U5, U6, S2.

```text
Add a HarfBuzz-backed shaper behind the Shaper interface from Phase 4.

1. Dependency: harfbuzz PRIVATE to ws::ui (hb-ot only; no hb-icu, no hb-glib). Keep the
   third-party rule: no hb_* types in libs/ui/include.
2. hb_face from the shared FaceHandle (hb_blob over the mmap'd bytes, no copy). One hb_font
   per FaceSize (scale = pixel_height * 64 or font units, then convert).
3. Glyph cache re-key: (face id, glyph id, size class, subpixel phase) instead of codepoint.
   Keep codepoint->glyph-id lookups for the ASCII fast path and the SimpleShaper fallback.
4. Shape per run with hb_buffer_set_direction/script/language from Phase 4, features default
   (kern, liga, clig, mark, mkmk, locl, ccmp, calt) with a TextStyle::features override.
   Output positioned glyphs: x_advance, x_offset, y_offset, cluster.
5. Rasterizer must rasterize by glyph id: add stbtt_MakeGlyphBitmap path (stb) and FT_Load_Glyph
   path (Phase 6). Tofu is emitted only for glyph id 0 after fallback.
6. measure_text == draw_text return: both call the same shape+position routine; add a small
   LRU of shaped runs keyed by (face-size set, text hash, style) to keep per-frame cost flat.
7. Performance gate: the ASCII-only Latin run must take the SimpleShaper fast path when
   the font has no kern/liga features that fire (precompute per face: does GPOS kern exist?
   If it does, shape; if not, fast path). Benchmark: 10,000 short UI labels/frame must stay
   within 1.2x of the current draw_text time on the ASCII path.
8. Embedded fonts: re-subset Inter/JetBrains Mono keeping GSUB/GPOS for the chosen features
   (README already keeps '*'); verify kerning pairs survive (test "AV", "To", "r." advance
   deltas against the font's GPOS values).

Tests: HarfBuzz's own shaping test strings (Latin kern/liga, Arabic joining, Devanagari
reordering, Thai) rendered headless and compared on glyph-id sequences and advances;
combining-mark placement test (e + U+0301 vs precomposed U+00E9 must look equivalent).
```

### Phase 6: FreeType rasterizer backend (optional, 1-2 weeks)

Fixes: V1, V3, V7, U6, U7, S4. Do this if you want real hinting, color emoji, variable fonts, CFF2 or LCD AA. Skip it if the current un-hinted plus vertical-fit look is acceptable.

```text
Add a Rasterizer interface with two backends (stb, FreeType) selected at build time or by
FontBakeOptions::rasterizer = auto|stb|freetype. FreeType is a PRIVATE dependency.

1. FT_Library is process-global behind a mutex; FT_Face from the shared FaceHandle bytes
   (FT_New_Memory_Face, keep bytes alive via the handle). Honor face index for .ttc and
   variable-font axes via FT_Set_Var_Design_Coordinates.
2. Hinting: default FT_LOAD_TARGET_LIGHT (vertical-only autohint) with FT_LOAD_FORCE_AUTOHINT
   off; expose FontBakeOptions::hinting = none|light|full. When hinting != none, use
   hinted integer advances (this fixes the uneven rhythm in V3) and drop the custom
   fit_vertical warp (keep it only for the stb backend).
3. Subpixel positioning option: bake 4 horizontal phases (0, .25, .5, .75) per glyph for
   sizes <= 24 px, cached by phase, and pick by fractional pen position in draw_text instead
   of rounding every quad to whole pixels. Gate behind FontBakeOptions::subpixel_positioning.
4. LCD: optional FT_RENDER_MODE_LCD with FT_Library_SetLcdFilter(FT_LCD_FILTER_DEFAULT),
   producing RGB coverage; needs a dual-source blend or a 3-channel path in batch.frag. Treat
   as a stretch goal; keep grayscale as default.
5. Color glyphs: FT_LOAD_COLOR for CBDT/sbix/COLR v0; route into the color atlas (RGBA8,
   premultiplied). Add draw path that ignores vertex tint for color glyphs.
6. Embolden for synthetic bold fallback (FT_Outline_Embolden) when only a Regular face is
   stacked and weight=semibold is requested.

Tests: visual golden bakes at 11-18 px for Inter, compare edge-row coverage statistics
(x-height row should be >= 95% or <= 5% covered for hinted light mode); a regression test
that both backends return the same advances to within 0.01 px when hinting is none.
```

### Phase 7: Zoomable text with MSDF (1 week, canvas labels only)

Fixes: V5.

```text
Make the SDF path actually scale. Current problem: rasterize_sdf_glyph uses the font's display
size as the field resolution, and stb's field is single-channel.

1. Decouple source resolution from display size: bake SDF/MSDF glyphs at a fixed source em
   (32 px; 48 px for fine scripts) and scale metrics by display_size / source_size at draw time.
   One SDF glyph set then serves every canvas zoom for that face.
2. Add msdfgen (core only; msdfgen-ext is not needed if outlines come from FreeType or from
   stb via a small adapter) as a PRIVATE dependency. Generate MTSDF (RGB = multi-channel
   distance, A = true SDF) with edge coloring (`edgeColoringInkTrap`) and error correction.
3. Shader: add a median(r,g,b) path, with the true-SDF alpha used for the outline/shadow
   and for sizes where MSDF artifacts show. Reuse the existing fwidth-based ramp and
   the text_coverage contrast curve. Put MSDF pages in their own RGBA8 atlas class
   (Phase 2 atlas supports classes).
4. Keep the existing stb SDF as the fallback if msdfgen is not available at build time
   (CMake option). Remove the "interior stretch" hack for the MSDF path.
5. Do NOT use SDF for 1:1 UI chrome; hinted bitmaps stay the default there.

Tests: render "RWgkQ@&" at 8x zoom to an offscreen target using the renderer stub or a CPU
reference of the shader math; assert corner pixel error vs a 256 px reference raster is
below a threshold for MSDF and fails for the old path (documenting the improvement).
```

### Phase 8: Rendering cost (as profiling dictates)

Fixes: P3, P4, V6.

```text
Only after a profiler (Tracy/PIX/RenderDoc) shows text is a top cost:

1. Vertex size: glyph quads currently cost 4 x 40 B = 160 B. Add a compact glyph vertex path
   (or instanced 16-byte glyph records: pos.xy, uv index, color rgba8, size) for text-only
   chunks. Keep the generic path for everything else.
2. Move the contrast curve off the per-fragment pow(): compute the effective inv_gamma/boost
   per vertex (they depend only on text color), or sample a 64x64 1-channel LUT texture
   indexed by (coverage, luminance).
3. Layout cache (Phase 1) hit-rate telemetry in r2d::Stats; log to the existing Stats struct.
4. Replace the per-draw `record("draw_text_plain", ...)` string-literal path if profiling
   shows it in the hot loop.
5. Batch glyph uploads: one staging buffer per frame, one barrier per atlas page.
```

### Phase 9: Test, benchmark and CI scaffolding (do alongside every phase)

```text
Add under libs/ui/tests and tools/:
- text_bench (apps/glyph_probe can host it): draw N labels (ASCII, Latin-1, CJK, Arabic once
  shaping lands), report ms/frame CPU, vertex bytes, atlas bytes, texture count, chunk count.
- Golden bakes: per (face, size, options) hash of the baked bitmaps for ASCII at 11..20 px,
  committed, updated deliberately (the repo already has golden test infrastructure).
- Fuzz: libFuzzer harness for utf8 decode, shaping (Phase 5), bidi (Phase 4) under ASan/UBSan.
- Memory gate: a test that loads the same CJK face onto 4 fonts and asserts one file copy,
  and that 20,000 distinct glyph draws under a capped atlas stay below a byte budget.
- Visual diff on CI: render a fixed "specimen" scene offscreen (software Vulkan, e.g.
  SwiftShader/lavapipe) and compare with tolerance.
```

---

## 6. One-shot master prompt (if you want to hand the whole thing to a single agent)

```text
You are a senior graphics/text-rendering engineer working in Dardrilkael/fluffy-giggle
(C++20, Vulkan, Ninja+MSVC; read CLAUDE.md and libs/ui/CLAUDE.md first).

Context: libs/ui/src/text implements a stb_truetype-based, per-(face,size) font bake with an
ASCII inline table, a lazily baked codepoint-keyed map for everything else, RGBA8 atlas pages
(one new texture per lazy batch, full mip chain), a custom vertical-fit autohinter, a
luminance-dependent contrast curve in batch.frag, and a face-stack fallback. Review notes are
in FONT_RENDERING_REVIEW_PLAN.md (findings U1-U9, V1-V8, P1-P6, M1-M4, S1-S5).

Execute the plan in this order, one commit per phase, tests green and check_deps passing at
each step, never exposing third-party headers in libs/*/include:
  Phase 0 quick wins -> Phase 1 metrics-first + auto request -> Phase 2 growing R8 atlas ->
  Phase 3 shared faces + eviction -> Phase 4 itemization/bidi/line breaking ->
  Phase 5 HarfBuzz -> (optional) Phase 6 FreeType -> Phase 7 MSDF canvas text.

Rules: keep draw_text/measure_text signatures and the "measure_text == draw_text return"
invariant; preserve headless behavior (metrics work without a GPU); no per-frame heap
allocation in steady state (test_ui_alloc_gate); every phase adds tests and a benchmark
number to the commit message; if a phase's acceptance criteria cannot be met, stop and
report instead of weakening the criteria.
```

---

## 7. Priority summary

| Order | Work | Why first |
|---|---|---|
| 1 | Phase 0 (U1, U3, U8, V2) | Visible bugs (tofu for invisible chars), tiny diffs |
| 2 | Phase 1 (U2, S3) | Removes layout pop-in and the manual request burden |
| 3 | Phase 2 + 3 (P1, P2, M1, M2, S1) | Bounded memory, fewer textures, fewer batch breaks; unblocks everything after |
| 4 | Phase 4 + 5 (U4-U6, S2) | Correct non-Latin and kerned Latin; large effort, big capability jump |
| 5 | Phase 6 (V1, V3, U7) | Only if hinted/subpixel/color quality is a product goal |
| 6 | Phase 7 (V5) | Only matters for zoomable canvas text |
| continuous | Phase 8, 9 | Measure before optimizing; keep golden tests honest |

## 8. Risks and open questions

- **Public header coupling (S5).** `Font` exposes `glyphs_[96]`; Phase 3 should add accessors before any storage change so apps are not broken.
- **Bindless vs non-bindless.** The 32-texture chunk limit is what makes P1 hurt on the fallback tier; confirm which tier your target devices (especially Android) actually use.
- **Licensing.** FreeType (FTL/GPLv2 dual), HarfBuzz (MIT), SheenBidi (Apache-2.0), msdfgen (MIT), libunibreak (zlib-style) are all compatible with the existing OFL fonts and the private-link rule; confirm FTL attribution requirements for shipped binaries.
- **Build/CI.** Adding four third-party libs affects the Android packaging script and `check_deps.ps1`; budget time for CMake wiring.
- **Visual change management.** Moving to R8 pages, hinted advances or subpixel positioning will change pixels. Keep the stb path and golden hashes available behind options until the new output is approved.
- **Things I could not verify from source alone:** actual Font page lifetime/teardown (M2), whether snapped text ever samples above mip 0 (V4), CPU cost of per-glyph work (P3), and whether `circsim_editor` requests CJK text anywhere (U2). Each is a short investigation at the start of the relevant phase.
