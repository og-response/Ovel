# Ovel

**Ovel** is a minimal-memory, retained-mode, visual-first GPU UI framework written in **Blood** (`v0.0.26`).

It combines:
- **A — Retained SoA Core (`core.blood`)**: flat Structure-of-Arrays arena (**44 bytes/node**); all text lives in one byte arena, so a text node allocates nothing of its own: a new text that fits the node's room is written in place, one that outgrows it moves to the arena's end with half again as much room, and the arena compacts once abandoned bytes outweigh live ones; an unchanged `set_text` costs nothing; `commit_frame` keeps the drained ids (`committed`) for the renderer; a root has parent `NO_NODE` and every other parent already exists, so parents always come before their children; dirty-only patch queue, no-op write elision, and O(1) layer-cached scrolling (0 child nodes re-encoded).
- **B — Visual-First Engine (`visual.blood`)**: `GlassSpec` backdrop blur (24-byte value type), `TextGradient`, critically-damped `Spring` physics, `SharedTransition` between screens/windows, multi-window shared `AtlasPool`, and `obsidian` / `pearl` / `ovel_glass` themes.
- **C — AI & DevTools (`ai.blood`)**: incremental streaming Markdown (`O(delta)` append, `block_text` for display, fenced code blocks that open and close even when a fence arrives split across chunks), `O(1)` `virtual_window`, and zero-alloc `fuzzy_score` for command palettes.
- **Layout (`layout.blood`)**: zero-allocation Flex/Column/Row solver writing through `Tree.set_rect`: unchanged rects are skipped, moved ones are marked dirty for the next frame.
- **Font (`font.blood`)**: built-in 5×7 bitmap font for printable ASCII (one packed `u64` per glyph, no allocation), a hollow box for any other character, and the text metrics layout uses: `fit_cols`, `fit_lines`, `box_height`.
- **Render (`render.blood`)**: instanced `DrawList`: consecutive instances with the same kind and layer share one batch, and each keeps its own rect and color. Opacity and visibility pass down the tree in one forward pass (a hidden or faded parent hides or fades its subtree) and scale the color alpha; hidden and fully transparent nodes are not encoded. Each layer has a view (scroll offset + clip) applied at raster time. Each node owns a fixed run of instances (a background slot, then glyph slots; unused ones are zero-sized), and `DrawList.sync` does the least work that is correct: nothing when idle, the layer views only for a scroll that stays inside the encoded band, an in-place rewrite of the runs of changed nodes (and of nodes whose inherited alpha changed), and a full encode only when nodes are added, a scroll leaves the band, or a node outgrows its run (a growing text then gets spare glyph slots). A full encode skips nodes outside their layer's band: what the view shows plus one view size past each edge. Text nodes emit one `CMD_GLYPH` instance per visible character, word-wrapped to the node's width and cut at its height; a button centers its label. Damage tracking: each node is compared with how it looked at the last encode, and a layer whose view moved damages its clip; `repaint` clears and redraws only that area (a scissor rect on a GPU), and the result equals a full redraw. Deterministic headless RGBA8 `FrameBuffer` rasterizer (solid rects, alpha-blended glass, horizontal gradients, glyphs, 1px borders, clipping), `diff_pixels` visual regression check, and `to_ppm()` image export.
- **Widgets (`widgets.blood`)**: retained theme-styled `panel`, `glass_card`, `button` (with its label), `text_block` (with its text), and `scroll_view` builders. A scroll view sits in its parent's layer; its children go in a content layer clipped to the view.
- **Input (`input.blood`)**: reverse-painter `hit_test` through the same layer view as the renderer (scroll offset, clip, half-open edges, hidden ancestors), dirty-only hover/pressed/focus `InputState`, wrapping `Tab`/`Shift+Tab` focus ring, and `Keymap` chord matcher.
- **Text (`text.blood`)**: FNV-1a `ShapeCache`, greedy `wrap_text`/`wrap_into` (counts characters, not bytes; `wrap_into` reuses its buffer), and `TextEditor` with selection, `select_all`, `insert`, `backspace`, `move_left`/`move_right` (Shift extends), and undo/redo history. Backspace and arrows step over whole UTF-8 characters (Cyrillic, emoji).
- **Overlay & Motion (`overlay.blood`)**: z-ordered `OverlayStack` (modal, popover, tooltip, toast) with Escape dismissal and auto-pruning `AnimPool` (settled springs are dropped immediately for 0 idle CPU).
- **Accessibility (`a11y.blood`)**: flat semantic `SemTree` (`Window`, `Group`, `Button`, `Text`, `TextInput`, `ScrollArea`, `Modal`, `List`) with dirty-only announcement flushing.
- **Host (`host.blood`)**: pure-Blood `FramePacket` platform contract + `HeadlessHost` stepping animations, dirty commit, `DrawList.sync`, a repaint of the damaged area only, and a11y deltas. `HeadlessHost.with_capacity` sizes the tree and draw list up front. `FramePacket.encoded_cmds` reports the instances written each frame and `damage_px` the pixels repainted.
- **Showcase (`showcase.blood`)**: end-to-end AI glass workspace driven through `HeadlessHost`: streamed Markdown blocks become feed rows that show their text (markers stripped), sized to their wrapped lines and stacked by the flex solver, scrolling the feed moves pixels with 0 dirty nodes and 0 re-encoded instances and repaints only the feed viewport, the header fade repaints only the header, and the final frame equals a full redraw.

