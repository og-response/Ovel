# Ovel

**Ovel** is a minimal-memory, retained-mode, visual-first GPU UI framework written in **Blood** (`v0.0.26`).

It combines:
- **A — Retained SoA Core (`core.blood`)**: flat Structure-of-Arrays arena (**44 bytes/node**), dirty-only patch queue, no-op write elision, and O(1) layer-cached scrolling (0 child nodes re-encoded).
- **B — Visual-First Engine (`visual.blood`)**: `GlassSpec` backdrop blur (24-byte value type), `TextGradient`, critically-damped `Spring` physics, `SharedTransition` between screens/windows, multi-window shared `AtlasPool`, and `obsidian` / `pearl` / `ovel_glass` themes.
- **C — AI & DevTools (`ai.blood`)**: incremental streaming Markdown (`O(delta)` append), `O(1)` `virtual_window`, and zero-alloc `fuzzy_score` for command palettes.
- **Layout (`layout.blood`)**: zero-allocation Flex/Column/Row solver writing directly into the SoA tree with dirty-geometry skip.
- **Render (`render.blood`)**: automatic state-coalescing `DrawList` batcher + deterministic headless RGBA8 `FrameBuffer` rasterizer (solid rects, alpha-blended glass, horizontal gradients, 1px borders), `diff_pixels` visual regression check, and `to_ppm()` image export.
- **Widgets (`widgets.blood`)**: retained theme-styled `panel`, `glass_card`, `button`, `text_block`, and `scroll_view` builders.
- **Input (`input.blood`)**: layer-scroll-aware reverse-painter `hit_test`, dirty-only hover/pressed/focus `InputState`, wrapping `Tab`/`Shift+Tab` focus ring, and `Keymap` chord matcher.
- **Text (`text.blood`)**: FNV-1a `ShapeCache`, greedy `wrap_text`, and `TextEditor` with selection, `select_all`, `insert`, `backspace`, and undo/redo history.
- **Overlay & Motion (`overlay.blood`)**: z-ordered `OverlayStack` (modal, popover, tooltip, toast) with Escape dismissal and auto-pruning `AnimPool` (settled springs are dropped immediately for 0 idle CPU).
- **Accessibility (`a11y.blood`)**: flat semantic `SemTree` (`Window`, `Group`, `Button`, `Text`, `TextInput`, `ScrollArea`, `Modal`, `List`) with dirty-only announcement flushing.
- **Host (`host.blood`)**: pure-Blood `FramePacket` platform contract + `HeadlessHost` stepping animations, dirty commit, batch encoding, rasterization, and a11y deltas.
- **Showcase (`showcase.blood`)**: end-to-end AI glass workspace driven through `HeadlessHost`.

## Quick start

```powershell
blood check
blood test --engine vm
```

With LLVM/Clang + Visual Studio Build Tools installed, run native wall-clock and heap allocation benchmarks (`std.perf.now_ns()`, `std.perf.heap_allocs()`):

```powershell
blood run
```

## Ovel vs Elm-style full rebuild (`pkg/ui` model)

Verified by `blood test --engine vm` (**14/14 passed**):

| Metric / Scenario | Ovel | Rebuild model | Improvement |
|---|---|---|---|
| Memory per node | **44 B** | 112 B | **2.5× less** |
| Single-node update (`200 nodes × 50 frames`) | **50** nodes, **0** frame allocs | 10,000 nodes, 50 allocs | **200× less work** |
| Layer-cached scroll (`200 nodes × 50 frames`) | **0** nodes encoded | 10,000 nodes | **∞ less encode** |
| Streaming Markdown (`80 chunks`) | `O(delta)` incremental | `O(N²)` full re-parse | Linear vs quadratic |
| Virtual list (`2,000 rows × 10 ticks`) | **316** rows materialized | 20,000 rows | **63× less work** |
| Batching (`50` identical panels) | **1** draw batch (49 merged) | 50 draw calls | **50× fewer calls** |
| Unchanged flex layout re-run (`3` children) | **0** writes, **3** skipped | 3 writes | Dirty-skip |
