# Ovel

**Ovel** is a minimal-memory, retained-mode, visual-first GPU UI framework written in **Blood** (`v0.0.28`). The library has no C code; its Windows host, `win/`, is one C file on Direct3D 11, and `window/`, which shows the CPU's frame, is one C file per system.

It combines:
- **A — Retained SoA Core (`core.blood`)**: flat Structure-of-Arrays arena (**46 bytes/node**); all text lives in one byte arena, so a text node allocates nothing of its own: a new text that fits the node's room is written in place, one that outgrows it moves to the arena's end with half again as much room, and the arena compacts once abandoned bytes outweigh live ones; an unchanged `set_text` costs nothing; `commit_frame` keeps the drained ids (`committed`) for the renderer; a root has parent `NO_NODE` and every other parent already exists, so parents always come before their children; nodes are painted in the order they were added, and `paint_after` puts those that a view adds later under what already lies over it, such as a menu; dirty-only patch queue, no-op write elision, and O(1) layer-cached scrolling (0 child nodes re-encoded).
- **B — Visual-First Engine (`visual.blood`)**: `GlassSpec` backdrop blur (24-byte value type), `TextGradient`, critically-damped `Spring` physics, `SharedTransition` between screens/windows, multi-window shared `AtlasPool`, and `obsidian` / `pearl` / `ovel_glass` / `crimson` themes, and the pair `indigo` (dark) and `daylight` (light): deep blue or white surfaces, one accent with its own ink (`Theme.on_accent`), rounder corners and soft shadows under cards and popups (`Theme.shadow`, `widgets.shadow`). `graphite` (dark) and `porcelain` (light) are the quiet pair: near-black or warm white, thin edges (`Tree.set_edge` draws one inside a box, round its corners, without a node of its own; `widgets.sheet` is a surface with one), a soft light on the top of buttons and tiles (`Theme.sheen`, `Tree.set_sheen`), and headings in a stronger font (`Tree.set_heading_fonts`, `widgets.label_in`).
- **C — AI & DevTools (`ai.blood`)**: incremental streaming Markdown (`O(delta)` append, `block_text` for display, fenced code blocks that open and close even when a fence arrives split across chunks), `O(1)` `virtual_window`, and zero-alloc `fuzzy_score` for command palettes.
- **Layout (`layout.blood`)**: zero-allocation Flex/Column/Row solver writing through `Tree.set_rect`: unchanged rects are skipped, moved ones are marked dirty for the next frame.
- **Font (`font.blood`)**: built-in 5×7 bitmap font for printable ASCII, Cyrillic (А–я, Ё, ё) and « » — – … ° • ← → № (one packed `u64` per glyph, no allocation; Cyrillic letters that share a Latin shape reuse it), a hollow box for any other character, and the text metrics layout uses: `fit_cols`, `fit_lines`, `box_height`. Glyph instances carry the Unicode code point (`ovel.text.decode_at`). `Font` is what a tree measures and wraps text with: the bitmap font, or a TrueType font from `Font.from_ttf(bytes, size_px)`. A tree holds two, one for UI text and one for code (`Tree.set_fonts(ui, mono)`, `Tree.set_mono(id, true)`); the app passes the font files in, and the library embeds none. `Font.add_fallback(face)` gives a font a face for the characters it lacks, such as Japanese or Korean; several are tried in order, and measuring, wrapping and the caret use the same choice. `Tree.set_text_size(id, k)` draws one node's text `k` times its font's size, up to 8: a heading at 2 or a caption at 0.8. Its lines, their spacing and where they wrap scale with it, and the box keeps its inset; `widgets.sized_width`, `sized_height` and `sized_lines` measure it in the UI font. A TrueType font rasterizes the glyphs at that size from the same bytes, so a second size costs atlas room, not a second copy of the font; the bitmap font takes the nearest whole size, at least 1. Sizes live in a table of their own, so a node without one costs nothing. Fields and the editor place their caret at the font's own size: give a text that is edited no size of its own. `Tree.set_inks(id, runs)` colors parts of one text node, and an `Ink` can also make its part bold, italic, underlined or struck through (`STYLE_BOLD`, `STYLE_ITALIC`, `STYLE_UNDERLINE`, `STYLE_STRIKE`), or fill behind it with `bg`, as inline code is shown. Bold and italic are drawn from the same face: a bold glyph's strokes are 0.04 em wider, drawn twice that far apart, and an italic one leans about 11 degrees. Both keep their advance, so styled words wrap, and a caret stands, where plain ones would, and no second font file is loaded. The bitmap font strikes a bold glyph twice and has no italic. A part's lines and fill are rects in its node's run, cut to the node.
- **TrueType (`ttf.blood`, `atlas.blood`)**: a reader for `.ttf` files and `.ttc` collections with `glyf` outlines (simple and compound glyphs), `cmap` formats 4 and 12, `hmtx`, and pair kerning from `GPOS` (lookup types 2 and 9); a rasterizer that turns an outline into an 8-bit coverage mask by signed area per pixel; and a glyph atlas, one R8 texture packed in shelves. A glyph rasterizes once per quarter-pixel offset; the atlas starts at 256×256, grows to 2048×2048 and keeps every slot's texels when it grows, and when it is full it starts over and the renderer lays text out again. That second layout never clears the atlas: if the text on screen needs more than 2048×2048, the glyphs that do not fit draw nothing. Once the screen changes, the atlas starts over 8 frames after its last clear, and the text that fits then comes back; `DrawList.wants_frame()` (and `needs_next_frame` in the headless host) asks for those frames, and a retry that still finds no room waits for the next change, so an idle screen stays idle. Hidden and faded text asks the atlas for nothing. It takes no memory until the first glyph, so a tree in the bitmap font pays nothing for it. `atlas.take_dirty()` gives the rect a GPU host uploads.
- **PNG (`png.blood`)**: `ovel.png.decode` reads a PNG file into a `Picture`: `0xRRGGBBAA` pixels, the color not multiplied by the alpha. It reads every color type and bit depth, palettes and their transparency, a transparent gray or RGB color, the five row filters and the deflate stream they are packed in, and it checks the stream's sum. Codes up to 9 bits long come from a table and longer ones bit by bit: a 1024×768 photo reads in 23 ms (`blood test --release`). A file it cannot follow gives `.None`. It never reads past the file's end, and a header that asks for more than 4096 × 4096 pixels or a side past 16384 is refused before anything is allocated.
- **Zoom**: the kit works in units, and a one-line box is 11 units high in every font. `Tree.set_zoom(z)` draws `z` pixels per unit: node rects scale with their edges rounded, so neighbours still meet, and a TrueType font keeps its pixel size and pads its line box to 11 units, so a kit laid out for the bitmap font fits Inter at zoom 2 with no change. That holds while the font's ink is at most 10 units at the zoom, about 7 px of font size per unit of zoom (Inter 14 px from zoom 2). A taller font suits an app's own boxes; the kit's one-line boxes cannot hold it, and a line that does not fit its box is not drawn. The bitmap font scales by whole pixels. With the bitmap font at zoom 1, every pixel is as before. A TrueType font's sizes in units change with the zoom, and boxes the kit sized from it keep theirs: when the zoom changes, set fonts made for it and build the tree again. `Tree.set_scale(s)` is the screen's own scale on top of that, for a window that moved to another screen, 1.5 at 150%: rects and glyphs get `s` times more pixels, text is rasterized at its new size, and every size in units stays, so a page laid out at one scale fits at any other and no line wraps in a new place.
- **Images (`image.blood`)**: `DrawList.images` keeps the app's pictures, `0xRRGGBBAA` pixels with straight alpha, and a `KIND_IMAGE` node shows one with `Tree.set_image`: one 32-byte instance. An image as large as its node in pixels is copied row by row, a 1920x1080 one in 0.3 ms, and stays sharp when rounding makes the node a pixel larger or smaller; any other size is stretched smoothly, in whole numbers, so the CPU and the GPU draw the same pixels. The pixels of an image never change: `add` gives a new id for new pixels, so an unchanged node costs nothing, and `remove` gives the buffer back for the next image. The Direct3D 11 host sends each image once, as a texture of its own. `Tree.set_fit` says how an image fills its node: stretched (`FIT_FILL`, until set), whole and in its proportions in the node's middle (`FIT_CONTAIN`), or over all of the node in its proportions, cut evenly at its edges (`FIT_COVER`); the fit stays when the node shows another image. The node's radius rounds the picture as it is drawn, a contained one by at most half its own shorter side. Both are worked out in whole pixels, the same steps on the CPU and in the GPU shader, and cost nothing more but in the rows of the rounded corners, which are drawn pixel by pixel.
- **Render (`render.blood`)**: instanced `DrawList`: consecutive instances with the same pipeline and layer share one batch, and each keeps its own kind, rect and color. Rects, gradients and glyphs share the quad pipeline (its shader picks the fill by instance kind), so a feed of text rows is one draw per layer; glass reads the backdrop and has its own pipeline. `Tree.set_radius` rounds a box's corners: its fill is cut to the rounded rect, with the edge anti-aliased in sixteen steps. `Tree.set_soft` fades a box's fill over a width inside its edges, on each axis, and the two ramps multiply, as a blurred box fades: a shadow is a soft node a little larger than the card it is under. A soft node is only paint: `hit_test` passes through it to what is below. A node has one or the other, both in the node's radius column, so they cost no memory; glass stays square. The rect instance carries the shape in its glyph field in whole pixels, and its coverage is worked out in whole numbers, the same steps on the CPU and in the GPU shader, so both draw the same pixels. Opacity and visibility pass down the tree in one forward pass (a hidden or faded parent hides or fades its subtree) and scale the color alpha; hidden and fully transparent nodes draw nothing. `Tree.set_group` makes a node a group: its subtree draws at full alpha into an offscreen layer that composites with the node's opacity, so overlapping children of a half-transparent card do not show through each other, and children's opacity is relative to the group. A group's run starts with a `CMD_GROUP_BEGIN` instance (alpha and enclosing group), the run of its last node ends with a `CMD_GROUP_END`, and every instance names the group it draws into (`DrawCmd.group`); these go in their own `PIPE_GROUP` batches, where a GPU host switches render targets. A group composites where its last node draws, so a node outside it that is painted between draws under it. Groups nest, and their spans in the buffer may overlap without nesting. The software rasterizer keeps one frame-sized layer per group open at once, made on first use; fading a group rewrites one instance and repaints its subtree's area. Nothing of this runs before the first group. Each layer has a view (scroll offset + clip) applied at raster time. Each node owns a fixed run of instances (a background slot, then glyph slots; unused ones are zero-sized), and `DrawList.sync` does the least work that is correct: nothing when idle, the layer views only for a scroll that stays inside the encoded band, an in-place rewrite of the runs of changed nodes (and of nodes whose inherited alpha changed), with added nodes appended at the end of the buffer (they come last in painter order, unless `Tree.paint_after` moved them: `regrow` then puts them in between). When a node outgrows its run (a growing text, a first background) or a scroll leaves the band, `regrow` moves the runs of unchanged nodes in place with memory copies and lays out only the changed nodes, the ones that entered or left the band, and the added ones; a growing text then gets spare glyph slots, and so does every text that changed in place since the last layout, so the next longer text fits without one. A patch writes the background slot and the new glyphs, and clears only the slots the old text used past them. `sync` returns the instances it wrote: after a regrow, the fresh runs and the runs that moved, not the whole buffer. Nothing re-encodes the whole tree after the first frame. Runs skip nodes outside their layer's band: what the view shows plus one view size past each edge. Spare glyph slots and the empty slot a hidden node keeps cost 36 B each and draw nothing. Text nodes emit one `CMD_GLYPH` instance per visible character, word-wrapped to the node's width and cut at its height; a button centers its label. In a TrueType font a character is a `CMD_ATLAS` instance instead: its rect is the glyph's mask, placed at the pen with kerning, and its glyph field holds the mask's texel position in the atlas. Icons stay bitmap glyphs in any font. Damage tracking: each node is compared with how it looked at the last encode, and a layer whose view moved damages its clip. Damage is up to `MAX_DAMAGE` (8) rects that never overlap: a new rect absorbs the ones it overlaps or borders, and a ninth merges with the rect it wastes least on. `repaint` clears and redraws only those rects (one scissor rect each on a GPU), and the result equals a full redraw. On the CPU a layer that scrolled moves inside the frame buffer, and `repaint` draws only what came into view, what changed, and the ends of what stands still over the layer or under it. Deterministic headless RGBA8 `FrameBuffer` rasterizer (solid rects, alpha-blended glass, horizontal gradients, glyphs, 1px borders, clipping), `diff_pixels` visual regression check, and `to_ppm()` image export.
- **Widgets (`widgets.blood`)**: retained theme-styled `panel`, `glass_card`, `button` (with its label), `gradient_text`, `text_block` (with its text), `label` (glyphs only), `badge` (sized to its text), `divider`, and `scroll_view` builders, `ellipsized(t, s, w)`, which shortens a title to one line that ends with an ellipsis, plus `text_width(t, s)`, `text_height(t, lines)` and `wrapped_lines(t, s, w)` for sizing in the tree's font. A scroll view sits in its parent's layer; its children go in a content layer clipped to the view. `button_tone` gives a button one of four tones: `BUTTON_PRIMARY` (the accent, as `button` has), `BUTTON_SECONDARY` (the raised surface), `BUTTON_GHOST` (accent text, no fill) and `BUTTON_DANGER`. Across the kit, boxes, buttons, fields and panels round their corners by `Theme.radius` (3 units; 0 keeps them square), and switches, sliders, chips, avatars, step markers and skeleton lines are round; tables, tabs and the drawer's edge stay square.
- **Controls (`controls.blood`)**: stateful `checkbox`, `switch`, `radio_group`, `slider`, `progress_bar`, `tabs`, `text_input` and `text_area` (over `TextEditor`), `tooltip`, and `focus_ring`. A text field clips a scroll layer of its own that holds the selection, the text (or a muted placeholder) and the caret: `text_input` is one line that scrolls sideways to keep the caret in view, `text_area` wraps at the box width, takes Enter as a line break, moves by line with Up/Down (keeping the column) and scrolls down. Both select with Shift and any key that moves the caret, or Shift+click. `on_press` places the caret at the nearest character gap, selects the word on a double click and the line on a triple one, and `on_drag` goes on by the same unit. Ctrl or Option moves and deletes by word, Cmd up to the line's end; Ctrl+A, Ctrl+Z, Ctrl+Y and Ctrl+Shift+Z work. The field has no clipboard of its own: `on_key` returns a `KeyReply`, where `Copy(text)`, `Cut(text)` and `Paste` ask the host for it. `set_marked` shows the text an input method has not finished yet, which `content` leaves out, `caret_at` says where the caret is on the screen, and `on_wheel` scrolls without moving the caret. Each is a small struct of node ids and state; it reads its geometry back from the tree, so layout can move it. `on_click`, `on_press` and `on_key` take the node or key from `InputState` and say whether they used it. A change writes only the nodes that look different: a checkbox click patches one node in place.
- **List (`list.blood`)**: `VirtualList`, a scroll view over a ring of row nodes sized to the view plus overscan. Row `r` lives in slot `r % pool`; a scroll moves the layer and rebinds only the rows that came into view. It keeps no copy of the rows: calls that may bind a row take the texts as a slice. `node_of` and `row_at` map rows to nodes and back; `set_rows` follows a feed that grows or shrinks. `set_row_h` gives a row its own height: the list then keeps heights and a running sum of row tops up to the last such row (8 B a row), finds the first row in view by binary search, and moves the scroll with a row above the view so the view stays still. `resize` follows a new view size. The ring grows when the view gets taller or a row gets shorter than any before; it never shrinks.
- **Input (`input.blood`)**: reverse-painter `hit_test` through the same layer view as the renderer (scroll offset, clip, half-open edges, hidden ancestors), dirty-only hover/pressed/focus `InputState` (a press focuses the nearest focusable node at or above the hit, so a press on a label focuses its control) that knows the left, right and middle button and counts clicks by time and distance, drags that start after a small distance and hold the pointer (`capture`, then `DragStart`, `Drag` and `Drop` with the node under the pointer, or `cancel_drag`, and `pointer_lost` when the system takes the pointer away), `wheel`, which finds the nearest scroll layer under the pointer and then the one around it (`Wheel.outer`), wrapping `Tab`/`Shift+Tab` focus over nodes with `FLAG_FOCUSABLE` (buttons get it when added) that allocates nothing, `KEY_*` codes (a printable key is its code point; named keys sit above Unicode), and `Keymap` chord matcher.
- **Text (`text.blood`)**: FNV-1a `ShapeCache`, greedy `wrap_text`/`wrap_into` (counts characters, not bytes; `wrap_into` reuses its buffer), and `TextEditor` with selection, `select_all`, `insert`, `backspace`, `delete_forward`, `place`, `move_left`/`move_right` (Shift extends), `selected`, `move_word`, `delete_word`, `select_word`, `set_marked` for unfinished input, and undo/redo. A word ends at spaces, signs and line breaks; Chinese and Japanese, which put no spaces between words, go by runs of one script. The text is a byte buffer edited in place; the history is a log of edits whose bytes share one arena, capped at 128 steps and 16 KiB (the oldest quarter goes past either), so a warm edit, undo or redo allocates nothing. Backspace and arrows step over whole UTF-8 characters (Cyrillic, emoji).
- **Overlay & Motion (`overlay.blood`)**: z-ordered `OverlayStack` (modal, popover, tooltip, toast) with Escape dismissal and auto-pruning `AnimPool` (settled springs are dropped immediately for 0 idle CPU).
- **Accessibility (`a11y.blood`)**: flat semantic `SemTree` (`Window`, `Group`, `Button`, `Text`, `TextInput`, `ScrollArea`, `Modal`, `List`, `Checkbox`, `Switch`, `Radio`, `Slider`, `ProgressBar`, `Tab`) with a state value per node (checked, selected index, or thousandths) and dirty-only announcement flushing.
- **Host (`host.blood`)**: pure-Blood `FramePacket` platform contract + `HeadlessHost` stepping animations, dirty commit, `DrawList.sync`, a repaint of the damaged area only, and a11y deltas. `HeadlessHost.with_capacity` sizes the tree and draw list up front. `FramePacket.encoded_cmds` reports the instances written each frame and `damage_px` the pixels of the damaged area; `HeadlessHost.damage` keeps the rects themselves, for a host that presents only what changed. `resize` gives the frame a new size and repaints all of it, `set_scale` follows the screen's scale, `size` is the window in kit units, and `needs_frame` says whether the next step has anything to do. `Event` is what any window tells the app, in kit units.
- **Windows host (`win/`)**: `WinHost` puts a tree in a window and draws it with Direct3D 11. The C side, `ovel_win.c`, holds the window, the device, a flip-model swap chain and the GPU buffers, and turns window messages into a queue of five-int events; the Blood side, `host.blood`, decides what to send. A frame copies to the GPU only the instance spans `DrawList.sync` wrote (`DrawList.uploads`, up to 8 spans, nearest ones merged), new images, the atlas's dirty rect and the layer views, then draws once per damage rect, scissored, and presents those rects only. Instances keep their 32 bytes on the GPU: one vertex buffer, one draw of 4 vertices per instance, and one shader (`quad.hlsl`) that picks rect, gradient, bitmap glyph or atlas glyph by kind and clips by the layer's view. A group draws into its own layer and composites with its alpha. With nothing changed a frame draws nothing, and `wait(WAIT_EVENT)` sleeps in the message wait; `WAIT_TICK` wakes at the next vertical blank, or twice a second while the window is hidden (minimized, or on a locked screen), and then nothing is drawn until it shows again. Layer views go to the GPU in whole pixels, cut as the CPU cuts them, in a buffer that grows with the tree's layers. Messages are pumped on a fiber of their own, so frames go on while the window is dragged or sized. A lost device (a driver update, a reset) is made again and the frame drawn whole. A process has one host. Off Windows, `stub.c` answers every call, `WinHost.open` gives `.None`, and the rest of the workspace builds and runs as before. Its tests draw scenes on Windows' software rasterizer (WARP) and compare every pixel with the CPU rasterizer: fills, blends, glass, images, bitmap and TrueType text, a faded group, a scrolled layer, a second frame drawn from its damage rects, twenty groups open at once, a scroll by a fraction of a pixel, and a layer numbered past 300. `shaders.sh` compiles the shader into `shaders.h`, which is committed, so a build needs only clang and the Windows SDK.
- **Window (`window/`)**: `WindowHost` puts a `HeadlessHost` in a system window: `open`, `poll(wait)` for the events since the last call, `frame` to step and copy only the damaged rects to the window, and `close`; also `set_title`, `set_theme` for the title bar, `set_cursor`, `set_min_size`, `clipboard`, `set_clipboard`, and `wake` for another thread, for which a program provides `Waker` beside `Native`. `open_frameless` opens it on Windows without the system's title bar, for an app that draws a bar of its own: `set_frame_areas` says which rects drag the window and which are its minimize, maximize and close buttons, and Windows still resizes it from its edges, snaps it, offers the places to snap to over the maximize button, maximizes it on a double click of the bar, keeps a maximized one on the screen and gives it its shadow. `minimize`, `toggle_maximize`, `restore` and the `Maximized` event go with it. On Linux and macOS the window opens with the system's bar, `is_frameless` is false and these commands and that event do not work yet. `ask_file` shows the system's own dialog and returns at once, so the window goes on drawing; the path comes as a `File` event, the same one a file dropped on the window brings (on Linux only the dialog, from `zenity` or `kdialog`). `ask_save` shows the save dialog with a title, a suggested name and the endings to save as; it asks before an existing file, and the path comes as a `SavePath` event. `open_url` opens an `http`, `https` or `mailto` address with the system's program for it, and `open_folder` shows a folder in the file manager; neither ever runs a file. A resize or a new screen scale has reached the frame buffer before its event comes. An input method's unfinished text comes as `ImeMarked`, for `TextInput.set_marked`, and the finished one as `ImeCommit`; a press or a lost focus ends the unfinished text before the app hears of it. `set_text_caret` takes `TextInput.caret_at`: the input method opens its list of words there, and while no text field has the focus it leaves the keys alone; when the app moves the focus itself, what was unfinished in the old field is dropped. `poll` sleeps while nothing changes and comes back at the next display tick while something does, so an idle window costs no CPU. The C side is one file per system, behind the same functions: `win32.c`, with the window on a thread of its own, so it keeps drawing while the user drags an edge, and `x11.c` for Linux, on Xlib alone, which a Wayland desktop runs through XWayland and which takes the scale and the theme from the desktop's settings, and `cocoa.m` for macOS, on AppKit, which opens windows on the main thread only. Its test runs a real window that stays off the screen, sends it the system's own messages, and compares the window's pixels with the frame buffer.
- **Showcase (`showcase.blood`)**: `run_settings` builds a 240×160 settings panel from every control and drives it with pointer and key input through `HeadlessHost`: a checkbox click writes 4 instances (the box, the mark and the focus ring) and repaints a 16×16 box, and a list scroll writes none. `run_workspace` is an end-to-end AI glass workspace driven through `HeadlessHost`: streamed Markdown blocks become feed rows that show their text (markers stripped), sized to their wrapped lines and stacked by the flex solver, scrolling the feed moves pixels with 0 dirty nodes and 0 re-encoded instances and repaints only the feed viewport, the header fade repaints only the header, and the final frame equals a full redraw.
- **Icons (`icons.blood`)**: 42 icons, smooth in TrueType text and pixel glyphs in the bitmap font, at U+E000 and up (`ovel.icons.CHECK`, `ovel.icons.STAR`, …) with their names in `NAMES`. Put one in any text with `text(code)` or its `\u{...}` escape. `shape(code, size)` and `ovel.display.smooth_icon` draw one at any size.
- **Display (`display.blood`)**: pieces that show something and take little input: `icon`, `big_glyph`, `avatar` (with an online dot), `callout` (info, ok, warning, danger), `key_cap`, `meter`, `skeleton` (with a shimmer), `empty_state`, `spinner`, `chip` (removable) and `breadcrumb`. Each keeps its node ids in a small struct, and a change writes only the nodes that look different.
- **Eased changes (`motion.blood`)**: `Glide` carries a number to a new value and rests; `touch` eases the fill of buttons, tabs, segments and rows under the pointer and while pressed (`add`, `on_hover`, `on_press`, `on_release`, `tick`). `animate()` on a `Switch`, `Tabs`, `Segmented` or `TreeView` lets its knob, bar, pill or mark slide, by its own `tick`; without it they jump, as before. `segmented_wide` shares a given width among equal segments.
- **Dashboard (`dashboard.blood`)**: `card` with a soft shadow, `ring` (progress with the percent), `dial` (ticks and a value, turned by hand or keys), `counter` (a large number), `sparkline` (line over a filled area), `period_switch` and `levels` (upright sliders). A new value glides in; `tick` says whether it still moves, and a resting card costs nothing.
- **Pickers (`pickers.blood`)**: controls that choose a value: `icon_button` (plain or toggle), `segmented`, `number_field`, `steps`, `pager` (with gaps between page numbers), `select`, `menu` (with shortcuts, separators, off commands in grey and danger ones in the danger color), `combobox` (filters as you type), command `palette` (ranked by `fuzzy_score`), `calendar` and `date_picker`. `on_click` takes the node a press ended on, `on_key` the focused node and a key; both say whether they used it, and the two with a text field pass its clipboard requests on. A menu's highlight follows the pointer, Up and Down skip what cannot run, Home and End go to the ends, and a letter goes to the next command that starts with it; `Menu.open_within` opens it at the pointer for a context menu, to the left of or above the point where it would cross the window's edge. Every list that opens over the page, a menu's, a select's or a combobox's, casts a soft shadow that takes no press.
- **Surfaces (`surfaces.blood`)**: pieces that hold content and move it: `accordion`, `dialog` (modal, Escape cancels), `drawer` (slides in a scroll layer), `toaster` (fades each toast as a group), `popover`, `split_pane`, `table` (sorts by a column, numbers as numbers; a drag of a column's right edge sets its width, at least `COL_MIN`, and the columns to its right follow), `tree_view` (the outline of a document or a tree of files: only the rows in view have nodes, so thousands of entries cost a screenful; long titles end with an ellipsis), `scroll_area` and `virtual_grid` (a ring of cells that the app fills, such as page thumbnails: it says which cells enter and leave, each row can have its own height, and one cell is chosen). They lean on what the core does cheaply: a hidden node hides its subtree, a scroll layer moves its content in O(1), and a group fades as one layer.
- **Paths and gradients (`path.blood`)**: `ovel.path.Path` holds the corners of a shape (`point`, `close`) or makes one: a `stroke`, a `star`, a `sector` of a ring, or any shape SVG path data draws. `svg(d, view_w, view_h, w, h, stroke)` reads M, L, H, V, C, S, Q, T, A and Z, absolute and relative, a command repeating while numbers follow it (it stops at the first thing it cannot read and keeps what came before), and fits the view box to a box `w` by `h` units from the node's corner: scaled evenly and centered, as SVG does. A `stroke` of 0 fills by the nonzero rule; a wider one draws the lines that wide in the view's units, with round ends and joins. `Shape` builds the same in code (`move_to`, `line_to`, `quad_to`, `cubic_to`, `arc_to` with one of four `Arc` ways, `circle`, `close`) for `Path.shape`. Curves and round joins become corners within 0.03 of a unit; a stroke is one outline round each line, so its edge is covered once, and strokes that cross in one path add up. The fit is made when the path is set: a node that changes size needs its path again. A `KIND_PATH` node draws it in its text color, smooth at any zoom, from a mask in the glyph atlas: one 32-byte instance. A shape that changes is drawn again over its old mask, so an animated one takes no more room. Two kinds of shape up to 32 pixels a side keep their masks instead, one for each quarter of a pixel: one that only moves (24 masks at most), and one that `comes_back` marked, for the few steps of a mark that turns. `Tree.set_gradient` runs a box's fill, or a text's letters, from one color to another, left to right; a box keeps its rounded corners.
- **Lines (`Tree.set_line`, `Tree.set_slope`, `Tree.set_box`)**: a `KIND_LINE` node is a straight stroke with round ends, or the fill on one side of a line. The shader and the CPU work out its coverage from the two ends, so it needs no mask: one that moves every frame costs one instance. The width is at most 15 pixels.
- **Marks (`Tree.add_marks`, `line_mark`, `box_mark`)**: a `KIND_MARKS` node is many lines and plain boxes that belong together, each in its own color, as the sparks of a click or the streets of a map. A mark looks as a node of its own would, for 64 B with its instance instead of about 160. `put_mark` and `end_marks` change some of them: only those are written, and only where they were and are is drawn again.
- **Charts (`charts.blood`)**: `chart` draws series of bars, lines and areas over one axis that ends at round numbers, with a legend, and shows the values of a place under the pointer or by the arrow keys; `ring_chart` cuts a ring into shares with a list beside it. New values write only what looks different and allocate nothing.
- **Color (`color.blood`)**: `color_panel`, with an area for saturation and brightness, a strip of hues, a field for the code and ready colors; `Hsv`, `hex` and `from_hex` on their own.
- **Motion (`motion.blood`)**: `rolling_number`, whose digits roll to the next value, `carousel`, whose slides move one scroll layer, and `hover_card`. Each has a `tick(t, dt)` that says whether it still moves; while one does, set `HeadlessHost.ticking`, so frames keep coming.
- **Depth (`depth.blood`)**: `Tree.set_pose` turns a node and all in it out of the page: leaned about three axes, scaled, moved, nearer or further from an eye, with a spot of light and a veil of color over it. The node is drawn flat into a group's layer, and the layer is laid down as the eye sees it, so a new pose writes no instance and lays out no text. Posed neighbours are painted by their `order`, not by their place in the tree, and `hit_test` finds a card where it is seen. The flat rect of a posed node has to be in the window.
- **Cards (`cards.blood`)**: `tilt_card`, which leans to the pointer and catches the light, `flip_card` with two sides, and `cards` in a row (`FLOW`), on a ring (`RING`) or in a pile (`PILE`), turned by a drag, a press or the arrow keys.
- **Letters and effects (`Tree.add_letter`, `effects.blood`)**: a `KIND_LETTER` node is one letter of any size, drawn from a mask in the atlas that the shader scales, so a letter that grows or moves writes one instance and rasterizes nothing. `letters` lays out a title of them, `lens_text` lets those near the pointer grow, and `reveal_text` lets them come in one after another. A mask is at most 255 pixels a side.
- **Dock (`dock.blood`)**: panels in places side by side or under each other. A tab that is dragged goes among other tabs, to a side of a place or along an edge of the dock; a gap that is dragged moves an edge; the keys do all of that too. Each panel's content is in a layer of its own, so moving a panel writes none of it. `Dock.layout` is a text to save, and `set_layout` reads it back.
- **Sidebar (`sidebar.blood`)**: the places of an app with icons, counts and titled parts, a mark that glides to the chosen one, and a narrow form with the icons alone.
- **Chat (`chat.blood`)**: messages that stay at the newest one, or where the user reads, with a button that counts what came since. An answer can grow word by word, older messages can come in above, and dots move while someone writes. Only the messages in view have nodes.
- **Code editor (`editor.blood`)**: colored code with line numbers. It indents a new line, closes brackets and quotes, marks a pair of brackets, and moves, indents, comments and deletes whole lines; undo takes back a step at a time. A line is one text node with colors in it (`Tree.set_inks`), and only the lines in view have nodes, so a file of 20,000 lines draws as fast as one of 50. `on_key` answers with a `KeyReply`, as `text_input` does; after Escape the next Tab leaves the editor.
- **Diff (`diff.blood`)**: what changed between two texts, in one column or side by side. Of two lines that are alike the words that differ stand out, and lines far from any change are folded into a row that opens. Alt+Down and Alt+Up go from change to change; lines can be selected and copied.
- **Code text (`code.blood`)**: what both stand on: a text with its lines, selection and history, and the colors for strings, comments, numbers and words of Blood, Rust, Python, SQL, Lua, shell and the languages that look like C. After an edit only the lines whose colors can change are read again.
- **Markdown (`markdown.blood`)**: `ovel.markdown.view` shows a Markdown text as nodes: headings at sizes of their own, in the tree's strong font when it has one, paragraphs, items with their bullets and numbers, quotes with a bar, code on a fill in the colors of its language, tables with a bold header, and rules. Bold, italic, struck, code and linked parts are inks of their paragraph's one node. `append` takes a reply as it streams in and reads and lays out again only its last block, and the one before it while a line that was not whole may still join that one. It reads that block whole, so a long code block or table costs more with each chunk: append what came in during a frame at once, not each token. `set` keeps the nodes of blocks whose bytes did not change and only moves them; `resize` wraps it anew. The nodes of a block that goes away are hidden and kept for the blocks that come, so a view holds about as many nodes as its longest text needed. It reads what replies use: `#` headings, `-`, `*`, `+` and numbered items, `>`, fences of three or more backticks or tildes, closed by a fence like the one that opened them, pipe tables, rules, `**`, `__`, `*`, `_`, `~~`, backticks, links and `\` escapes. A span still open at the end stays open, so a reply that streams in shows its bold before the closing `**` arrives.
- **Launch (`launch.blood`)**: things that grow under the hand. `launch_bar` is a row of icons that swell near the pointer, with the name of the one under it; `island` a pill that opens at a press to show more; `opening_card` a card that grows into a page from where it stands. While they move only poses change, so no icon and no text is drawn again.
- **Work (`work.blood`)**: how something goes that takes a while. `work_button` closes to a circle with a turning arc and opens again with a check mark or a cross; `hold_button` has to be held, or pressed twice with the keyboard, for what cannot be taken back; `busy_card` has a light that runs round its edge.
- **Reel (`reel.blood`)**: things that go by. `wheel_picker` is a drum with options that a drag, a throw, the wheel or the keys turn; `endless_row` items that go past without an end and stand under the pointer; `before_after` two pictures with a line between them (`cover` lays it over them once they are there); `confetti` falls over a page and lets clicks through. Everything in these three files says in `tick` whether it still moves, and most have `finish` for a user who wants less motion.
- **Living text (`living.blood`)**: `shimmer` runs a light over any text node while something goes on, and `stream_text` lets the words of an answer come in softly; both only change the colors of one text node (`Tree.set_inks`), so they cost the same however long the text is. `decode_text` runs letters through others until each is right, and `morph_text` turns a line into another: the letters that both have glide to their new places.
- **Around an assistant (`assistant.blood`, `bead.blood`)**: `prompt_box` grows up with its lines, holds what is attached and the app's own buttons, sends on Enter, and has two lights run round it while the assistant works. `thinking_steps` lists what it does, with a mark that turns, then a check that draws itself, and folds up when it has thought. `backdrop.voice_ball` is a ball of glass that ripples and shines with a voice; it is worked out on the CPU like the moving backgrounds, and asks for no frame while idle.
- **Around the pointer (`pointer.blood`)**: `trail`, `ring`, which goes round the button, tab or field the pointer is on, and `sparks` for a click. They are paint: `Tree.set_paint_only` lets the pointer through to what is below.
- **Frosted glass (`glass.blood`)**: `Tree.set_blur(id, reach)` blurs what is behind a glass node, whose fill is then its tint, with round corners, light and an edge like a box's; `widgets.glass_card` is one in the theme's look. The blurred picture is kept at a quarter of the size, and made again only when something behind the pane changes: text that ticks on it, or a new tint, costs no blur. The CPU and Direct3D 11 take the same whole-number steps.
- **A key and a blind (`raised.blood`, `loading.blood`)**: `raised_button` stands out of the page, goes down on the side that is pressed and springs back. `loading_screen` covers what is not ready with a wave of tiles and a bar, and opens like a blind when its share reaches 1.
- **Small things of a day (`glance.blood`)**: `countdown` rolls only the digits that change, writes nothing between two seconds and says once that it ended; `day_strip` slides a pill along days of a real calendar; `pick_bars` has bars with names of which one is picked; `dot_columns` shows weeks as columns of dots, which are drawn once and only covered; `avatar_group` lays round faces over each other and counts the rest; `eyes` look at the pointer and blink.
- **Around a sound (`player.blood`)**: `waveform` shows and seeks the place in a sound, and while it plays writes only the bars at that place; `play_button` turns its triangle into two bars; `round_toggle` stays pressed; `pulse_line` is written on all the time, and fades before its head.
- **On the way (`route.blood`)**: `journey` is a bow with a mark that leans as it goes; `route_map` follows a route over parks, houses, water and streets. The route bends at its corners, and the arrow turns with it, evenly at any speed. Its streets are a scroll layer, so on the way one offset changes and the route's own line is written, however large the map is.
- **Fields that know what goes in (`fields.blood`)**: `time_field` fills hour, minute and second (or AM and PM) from digits, steps a part with the arrows, takes a pasted `9:30 pm`, and stays between its limits; `shortcut_field` waits for the keys and shows them as caps; `multi_select` finds options as one types, shows the chosen ones as tags that glide to their places, and grows with them.
- **What a window is made of (`bars.blood`)**: `toolbar`, whose tools and other controls share the arrow keys; `status_bar`; `description_list`, names with their values; and `panes`, two of them for any contents with a grip between. What is in a pane is on its own scroll layer, so a drag writes the panes and the grip alone, however much is in them.
- **Settings (`settings.blood`)**: `settings` has its pages in a sidebar, groups of settings with a title, a hint and any control, and a search over all pages. A setting moves with two writes, and its control stays as it was made.
- **Moving backgrounds (`backdrop.blood`)**: `backdrop` puts one of twelve behind anything: `SATIN`, `BOREALIS`, `BLOOM`, `POND`, `SKYLIGHT`, `DRIFT`, `MERCURY`, `TERRAIN`, `STRINGS`, `DUNE`, `LAGOON` or `MOSAIC`. A `Look` holds its colors, scale, strength, speed and detail, and nine of them answer to the pointer. Each is worked out on the CPU, eight points at a time, into a picture that one image node shows; the soft ones at few points and stretched. `tick` makes a new picture at most `fps` times a second (30), and none out of view.
- **Inputs (`inputs.blood`)**: `rating` in stars, `toggle_group` and `code_field` for one-time codes, which takes a pasted code whole.
- **Site**: the site has its own repository, [og-response/ovel-site](https://github.com/og-response/ovel-site). It is in Blood on blood-web, with a live scene for each component, and it pins this repository by commit.

## Quick start

```powershell
blood check
blood test
```

`blood test` runs the allocation tests natively, since heap counters need a native run; `blood test --engine vm` runs everything else and refuses those. The Blood VM cannot write files either, so to save `FrameBuffer.to_ppm()` output as an image, write it from a native run.

With LLVM/Clang + Visual Studio Build Tools installed, run native wall-clock and heap allocation benchmarks (`std.perf.now_ns()`, `std.perf.heap_allocs()`):

```powershell
blood run ovel_benchmark.main --release
```

To open the showcase in a window, drawn by the Direct3D 11 host:

```powershell
blood run ovel_vs_organza.main --release -- --window
```

To see the kit as images, `gallery/` draws thirteen pages of its components, each in the bitmap font and in Inter at zoom 2, and writes them as PPM images to the folder you name:

```powershell
blood run ovel_gallery.main --release -- C:\path\to\folder
```

Or open both pages in a window, where the controls work:

```powershell
blood run ovel_gallery.main --release -- --window
```

Inter has no Chinese, Japanese or Korean characters. Name font files after `--window` and the gallery takes what it lacks from them:

```powershell
blood run ovel_gallery.main --release -- --window C:\Windows\Fonts\YuGothM.ttc C:\Windows\Fonts\malgun.ttf
```

On Linux, building it needs the X11 headers (`libx11-dev` on Debian and Ubuntu), and the window's test needs a display: `xvfb-run -s "-screen 0 1280x1024x24 -noreset" blood test -k window:` gives it one. Without `-noreset` that server starts over when the test closes its first window, and may refuse the second.

Every pull request is checked and tested on Linux, macOS and Windows (`.github/workflows/ci.yml`), and each system opens the gallery in a window; its pictures are in the run's artifacts. The runners have no video card, so Direct3D 11 runs on WARP there, and a fault of one maker's driver does not show. On a PC with a card, `OVEL_TEST_GPU=1 blood test -k win:` runs the same tests on it, and fails if Windows offers only its software rasterizer. `OVEL_TEST_DIALOG=1 blood test -k dialog` closes windows while the system's file dialog is open; the dialogs flash on the screen. `OVEL_TEST_DIALOG=1 blood test -k maximizes` puts a frameless window on the screen, maximizes and minimizes it.

`fonts/` holds Inter, its semibold cut to Latin, Greek and Cyrillic (64 KB), and JetBrains Mono, each under the SIL Open Font License (its text is next to the font). The tests and the gallery read them; the library does not.

The workspace also holds `win/`, the Windows host, `window/`, the window for any system, `benchmark/`, the program above, `compare/`, which depends on Blood's `pkg/ui` (pinned in `package.lock`), `compare-organza/`, which depends on Ovel and the Windows host, and `gallery/`, which depends on Ovel and `window/`, so `blood check` checks them all. The library itself has no program, so another workspace can take it as a git dependency without granting it any access.

## Ovel vs Organza (`compare-organza/`)

[Organza](https://github.com/og-response/organza) is a retained UI framework in Rust that caches layers on the GPU. Its benchmark app, `organza-perf`, drives its showcase through fixed scenes. `compare-organza/main.blood` builds the same showcase in Ovel: a 1280×820 window with a 40 px toolbar, a 256 px sidebar of 245 pages in 8 groups, a 28 px status bar, and the page each scene needs: 24 sections of components, a table of 5,000 quotes in 8 columns, or a list of 5,000 messages. The timers are the same: the unread count every 2 s, the status sample every 0.5 s, the table refresh every 33 ms, a spinner with a 0.8 s period, and a scroll of 32 px a frame that turns back at each end. Each scene runs 30 frames to warm up, then 240 frames at 60 Hz.

```powershell
blood run ovel_vs_organza.main --release
```

In Organza's repository: `cargo run --release -p organza-perf -- --headless --auto`, then the same with `--gpu`, and with `--gpu --scale 1`.

Scenes: **Spinner** turns the toolbar spinner; **ScrollSidebar** scrolls the sidebar; **ScrollPage** scrolls the components page; **ScrollTable** scrolls the table; **RefreshTable** updates a third of the first 2,000 rows every 33 ms; **ScrollList** scrolls the message list.

Medians of three rounds, run in turn on one Windows 11 PC with a fast video card. A render was using the card at the time, and the processor was mostly free. Ovel at commit `648f053`, Organza at `fb826d8`; both release builds. Ovel's median frame is 2.8× to 16.6× shorter.

Frame time in µs, median and p95 of 240 frames:

| Scene | Ovel, median | Ovel, p95 | Organza, median | Organza, p95 |
|---|---:|---:|---:|---:|
| Spinner | **4.5** | 13.6 | 16.4 | 28.6 |
| ScrollSidebar | **1.5** | 41.4 | 21.0 | 44.3 |
| ScrollPage | **1.5** | 23.3 | 20.1 | 34.0 |
| ScrollTable | **8.6** | 43.4 | 76.8 | 125 |
| RefreshTable | **13.7** | 31.2 | 38.8 | 62.7 |
| ScrollList | **2.3** | 70.3 | 38.2 | 113 |

Instances written to the buffer the GPU reads, a frame on average, and their size: 32 B each in Ovel, 64 B in Organza. Both scroll by moving a layer. Organza keeps every instance of a layer encoded, so a scroll writes only the rows a virtual list brings in. Ovel keeps instances only for what shows plus one view past each edge, and writes more each time the scroll leaves that band.

| Scene | Ovel, instances | Ovel, KB | Organza, instances | Organza, KB |
|---|---:|---:|---:|---:|
| Spinner | 6.4 | 0.2 | 0.5 | 0.0 |
| ScrollSidebar | 107.8 | 3.4 | 0.0 | 0.0 |
| ScrollPage | 54.5 | 1.7 | 0.0 | 0.0 |
| ScrollTable | 152.3 | 4.9 | 82.7 | 5.3 |
| RefreshTable | 46.1 | 1.5 | 0.1 | 0.0 |
| ScrollList | 284.4 | 9.1 | 52.6 | 3.4 |

Finished pixels: frame work plus drawing, median µs. Ovel repaints its damage rects on the CPU at 1280×820; a scroll moves the pixels that are there and draws only what came into view or stands still over it. Organza draws the frame on the GPU and waits for the GPU to finish, at 1× (1280×820) and at its default 2× (2560×1640); its two medians are added. Organza's columns are from earlier rounds of the same version on the same PC, while the card was free. A slower card takes longer: with the older versions of both, on a PC with Intel UHD Graphics 630, these were 862 to 1,771 µs at 1× and 852 to 3,921 at 2×, and Ovel's 12 to 615.

| Scene | Ovel, CPU | Organza, GPU 1× | Organza, GPU 2× |
|---|---:|---:|---:|
| Spinner | **7.2** | 230 | 213 |
| ScrollSidebar | **39.8** | 502 | 489 |
| ScrollPage | **80.2** | 482 | 486 |
| ScrollTable | **90.8** | 579 | 586 |
| RefreshTable | **57.9** | 491 | 494 |
| ScrollList | **76.0** | 536 | 531 |

Memory:

| Measure | Ovel | Organza | BamboUI |
|---|---:|---:|---:|
| process, peak | **12.5 MiB** | 42.4 MiB | - |
| heap, biggest scene | **2.9 MiB** | 4.0 MiB | - |
| heap, with the pixels Ovel draws | 6.9 MiB | **4.0 MiB** | - |
| a tree node | **46 B** | 368 B | - |
| a GPU instance | **32 B** | 64 B | 128 B |

What it does not show:

- Ovel's frame time is the wall time of the frame's work on the main thread. Organza's is its main thread's CPU time. Wall time also counts waits, so this favors Organza.
- These numbers are with Ovel's 5×7 bitmap font. Ovel also draws TrueType fonts now, with kerning and a glyph atlas but no shaping; Organza shapes text. On the gallery page (814 instances), the first frame in Inter takes 0.55 ms against 0.08 ms in the bitmap font, most of it rasterizing glyphs into the atlas, and a changed label then takes under 2 µs. The atlas holds 70 KB, and the font file stays in memory (402 KB for Inter).
- Ovel's tree has about half the nodes for the same screen (485 against 932 on the table page), because a text lives in its node.
- Organza's process holds a GPU device even with no window; Ovel makes none. Organza's peak is what it held after these six scenes. Its heap is the most it held at once in any of them, read with a counting allocator added to `organza-perf` for this measure only. Ovel's is every byte allocated to build the scene and prepare its first frame, freed or not, so it is an upper bound. To draw the pixels too, it adds a 4 MiB framebuffer; Organza's pixels are in the memory of the video card, which is not counted.
- Organza's time to finished pixels is mostly a wait for the GPU, and twice the scale takes no longer on this card. Ovel's is all the work of one thread.
- The tables above run without a window. The instance table counts what each frame writes for a GPU; the finished-pixels table sets Ovel's CPU rasterizer against Organza's GPU. The window measures are below.
- Organza's three workspace scenes are not built in Ovel.
- From round to round, a median moved by up to 22% for Ovel and 13% for Organza.

### Single components

`blood run ovel_vs_organza.main --release -- --components` changes one component a frame and times it from the change to the instance buffers; `--components-memory K` makes 200 copies of component `K`. Organza's side is a small program that makes the same changes on its `Headless` app, with layout and encoding and without GPU work. Medians of three rounds in a Linux container with 4 cores, Organza at commit `17438af`:

| A frame that changes | Ovel, median µs | Organza, median µs | Ovel, KB a copy | Organza, KB a copy |
|---|---:|---:|---:|---:|
| 16 bars of a chart | **1.6** | 6.3 | **21** | 66 |
| 8 bars and a line of 8 points | **1.7** | 6.3 | **21** | 66 |
| the color of a color panel | **1.4** | 5.7 | **24** | 35 |
| the stars of a rating | **0.3** | 2.6 | **8** | 18 |
| a rolling number | **1.1** | 2.6 | **4** | 22 |
| a carousel that slides | **0.2** | 0.6 | **4** | 40 |
| 7 cards in a row that turn | **1.4** | 5.8 | **8** | 49 |
| a card that leans to the pointer | **1.0** | 3.8 | **2** | 12 |
| a title of 9 letters under a lens | 1.9 | 2.0 | **3** | 8 |
| an edge between panels of a dock | **4.2** | 14.9 | **11** | 71 |
| the panel that shows in a dock | **4.9** | 10.5 | **11** | 71 |
| the chosen place of a sidebar of 12 | **0.5** | 1.0 | **21** | 69 |
| a word more in an answer, in a chat of 200 | **4.9** | 66.9 | **59** | 2,388 |
| a chat of 200 that scrolls | **0.5** | 2.8 | **59** | 2,388 |
| a letter typed in a file of 1000 lines | **3.8** | 28.0 | **73** | 372 |
| a file of 1000 lines that scrolls | **2.8** | 26.8 | **73** | 372 |
| a diff of 1000 lines that scrolls | **3.6** | 28.4 | **106** | 785 |
| two other texts of 1000 lines, compared | **425** | 736 | **106** | 785 |

These came later: medians of five rounds, with Organza at commit `80090b4`, and the drawing alone in the last two columns, as in the table below:

| A frame that changes | Ovel, median µs | Organza, median µs | Ovel, KB a copy | Organza, KB a copy | Ovel draws, µs | Organza draws, µs |
|---|---:|---:|---:|---:|---:|---:|
| 8 icons of a launch bar | **1.4** | 3.8 | **6** | 39 | 1,208 | **911** |
| an island that opens and closes | **0.8** | 2.0 | **4** | 15 | **334** | 1,433 |
| a button that shows its work | **1.1** | 1.6 | **3** | 23 | **14** | 733 |
| a button that is held | **0.1** | 2.9 | **2** | 15 | **4** | 295 |
| the light of a busy card | **2.8** | 3.2 | **6** | 33 | **30** | 1,112 |
| a drum that turns | **1.6** | 5.4 | **6** | 47 | **104** | 320 |
| 12 items of an endless row | **0.5** | 4.8 | **24** | 75 | **40** | 257 |
| the line between two pictures | **0.7** | 2.9 | **4** | 13 | **94** | 1,063 |
| 150 pieces of confetti | **8.7** | 9.6 | | | **309** | 852 |
| a card that opens to a page | **0.5** | 3.4 | **2** | 14 | 5,452 | **2,837** |

What is around an assistant, text that lives and what follows the pointer came after those: medians of three rounds, with Organza at commit `192d214`:

| A frame that changes | Ovel, median µs | Organza, median µs | Ovel, KB a copy | Organza, KB a copy | Ovel draws, µs | Organza draws, µs |
|---|---:|---:|---:|---:|---:|---:|
| an answer that comes in word by word | **4.1** | 29.0 | **0.2** | 8 | **52** | 1,661 |
| a light that runs over a line | **1.5** | 4.7 | **2** | 13 | **11** | 210 |
| a line whose letters are found out | **0.4** | 2.8 | **3** | 7 | | |
| a line that turns into another | **2.7** | 4.7 | **4** | 15 | **29** | 370 |
| three thinking steps | **1.9** | 3.8 | **8** | 26 | **7** | 178 |
| a prompt box while the assistant works | **6.4** | 52.6 | **16** | 32 | **22** | 8,007 |
| the trail behind the pointer | **2.7** | 2.8 | **5** | 6 | **46** | 661 |
| the ring around the pointer | **0.3** | 0.8 | **0.4** | 7 | **20** | 287 |
| sparks of a click | 1.1 | **0.9** | **4** | 6 | **34** | 431 |
| a raised button that is pressed | **0.3** | 2.1 | **3** | 11 | **245** | 1,341 |
| a loading screen, 1280x800, that opens | **2.8** | 4.9 | **15** | 52 | **152** | 638 |
| a ball under 600x300 pixels of glass | **0.2** | 0.5 | **2** | 12 | **1,523** | 2,620 |
| a text that ticks on that glass | **0.4** | 0.7 | **2** | 12 | **25** | 2,571 |
| the voice ball, 220x220 pixels | 1,026 | **0.4** | | | **183** | 1,528 |

The small things of a day came last: medians of three rounds, with the same Organza:

| A frame that changes | Ovel, median µs | Organza, median µs | Ovel, KB a copy | Organza, KB a copy | Ovel draws, µs | Organza draws, µs |
|---|---:|---:|---:|---:|---:|---:|
| a map, 376x180, that follows a route | **0.4** | 2.8 | **14** | 18 | **318** | 1,676 |
| the place in a waveform | **0.4** | 2.6 | **12** | 13 | **1** | 249 |
| 49 columns of dots | **1.3** | 7.1 | **8** | 25 | **1** | 774 |
| a countdown whose digits roll | **0.4** | 1.4 | **4** | 51 | **9** | 190 |
| eyes that follow the pointer | **0.4** | 0.6 | **2** | 4 | **0.03** | 193 |
| 7 bars of which another is picked | **0.4** | 0.6 | **6** | 37 | **10** | 699 |
| a strip of 7 days | **0.4** | 0.5 | **6** | 51 | **13** | 172 |
| a journey | 3.8 | **3.1** | **13** | 19 | **14** | 556 |
| a button that plays and pauses | **0.38** | 0.42 | **1** | 7 | **5** | 215 |
| a pulse line of 110 values | **1.0** | 2.9 | 8 | **6** | **63** | 296 |

The journey stays the longer one in Ovel, by 0.7 µs: its plane turns while it moves, so its shape is drawn anew in each frame, on the CPU. The pulse line keeps 2 KB more: each of its 110 lines is there as the app put it and as the GPU reads it. The dots of the copies are one picture, 6 KB, that all of them share.

The rows of the thinking steps, the trail, the sparks, the bars, the days, the journey, the button, the pulse line and the tags were measured again on 2026-12-31 after work on them: medians of 25 rounds in turn with Organza on one core, their drawing in Organza as before. A box or a line that moves is now compared and written on a shorter way, text that only fades keeps its glyphs, a small icon that moves keeps a mask for each quarter of a pixel, and a mark that goes through the same few shapes (`Path.comes_back`) has each drawn once.

The confetti, the sparks, the days, the journey, the dots, the map and the pulse line were measured once more after that, the same way. Many lines and boxes that belong together are one node now (`Tree.add_marks`), and a field of dots keeps the shape of one dot (`Path.again`). Over all frames the sparks take both 1.0 µs.

The parts of a window, measured the same way:

| A frame that changes | Ovel, median µs | Organza, median µs | Ovel, KB a copy | Organza, KB a copy | Ovel draws, µs | Organza draws, µs |
|---|---:|---:|---:|---:|---:|---:|
| two panes of 20 lines, dragged | **0.4** | 26.2 | **28** | 52 | **202** | 850 |
| another time in a time field | **0.5** | 2.3 | **3** | 14 | **1** | 215 |
| another shortcut, every 20 frames | **0.08** | 0.15 | **3** | 7 | **0.03** | 1.5 |
| 16 settings, another page every 20 frames | **0.5** | 1.2 | **64** | 165 | 14 | **1.5** |
| tags that change every 20 frames | 1.1 | **0.2** | 17 | **16** | 5.9 | **1.4** |

In the last three most frames change nothing in Organza, so its medians are those of a still frame; in Ovel the tags and the mark of the open page glide there. In the slowest twentieth of the frames, where something does change, the settings take Ovel 14 µs or more and Organza 45, and the tags 4 and 12. Over all frames the tags take Ovel 0.95 µs and Organza 1.1, and the settings 1.4 and 3.5.

Organza's voice ball is a shader, so its cost is all in the drawing; Ovel works the picture out on the CPU, 30 times a second at most, and none while the ball is idle.

Ovel's CPU draws large cards in depth on one thread, where lavapipe uses all four.

The look that these ten have since then, with an edge, a shadow and light on their tops, takes the same time a frame to within 0.13 µs, and has their drawing take up to a third longer: 1.87 ms after 1.45 for the launch bar, 0.57 after 0.43 for the island, on another machine than the table's.

A new picture of a moving background, 640x400 pixels: medians of three rounds. Ovel works on one thread, lavapipe on all four. With a video card Organza leaves this work to it, and Ovel does not: 30 pictures a second take 2 to 7% of one core.

| A moving background | Ovel, the picture, µs | Ovel, drawing it, µs | Ovel, both, µs | Organza, Vulkan in software, µs |
|---|---:|---:|---:|---:|
| satin | 200 | 576 | **776** | 3,844 |
| borealis | 94 | 591 | **685** | 12,959 |
| bloom | 69 | 503 | **572** | 5,408 |
| pond | 623 | 289 | **912** | 3,813 |
| skylight | 182 | 602 | **784** | 4,892 |
| drift | 113 | 546 | **659** | 12,804 |
| mercury | 829 | 721 | **1,550** | 3,319 |
| terrain | 1,757 | 357 | **2,114** | 3,345 |
| strings | 1,818 | 365 | **2,183** | 15,470 |
| dune | 354 | 911 | **1,265** | 3,405 |
| lagoon | 1,500 | 794 | **2,294** | 7,122 |
| mosaic | 481 | 366 | **847** | 3,911 |

Drawing is not in the table above, and is no measure of a video card: this container has none. Ovel draws what changed on the CPU, and Organza goes through Vulkan in software (lavapipe) and waits for it. At 1280x800 pixels, median µs:

| The drawing alone | Ovel, CPU | Organza, Vulkan in software |
|---|---:|---:|
| a letter typed in a file of 1000 lines | **51** | 420 |
| a file of 1000 lines that scrolls | **1,074** | 2,073 |
| a diff of 1000 lines that scrolls | **1,204** | 2,343 |
| two other texts of 1000 lines, compared | **196** | 2,357 |

- Ovel allocates nothing in these frames, but for one in ten of a chat's answer, one for a typed letter and 6 to compare two texts; Organza makes 1 to 126 allocations a frame, and 3,095 to compare.
- A chat that scrolls takes Ovel 15.7 µs at the 95th percentile, when a message comes into view and gets its nodes, and Organza 3.0; the means are 3.1 and 2.9. Organza keeps the nodes of all messages, which is also where its memory goes.
- The dock, the sidebar, the chat, the editor and the diff are measured against Organza at commit `389bc4a`.
- Memory is the growth of the process for a copy, the instances with it. The layer that a posed card is drawn into, on the GPU, is not in it.
- Organza's cards in depth were not in its main branch yet: those two rows are measured at commit `ebc70c2` of its pull request 46.
- Without a video card, a frame of the 7 cards takes Ovel 8 ms at 1280x800 pixels (`--cards-cpu`): only what no nearer card hides is laid down.
- The texts are in Inter in Ovel and in the system's font in Organza, which also shapes them.

### In a window

With `--auto`, `--only SCENE`, `--frames N` and `--no-activate`, the same program opens a 1280×820 window, times the screen's scale, and runs the scenes in it on the Direct3D 11 host with `organza-perf`'s flags and report lines, so one tool outside both processes can measure the two. Text is Inter at 14 px when `fonts/` is next to the program, as in Organza.

Both showcases at rest, the first page drawn, measured from outside the process over 6 s, medians of three starts on the same PC:

| Measure | Ovel | Organza |
|---|---:|---:|
| CPU | 0 ms | 0 ms |
| working set | **43.2 MB** | 48.5 MB |
| private bytes | 62.0 MB | **60.2 MB** |
| threads | 59 | **28** |

- What a process holds here depends on the driver of the video card: with Intel UHD Graphics 630, older versions of Ovel and Organza held 13.4 and 16.6 MB of private bytes, in 4 and 7 threads.
- The scene frame rates and CPU per frame in a window need the window on screen: while it is hidden, Windows holds back its presents, and Ovel draws nothing at all. They are not in this README yet.

## Ovel and BamboUI

[BamboUI](https://github.com/Scrakk-Team/bamboui) is a C++20 framework on Dawn (WebGPU), with FreeType, HarfBuzz and ICU for text and flex, block and grid layout over a retained scene. It is not run here: its Windows build needs the Visual Studio 2022 C++ Build Tools, CMake, Ninja and vcpkg for its text libraries, and fetches Dawn, and this PC has no C++ toolchain. Its own benchmarks run on Linux, on another machine and with other scenes, so their numbers do not go next to Ovel's.

What its source at `ed4e365` shows:

| | Ovel | BamboUI |
|---|---|---|
| GPU instance, a glyph | **32 B** | 128 B |
| GPU instance, a rect | **32 B** | 448 B: 28 four-float fields for shadows, gradients, clips and transforms |
| Text | 5×7 bitmap font, or TrueType with kerning and an atlas; no shaping | FreeType, HarfBuzz, ICU: shaping, bidi, any script |
| Graphics | Direct3D 11 on Windows, one C file; a CPU rasterizer for tests and headless runs | Dawn on Vulkan, D3D12 or Metal |
| A change costs | the changed slots of the changed nodes | a paint, a relayout inside a fixed box, or a full layout |
| Repaint | up to 8 damage rects; a scroll on the CPU moves the pixels | damage rects over a kept frame; the whole frame past 60% of it |

## Ovel vs real `pkg/ui` (`compare/`)

`compare/main.blood` builds one scene in both frameworks: an 800×600 window with a header, a sidebar with a button, and a feed of 1,000 text rows. Each frame kind runs 200 times after a warm-up. Both sides stop at GPU-ready instance buffers: `pkg/ui` at its headless window's frame buffers (`Scene.step_with` with `OutlineText`), Ovel at its draw list.

```powershell
blood run ovel_compare.main --release
```

On Windows this compiles the C stubs of `pkg/ui`. Blood accepts their MSVC headers only from a known system root, so when Visual Studio is not in a standard place, set `VCToolsInstallDir` to its `VC\Tools\MSVC\<version>\` folder first.

Frame kinds: **color** changes the background of one visible row; **text** changes the text of one visible row, as a streamed token does; **grow** streams a text into one visible row, 4 to 88 characters, 4 more each frame; **append** adds a row to the feed, as a chat does with a new message; **scroll** moves the feed 2 px. Variants: **all rows** keeps every row as a node (Ovel) or declares every row each frame inside `v.scroll` (`pkg/ui`); **window** keeps only the visible rows and overscan: `v.list` with `ui.VList` in `pkg/ui`, and `ovel.list.VirtualList` (31 row nodes) in Ovel. The program also prints both Ovel window variants with 13 px **Inter** in place of the 5×7 font.

Median µs per frame, with heap allocations over the 200 frames in brackets: medians of fifteen runs of one release build on one Windows 11 PC, whose clock counts in steps of 0.1 µs. The first frame is a single sample in each run, and the slowest took up to 3.3 times the median.

| Frame | Ovel, all rows | `pkg/ui`, all rows | Ovel, window | `pkg/ui`, window | Ovel, window + CPU raster |
|---|---:|---:|---:|---:|---:|
| cold (build + first frame) | **229** (21) | 902 (13) | **40** (14) | 99 (6) | 277 (63) |
| idle | 0.1 (0) | 0.0 (0) | 0.1 (0) | 0.0 (0) | 0.1 (0) |
| color | **0.2** (0) | 455 (0) | **0.2** (0) | 19.4 (0) | 2.6 (0) |
| text | **4.0** (0) | 455 (0) | **0.4** (0) | 19.2 (0) | 3.3 (0) |
| grow | **4.3** (1) | 457 (0) | **0.5** (2) | 19.2 (0) | 4.2 (2) |
| append | **7.3** (1) | 508 (241) | **0.2** (0) | 19.1 (0) | 0.2 (0) |
| scroll | **0.1** (0) | 288 (0) | **0.2**, p95 5.4 (1) | 20.4 (0) | 18.7 (2) |

Heap bytes allocated from creating the window state to the end of the first frame (`std.perf.heap_bytes()` counts every allocation, freed or not):

| Ovel, all rows | `pkg/ui`, all rows | Ovel, window | `pkg/ui`, window | Ovel, window + CPU raster |
|---:|---:|---:|---:|---:|
| **360 KB** | 21,524 KB | **90 KB** | 21,111 KB | 2,058 KB (1,875 KB of it the 800×600 framebuffer) |

Ovel's share includes the per-node bookkeeping that lets a frame move runs in place instead of encoding again (about 6 B a node) and the group each instance draws into (4 B an instance).

What it shows:

- A change frame rewrites only the changed row's run (26 instances), so even with all 1,000 rows as nodes Ovel is about 100× faster than `pkg/ui` with a virtual list. The text frame's 4.0 µs is mostly the flex solver re-run over 1,000 rows, which this benchmark does on every text change.
- A scroll does not touch the instance buffers while it stays inside the encoded band (one screenful past each edge): only the layer offset moves. Leaving the band regrows the buffer in place.
- Streaming and new messages stay cheap: a growing text patches its run while it fits and regrows the buffer when it does not, and an appended row is laid out at the end of the buffer. With all rows as nodes, most of the 4–7 µs is the flex solver re-run over 1,000 rows, which this benchmark does on every change.
- Ovel makes 0 allocations on repeated warm frames, like `pkg/ui`. The few in the grow, append and windowed scroll frames come from buffers growing to fit longer texts and more rows; they then keep their size. `pkg/ui`'s all-rows append allocates once per new row.

What it does not show:

- `pkg/ui` does more per frame: the accessibility tree, hit regions, focus and control ownership, and motion. Ovel keeps these in separate modules that this frame does not run.
- Text work differs. `OutlineText` returns fixed metrics, and `pkg/ui` emits one run per string for the GPU host to shape later. Ovel emits one instance per glyph, here in its 5×7 bitmap font. A TrueType font costs more on the first frame, which rasterizes its glyphs.
- Nothing reaches a GPU or the screen. The CPU raster column adds Ovel's software rasterizer, which `pkg/ui` leaves to the GPU; it shows what painting pixels on the CPU costs.

## Ovel vs UI libraries in Rust, C and C++ (`compare-native/`)

The scene and the frame kinds of `compare/`, written once more for eight libraries: egui, iced, Masonry, GPUI and Slint in Rust, Clay and LVGL in C, Dear ImGui in C++. The programs run one after another and draw no window. After each frame kind the eight new ones check their output: the changed row shows its color, and a scroll moved the rows.

```sh
IMGUI=<folder> CLAY=<folder> LVGL=<folder> sh compare-native/run.sh
```

It runs on Linux and needs Blood, Rust, Clang, Python 3, the headers of fontconfig, and the sources of the three C and C++ libraries. The `compare-native` workflow fetches them at the measured versions, runs the script, and keeps the logs and pictures of the last frame.

Median µs per frame over 200 frames, then the median of five rounds, on one GitHub runner (Intel Xeon 6975P-C, 4 cores), so do not mix these numbers with the tables above. **First frame** builds the window and loads the font, once a round. A second run got a runner with an Intel Xeon Platinum 8370C: the times were up to 55% longer, and the ratios to Ovel with Inter differed by at most 22%. Only Slint's append, under half a microsecond, moved more.

Until the frame is ready for the GPU:

| Library | Language | color | text | grow | append | scroll | scroll, p95 | first frame |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| **Ovel**, Inter | Blood | 0.17 | 0.83 | 1.44 | 0.16 | 0.24 | 6.2 | 501 |
| Ovel, 5×7 font | Blood | 0.17 | 0.42 | 0.59 | 0.16 | 0.23 | 5.2 | 25.4 |
| Clay 0.14 | C | 6.2 | 6.2 | 6.2 | 6.1 | 6.3 | 6.8 | 311 |
| iced 0.14 | Rust | 6.2 | 10.6 | 15.5 | 6.2 | 7.1 | 145 | 493 |
| Dear ImGui 1.93 | C++ | 7.3 | 7.2 | 7.4 | 7.1 | 7.2 | 7.6 | 723 |
| `pkg/ui` 0.0.28 | Blood | 21.4 | 21.5 | 21.4 | 21.4 | 22.5 | 25.9 | 105 |
| egui 0.38 | Rust | 25.1 | 33.5 | 39.1 | 25.8 | 26.6 | 38.0 | 2,580 |
| Masonry 0.5 (Xilem) | Rust | 30.2 | 69.6 | 77.2 | 57.2 | 58.6 | 165 | 2,209 |
| GPUI 0.3 | Rust | 114 | 127 | 146 | 113 | 121 | 152 | 2,858 |

Until the pixels are painted on the CPU:

| Library | Language | color | text | grow | append | scroll | scroll, p95 | first frame |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| **Ovel**, Inter | Blood | 4.3 | 5.6 | 7.7 | 0.20 | 22.1 | 32.0 | 818 |
| Ovel, 5×7 font | Blood | 3.6 | 4.5 | 5.7 | 0.20 | 22.0 | 29.7 | 316 |
| LVGL 9.6 | C | 8.8 | 13.1 | 18.9 | 0.31 | 291 | 316 | 1,352 |
| Slint 1.19 | Rust | 50.8 | 47.8 | 63.4 | 0.20 | 453 | 486 | 6,758 |
| iced 0.14 | Rust | 139 | 110 | 137 | 93.7 | 5,338 | 6,235 | 4,255 |

What to know before reading them:

- One row changes at a time, and that is the case Ovel is built for: it changes the node it is told to change. Clay, Dear ImGui, egui, iced and GPUI declare the visible window again each frame, so the app does not have to track what changed. The tables say nothing about a page where everything changes at once.
- The first table does not compare equal outputs. Clay, iced and `pkg/ui` hand over strings that the renderer still has to turn into glyphs; the others hand over placed glyphs.
- A scroll in Ovel moves a layer, and one frame in eleven brings in a row. The p95 column shows those frames. On the CPU Ovel moves the pixels that are there and draws only what came into view; LVGL draws the whole window again.
- Nearly all of Ovel's first frame with Inter is the font, loading it and drawing its glyphs: with the 5×7 font that frame takes 25.4 µs. iced has read the fonts of the system before its clock starts.
- egui, GPUI, Masonry, Slint and Dear ImGui use their own virtual lists. For iced, Clay and LVGL the program picks the visible rows.
- GPUI runs in its test platform with accessibility off. LVGL draws its built-in Montserrat at 14 px, the others Inter at 13 px.
- Every number here fits into the 16,667 µs of a frame at 60 Hz. The gain is CPU time, not smoothness.

## Ovel vs a model of full rebuild

The rebuild side here is a model written in this repo (`bench.blood`), not `pkg/ui` itself. Verified by `blood test`:

| Metric / Scenario | Ovel | Rebuild model | Improvement |
|---|---|---|---|
| Memory per node | **46 B** | 112 B | **2.4× less** |
| Single-node update (`200 nodes × 50 frames`) | **50** nodes, **0** frame allocs | 10,000 nodes, 50 allocs | **200× less work** |
| Layer-cached scroll (`200 nodes × 50 frames`) | **0** nodes encoded | 10,000 nodes | **∞ less encode** |
| Streaming Markdown (`80 chunks`) | `O(delta)` incremental | `O(N²)` full re-parse | Linear vs quadratic |
| Virtual list (`2,000 rows × 10 ticks`) | **316** rows materialized | 20,000 rows | **63× less work** |
| Batching (`50` identical panels) | **1** instanced draw (all 50 rects kept) | 50 draw calls | **50× fewer calls** |
| Unchanged flex layout re-run (`3` children) | **0** writes, **3** skipped | 3 writes | Dirty-skip |
| Showcase header fade (`160×100` window) | **2,560** px repainted | 16,000 px | **6.25× fewer pixels** |
| Showcase feed scroll | **10,080** px repainted, **0** instances re-encoded | 16,000 px, all instances | Scroll = view + scissor |

## Known limits

- The GPU host runs on Windows only, one per process. Elsewhere Ovel has its CPU rasterizer and the headless host.
- Glass in a group or a posed card shows its tint without a blur.
- The GPU keeps up to 16 group layers open at once, each the size of the frame. A group past them draws child by child at its alpha, so its overlapping children show through each other, and it draws where its children are in the buffer, not where it ends: if it overlaps an earlier group that is still open, it shows under that group, where the CPU puts it above.
- A window covered by other windows keeps drawing; only a minimized window or a locked screen stops it.

- The bitmap font covers ASCII, Cyrillic and a few symbols; other scripts (CJK, Arabic, emoji) draw as a box per character, though editing and wrapping handle them. It takes no fallbacks.
- A path node draws in one color, the node's text color; a picture in several colors is several path nodes. A node wider or taller than 2047 px draws no path: its mask would not fit the atlas. A path's corners lie within 1023 units of its node's corner, so `Path.svg` fits a shape to a larger box within its first 1023 units each way. A fill and its stroke in one path add up, except where the fill's own contours turn against each other, as two that cut each other out do: there the stroke cuts into the fill, so draw such a fill and its stroke as two path nodes.
- TrueType: `glyf` outlines only (no CFF), kerning from `GPOS` pairs only, and no shaping: no ligatures, no bidi, no marks placed by `GPOS`. A character that neither the font nor its fallbacks have draws the font's missing glyph. A font of color emoji keeps them as pictures, which Ovel does not draw: they come from the next fallback, or as the box. Ovel does not look for the system's fonts: the app picks the fallback files, and a `.ttc` collection's first font or one by number (`Face.parse_nth`). Lines wrap at spaces, so a run of Chinese or Japanese is cut where the line is full. Whole font files stay in memory, one copy for each font that has them. A broken font file gives no font or wrong glyphs, never a read past its end.
- PNG: no interlaced pictures, gamma and color profiles are ignored, a 16-bit sample keeps its high byte, and the chunks' checksums are not checked.

## License

Ovel is under the [MIT License](LICENSE). The fonts in `fonts/` are not: Inter and JetBrains Mono are under the SIL Open Font License, whose text is next to them.