## Quick start

```powershell
blood check
blood test
```

`blood test` runs the allocation test natively, since heap counters need a native run; `blood test --engine vm` runs everything else.

With LLVM/Clang + Visual Studio Build Tools installed, run native wall-clock and heap allocation benchmarks (`std.perf.now_ns()`, `std.perf.heap_allocs()`):

```powershell
blood run
```

The workspace also holds `compare/`, which depends on Blood's `pkg/ui` (pinned in `package.lock`), so `blood check` checks both packages.

## Ovel vs real `pkg/ui` (`compare/`)

`compare/main.blood` builds one scene in both frameworks: an 800×600 window with a header, a sidebar with a button, and a feed of 1,000 text rows. Each frame kind runs 200 times after a warm-up. Both sides stop at GPU-ready instance buffers: `pkg/ui` at its headless window's frame buffers (`Scene.step_with` with `OutlineText`), Ovel at its draw list.

```powershell
blood run ovel_compare.main --release
```

On Windows this compiles the C stubs of `pkg/ui`. Blood accepts their MSVC headers only from a known system root, so when Visual Studio is not in a standard place, set `VCToolsInstallDir` to its `VC\Tools\MSVC\<version>\` folder first.

Frame kinds: **color** changes the background of one visible row; **text** changes the text of one visible row, as a streamed token does; **scroll** moves the feed 2 px. Variants: **all rows** keeps every row as a node (Ovel) or declares every row each frame inside `v.scroll` (`pkg/ui`); **window** keeps only the visible rows and overscan: `v.list` with `ui.VList` in `pkg/ui`, and in Ovel a ring of 32 row nodes that `ovel.ai.virtual_window` rebinds as the feed scrolls.

Median µs per frame, with heap allocations over the 200 frames in brackets. One release build on one Windows PC; two more runs stayed within about 10%, except cold, which is a single sample and moves by up to 50%.

| Frame | Ovel, all rows | `pkg/ui`, all rows | Ovel, window | `pkg/ui`, window | Ovel, window + CPU raster |
|---|---:|---:|---:|---:|---:|
| cold (build + first frame) | 207 (15) | 1,731 (13) | **33** (11) | 168 (6) | 465 (11) |
| idle | 0.1 (0) | 0.0 (0) | 0.1 (0) | 0.0 (0) | 0.1 (0) |
| color | **0.3** (0) | 749 (0) | **0.3** (0) | 32 (0) | 9.5 (0) |
| text | **5.2** (0) | 751 (0) | **0.3** (0) | 32 (0) | 13 (0) |
| scroll | **0.1** (0) | 367 (0) | **0.1**, p95 9.7 (2) | 33 (0) | 223 (2) |

Heap bytes allocated from creating the window state to the end of the first frame (`std.perf.heap_bytes()` counts every allocation, freed or not):

| Ovel, all rows | `pkg/ui`, all rows | Ovel, window | `pkg/ui`, window | Ovel, window + CPU raster |
|---:|---:|---:|---:|---:|
| **290 KB** | 21,317 KB | **76 KB** | 20,905 KB | 1,951 KB (1,875 KB of it the 800×600 framebuffer) |

What it shows:

- A change frame rewrites only the changed row's run (26 instances), so even with all 1,000 rows as nodes Ovel is 100× faster than `pkg/ui` with a virtual list. The text frame's 5.2 µs is mostly the flex solver re-run over 1,000 rows, which this benchmark does on every text change.
- A scroll does not touch the instance buffers while it stays inside the encoded band (one screenful past each edge): only the layer offset moves. Leaving the band costs one full encode of the visible rows and the band.
- Ovel makes 0 allocations on warm frames, like `pkg/ui`. The windowed feed's 2 come from the text arena growing while rows are rebound; the arena then keeps its size.

What it does not show:

- `pkg/ui` does more per frame: the accessibility tree, hit regions, focus and control ownership, and motion. Ovel keeps these in separate modules that this frame does not run.
- Text work differs. `OutlineText` returns fixed metrics, and `pkg/ui` emits one run per string for the GPU host to shape later. Ovel emits one instance per glyph of a 5×7 bitmap font. Proportional text would cost Ovel more.
- Nothing reaches a GPU or the screen. The CPU raster column adds Ovel's software rasterizer, which `pkg/ui` leaves to the GPU; it shows what painting pixels on the CPU costs.

## Ovel vs a model of full rebuild

The rebuild side here is a model written in this repo (`bench.blood`), not `pkg/ui` itself. Verified by `blood test` (**30/30 passed**):

| Metric / Scenario | Ovel | Rebuild model | Improvement |
|---|---|---|---|
| Memory per node | **44 B** | 112 B | **2.5× less** |
| Single-node update (`200 nodes × 50 frames`) | **50** nodes, **0** frame allocs | 10,000 nodes, 50 allocs | **200× less work** |
| Layer-cached scroll (`200 nodes × 50 frames`) | **0** nodes encoded | 10,000 nodes | **∞ less encode** |
| Streaming Markdown (`80 chunks`) | `O(delta)` incremental | `O(N²)` full re-parse | Linear vs quadratic |
| Virtual list (`2,000 rows × 10 ticks`) | **316** rows materialized | 20,000 rows | **63× less work** |
| Batching (`50` identical panels) | **1** instanced draw (all 50 rects kept) | 50 draw calls | **50× fewer calls** |
| Unchanged flex layout re-run (`3` children) | **0** writes, **3** skipped | 3 writes | Dirty-skip |
| Showcase header fade (`160×100` window) | **2,560** px repainted | 16,000 px | **6.25× fewer pixels** |
| Showcase feed scroll | **10,080** px repainted, **0** instances re-encoded | 16,000 px, all instances | Scroll = view + scissor |

## Known limits

- A node's run of instances is fixed between full encodes. A node that gains a background, a text that outgrows its glyph slots, an added node, or a scroll past the encoded band makes the next frame a full encode (about 200 µs for 1,000 rows, since it skips what lies outside the band).
- Each node keeps its slot in the instance buffer, so zero-sized slots stay where texts shrank or nodes went out of view until the next full encode.
- Damage is one bounding rect per frame: two small changes far apart repaint the area between them too.
- The font covers ASCII only; Cyrillic and other scripts draw as a box per character (editing and wrapping still handle them).
- Text between two backgrounds starts a new batch, so a list of text rows costs two batches per row.
- A faded parent multiplies its alpha into each child, so overlapping children of a half-transparent parent show through each other (no offscreen group pass).
- `blood test --engine vm` cannot write files, so `to_ppm()` output can only be saved from a native run (`blood run` needs LLVM/Clang + Visual Studio Build Tools).
