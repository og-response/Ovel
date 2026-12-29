# Ovel

**Ovel** is a minimal-memory, retained-mode, visual-first GPU UI framework written in **Blood** (`v0.0.26`).

It combines:
- **A — Retained SoA Core (`core.blood`)**: flat Structure-of-Arrays arena (**44 bytes/node**, text in a side store: a node keeps its slot when its text changes, and an unchanged `set_text` costs nothing); a root has parent `NO_NODE` and every other parent already exists, so parents always come before their children; dirty-only patch queue, no-op write elision, and O(1) layer-cached scrolling (0 child nodes re-encoded).
- **B — Visual-First Engine (`visual.blood`)**: `GlassSpec` backdrop blur (24-byte value type), `TextGradient`, critically-damped `Spring` physics, `SharedTransition` between screens/windows, multi-window shared `AtlasPool`, and `obsidian` / `pearl` / `ovel_glass` themes.
- **C — AI & DevTools (`ai.blood`)**: incremental streaming Markdown (`O(delta)` append, `block_text` for display, fenced code blocks that open and close even when a fence arrives split across chunks), `O(1)` `virtual_window`, and zero-alloc `fuzzy_score` for command palettes.
- **Layout (`layout.blood`)**: zero-allocation Flex/Column/Row solver writing through `Tree.set_rect`: unchanged rects are skipped, moved ones are marked dirty for the next frame.
- **Font (`font.blood`)**: built-in 5×7 bitmap font for printable ASCII (one packed `u64` per glyph, no allocation), a hollow box for any other character, and the text metrics layout uses: `fit_cols`, `fit_lines`, `box_height`.
- **Render (`render.blood`)**: instanced `DrawList`: consecutive instances with the same kind and layer share one batch, and each keeps its own rect and color. Opacity and visibility pass down the tree in one forward pass (a hidden or faded parent hides or fades its subtree) and scale the color alpha; hidden and fully transparent nodes are not encoded. Each layer has a view (scroll offset + clip) applied at raster time, so a scroll-only frame refreshes views and re-encodes nothing. Text nodes emit one `CMD_GLYPH` instance per visible character, word-wrapped to the node's width and cut at its height; a button centers its label. Damage tracking: each node is compared with how it looked at the last encode, and a layer whose view moved damages its clip; `repaint` clears and redraws only that area (a scissor rect on a GPU), and the result equals a full redraw. Deterministic headless RGBA8 `FrameBuffer` rasterizer (solid rects, alpha-blended glass, horizontal gradients, glyphs, 1px borders, clipping), `diff_pixels` visual regression check, and `to_ppm()` image export.
- **Widgets (`widgets.blood`)**: retained theme-styled `panel`, `glass_card`, `button` (with its label), `text_block` (with its text), and `scroll_view` builders. A scroll view sits in its parent's layer; its children go in a content layer clipped to the view.
- **Input (`input.blood`)**: reverse-painter `hit_test` through the same layer view as the renderer (scroll offset, clip, half-open edges, hidden ancestors), dirty-only hover/pressed/focus `InputState`, wrapping `Tab`/`Shift+Tab` focus ring, and `Keymap` chord matcher.
- **Text (`text.blood`)**: FNV-1a `ShapeCache`, greedy `wrap_text`/`wrap_into` (counts characters, not bytes; `wrap_into` reuses its buffer), and `TextEditor` with selection, `select_all`, `insert`, `backspace`, `move_left`/`move_right` (Shift extends), and undo/redo history. Backspace and arrows step over whole UTF-8 characters (Cyrillic, emoji).
- **Overlay & Motion (`overlay.blood`)**: z-ordered `OverlayStack` (modal, popover, tooltip, toast) with Escape dismissal and auto-pruning `AnimPool` (settled springs are dropped immediately for 0 idle CPU).
- **Accessibility (`a11y.blood`)**: flat semantic `SemTree` (`Window`, `Group`, `Button`, `Text`, `TextInput`, `ScrollArea`, `Modal`, `List`) with dirty-only announcement flushing.
- **Host (`host.blood`)**: pure-Blood `FramePacket` platform contract + `HeadlessHost` stepping animations, dirty commit, batch encoding (or a view refresh on scroll-only frames), a repaint of the damaged area only, and a11y deltas. `FramePacket.encoded_cmds` reports the instances rebuilt each frame and `damage_px` the pixels repainted.
- **Showcase (`showcase.blood`)**: end-to-end AI glass workspace driven through `HeadlessHost`: streamed Markdown blocks become feed rows that show their text (markers stripped), sized to their wrapped lines and stacked by the flex solver, scrolling the feed moves pixels with 0 dirty nodes and 0 re-encoded instances and repaints only the feed viewport, the header fade repaints only the header, and the final frame equals a full redraw.

## Quick start

```powershell
blood check
blood test --engine vm
```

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

Median µs per frame, with heap allocations over the 200 frames in brackets. One release build on one Windows PC; three more runs stayed within about 10%, except cold, which is a single sample and moves by up to 50%.

| Frame | Ovel, all rows | `pkg/ui`, all rows | Ovel, window | `pkg/ui`, window | Ovel, window + CPU raster |
|---|---:|---:|---:|---:|---:|
| cold (build + first frame) | 919 (1,113) | 1,693 (13) | **39** (67) | 239 (6) | 520 (67) |
| idle | 0.0 (0) | 0.0 (0) | 0.0 (0) | 0.1 (0) | 0.0 (0) |
| color | 210 (1) | 686 (0) | **6.8** (1) | 32 (0) | 21 (1) |
| text | 212 (0) | 726 (0) | **6.8** (0) | 35 (0) | 23 (0) |
| scroll | **0.1** (0) | 357 (0) | **0.1**, p95 6.9 (14) | 34 (0) | 311 (14) |

What it shows:

- Like for like, Ovel's change frames are 3–5× faster, and its scroll does not touch the instance buffers: only the layer offset moves.
- Without a window, Ovel is 6× slower than `pkg/ui` with one. Any change makes `encode_tree` re-encode the whole tree: 26,910 instances for 1,000 rows, one per glyph.
- `pkg/ui` makes 0 allocations on warm frames. Ovel stores an owned string per text node, so each row that scrolls into the window allocates once, and building 1,000 rows allocates over 1,000 times.

What it does not show:

- `pkg/ui` does more per frame: the accessibility tree, hit regions, focus and control ownership, and motion. Ovel keeps these in separate modules that this frame does not run.
- Text work differs. `OutlineText` returns fixed metrics, and `pkg/ui` emits one run per string for the GPU host to shape later. Ovel emits one instance per glyph of a 5×7 bitmap font. Proportional text would cost Ovel more.
- Nothing reaches a GPU or the screen. The CPU raster column adds Ovel's software rasterizer, which `pkg/ui` leaves to the GPU; it shows what painting pixels on the CPU costs.

## Ovel vs a model of full rebuild

The rebuild side here is a model written in this repo (`bench.blood`), not `pkg/ui` itself. Verified by `blood test --engine vm` (**24/24 passed**):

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

- When any node changes, `encode_tree` re-encodes every node: about 210 µs for a 1,000-row feed. Window long feeds (as `compare/` does) until encoding is incremental.
- Each text node owns its string, so setting a new text allocates once.
- Damage is one bounding rect per frame: two small changes far apart repaint the area between them too.
- The font covers ASCII only; Cyrillic and other scripts draw as a box per character (editing and wrapping still handle them).
- Text between two backgrounds starts a new batch, so a list of text rows costs two batches per row.
- A faded parent multiplies its alpha into each child, so overlapping children of a half-transparent parent show through each other (no offscreen group pass).
- `blood test --engine vm` cannot write files, so `to_ppm()` output can only be saved from a native run (`blood run` needs LLVM/Clang + Visual Studio Build Tools).
