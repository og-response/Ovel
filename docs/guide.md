# How Ovel works

What each part does, what it costs, and where it is. For a first look see the [README](../README.md); every number of a comparison is in [benchmarks](benchmarks.md).

- **The core**: [the tree](#the-tree), [layout](#layout), [input](#input), [host](#host), [overlays and springs](#overlays-and-springs), [accessibility](#accessibility)
- **Text**: [font](#font), [TrueType](#truetype), [wrapping and editing](#wrapping-and-editing), [icons](#icons), [zoom](#zoom)
- **Drawing**: [render](#render), [images](#images), [PNG](#png), [paths and gradients](#paths-and-gradients), [lines](#lines), [marks](#marks), [frosted glass](#frosted-glass), [depth](#depth), [the look](#the-look)
- **Widgets**: [basic pieces](#basic-pieces), [controls](#controls), [inputs](#inputs), [fields that know what goes in](#fields-that-know-what-goes-in), [pickers](#pickers), [surfaces](#surfaces), [long lists](#long-lists), [display](#display), [color](#color), [sidebar](#sidebar), [dock](#dock), [what a window is made of](#what-a-window-is-made-of), [settings](#settings), [eased changes](#eased-changes), [motion](#motion)
- **Content**: [charts](#charts), [dashboard](#dashboard), [money](#money), [chat](#chat), [markdown](#markdown), [around an assistant](#around-an-assistant), [streams, long lists and search](#streams-long-lists-and-search), [code editor](#code-editor), [diff](#diff), [code text](#code-text)
- **Effects**: [moving backgrounds](#moving-backgrounds), [letters and effects](#letters-and-effects), [living text](#living-text), [cards](#cards), [things that grow](#things-that-grow), [work that takes a while](#work-that-takes-a-while), [things that go by](#things-that-go-by), [a key and a blind](#a-key-and-a-blind), [around the pointer](#around-the-pointer), [around a sound](#around-a-sound), [on the way](#on-the-way), [small things of a day](#small-things-of-a-day)
- **Windows**: [on any system](#on-any-system), [with Direct3D 11](#with-direct3d-11), [in a web page](#in-a-web-page)
- **A whole app**: [a pen](#a-pen), [the calm look](#the-calm-look), [a log](#a-log), [the showcase](#the-showcase)
- **[Working on Ovel](#working-on-ovel)**: checks, tests, the gallery, the folders
- **[Known limits](#known-limits)**

## The core

### The tree

[`src/core/core.blood`](../src/core/core.blood)

Flat Structure-of-Arrays arena (**46 bytes/node**); all text lives in one byte arena, so a text node allocates nothing of its own: a new text that fits the node's room is written in place, one that outgrows it moves to the arena's end with half again as much room, and the arena compacts once abandoned bytes outweigh live ones; an unchanged `set_text` costs nothing; `commit_frame` keeps the drained ids (`committed`) for the renderer.

A root has parent `NO_NODE` and every other parent already exists, so parents always come before their children.

Nodes are painted in the order they were added, and `paint_after` puts those that a view adds later under what already lies over it, such as a menu, while `restack` brings old ones in another order, such as a card to the front; dirty-only patch queue, no-op write elision, and O(1) layer-cached scrolling (0 child nodes re-encoded).

### Layout

[`src/core/layout.blood`](../src/core/layout.blood)

Zero-allocation Flex/Column/Row solver writing through `Tree.set_rect`: unchanged rects are skipped, moved ones are marked dirty for the next frame.

### Input

[`src/core/input.blood`](../src/core/input.blood)

Reverse-painter `hit_test` through the same layer view as the renderer (scroll offset, clip, half-open edges, hidden ancestors), dirty-only hover/pressed/focus `InputState` (a press focuses the nearest focusable node at or above the hit, so a press on a label focuses its control) that knows the left, right and middle button and counts clicks by time and distance, drags that start after a small distance and hold the pointer (`capture`, then `DragStart`, `Drag` and `Drop` with the node under the pointer, or `cancel_drag`, and `pointer_lost` when the system takes the pointer away), `wheel`, which finds the nearest scroll layer under the pointer and then the one around it (`Wheel.outer`), wrapping `Tab`/`Shift+Tab` focus over nodes with `FLAG_FOCUSABLE` (buttons get it when added) that allocates nothing, `KEY_*` codes (a printable key is its code point; named keys sit above Unicode), and `Keymap` chord matcher.

### Host

[`src/core/host.blood`](../src/core/host.blood)

Pure-Blood `FramePacket` platform contract + `HeadlessHost` stepping animations, dirty commit, `DrawList.sync`, a repaint of the damaged area only, and a11y deltas. `HeadlessHost.with_capacity` sizes the tree and draw list up front. `FramePacket.encoded_cmds` reports the instances written each frame and `damage_px` the pixels of the damaged area; `HeadlessHost.damage` keeps the rects themselves, for a host that presents only what changed.

`resize` gives the frame a new size and repaints all of it, `set_scale` follows the screen's scale, `size` is the window in kit units, and `needs_frame` says whether the next step has anything to do. `Event` is what any window tells the app, in kit units.

### Overlays and springs

[`src/core/overlay.blood`](../src/core/overlay.blood)

Z-ordered `OverlayStack` (modal, popover, tooltip, toast) with Escape dismissal and auto-pruning `AnimPool` (settled springs are dropped immediately for 0 idle CPU).

### Accessibility

[`src/core/a11y.blood`](../src/core/a11y.blood)

Flat semantic `SemTree` (`Window`, `Group`, `Button`, `Text`, `TextInput`, `ScrollArea`, `Modal`, `List`, `Checkbox`, `Switch`, `Radio`, `Slider`, `ProgressBar`, `Tab`) with a state value per node (checked, selected index, or thousandths) and dirty-only announcement flushing.

## Text

### Font

[`src/text/font.blood`](../src/text/font.blood)

Built-in 5×7 bitmap font for printable ASCII, Cyrillic (А–я, Ё, ё) and « » — – … ° • ← → № (one packed `u64` per glyph, no allocation; Cyrillic letters that share a Latin shape reuse it), a hollow box for any other character, and the text metrics layout uses: `fit_cols`, `fit_lines`, `box_height`.

Glyph instances carry the Unicode code point (`ovel.text.decode_at`). `Font` is what a tree measures and wraps text with: the bitmap font, or a TrueType font from `Font.from_ttf(bytes, size_px)`.

A tree holds two, one for UI text and one for code (`Tree.set_fonts(ui, mono)`, `Tree.set_mono(id, true)`); the app passes the font files in, and the library embeds none.

`Font.add_fallback(face)` gives a font a face for the characters it lacks, such as Japanese or Korean; several are tried in order, and measuring, wrapping and the caret use the same choice.

`Tree.set_text_size(id, k)` draws one node's text `k` times its font's size, up to 8: a heading at 2 or a caption at 0.8. Its lines, their spacing and where they wrap scale with it, and the box keeps its inset; `widgets.sized_width`, `sized_height` and `sized_lines` measure it in the UI font. A TrueType font rasterizes the glyphs at that size from the same bytes, so a second size costs atlas room, not a second copy of the font; the bitmap font takes the nearest whole size, at least 1. Sizes live in a table of their own, so a node without one costs nothing. Fields and the editor place their caret at the font's own size: give a text that is edited no size of its own.

`Tree.set_inks(id, runs)` colors parts of one text node, and an `Ink` can also make its part bold, italic, underlined or struck through (`STYLE_BOLD`, `STYLE_ITALIC`, `STYLE_UNDERLINE`, `STYLE_STRIKE`), or fill behind it with `bg`, as inline code is shown. Bold and italic are drawn from the same face: a bold glyph's strokes are 0.04 em wider, drawn twice that far apart, and an italic one leans about 11 degrees. Both keep their advance, so styled words wrap, and a caret stands, where plain ones would, and no second font file is loaded. The bitmap font strikes a bold glyph twice and has no italic. A part's lines and fill are rects in its node's run, cut to the node.

### TrueType

[`src/text/ttf.blood`](../src/text/ttf.blood) · [`src/render/atlas.blood`](../src/render/atlas.blood)

A reader for `.ttf` files and `.ttc` collections with `glyf` outlines (simple and compound glyphs), `cmap` formats 4 and 12, `hmtx`, and pair kerning from `GPOS` (lookup types 2 and 9); a rasterizer that turns an outline into an 8-bit coverage mask by signed area per pixel; and a glyph atlas, one R8 texture packed in shelves.

A glyph rasterizes once per quarter-pixel offset; the atlas starts at 256×256, grows to 2048×2048 and keeps every slot's texels when it grows, and when it is full it starts over and the renderer lays text out again. That second layout never clears the atlas: if the text on screen needs more than 2048×2048, the glyphs that do not fit draw nothing.

Once the screen changes, the atlas starts over 8 frames after its last clear, and the text that fits then comes back; `DrawList.wants_frame()` (and `needs_next_frame` in the headless host) asks for those frames, and a retry that still finds no room waits for the next change, so an idle screen stays idle. Hidden and faded text asks the atlas for nothing. It takes no memory until the first glyph, so a tree in the bitmap font pays nothing for it. `atlas.take_dirty()` gives the rect a GPU host uploads.

### Wrapping and editing

[`src/text/text.blood`](../src/text/text.blood)

FNV-1a `ShapeCache`, greedy `wrap_text`/`wrap_into` (counts characters, not bytes; `wrap_into` reuses its buffer), and `TextEditor` with selection, `select_all`, `insert`, `backspace`, `delete_forward`, `place`, `move_left`/`move_right` (Shift extends), `selected`, `move_word`, `delete_word`, `select_word`, `set_marked` for unfinished input, and undo/redo. A word ends at spaces, signs and line breaks; Chinese and Japanese, which put no spaces between words, go by runs of one script.

The text is a byte buffer edited in place; the history is a log of edits whose bytes share one arena, capped at 128 steps and 16 KiB (the oldest quarter goes past either), so a warm edit, undo or redo allocates nothing. Backspace and arrows step over whole UTF-8 characters (Cyrillic, emoji).

### Icons

[`src/text/icons.blood`](../src/text/icons.blood)

42 icons, smooth in TrueType text and pixel glyphs in the bitmap font, at U+E000 and up (`ovel.icons.CHECK`, `ovel.icons.STAR`, …) with their names in `NAMES`. Put one in any text with `text(code)` or its `\u{...}` escape. `shape(code, size)` and `ovel.display.smooth_icon` draw one at any size.

### Zoom

The kit works in units, and a one-line box is 11 units high in every font. `Tree.set_zoom(z)` draws `z` pixels per unit: node rects scale with their edges rounded, so neighbours still meet, and a TrueType font keeps its pixel size and pads its line box to 11 units, so a kit laid out for the bitmap font fits Inter at zoom 2 with no change. That holds while the font's ink is at most 10 units at the zoom, about 7 px of font size per unit of zoom (Inter 14 px from zoom 2). A taller font suits an app's own boxes; the kit's one-line boxes cannot hold it, and a line that does not fit its box is not drawn.

The bitmap font scales by whole pixels. With the bitmap font at zoom 1, every pixel is as before. A TrueType font's sizes in units change with the zoom, and boxes the kit sized from it keep theirs: when the zoom changes, set fonts made for it and build the tree again.

`Tree.set_scale(s)` is the screen's own scale on top of that, for a window that moved to another screen, 1.5 at 150%: rects and glyphs get `s` times more pixels, text is rasterized at its new size, and every size in units stays, so a page laid out at one scale fits at any other and no line wraps in a new place.

## Drawing

### Render

[`src/render/render.blood`](../src/render/render.blood)

Instanced `DrawList`: consecutive instances with the same pipeline and layer share one batch, and each keeps its own kind, rect and color. Rects, gradients and glyphs share the quad pipeline (its shader picks the fill by instance kind), so a feed of text rows is one draw per layer; glass reads the backdrop and has its own pipeline.

`Tree.set_radius` rounds a box's corners: its fill is cut to the rounded rect, with the edge anti-aliased in sixteen steps.

`Tree.set_soft` fades a box's fill over a width inside its edges, on each axis, and the two ramps multiply, as a blurred box fades: a shadow is a soft node a little larger than the card it is under. A soft node is only paint: `hit_test` passes through it to what is below. A node has one or the other, both in the node's radius column, so they cost no memory; glass stays square. The rect instance carries the shape in its glyph field in whole pixels, and its coverage is worked out in whole numbers, the same steps on the CPU and in the GPU shader, so both draw the same pixels.

Opacity and visibility pass down the tree in one forward pass (a hidden or faded parent hides or fades its subtree) and scale the color alpha; hidden and fully transparent nodes draw nothing.

`Tree.set_group` makes a node a group: its subtree draws at full alpha into an offscreen layer that composites with the node's opacity, so overlapping children of a half-transparent card do not show through each other, and children's opacity is relative to the group. A group's run starts with a `CMD_GROUP_BEGIN` instance (alpha and enclosing group), the run of its last node ends with a `CMD_GROUP_END`, and every instance names the group it draws into (`DrawCmd.group`); these go in their own `PIPE_GROUP` batches, where a GPU host switches render targets. A group composites where its last node draws, so a node outside it that is painted between draws under it. Groups nest, and their spans in the buffer may overlap without nesting. The software rasterizer keeps one frame-sized layer per group open at once, made on first use; fading a group rewrites one instance and repaints its subtree's area. Nothing of this runs before the first group.

Each layer has a view (scroll offset + clip) applied at raster time.

Each node owns a fixed run of instances (a background slot, then glyph slots; unused ones are zero-sized), and `DrawList.sync` does the least work that is correct: nothing when idle, the layer views only for a scroll that stays inside the encoded band, an in-place rewrite of the runs of changed nodes (and of nodes whose inherited alpha changed), with added nodes appended at the end of the buffer (they come last in painter order, unless `Tree.paint_after` moved them: `regrow` then puts them in between).

When a node outgrows its run (a growing text, a first background) or a scroll leaves the band, `regrow` moves the runs of unchanged nodes in place with memory copies and lays out only the changed nodes, the ones that entered or left the band, and the added ones; a growing text then gets spare glyph slots, and so does every text that changed in place since the last layout, so the next longer text fits without one. A patch writes the background slot and the new glyphs, and clears only the slots the old text used past them. `sync` returns the instances it wrote: after a regrow, the fresh runs and the runs that moved, not the whole buffer. Nothing re-encodes the whole tree after the first frame. Runs skip nodes outside their layer's band: what the view shows plus one view size past each edge. Spare glyph slots and the empty slot a hidden node keeps cost 36 B each and draw nothing.

Text nodes emit one `CMD_GLYPH` instance per visible character, word-wrapped to the node's width and cut at its height; a button centers its label. In a TrueType font a character is a `CMD_ATLAS` instance instead: its rect is the glyph's mask, placed at the pen with kerning, and its glyph field holds the mask's texel position in the atlas. Icons stay bitmap glyphs in any font.

Damage tracking: each node is compared with how it looked at the last encode, and a layer whose view moved damages its clip. Damage is up to `MAX_DAMAGE` (8) rects that never overlap: a new rect absorbs the ones it overlaps or borders, and a ninth merges with the rect it wastes least on. `repaint` clears and redraws only those rects (one scissor rect each on a GPU), and the result equals a full redraw. On the CPU a layer that scrolled moves inside the frame buffer, and `repaint` draws only what came into view, what changed, and the ends of what stands still over the layer or under it.

Deterministic headless RGBA8 `FrameBuffer` rasterizer (solid rects, alpha-blended glass, horizontal gradients, glyphs, 1px borders, clipping), `diff_pixels` visual regression check, and `to_ppm()` image export.

### Images

[`src/render/image.blood`](../src/render/image.blood)

`DrawList.images` keeps the app's pictures, `0xRRGGBBAA` pixels with straight alpha, and a `KIND_IMAGE` node shows one with `Tree.set_image`: one 32-byte instance. An image as large as its node in pixels is copied row by row, a 1920x1080 one in 0.3 ms, and stays sharp when rounding makes the node a pixel larger or smaller; any other size is stretched smoothly, in whole numbers, so the CPU and the GPU draw the same pixels.

The pixels of an image never change: `add` gives a new id for new pixels, so an unchanged node costs nothing, and `remove` gives the buffer back for the next image. The Direct3D 11 host sends each image once, as a texture of its own.

`Tree.set_fit` says how an image fills its node: stretched (`FIT_FILL`, until set), whole and in its proportions in the node's middle (`FIT_CONTAIN`), or over all of the node in its proportions, cut evenly at its edges (`FIT_COVER`); the fit stays when the node shows another image. The node's radius rounds the picture as it is drawn, a contained one by at most half its own shorter side. Both are worked out in whole pixels, the same steps on the CPU and in the GPU shader, and cost nothing more but in the rows of the rounded corners, which are drawn pixel by pixel.

### PNG

[`src/render/png.blood`](../src/render/png.blood)

`ovel.png.decode` reads a PNG file into a `Picture`: `0xRRGGBBAA` pixels, the color not multiplied by the alpha. It reads every color type and bit depth, palettes and their transparency, a transparent gray or RGB color, the five row filters and the deflate stream they are packed in, and it checks the stream's sum. Codes up to 9 bits long come from a table and longer ones bit by bit: a 1024×768 photo reads in 23 ms (`blood test --release`). A file it cannot follow gives `.None`. It never reads past the file's end, and a header that asks for more than 4096 × 4096 pixels or a side past 16384 is refused before anything is allocated.

### Paths and gradients

[`src/render/path.blood`](../src/render/path.blood)

`ovel.path.Path` holds the corners of a shape (`point`, `close`) or makes one: a `stroke`, a `star`, a `sector` of a ring, or any shape SVG path data draws. `svg(d, view_w, view_h, w, h, stroke)` reads M, L, H, V, C, S, Q, T, A and Z, absolute and relative, a command repeating while numbers follow it (it stops at the first thing it cannot read and keeps what came before), and fits the view box to a box `w` by `h` units from the node's corner: scaled evenly and centered, as SVG does. A `stroke` of 0 fills by the nonzero rule; a wider one draws the lines that wide in the view's units, with round ends and joins.

`Shape` builds the same in code (`move_to`, `line_to`, `quad_to`, `cubic_to`, `arc_to` with one of four `Arc` ways, `circle`, `close`) for `Path.shape`. Curves and round joins become corners within 0.03 of a unit; a stroke is one outline round each line, so its edge is covered once, and strokes that cross in one path add up.

The fit is made when the path is set: a node that changes size needs its path again.

A `KIND_PATH` node draws it in its text color, smooth at any zoom, from a mask in the glyph atlas: one 32-byte instance. A shape that changes is drawn again over its old mask, so an animated one takes no more room. Two kinds of shape up to 32 pixels a side keep their masks instead, one for each quarter of a pixel: one that only moves (24 masks at most), and one that `comes_back` marked, for the few steps of a mark that turns.

`Tree.set_gradient` runs a box's fill, or a text's letters, from one color to another, left to right; a box keeps its rounded corners.

### Lines

`Tree.set_line`, `Tree.set_slope`, `Tree.set_box`

A `KIND_LINE` node is a straight stroke with round ends, or the fill on one side of a line. The shader and the CPU work out its coverage from the two ends, so it needs no mask: one that moves every frame costs one instance. The width is at most 15 pixels.

### Marks

`Tree.add_marks`, `line_mark`, `box_mark`

A `KIND_MARKS` node is many lines and plain boxes that belong together, each in its own color, as the sparks of a click or the streets of a map. A mark looks as a node of its own would, for 64 B with its instance instead of about 160. `put_mark` and `end_marks` change some of them: only those are written, and only where they were and are is drawn again.

### Frosted glass

[`src/render/glass.blood`](../src/render/glass.blood)

`Tree.set_blur(id, reach)` blurs what is behind a glass node, whose fill is then its tint, with round corners, light and an edge like a box's; `widgets.glass_card` is one in the theme's look. The blurred picture is kept at a quarter of the size, and made again only when something behind the pane changes: text that ticks on it, or a new tint, costs no blur. The CPU and Direct3D 11 take the same whole-number steps.

### Depth

[`src/render/depth.blood`](../src/render/depth.blood)

`Tree.set_pose` turns a node and all in it out of the page: leaned about three axes, scaled, moved, nearer or further from an eye, with a spot of light and a veil of color over it. The node is drawn flat into a group's layer, and the layer is laid down as the eye sees it, so a new pose writes no instance and lays out no text. Posed neighbours are painted by their `order`, not by their place in the tree, and `hit_test` finds a card where it is seen. The flat rect of a posed node has to be in the window.

### The look

[`src/core/visual.blood`](../src/core/visual.blood)

`GlassSpec` backdrop blur (24-byte value type), `TextGradient`, critically-damped `Spring` physics, `SharedTransition` between screens/windows, multi-window shared `AtlasPool`, and `obsidian` / `pearl` / `ovel_glass` / `crimson` themes, and the pair `indigo` (dark) and `daylight` (light): deep blue or white surfaces, one accent with its own ink (`Theme.on_accent`), rounder corners and soft shadows under cards and popups (`Theme.shadow`, `widgets.shadow`).

`graphite` (dark) and `porcelain` (light) are the quiet pair: near-black or warm white, thin edges (`Tree.set_edge` draws one inside a box, round its corners, without a node of its own; `widgets.sheet` is a surface with one), a soft light on the top of buttons and tiles (`Theme.sheen`, `Tree.set_sheen`), and headings in a stronger font (`Tree.set_heading_fonts`, `widgets.label_in`).

### One look for everything

[`src/core/visual.blood`](../src/core/visual.blood), [`src/ledger/look.blood`](../src/ledger/look.blood)

Every component takes its colors, corners and shadows from the `Theme` it is given, so one line changes all of them:

```blood
let theme = ovel.ledger.look(ovel.ledger.SAPPHIRE, false).theme()
```

It is the look of the [parts about money](#money), for a program about anything: cards without edges on a quiet ground, a black or white main button, one accent, and that in rings, sliders, switches and charts. The first argument is one of `SAPPHIRE`, `LAGOON`, `MEADOW`, `HEATHER`, `SAFFRON` and `GRAPHITE`, the second is true in the dark. Nothing else in the program changes, and words keep a contrast of 4.5 or more in all twelve.

![Controls, messages, dates and a table in the light look](images/look.webp)

![A sidebar, a chat, a chart and a log in the dark look](images/look-dark.webp)

The light at the top of a page is a node of its own, made before what lies on it:

```blood
let look = ovel.ledger.look(ovel.ledger.SAPPHIRE, false)
let light = ovel.ledger.ground(mut t, mut images, ovel.core.NO_NODE, 0u16, look, look.accent, 0.0, 0.0, w, h, 0.0)
```

A look of your own gives a `Theme` these roles. One left at 0 takes what the theme's other colors say, so a theme that names none is as it was:

| Role | What it colors |
| --- | --- |
| `action`, `on_action` | the main button and the hint at the pointer, and the ink on them; with it a button that deletes is a quiet tint of `danger` |
| `thumb` | the chosen part of a segmented control or a group of toggles, and the knob of a slider |
| `fill` | what shows how much: sliders, switches, progress, rings, and the first color of a chart |
| `soft` | badges, the page one is on, and the highlighted row of a list |
| `raised`, `deep_shadow` | menus, dialogs, popovers and toasts, and the shadow under them |
| `card_radius` | the corners of cards, dialogs and tables |
| `bare` | cards, fields and popups without edges, a table as one card with lines between its rows, tabs of a dock as pills |

A component of your own asks the theme the same way: `main_fill` and `main_ink`, `danger_pair`, `chosen_pair`, `badge_pair` and `hint_pair` (a fill and the ink on it), `level`, `edge`, `card_corner(usual)`, and `lifted`, the theme for what lies over the page.

## Widgets

### Basic pieces

[`src/widgets/widgets.blood`](../src/widgets/widgets.blood)

Retained theme-styled `panel`, `glass_card`, `button` (with its label), `gradient_text`, `text_block` (with its text), `label` (glyphs only), `badge` (sized to its text), `divider`, and `scroll_view` builders, `ellipsized(t, s, w)`, which shortens a title to one line that ends with an ellipsis, plus `text_width(t, s)`, `text_height(t, lines)` and `wrapped_lines(t, s, w)` for sizing in the tree's font.

A scroll view sits in its parent's layer; its children go in a content layer clipped to the view.

`button_tone` gives a button one of four tones: `BUTTON_PRIMARY` (the accent, as `button` has), `BUTTON_SECONDARY` (the raised surface), `BUTTON_GHOST` (accent text, no fill) and `BUTTON_DANGER`. Across the kit, boxes, buttons, fields and panels round their corners by `Theme.radius` (3 units; 0 keeps them square), and switches, sliders, chips, avatars, step markers and skeleton lines are round; tables, tabs and the drawer's edge stay square.

### Controls

[`src/widgets/controls.blood`](../src/widgets/controls.blood)

Stateful `checkbox`, `switch`, `radio_group`, `slider`, `progress_bar`, `tabs`, `text_input` and `text_area` (over `TextEditor`), `tooltip`, and `focus_ring`.

A text field clips a scroll layer of its own that holds the selection, the text (or a muted placeholder) and the caret: `text_input` is one line that scrolls sideways to keep the caret in view, `text_area` wraps at the box width, takes Enter as a line break, moves by line with Up/Down (keeping the column) and scrolls down. Both select with Shift and any key that moves the caret, or Shift+click. `on_press` places the caret at the nearest character gap, selects the word on a double click and the line on a triple one, and `on_drag` goes on by the same unit. Ctrl or Option moves and deletes by word, Cmd up to the line's end; Ctrl+A, Ctrl+Z, Ctrl+Y and Ctrl+Shift+Z work.

The field has no clipboard of its own: `on_key` returns a `KeyReply`, where `Copy(text)`, `Cut(text)` and `Paste` ask the host for it. `set_marked` shows the text an input method has not finished yet, which `content` leaves out, `caret_at` says where the caret is on the screen, and `on_wheel` scrolls without moving the caret.

Each is a small struct of node ids and state; it reads its geometry back from the tree, so layout can move it. `on_click`, `on_press` and `on_key` take the node or key from `InputState` and say whether they used it. A change writes only the nodes that look different: a checkbox click patches one node in place.

### Inputs

[`src/widgets/inputs.blood`](../src/widgets/inputs.blood)

`rating` in stars, `toggle_group` and `code_field` for one-time codes, which takes a pasted code whole.

### Fields that know what goes in

[`src/widgets/fields.blood`](../src/widgets/fields.blood)

`time_field` fills hour, minute and second (or AM and PM) from digits, steps a part with the arrows, takes a pasted `9:30 pm`, and stays between its limits; `shortcut_field` waits for the keys and shows them as caps; `multi_select` finds options as one types, shows the chosen ones as tags that glide to their places, and grows with them.

### A span with two thumbs

[`src/widgets/ranges.blood`](../src/widgets/ranges.blood)

`range_slider` picks a span, as the least and the most one would pay. Its `Scale` holds the ends, a `step` (0 for every value), the distance `apart` that the thumbs keep, and how values are written: `places`, `before` and `after`. The values stand over the thumbs and make room for each other. With `counts`, how many things lie in each equal part of the scale, small bars stand behind it, and those inside the span are lit.

`on_press` takes the thumb under the pointer, or brings the nearer one, and gives it the focus; then `drag_to` and `drop`. Each thumb is a stop for Tab: the arrows go by a step, Page Up and Page Down by ten, Home and End as far as it goes. The thumbs never cross. Where both are in one place, the way of the drag says which one moves. Read `from` and `to`, and call `tick` while it returns true.

### What a person hands over

[`src/widgets/intake.blood`](../src/widgets/intake.blood)

Files, a code from a message, and a signature. The three parts only show and ask: the app opens the dialog, reads the files, checks the code and keeps the ink.

`file_drop` is a dashed zone with a button, and under it the list of files, which scrolls. `add` takes a name or a path and a size, and says what became of it: `Added.Yes` with the file's number, or `Kind`, `Large` or `Many`, and then the zone says why in words (`DropWords` has all of them, for another language). `set_share`, `set_done`, `set_failed` and `remove` say how a file goes on. A name that is too long loses its middle, so that its ending stays. `on_click` and `on_key` answer with what the app has to do: `Asked.Choose` opens the dialog, `Retry` starts a file again, `Removed` stops it. Up, Down, Home and End go through the list, Delete removes, Enter tries again.

A window host tells of a file only when it is dropped or chosen: `Event.File(path)`, one for each, and not where the pointer is. So `add` is all that an app needs there. A host that also knows when files are held over the window calls `set_over`; the zone then lights up and its dashes go round. A web page knows that, for one. The size is not in the event: the app asks the system for it, or passes `.None`.

`code_boxes` has 4 to 8 boxes that are one field for Tab, the keys and a paste. `CodeKind` says how many there are, whether letters count, whether there is a gap in the middle and whether dots hide them. A pasted text may have spaces, dashes or words round the digits; with a whole code in it, it takes the place of all that was there. Where letters count, words round the code count too. `take_full` is true once each time the last box was filled; then `set_wrong` shakes it, and the next character begins anew, or `set_right` turns it good and ends the typing. Send it `Text` and `ImeCommit`, and leave `ImeMarked` out. It has a ring of its own (`show_focus`), so leave the focus ring of the page away from it.

`signature` draws smooth lines with the pointer, thin where it is fast. Give it the pointer with `capture(s.node, 0.0)` when `on_press` is true, then call `on_drag`, `on_drop` and, each frame, `tick`: the speed comes from the time that it is told. Where the pointer leaves the field the line ends at its edge, and it goes on where the pointer comes back; `take_back` takes both parts, as they are one press. A node holds 256 lines, a point changes only the last few, and after about 8100 lines the field is full (`is_full`). `to_strokes` gives the points to keep and `show` draws them again; `to_picture` draws the ink alone, as large as it fits in a wanted size, for `Images.add` or a file. With the keyboard the arrows move a pen, further with Shift, Space puts it down and lifts it, Backspace takes a stroke back and Delete all.

### Pickers

[`src/widgets/pickers.blood`](../src/widgets/pickers.blood)

Controls that choose a value: `icon_button` (plain or toggle), `segmented`, `number_field`, `steps`, `pager` (with gaps between page numbers), `select`, `menu` (with shortcuts, separators, off commands in grey and danger ones in the danger color), `combobox` (filters as you type), command `palette` (ranked by `fuzzy_score`), `calendar` and `date_picker`. `on_click` takes the node a press ended on, `on_key` the focused node and a key; both say whether they used it, and the two with a text field pass its clipboard requests on.

A menu's highlight follows the pointer, Up and Down skip what cannot run, Home and End go to the ends, and a letter goes to the next command that starts with it; `Menu.open_within` opens it at the pointer for a context menu, to the left of or above the point where it would cross the window's edge. Every list that opens over the page, a menu's, a select's or a combobox's, casts a soft shadow that takes no press.

### Surfaces

[`src/widgets/surfaces.blood`](../src/widgets/surfaces.blood)

Pieces that hold content and move it: `accordion`, `dialog` (modal, Escape cancels), `drawer` (slides in a scroll layer), `toaster` (fades each toast as a group), `popover`, `split_pane`, `table` (sorts by a column, numbers as numbers; a drag of a column's right edge sets its width, at least `COL_MIN`, and the columns to its right follow), `tree_view` (the outline of a document or a tree of files: only the rows in view have nodes, so thousands of entries cost a screenful; long titles end with an ellipsis), `scroll_area` and `virtual_grid` (a ring of cells that the app fills, such as page thumbnails: it says which cells enter and leave, each row can have its own height, and one cell is chosen).

They lean on what the core does cheaply: a hidden node hides its subtree, a scroll layer moves its content in O(1), and a group fades as one layer.

### Long lists

[`src/widgets/list.blood`](../src/widgets/list.blood)

`VirtualList`, a scroll view over a ring of row nodes sized to the view plus overscan. Row `r` lives in slot `r % pool`; a scroll moves the layer and rebinds only the rows that came into view. It keeps no copy of the rows: calls that may bind a row take the texts as a slice. `node_of` and `row_at` map rows to nodes and back; `set_rows` follows a feed that grows or shrinks.

`set_row_h` gives a row its own height: the list then keeps heights and a running sum of row tops up to the last such row (8 B a row), finds the first row in view by binary search, and moves the scroll with a row above the view so the view stays still. `resize` follows a new view size. The ring grows when the view gets taller or a row gets shorter than any before; it never shrinks.

### Display

[`src/widgets/display.blood`](../src/widgets/display.blood)

Pieces that show something and take little input: `icon`, `big_glyph`, `avatar` (with an online dot), `callout` (info, ok, warning, danger), `key_cap`, `meter`, `skeleton` (with a shimmer), `empty_state`, `spinner`, `chip` (removable) and `breadcrumb`. Each keeps its node ids in a small struct, and a change writes only the nodes that look different.

### Color

[`src/widgets/color.blood`](../src/widgets/color.blood)

`color_panel`, with an area for saturation and brightness, a strip of hues, a field for the code and ready colors; `Hsv`, `hex` and `from_hex` on their own.

### Sidebar

[`src/widgets/sidebar.blood`](../src/widgets/sidebar.blood)

The places of an app with icons, counts and titled parts, a mark that glides to the chosen one, and a narrow form with the icons alone.

### Dock

[`src/widgets/dock.blood`](../src/widgets/dock.blood)

Panels in places side by side or under each other. A tab that is dragged goes among other tabs, to a side of a place or along an edge of the dock; a gap that is dragged moves an edge; the keys do all of that too. Each panel's content is in a layer of its own, so moving a panel writes none of it. `Dock.layout` is a text to save, and `set_layout` reads it back.

### What a window is made of

[`src/widgets/bars.blood`](../src/widgets/bars.blood)

`toolbar`, whose tools and other controls share the arrow keys; `status_bar`; `description_list`, names with their values; and `panes`, two of them for any contents with a grip between. What is in a pane is on its own scroll layer, so a drag writes the panes and the grip alone, however much is in them.

### Settings

[`src/widgets/settings.blood`](../src/widgets/settings.blood)

`settings` has its pages in a sidebar, groups of settings with a title, a hint and any control, and a search over all pages. A setting moves with two writes, and its control stays as it was made.

### Eased changes

[`src/widgets/motion.blood`](../src/widgets/motion.blood)

`Glide` carries a number to a new value and rests; `touch` eases the fill of buttons, tabs, segments and rows under the pointer and while pressed (`add`, `on_hover`, `on_press`, `on_release`, `tick`). `animate()` on a `Switch`, `Tabs`, `Segmented` or `TreeView` lets its knob, bar, pill or mark slide, by its own `tick`; without it they jump, as before. `segmented_wide` shares a given width among equal segments.

### Motion

[`src/widgets/motion.blood`](../src/widgets/motion.blood)

`rolling_number`, whose digits roll to the next value, `carousel`, whose slides move one scroll layer, and `hover_card`. Each has a `tick(t, dt)` that says whether it still moves; while one does, set `HeadlessHost.ticking`, so frames keep coming.

### Notices

`ovel.notices` has two ways to tell the user what happened: cards that arrive on
their own, and a bell that keeps them. Neither knows the time, so each notice
carries `when` as words.

A notice has a `title`, a `body`, `when`, an `icon` of `ovel.icons` and a `tint`
for the icon's tile (0 for the theme's accent).

#### A stream of cards

```blood
let s = ovel.notices.notification_stream(mut t, NO_NODE, layer, theme, 70.0, 8.0, 180.0, 164.0)
let _ = s.push(ovel.notices.Notice { title: "Backup finished", body: "42 files are safe.", when: "9:02", icon: ovel.icons.CHECK })
```

`push` puts a notice in line and gives its number. A burst arrives one card at a
time. The newest is on top; the older ones move down, shrink and fade, and as
many are seen as the height has room for, four at most. A card leaves after seven
seconds (`set_stay`, 0 for never) or when a newer one pushes it out. While the
pointer or the focus is on a card nothing arrives, ages or leaves.

Pass it `on_hover`, `on_focus`, `on_click`, `on_key` and `tick`. A click or Enter
opens a card (`take_opened`). Its cross, Delete and Backspace take it away, and
the arrows go between cards. `finish` puts everything in place at once.
Pass `on_focus` the focus that the keys moved: a card that holds it keeps the stream still.

A frame of motion writes only the nodes of the cards. The letters of an older card keep their size, so none is drawn anew.

#### A bell with a panel

```blood
let c = ovel.notices.notification_center(mut t, NO_NODE, layer, theme, 292.0, 8.0, 160.0, 146.0)
let _ = c.add(mut t, ovel.notices.Item { notice: n, day: "Today", action: "Accept", other: "Decline" })
```

The bell shows how many are unread and swings when a new one comes. Its panel
opens under it, with the right edges in line, so make it after what it covers.
Notices are headed by their `day`; keep those of one day together. A row can have
two buttons. Pulling it aside, its cross or Delete takes it away, and a bar at the
foot can bring it back for five seconds, as Ctrl or Command with Z does. The panel
keeps 24 notices: when it is full, the oldest read one gives way.

Pass it `on_click` (also for a click on nothing, which shuts it), `on_press`,
`on_drag`, `on_drop`, `cancel`, `on_hover`, `on_focus`, `on_wheel`, `on_key` and
`tick`. `take_told` says what the user did: opened, pressed a button, dismissed,
restored, read all, or shut the panel. Escape shuts it and puts the focus back on
the bell.

### Date range

[`src/widgets/daterange.blood`](../src/widgets/daterange.blood)

`date_range` is a field that opens two months side by side. A press takes the first day, the span follows the pointer, and a second press takes the last. Its ends are round marks and a soft band joins them. Ready spans stand at the side (today, the last 7 or 30 days, this month, last month, this year), and the foot says how many days there are. Turned months slide.

```blood
let r = ovel.daterange.date_range(mut tree, NO_NODE, 0u16, theme, 10.0, 20.0, 160.0, (2027u32, 3u32, 18u32))
r.bar_after(mut tree, (2027u32, 3u32, 18u32))
```

The last argument is today: the library has no clock. Give it `on_click` with the node a press ended on, `on_hover` with the node under the pointer, `on_key` with the input state and a key, and `tick` each frame. `take_chosen` is true once after the user chose, and `range`, `days` and `iso` say what. `set_range` and `clear` set it from the app. The panel opens under the field, is `PANEL_W` by `PANEL_H` large and is drawn over what was made before it.

The app can bar days: `bar_before`, `bar_after`, `bar_weekdays` and `bar_days`, whose days are struck through. A barred day is never an end of a span, and a span does not cross one unless `spans_barred` is set. The panel closes a moment after a span was chosen; set `closes` to false to keep it. A press outside it closes it too.

With the keyboard Space, Enter or Down open it from the field. The arrows move by a day and a week, Page Up and Page Down by a month, Home and End to the ends of a week, Space or Enter take a day, and Escape gives up a span that was begun and then closes. Tab stops once at the ready spans, and Up and Down go through them.

A month that slides writes no node: its layer is scrolled. `finish` ends all motion at once, for a user who wants less of it.

## Content

### Charts

[`src/content/charts.blood`](../src/content/charts.blood)

`chart` draws series of bars, lines and areas over one axis that ends at round numbers, with a legend, and shows the values of a place under the pointer or by the arrow keys; `ring_chart` cuts a ring into shares with a list beside it. New values write only what looks different and allocate nothing.

### Candles

[`src/content/candles.blood`](../src/content/candles.blood)

`candles` shows a price over time: a `Candle` for each span with its `time` (seconds since 1970, in the time of the place whose clock to show), `open`, `high`, `low`, `close` and `volume`. Bars of the volume stand under them, round prices at the right and round times below, and a line with a tag at the last price. `means` are numbers of candles, such as 9 and 21, whose mean close is a line; four at most.

A candle that rose is hollow and one that fell is full, so they differ without their colors too. Where they get too narrow to be hollow, one that rose is paler.

`put` adds a newer candle, or takes the place of the last one when the time is the same, as while it still changes; an older one is refused. A chart that shows the newest goes along, and one where somebody looks at the past stays. `set` shows other candles. A price that is not a number is a gap.

Give it the pointer with `on_move`: the candle under it has lines through it, and its values stand over the plot. `on_press`, `drag_to` and `drop` move through time, and `on_wheel` makes candles wider or narrower about the one under the pointer; sideways it goes through time, and it returns false where it can go no further, so that the page scrolls. By key: Left and Right from candle to candle, Home and End, Page Up and Page Down through time, Up and Down or + and - for the width, Escape to hide the lines. Call `tick` while it returns true.

What is in sight is drawn and no more, as marks of four nodes, so ten thousand candles cost what a hundred do. A change of the last one writes that candle and a few words.

### Dashboard

[`src/content/dashboard.blood`](../src/content/dashboard.blood)

`card` with a soft shadow, `ring` (progress with the percent), `dial` (ticks and a value, turned by hand or keys), `counter` (a large number), `sparkline` (line over a filled area), `period_switch` and `levels` (upright sliders). A new value glides in; `tick` says whether it still moves, and a resting card costs nothing.

### Money

[`src/ledger/`](../src/ledger)

The parts of an app about money, or about anything one has a limit of, all in `ovel.ledger`. A `look` holds the colors of one of six themes, in light or in dark, and how many units a point has; every part takes it, and `Look.theme` gives [the rest of the kit](#one-look-for-everything) the same look.

- [`look.blood`](../src/ledger/look.blood): `ground`, a screen lit in one color from its top, which goes over to another with `shine`; `card`, `words` in ten styles, and `foot`, where a screen fades out under what floats.
- [`tiles.blood`](../src/ledger/tiles.blood): `tile`, a glossy square with a glyph. `tile_colors` makes its gradient, its glyph and its quiet form from one color, and a `Gloss` keeps one picture for each color and size, however many tiles show it. `tile_wheel` chooses one by a drag, a click or the arrows.
- [`pace.blood`](../src/ledger/pace.blood): `pace_bar` and `pace_ring` show what is used, what is due and, as a tick, how much of the time is gone; past the limit a second lap begins in another color. `gauge` is the large ring with its figure.
- [`figure.blood`](../src/ledger/figure.blood): `hero`, the one large figure of a screen, which rolls and gets smaller rather than be cut off; `trend`, a line of what there was and dots for what is expected, with a card under the pointer.
- [`cards.blood`](../src/ledger/cards.blood): `row`, `account_card`, `goal` and the heading of a `section`.
- [`entry.blood`](../src/ledger/entry.blood): `segments`, `tag`, buttons, a `keypad`, `floating_bar` and `undo`. An `Amount` is what the keypad types, in hundredths, and works out `+`, `−`, `×` and `÷` from left to right.
- [`glyphs.blood`](../src/ledger/glyphs.blood): 27 filled glyphs as shapes, sharp at any size.

What moves has a `tick` that says whether it still does, and a resting part writes nothing.

### A sheet of cells and a table of plans

[`src/content/grid.blood`](../src/content/grid.blood)

`sheet` is a grid of cells that one writes in. The letters and numbers stay while the cells scroll both ways, and so do the first rows and columns when `SheetSpec` freezes them. Only the cells in view have nodes: ten thousand rows by a hundred columns take fewer than two hundred in a sheet of 200 x 120. A scroll inside a row writes only the thumb, and one by a row writes that row.

A drag, Shift and the arrows choose a range, a letter or a number chooses its whole column or row, and the corner chooses all. A letter typed, Enter, F2 or a double click writes in the cell. Enter goes on below, Tab to the right, and Escape leaves the cell as it was. Delete empties what is chosen, and `undo` and `redo` go back and forth over two hundred steps. The edge of a letter drags its column wider, a double click there fits it, and Alt with Left and Right does it by the keys. The bar above shows the name of the cell and what it holds. `take_changed` tells the app once which cells the user changed.

`copy_text`, `cut_text` and `paste` take and give text with tabs between the cells, so the app keeps the clipboard. `chosen_text` gives what a copy would take without taking it, for an app that is asked beforehand. Inside the sheet a copied formula moves its cells along; a `$` holds one still. `set` and `load` are for the app and are not undone.

A formula begins with `=` and has `+ - * / ( )`, names of cells, ranges, and `SUM`, `AVERAGE`, `MIN`, `MAX` and `COUNT`. What depends on a cell is worked out again when it changes. What cannot be worked out shows a short mark: `#ERR` for a formula that is not one, `#LOOP` for a circle, `#REF` for a cell that is not there, `#DIV` for a division by nothing, `#TEXT` for a word where a number belongs and `#NUM` for a number too big. A sum leaves words out, and a formula that only names a cell with text gives that text. A number may have commas between its thousands, as in `1,000`, and stays as it was typed. Numbers stand at the right and text at the left; a number too wide for its column loses decimals, and then shows `###`, never a part of itself.

```
let s = ovel.grid.sheet(mut t, parent, 0u16, theme, .{ rows: 10000u64, cols: 100u64, frozen_rows: 1u64 }, x, y, w, h)
s.load(mut t, 0u64, 0u64, "Item\tCount\nLamp\t12\nShelf\t4\nAll\t=SUM(B2:B3)")
```

Call `on_press` after the pointer went down, `on_drag` and `on_release` after it, `on_key` and `on_text` for the keys, and `show_focus` when the focus moved: what was being written is kept then.

`price_table` puts up to four plans side by side: the name, a note, the price, what is in it and what is not, and a button. One may stand out, with a badge, the main button and a taller frame around lines that stay level with the others. Over them is a switch for prices by the month or by the year, and the figures roll from one to the other, up when the other is more. At rest the figures have their own widths and kerning; only while they roll do they move apart to equal places. The app writes the prices, so their currency is its own. `on_click` and `on_key` say `.Period` when the switch moved and `.Plan(i)` when a plan was chosen. Lines that do not fit are counted in the last one.

### What happens when

[`src/content/agenda.blood`](../src/content/agenda.blood)

`week_schedule` shows one to seven days side by side with their hours, which scroll. Events at the same time share the width of the day. Where a share would be narrower than a word they lie in a cascade, each over the one before and a strip to the right; the one under the pointer (`on_hover`) or with the focus (`on_focus`) is in front, as wide as the day, with its title and its time. A drag over empty room marks a new event, a drag of an event carries it to another time or day, and one of its lower edge stretches it, all in steps of 15 minutes; near the upper or the lower edge the hours come along. `take_change` says what the user did: `Add` is a question, whose place stays marked until `add` or `refuse`; a `Move` stands there already, and `set` puts it back; `Open` and `Remove` leave all else to the app. Give it the pointer as a slider gets it: `on_press`, then `InputState.capture` with `DRAG_START`, `drag_to`, `drop`, and `cancel` on Escape. With the keys, Tab stops at a place in the hours, which the arrows move, Shift with Up and Down stretches and Enter asks an event for, and at one event: the arrows go to the others, Alt with an arrow moves it, Shift with Up and Down stretches it, Enter opens it and Delete asks to remove it. `set_now` puts the line where it is now. An event lies within one day.

`heatmap` is a square for each day and a column for each week, of a year or of as many weeks as there are values; where not all have room, the latest do. It has five levels: none, and a quarter each of the value that nineteen in twenty of the days with any stay under, so that one day far above the rest does not make all others pale. The squares are marks of one node, so a year costs about twenty nodes, and `set_values` writes only the squares that get another level, week by week. The day under the pointer (`on_move`), or the one the arrows go to, tells its date and value.

`event_feed` is a line of what happened, the newest first, with a dot or an icon for each entry and a name over each day. `add` lets one glide in at the top while the others make room; of more than `keep` the oldest leaves, and its nodes are used again. An entry with `more` to say opens at a press or with Enter. The feed is as tall as its entries (`height`), so put it in a layer that scrolls when there are many.

None of them reads a clock: the app says what now is, and gives the words for the times of a feed and the names of the days. The times of a week are written with 24 hours.

### A board of cards and a chart of tasks

[`src/content/board.blood`](../src/content/board.blood)

`board` has columns with a title and a count, and cards with a title over two lines at most, a tag in a color and a face with initials. A card that is dragged is lifted out of its column: it stands a little larger and turned over the board with a shadow, the others glide apart where it will land, and it settles there. A column that holds more than fits scrolls, a board with more columns than fit scrolls sideways, and both scroll by themselves while a card is held near an edge. The arrows go from card to card, Space lifts one, the arrows carry it, Space puts it down and Escape puts it back. `take_move` says which card went from which column to which place. `add`, `remove` and `move_card` do the same by call, also while a card is held; `finish` after the first ones puts them there at once. Each column has papers that are used again, so a card has another node after it went to another column: ask `node_of`.

`gantt` has a row for each task, with its name at the left and a bar from its first day to its last, of which a part is done. The head has the months and the days, the weekends are shaded, today has a line, and a link goes from the end of one bar to the start of another. A bar is dragged by its middle to other days and by an end to more or fewer of them, always whole ones, with the dates beside it; Left and Right do that too, with Shift for the end and Alt for the start. `take_change` says which task has which days now. `zoom` sets how many days are side by side and keeps the one in the middle there; where the days are narrow the head numbers only the Mondays, and then only the months, without the weekends. A drag of the ground, the wheel, Page Up and Page Down scroll it. Scrolling moves layers and writes only the labels of the days that come into view.

```blood
let b = ovel.board.board(mut t, page, layer, theme, ["To do", "Doing", "Done"], x, y, w, h)
let card = b.add(mut t, 0u64, 0u64, ovel.board.Note { title: "Order paper", tag: "Office", color: 0x4C8DFFFFu32 })
b.finish(mut t)

// A press, what follows it, and a key:
let _ = b.on_press(mut t, mut st, hit)
b.on_drag(mut t, drag)
b.on_drop(mut t, mut st, drag)
b.on_key(mut t, mut st, key)
while b.take_move() is .Some(m) { save(m.card, m.to, m.index) }
```

### Cards and links on a plane

[`src/content/nodes.blood`](../src/content/nodes.blood)

`node_editor` is a plane with a faint dotted ground. A card on it has an icon, a title, a line of state (waiting, running, done, failed), inputs at the left and outputs at the right. Each of these has a name and a kind, and the kind has a colour. Links are smooth curves whose ends stay with the cards, and a light goes along each link into a card that runs.

A card is dragged, and all that are chosen go with it. What is pressed or chosen comes over the other cards and stays there. A card, a line or a frame that is held near the edge moves the view on, so call `tick` during a drag too. A drag from an output to an input links them; an input takes one link, so a new one replaces the old. A wrong kind and a link that would close a circle turn the line to the warning colour, a few words say why, and let go, it returns. A drag from an input takes its link out. A drag on the ground moves the view, the wheel zooms around the pointer, and with Shift a frame chooses several. The corners have buttons for the zoom, one that shows all, and a small map to press on.

The editor is one stop for Tab. The arrows go from card to card, with Shift they move it, and with Ctrl they choose more. Enter starts a link: up and down pick the output, left and right the input, Enter makes or cuts it and Escape leaves it. Delete removes, Ctrl+A chooses all, `+` and `-` zoom, and `0` shows all.

`next_change` tells one by one what the person did: `Moved`, `Linked`, `Unlinked`, `Refused`, `Removed`, `Chosen`. What the app does itself is not told. A kind goes into the same kind; `set_rule` allows another pair or refuses one. `place`, `source` and `count` read the plan back.

    let plan = ovel.nodes.node_editor(mut t, root, 0u16, theme, kinds, x, y, w, h)
    let read = plan.add(mut t, ovel.icons.UPLOAD, 0u32, "Read orders", [], [ovel.nodes.Plug { name: "rows", kind: 0u64 }], 0.0, 0.0)
    plan.set_state(mut t, read, ovel.nodes.RUNNING, "1 204 rows")
    plan.fit(mut t, false)

To move a card writes that card, its links and the map. To move the view writes no card. A zoom lays out again what is in view or near it, at each frame of its way; the rest is hidden until it comes near, so show a card with `reveal` before something else points at its node. It holds 400 cards and 800 links. The number of a removed card is given to a later one, so drop it at `Removed`. The frame in which a card comes up draws the whole window anew.

### Chat

[`src/content/chat.blood`](../src/content/chat.blood)

Messages that stay at the newest one, or where the user reads, with a button that counts what came since. An answer can grow word by word, older messages can come in above, and dots move while someone writes. Only the messages in view have nodes.

### Markdown

[`src/content/markdown.blood`](../src/content/markdown.blood)

`ovel.markdown.view` shows a Markdown text as nodes: headings at sizes of their own, in the tree's strong font when it has one, paragraphs, items with their bullets and numbers, quotes with a bar, code on a fill in the colors of its language, tables with a bold header, and rules. Bold, italic, struck, code and linked parts are inks of their paragraph's one node.

`append` takes a reply as it streams in and reads and lays out again only its last block, and the one before it while a line that was not whole may still join that one. It reads that block whole, so a long code block or table costs more with each chunk: append what came in during a frame at once, not each token.

`set` keeps the nodes of blocks whose bytes did not change and only moves them; `resize` wraps it anew. The nodes of a block that goes away are hidden and kept for the blocks that come, so a view holds about as many nodes as its longest text needed.

It reads what replies use: `#` headings, `-`, `*`, `+` and numbered items, `>`, fences of three or more backticks or tildes, closed by a fence like the one that opened them, pipe tables, rules, `**`, `__`, `*`, `_`, `~~`, backticks, links and `\` escapes. A span still open at the end stays open, so a reply that streams in shows its bold before the closing `**` arrives.

### Around an assistant

[`src/content/assistant.blood`](../src/content/assistant.blood) · [`src/effects/bead.blood`](../src/effects/bead.blood)

`prompt_box` grows up with its lines, holds what is attached and the app's own buttons, sends on Enter, and has two lights run round it while the assistant works. `thinking_steps` lists what it does, with a mark that turns, then a check that draws itself, and folds up when it has thought. `backdrop.voice_ball` is a ball of glass that ripples and shines with a voice; it is worked out on the CPU like the moving backgrounds, and asks for no frame while idle.

### Streams, long lists and search

[`src/content/ai.blood`](../src/content/ai.blood)

Incremental streaming Markdown (`O(delta)` append, `block_text` for display, fenced code blocks that open and close even when a fence arrives split across chunks), `O(1)` `virtual_window`, and zero-alloc `fuzzy_score` for command palettes.

### Formatted text

[`src/content/rich.blood`](../src/content/rich.blood)

`rich_editor` is for text that is written, not for code: paragraphs, two sizes of heading, plain, numbered and check lists, quotes, code blocks and lines between them, with bold, italic, underlined, struck through, inline code and links inside. It reads and writes Markdown, with `<u>` for underlined text; what Markdown cannot hold, which is empty paragraphs and quotes and the spaces around a block, is left out, and a table stays as it was written, in a code block. At the start of a line `# `, `## `, `- `, `1. `, `[] `, `> `, three backticks or `---` make a block what they stand for, and one undo gives the letters back.

The tools on top are lit where the caret stands, and a small bar with the formats comes up over what is selected. A narrow editor shows the tools it has room for; all of them have keys too, which `on_key` lists. For a link the bar asks for the address; one that is pressed with Ctrl is for the app to open, and `take_opened` tells which. `on_key` answers with a `KeyReply`, as `text_input` does, and the clipboard's text goes to `on_paste`: what was copied here comes back with its formats. `take_changed` says when it is time to save.

Give it each press with the input state, after `st.pointer_down`, and `on_drag`, `on_drop`, `on_click`, `on_hover`, `on_wheel`, `show_focus` and `tick` what follows:

```
let notes = ovel.rich.rich_editor(mut t, NO_NODE, 0u16, theme, "Write something", markdown, x, y, 300.0, 200.0)
let _ = notes.on_press(mut t, mut st, px, py)
if notes.on_text(mut t, st.focused, typed) && notes.take_changed() { save(notes.markdown()) }
```

An edit lays out the blocks it touches and moves those below, and only the rows in view have nodes. The text with its caret and history is a `RichText`, `notes.doc`, which works without a tree; after calling it, call `refresh`.

### Code editor

[`src/content/editor.blood`](../src/content/editor.blood)

Colored code with line numbers. It indents a new line, closes brackets and quotes, marks a pair of brackets, and moves, indents, comments and deletes whole lines; undo takes back a step at a time. A line is one text node with colors in it (`Tree.set_inks`), and only the lines in view have nodes, so a file of 20,000 lines draws as fast as one of 50. `on_key` answers with a `KeyReply`, as `text_input` does; after Escape the next Tab leaves the editor.

### Diff

[`src/content/diff.blood`](../src/content/diff.blood)

What changed between two texts, in one column or side by side. Of two lines that are alike the words that differ stand out, and lines far from any change are folded into a row that opens. Alt+Down and Alt+Up go from change to change; lines can be selected and copied.

### Code text

[`src/content/code.blood`](../src/content/code.blood)

What both stand on: a text with its lines, selection and history, and the colors for strings, comments, numbers and words of Blood, Rust, Python, SQL, Lua, shell and the languages that look like C. After an edit only the lines whose colors can change are read again.

### Looking at pictures

[`src/content/viewer.blood`](../src/content/viewer.blood)

`image_viewer` shows one picture large over the dimmed page, with a count, a caption and the others in a strip. Add it after the page, give it the nodes of the page that show the pictures with `set_homes`, and call `open(mut t, mut st, i)`: the picture grows out of its node, and when it closes it goes back into the node of the picture that shows by then. One whose node cannot be seen fades. When it was opened from one of those nodes, the focus goes to the node of the last picture too, and else back to where it was. The wheel, a double click, and plus, minus and 0 zoom; the wheel and the double click keep the point under the pointer in place. A near picture is dragged within its bounds, a whole one is swiped to the next. The arrows turn, or move a near picture, Page Up and Page Down always turn, and Escape closes. While it is open, send it all keys and clicks, and send Tab to `on_tab`, so that the focus stays in it. When `on_press` is true, give `stage` the pointer with `capture(v.stage, ovel.input.DRAG_START)`. The strip has nodes only for the thumbnails that can be seen, so a thousand pictures cost no more than twenty. A `Photo` may come before its pixels: its size is enough until `set_image`. Give large pictures a small `thumb` too, as the strip does not make one.

`crop_tool` lays a frame over a picture, for the part to keep. It has eight handles and moves as a whole, shows lines of thirds while it is held, keeps 1:1, 4:5 or 16:9 if asked, and turns the picture a quarter at a time. The arrows move the frame or the handle with the focus, with Shift ten times as far. `rect()` is the part in the picture's own pixels, as it was before any turn, with the number of turns to the right; `cut_pixels` takes that and returns the pixels of the part, turned as they were shown, ready for `images.add` or a file. The tool changes no image itself.

`video_controls` are the controls of a video and not a player. **Ovel has no video decoder and plays no sound.** The app decodes, puts each frame into an image and gives it with `set_frame`, and tells the controls the time, what is loaded and whether it plays. They tell the app what the user asked for: take it with `next_ask()` after each event until it is empty.

```blood
while video.next_ask() is .Some(ask) {
    match ask {
        .Play(on) => decoder.play(on)
        .Seek(second) => decoder.seek(second)
        .FullScreen(on) => full = on
        .Volume(_) | .Mute(_) | .Speed(_) | .Subtitles(_) => sound.take(ask)
    }
}
```

Full screen is asked for too: the app makes the window so and gives the controls their new rect with `set_rect`. The words of the subtitles are the app's to draw; the button only says whether they are wanted. Chapters are cuts in the time line, and a bubble over it names the time and the chapter under the pointer. While the video plays, the bar hides after 2.6 seconds without movement and comes back with the pointer or a key; `is_awake` says so, for an app that hides the pointer with it. A hidden bar is not written to, and a shown one only when its line moves by a pixel. Space plays, Left and Right go five seconds, Up and Down change the volume, Page Up and Page Down go by chapters, and M, C and F are for the sound, the subtitles and the full screen. The controls need 200 x 60 units, and about 130 in height for the list of speeds to stay over the video.

### QR codes

[`src/content/qr.blood`](../src/content/qr.blood)

`qr` draws the code of a text or of bytes on a plate `side` units wide: dark on light in every look, with the quiet zone that a camera needs, and squares of whole pixels. `show` changes the text and returns false when it is too long for any code. A code is two nodes whatever its size: the plate, and the squares as marks.

With an icon as `mark` the code is made at level `High` and its middle is left free for it. The hole is only as large as leaves half of what the code can mend for dirt and glare.

`encode` makes the squares alone, for a printer or a file, and `encode_from` one of at least a given version, so that codes beside each other are of one size. It takes digits, capitals or bytes, whichever is the shortest for the whole text, versions 1 to 40 and the four levels, and the mask with the least penalty. Too long a text gives `.None`.

### Bento grid

[`src/content/bento.blood`](../src/content/bento.blood)

`ovel.bento.bento` lays cards of unlike sizes on a grid. `add` puts a card, with a title, a line and the columns and rows it takes, in the first free place, and gives a stage: a node and a rect where the app draws a small picture of its own, before it adds the next card. A card for which there is no room has no node.

The cards come in one after another. A card under the pointer or the keys rises, casts a deeper shadow and shows a mark that it opens; in a dark look it also grows a little lighter. The arrows go to the card that stands that way, Home and End to the first and last, and a press, Enter or Space opens one: `take_opened` says which, and what opening means is the app's.

Draw a card's picture in the stage's `layer`: each card is a layer that only slides, so its texts are not laid out again while it moves. `tick` returns false once all rest. `finish` puts every card in at once, for when motion is off, and `set_shown(false)` asks for no frames.

### Terminal

[`src/content/terminal.blood`](../src/content/terminal.blood)

`ovel.terminal.terminal` is a window of commands and what they printed. It runs nothing. `command` types a command out, `print` adds output of a kind (plain, muted, fine, a warning or an error) line by line, `set_work` shows a spinner with a few words until it is given `""`, and all of these come out in the order they were given.

With `set_accepts` a line can also be typed by hand. Enter hands it to the app through `take_entered`; the arrows bring earlier lines back; Ctrl+C clears the line, or, while something is at work, sets `take_interrupt`. The copy button and Ctrl+Shift+C put the whole text in `take_copy`, long lines whole.

It keeps the last 500 lines and has nodes only for those that are seen. The wheel and Page Up scroll back; lines that come meanwhile are counted on a button that leads to the newest. A frame of the spinner writes one node. `set_still` makes everything come at once, and a window that is hidden asks for no frames.

### Plots

[`src/content/plots.blood`](../src/content/plots.blood)

Three charts that answer the pointer and the keys. Each is made once, writes only what moves and asks for frames only while something does; `finish` puts one at rest at once, for an app that turns motion off. Give the pointer to `on_move` and clicks to `on_click`, and call `tick` while it returns true.

`radar_chart` draws up to eight series over 3 to 12 axes as filled shapes that grow from the middle. The pointer near an axis shows its values in a panel; over a name of the legend, or a corner, one series stands out and its values appear under the axis names, and a press on the name keeps it. Left and Right go round the axes, Up and Down through the series, Escape lets go. `set_values` glides to new ones.

`funnel_chart` shows stages from left to right with smooth sides, each with its count, and between two of them the share that goes on. The column under the pointer, or chosen with Left and Right, shows its count, its share of the first stage and how many stopped there. At most ten stages.

`treemap` shows items as rectangles whose areas are their shares, as near to square as they can be (`squarify` does that part alone). Items are in groups of one color each, paler the smaller. A press on a group goes into it and "All" goes back, the tiles gliding; the arrows go from tile to tile, Enter goes in, Escape or Backspace out. A name shows only where it fits. At most 96 items and 12 groups.

## Effects

### Moving backgrounds

[`src/effects/backdrop.blood`](../src/effects/backdrop.blood)

`backdrop` puts one of twelve behind anything: `SATIN`, `BOREALIS`, `BLOOM`, `POND`, `SKYLIGHT`, `DRIFT`, `MERCURY`, `TERRAIN`, `STRINGS`, `DUNE`, `LAGOON` or `MOSAIC`. A `Look` holds its colors, scale, strength, speed and detail, and nine of them answer to the pointer. Each is worked out on the CPU, eight points at a time, into a picture that one image node shows; the soft ones at few points and stretched. `tick` makes a new picture at most `fps` times a second (30), and none out of view.

### Letters and effects

`Tree.add_letter`, [`src/effects/effects.blood`](../src/effects/effects.blood)

A `KIND_LETTER` node is one letter of any size, drawn from a mask in the atlas that the shader scales, so a letter that grows or moves writes one instance and rasterizes nothing. `letters` lays out a title of them, `lens_text` lets those near the pointer grow, and `reveal_text` lets them come in one after another. A mask is at most 255 pixels a side.

### Living text

[`src/effects/living.blood`](../src/effects/living.blood)

`shimmer` runs a light over any text node while something goes on, and `stream_text` lets the words of an answer come in softly; both only change the colors of one text node (`Tree.set_inks`), so they cost the same however long the text is. `decode_text` runs letters through others until each is right, and `morph_text` turns a line into another: the letters that both have glide to their new places.

### Cards

[`src/effects/cards.blood`](../src/effects/cards.blood)

`tilt_card`, which leans to the pointer and catches the light, `flip_card` with two sides, and `cards` in a row (`FLOW`), on a ring (`RING`) or in a pile (`PILE`), turned by a drag, a press or the arrow keys.

### Things that grow

[`src/effects/launch.blood`](../src/effects/launch.blood)

Things that grow under the hand. `launch_bar` is a row of icons that swell near the pointer, with the name of the one under it; `island` a pill that opens at a press to show more; `opening_card` a card that grows into a page from where it stands. While they move only poses change, so no icon and no text is drawn again.

### Work that takes a while

[`src/effects/work.blood`](../src/effects/work.blood)

How something goes that takes a while. `work_button` closes to a circle with a turning arc and opens again with a check mark or a cross; `hold_button` has to be held, or pressed twice with the keyboard, for what cannot be taken back; `busy_card` has a light that runs round its edge.

### Things that go by

[`src/effects/reel.blood`](../src/effects/reel.blood)

Things that go by. `wheel_picker` is a drum with options that a drag, a throw, the wheel or the keys turn; `endless_row` items that go past without an end and stand under the pointer; `before_after` two pictures with a line between them (`cover` lays it over them once they are there); `confetti` falls over a page and lets clicks through. Everything in these three files says in `tick` whether it still moves, and most have `finish` for a user who wants less motion.

### A key and a blind

[`src/effects/raised.blood`](../src/effects/raised.blood) · [`src/effects/loading.blood`](../src/effects/loading.blood)

`raised_button` stands out of the page, goes down on the side that is pressed and springs back. `loading_screen` covers what is not ready with a wave of tiles and a bar, and opens like a blind when its share reaches 1.

### Around the pointer

[`src/effects/pointer.blood`](../src/effects/pointer.blood)

`trail`, `ring`, which goes round the button, tab or field the pointer is on, and `sparks` for a click. They are paint: `Tree.set_paint_only` lets the pointer through to what is below.

### A tour of an app

[`src/effects/tour.blood`](../src/effects/tour.blood)

`tour` takes someone new from place to place. All of the app dims but for one node, and a card beside it has a title, a text, the count as dots (figures from nine on), Back, Next and Skip. At the next stop the light glides there and takes the size of the new place. The card goes below, to the right, to the left or above, where there is room; over a place that fills the app it stands at the foot.

A `Stop` is a node, a title and a text. `NO_NODE` puts the card in the middle, as for a greeting. The light follows a node that moves or scrolls, and shows as much of it as can be seen. When it is hidden or gone the light closes and the card waits in the middle; it opens again when the node is back.

While `on` is true the tour takes every key and click. Arrows go on and back, Home and End to the first and last stop, Enter presses, Tab goes round the buttons, Escape ends it. The focus stays in the card and then returns to where it was. `take_stop` says once which stop it came to, for an app that has to open a page first; `take_end` says once that it is over, and whether all was seen.

    let walk = ovel.tour.tour(mut t, ovel.core.NO_NODE, 0u16, theme, stops, ovel.tour.words(), 0.0, 0.0, w, h)
    walk.start(mut t, mut st)

Make it last, so that it lies over the rest, and call `tick` at every frame while it is on, not only while it returns true: that is how it sees that a place moved. Nothing is written when nothing did.

### Around a sound

[`src/effects/player.blood`](../src/effects/player.blood)

`waveform` shows and seeks the place in a sound, and while it plays writes only the bars at that place; `play_button` turns its triangle into two bars; `round_toggle` stays pressed; `pulse_line` is written on all the time, and fades before its head.

### On the way

[`src/effects/route.blood`](../src/effects/route.blood)

`journey` is a bow with a mark that leans as it goes; `route_map` follows a route over parks, houses, water and streets. The route bends at its corners, and the arrow turns with it, evenly at any speed. Its streets are a scroll layer, so on the way one offset changes and the route's own line is written, however large the map is.

### Small things of a day

[`src/effects/glance.blood`](../src/effects/glance.blood)

`countdown` rolls only the digits that change, writes nothing between two seconds and says once that it ended; `day_strip` slides a pill along days of a real calendar; `pick_bars` has bars with names of which one is picked; `dot_columns` shows weeks as columns of dots, which are drawn once and only covered; `avatar_group` lays round faces over each other and counts the rest; `eyes` look at the pointer and blink.

### Light with a place: beam, spotlight and magnetic button

`ovel.shine` has three parts for the one place on a page that should be seen first. Their light comes
from the theme: the accent where it shows, and on a white ground with a near-black accent the second
color. A part at rest writes nothing and its `tick` returns false.

`beam_card` is a card with a light that runs round its rounded edge; put what it holds under `node`.
`beam` is the light alone, round a box that is there already, with its corners and what it is filled
with. Both need the renderer's images for the soft light around the front. `set(false)` puts it out
softly. `tick` asks for no frame while the part is hidden or scrolled away. For a user who wants no
motion, `finish` leaves a still light on the top edge.

```
let card = ovel.shine.beam_card(mut t, mut images, page, 0u16, theme, 14.0, 14.0, 174.0, 152.0)
// each frame
let moving = card.tick(mut t, dt_s)
```

`spotlight` lays cards out in rows. One soft light follows the pointer over them, over the gaps too,
and their edges catch it. Put what a card holds under `card(i)`, at `rect(i)`. Pass `on_move`,
`on_leave`, `on_click`, `on_key` and `on_focus` through. With the keys the light goes to the card
with the focus: Tab stops at one card, the arrows, Home and End go to another, Enter and Space pick
it, and `take_pick` says which.

```
let cards = ovel.shine.spotlight(mut t, page, 0u16, theme, 3u64, 6u64, 12.0, 12.0, 296.0, 142.0, 8.0)
cards.on_move(t, x, y)
let moving = cards.tick(mut t, mut images, dt_s)
```

`magnetic_button` leans to a pointer that comes near, on a spring, its words a little further than its
body, and springs back. It is pressed and takes Enter and Space like any button. Pass `on_move`,
`on_leave`, `on_press`, `on_release` and `cancel` for the pointer, `on_key` for the keys, and read
`take_press`. What can be pressed and focused stays where the button rests. `finish` stops the leaning.

### Tiles and the light between them

[`src/effects/beam.blood`](../src/effects/beam.blood)

`beam` joins round tiles with curved hairlines, and light travels along each from the one that gives to the one that takes: `Wire.flow` says which way, both ways or not at all, and `set_flow` changes it. A tile lights its own lines under the pointer or the focus and dims the others; the rim of the taker flashes as a light comes in. The hairlines are one node of marks and the light is another, so a frame writes the light and hardly anything else. `tick` is false while the part is not shown, and `finish` leaves the light standing where it still shows its way.

### A globe

[`src/effects/globe.blood`](../src/effects/globe.blood)

`globe` is a globe of dots that turns slowly, with rough land of its own, places named on it and arcs of light that rise between them. A drag spins it and a throw keeps its speed for a while; the arrows turn it, Home brings it back, and Enter goes from place to place, as does a press on a name. What is behind is hidden. The dots are one node of marks, made once, so a turn moves marks and builds nothing. `finish` stops the turn and draws the arcs whole.

## Windows

### On any system

[`window/`](../window/)

`WindowHost` puts a `HeadlessHost` in a system window: `open`, `poll(wait)` for the events since the last call, `frame` to step and copy only the damaged rects to the window, and `close`; also `set_title`, `set_theme` for the title bar, `set_cursor`, `set_min_size`, `clipboard`, `set_clipboard`, and `wake` for another thread, for which a program provides `Waker` beside `Native`.

`open_frameless` opens it on Windows without the system's title bar, for an app that draws a bar of its own: `set_frame_areas` says which rects drag the window and which are its minimize, maximize and close buttons, and Windows still resizes it from its edges, snaps it, offers the places to snap to over the maximize button, maximizes it on a double click of the bar, keeps a maximized one on the screen and gives it its shadow. `minimize`, `toggle_maximize`, `restore` and the `Maximized` event go with it. On Linux and macOS the window opens with the system's bar, `is_frameless` is false and these commands and that event do not work yet.

`ask_file` shows the system's own dialog and returns at once, so the window goes on drawing; the path comes as a `File` event, the same one a file dropped on the window brings (on Linux only the dialog, from `zenity` or `kdialog`). `ask_save` shows the save dialog with a title, a suggested name and the endings to save as; it asks before an existing file, and the path comes as a `SavePath` event. `open_url` opens an `http`, `https` or `mailto` address with the system's program for it, and `open_folder` shows a folder in the file manager. `open_file` opens a document or a picture that is there (PDF, plain and rich text, DOCX, PPTX, XLSX, CSV, PNG, JPEG, HTML) with the system's program for it and refuses every other name. None of the three ever starts a program.

A resize or a new screen scale has reached the frame buffer before its event comes. An input method's unfinished text comes as `ImeMarked`, for `TextInput.set_marked`, and the finished one as `ImeCommit`; a press or a lost focus ends the unfinished text before the app hears of it. `set_text_caret` takes `TextInput.caret_at`: the input method opens its list of words there, and while no text field has the focus it leaves the keys alone; when the app moves the focus itself, what was unfinished in the old field is dropped.

`poll` sleeps while nothing changes and comes back at the next display tick while something does, so an idle window costs no CPU.

The C side is one file per system, behind the same functions: `win32.c`, with the window on a thread of its own, so it keeps drawing while the user drags an edge, and `x11.c` for Linux, on Xlib alone, which a Wayland desktop runs through XWayland and which takes the scale and the theme from the desktop's settings, and `cocoa.m` for macOS, on AppKit, which opens windows on the main thread only. Its test runs a real window that stays off the screen, sends it the system's own messages, and compares the window's pixels with the frame buffer.

### With Direct3D 11

[`win/`](../win/)

`WinHost` puts a tree in a window and draws it with Direct3D 11. The C side, `ovel_win.c`, holds the window, the device, a flip-model swap chain and the GPU buffers, and turns window messages into a queue of five-int events; the Blood side, `host.blood`, decides what to send. A frame copies to the GPU only the instance spans `DrawList.sync` wrote (`DrawList.uploads`, up to 8 spans, nearest ones merged), new images, the atlas's dirty rect and the layer views, then draws once per damage rect, scissored, and presents those rects only.

Instances keep their 32 bytes on the GPU: one vertex buffer, one draw of 4 vertices per instance, and one shader (`quad.hlsl`) that picks rect, gradient, bitmap glyph or atlas glyph by kind and clips by the layer's view. A group draws into its own layer and composites with its alpha.

With nothing changed a frame draws nothing, and `wait(WAIT_EVENT)` sleeps in the message wait; `WAIT_TICK` wakes at the next vertical blank, or twice a second while the window is hidden (minimized, or on a locked screen), and then nothing is drawn until it shows again. Layer views go to the GPU in whole pixels, cut as the CPU cuts them, in a buffer that grows with the tree's layers. Messages are pumped on a fiber of their own, so frames go on while the window is dragged or sized.

A lost device (a driver update, a reset) is made again and the frame drawn whole. A process has one host. Off Windows, `stub.c` answers every call, `WinHost.open` gives `.None`, and the rest of the workspace builds and runs as before.

Its tests draw scenes on Windows' software rasterizer (WARP) and compare every pixel with the CPU rasterizer: fills, blends, glass, images, bitmap and TrueType text, a faded group, a scrolled layer, a second frame drawn from its damage rects, twenty groups open at once, a scroll by a fraction of a pixel, and a layer numbered past 300. `shaders.sh` compiles the shader into `shaders.h`, which is committed, so a build needs only clang and the Windows SDK.

### In a web page

[`web/`](../web/)

`WebHost` puts a `HeadlessHost` in a canvas of a page. The app is a WebAssembly module with two exports, `ovel_web_start` and `ovel_web_turn`, and `page.js` is the page's side of it: it loads the module and the fonts, queues what the page hears, and copies to the canvas only the rects a frame repainted. The CPU rasterizer draws, so a page looks like a window to the pixel. With nothing to do there are no turns; `wake_in` asks for one later.

Typing goes through a field of the page's own that lies under the caret (`set_text_caret`), so input methods, the keyboard of a phone and the clipboard work. A copy and a paste are answered inside the browser's own events, the only time it gives the clipboard. A finger that moves scrolls, and one that stays presses.

`ask` sends a request and its answer comes as a `Reply` event, `listen` opens a stream of events, `go` and `path` are the address and its history, `save` gives a file of the site to the browser's downloads, and `keep` and `kept` are a small store. An address has to be on the page's own site, and text of the app is never read as HTML. The page needs only `script-src 'self' 'wasm-unsafe-eval'` and `connect-src 'self'` of its Content-Security-Policy. A module that stops shows a message and a button that loads the page again.

`gentle` is true while the system asks for less motion, and follows it, and `elapsed` is the time since the last turn. `page.js` belongs to the host it came with: take both from one version of Ovel.

`web/demo/` is a log of 100,000 lines in a page; `web/demo/build.sh` builds it. `web/calm/` has every component of [the calm look](#the-calm-look) with good data and with the worst; `web/calm/build.sh` builds that one.

## A whole app

### A pen

[`src/pen/pen.blood`](../src/pen/pen.blood), [`src/pen/field.blood`](../src/pen/field.blood)

For an app whose screens follow from its state. `Pen.begin`, then draw the whole screen with `fill`, `text`, `lines`, `icon`, `picture`, `clip_to` and the rest, then `Pen.end`. The pen gives each call the node that the same call had in the last frame and writes only what differs, so the frame after a change repaints what changed, as with a tree that is kept by hand.

`spot` says that a rect does something: what it does is a value of the app's own type, with a name. The pen answers which spot is under the pointer, held, or has the focus, and `tab` goes through them in the order they were drawn, also those that are scrolled out of sight. Two spots with the same act are two stops for Tab. `hold` keeps a rect to itself and does nothing, as a button that is off does, so that no press falls through to what lies below. What is drawn after `over` is a layer of its own, such as a menu: Tab stays in it. The pointer still reaches what lies below, so draw a spot first that covers the page and closes the layer.

Motion needs no objects of its own. `ease(act, way, to, secs)` gives the value between where it was and `to`, `slide` the same for a place, and `turn` the angle of something that goes round. Call `step` with the seconds since the last frame before `begin`, and draw again while `moves` is true. A change in the middle goes on from where it is, and after a press of a key it is there at once. With `gentle` set, nothing slides or turns; colors still fade. A window does not know yet whether the system asks for that, so an app sets it itself; a web page has it from `WebHost.gentle`.

`about` gives what the pointer or the keyboard is at once all is drawn, for a word about it, and `tell` where that is and how much of it is seen: nothing during the first short rest, and all of it at once for the next thing.

Text is shown as text: characters that are not seen but change what is, such as those that turn the direction around, join letters or are icons of Ovel's own, are left out, and a text is read only as far as it can be seen, so 10 MB in one line cost no more than a line. `seen` gives what is shown. `near` says which of many rows are in sight, so a list of thousands draws as much as a window holds.

`Field` is a text field for it, on one line or on many, with the keys, the undo and the selection of `TextInput`. A `hidden` one shows dots and gives nothing to copy, and its words are not told by the word keys either. It takes as much as it has room for, and shows its beginning while it has no focus.

### The calm look

[`src/pen/calm.blood`](../src/pen/calm.blood) and the files beside it

Parts for a pen in one look, light and dark: white cards on a quiet ground, one large phrase, and a light from above in the color of the state. `Look.light()` and `Look.night()` have the colors. Every part is a function that draws into a rect or at a place, and those whose height depends on the data give back where they end.

| File | Parts |
| --- | --- |
| [`calm`](../src/pen/calm.blood) | `card`, `button`, `action`, `round`, `segments`, `entry`, `tile`, `ring`, `badge` |
| [`page`](../src/pen/page.blood) | `column`, `page_light`, `header`, `header_with`, the same with a search; `hero`, `heading`, `page_bar` |
| [`cards`](../src/pen/cards.blood) | `titled`, a card with a title and a link; `notice`, what needs someone, with one or two buttons; `empty` and `nothing`; `quote`, lines of a log; `rule` |
| [`rows`](../src/pen/rows.blood) | `row`, with a tile, a sign or letters, a value, a state, a ring and a button; `row_with`, the same with a `trail`; `avatar`; `fact`, a label with its value and a link |
| [`time`](../src/pen/time.blood) | `day`, what ran when as bars; `trail`, the last results of one thing as small bars; `lanes`, the same for several with an axis, whose names can be pressed; `legs`, the steps of one thing with the time they took; `dials`, rings of what runs |
| [`trend`](../src/pen/trend.blood) | `trend`, one value over time as a line, with the last one and the usual one |
| [`results`](../src/pen/results.blood) | `results`, how many checks passed, failed and were left out, as one bar; `checks`, each of them, the failed ones first, which opens to what it said |
| [`files`](../src/pen/files.blood) | `files`, files in folders that open, with their sizes and a button that fetches each; `size_text` |
| [`forms`](../src/pen/forms.blood) | `labelled`, a field with its name and what is wrong; `icon_picker`, `color_picker`; `part_card`, one step of several that can be edited; `form_end`, the button and what the save said |
| [`pick`](../src/pen/pick.blood) | `choice`, a button that opens a list of names, `choice_list`, the list, and `Choices`, what it keeps; `labelled_choice`, the same with its name; `switch`, something that is on or off, as a row |
| [`times`](../src/pen/times.blood) | `times`, when something happens by itself; `Plan`, what was set, in words and with the next times; `Times.never` and `never_said` are the app's own words for when it is not by itself |
| [`pairs`](../src/pen/pairs.blood) | `pairs`, names with their values that are edited, added and taken away; `Pair`, one of them, whose value can be a secret |
| [`find`](../src/pen/find.blood) | `finder`, a search over everything, with what was found in groups; `Finder`, what it keeps |
| [`over`](../src/pen/over.blood) | `menu`, of an account, with pages that are reached from it; `ask`, a question about what cannot be undone; `toast`, what was done, with a way back; `pill`, a note above the page; `tip`, a word about what is under the pointer; `refusal`, why something did not work |
| [`art`](../src/pen/art.blood) | `Art`, the pictures of the lights and the tiles, made once; `TILE_ICONS`, `TILE_HUES` |

```blood
fn draw(mut h: ovel.host.HeadlessHost, mut p: ovel.pen.Pen<Act>, k: ovel.calm.Look, art: ovel.calm.Art, dt: f32) {
    let (w, tall) = h.size()
    p.step(dt)
    p.tall = tall
    p.begin()
    ovel.calm.page_light(mut p, mut h.tree, art, .Good, 0.0, w)
    let (x, wide) = ovel.calm.column(w)
    let y = ovel.calm.hero(mut p, mut h.tree, k, x, 24.0, wide, .{ big: "All in order", rest: "3 baking" }) + 24.0
    let card = ovel.pen.rect(x, y, wide, ovel.calm.card_height(1u64))
    let top = ovel.calm.titled(mut p, mut h.tree, k, card, "Last batches", .Some(("See all", Act.All)))
    ovel.calm.row(mut p, mut h.tree, k, ovel.pen.rect(x, top, wide, ovel.calm.ROW_H), .{ title: "Rye loaf", note: "4 steps", value: "Came out well", when: "08:10", state: .Some(.Good) }, .Some(Act.Open(0)), .Some(.{ label: "Bake", act: Act.Bake(0) }))
    let _ = p.end(mut h.tree)
}
```

A `choice` needs a little more of the app, since its list lies over the page and takes the keys. Keep a `Choices` for each, open it with `show` when its button is pressed, and draw `choice_list` after the page, also while it is closed. While it is `open` send it the keys, the text and the wheel first:

```blood
match c.on_key(h.tree, key, mods) {
    .Take(i) => { chosen = .Some(i), c.hide() }
    .Close => c.hide()
    .Copy(s) => return .Copy(s)
    .Paste => return .Paste
    .Nothing => {}
}
```

A list of more than eight names has a field that finds the ones with what is typed; in a shorter one a letter goes to the next name that begins with it.

A `finder` works the same way: keep a `Finder`, draw it after the page, and while it is `open` send it the keys, the text and the wheel first. Search for `Finder.typed` when it changes, and say `busy` until the answer is there. What was found before may stay meanwhile, and Enter takes nothing of it. An answer that comes when something else is typed already is not for it, so leave it out. `hit_at` says what the row means that `.Take` names.

A value that is saved as a secret never comes back to the page. Send its name alone and make it with `Pair.sealed(name)`: it shows ten dots whatever its length, has nothing to copy, and can only be replaced. `Pair.wanted` says what to save, which is `.Kept` for a secret that stays, and after a save `Pair.saved` forgets what was typed.

An `ask` comes before what cannot be undone. Keep the `Ask` as it was when it was asked, together with what it is about, and act on that at the answer, since the page may show something else by then. The focus starts on the safe answer and Tab stays inside. The app takes Escape as the safe answer, and gives the focus back to the button that asked. With a `name` it has to be written first: check `Ask.is_sure` again when the answer comes. For what can be undone do it at once and say so with a `Toasts`:

```blood
toasts.offer("Oven 2 was taken away", "Undo")
// In each frame. True once it can no longer be taken back.
if toasts.step(dt) { gone = .None }
ovel.calm.toast(mut p, mut h.tree, k, w, tall, mut toasts, Act.Undo)
```

`files` and `checks` show a name as it came, without what hides in it, and never use it as a path. What is fetched is known by its act, so look up where it lies by that, and not by the name.

What a press means comes back from `Pen.release` and `Pen.on_key` as the app's own value, here an `Act`.

- A state is never told by its color alone: a sign or a word goes with it. Every text has a contrast of 4.5 to 1, by day and at night.
- Buttons, rows, tiles and links take a press on at least 44 by 44. The steps, bars and lines of a log are smaller, so give the same way by a button or a link too.
- A time that goes on every second, such as "2:41 left", does not shake what stands after it: say `counts` in the `Hero`, `Dial`, `Row`, `Leg` or `Lane` that has it. Leave it out for one that changes once a minute.
- `action` is a button that works: while it does, it keeps the width it has and takes no second press.
- Words that come from someone, such as a name, cannot put a sign of Ovel's own, a second line or another direction into the page. What is too long ends in `…`, and a part never draws out of its rect.
- On a window less than 720 wide the header goes over two lines; the parts need no less than 320.

To see all of them: `blood run ovel_gallery.main --release -- --calm-window` opens the pages in a window, `-- --calm DIR` writes them as pictures, and `web/calm/` has them for a browser. Its address says what to show, such as `?page=recipes&data=worst&theme=night`. The pages themselves are [`src/demo/calm.blood`](../src/demo/calm.blood).

### A log

[`src/pen/log.blood`](../src/pen/log.blood)

`Log` holds the lines of a program in parts that fold, and `LogView` is where one looks: it follows the end, searches, goes to the next error, and selects and copies over many lines. Only the lines in sight are drawn. The scroll bar has a mark for each error.

### The showcase

[`src/demo/showcase.blood`](../src/demo/showcase.blood)

`run_settings` builds a 240×160 settings panel from every control and drives it with pointer and key input through `HeadlessHost`: a checkbox click writes 4 instances (the box, the mark and the focus ring) and repaints a 16×16 box, and a list scroll writes none.

`run_workspace` is an end-to-end AI glass workspace driven through `HeadlessHost`: streamed Markdown blocks become feed rows that show their text (markers stripped), sized to their wrapped lines and stacked by the flex solver, scrolling the feed moves pixels with 0 dirty nodes and 0 re-encoded instances and repaints only the feed viewport, the header fade repaints only the header, and the final frame equals a full redraw.

## Working on Ovel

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

To see the kit as images, `gallery/` draws fourteen pages of its components, each in the bitmap font and in Inter at zoom 2, and writes them as PPM images to the folder you name:

```powershell
blood run ovel_gallery.main --release -- C:\path\to\folder
```

Or open them in a window, where the controls work:

```powershell
blood run ovel_gallery.main --release -- --window
```

`--theme NAME` in front of either shows all pages in one of the looks, such as `meadow` or `heather-dark`:

```powershell
blood run ovel_gallery.main --release -- --theme heather-dark --window
```

Inter has no Chinese, Japanese or Korean characters. Name font files after `--window` and the gallery takes what it lacks from them:

```powershell
blood run ovel_gallery.main --release -- --window C:\Windows\Fonts\YuGothM.ttc C:\Windows\Fonts\malgun.ttf
```

On Linux, building it needs the X11 headers (`libx11-dev` on Debian and Ubuntu), and the window's test needs a display: `xvfb-run -s "-screen 0 1280x1024x24 -noreset" blood test -k window:` gives it one. Without `-noreset` that server starts over when the test closes its first window, and may refuse the second.

Every pull request is checked and tested on Linux, macOS and Windows (`.github/workflows/ci.yml`), and each system opens the gallery in a window; its pictures are in the run's artifacts. The runners have no video card, so Direct3D 11 runs on WARP there, and a fault of one maker's driver does not show. On a PC with a card, `OVEL_TEST_GPU=1 blood test -k win:` runs the same tests on it, and fails if Windows offers only its software rasterizer. `OVEL_TEST_DIALOG=1 blood test -k dialog` closes windows while the system's file dialog is open; the dialogs flash on the screen. `OVEL_TEST_DIALOG=1 blood test -k maximizes` puts a frameless window on the screen, maximizes and minimizes it.

`fonts/` holds Inter, its semibold cut to Latin, Greek and Cyrillic (64 KB), and JetBrains Mono, each under the SIL Open Font License (its text is next to the font). The tests and the gallery read them; the library does not.

The library is in `src/`, its tests in `tests/`, one file for each part. A file's place does not change its name for others: `src/content/chat.blood` is `ovel.chat`. The pictures of the README are drawn by the gallery too: `sh gallery/readme.sh` reads the numbers from the tables of [benchmarks](benchmarks.md), and needs ffmpeg.

The workspace also holds `win/`, the Windows host, `window/`, the window for any system, `web/`, the page, `benchmark/`, the program above, `compare/`, which depends on Blood's `pkg/ui` (pinned in `package.lock`), `compare-organza/`, which depends on Ovel and the Windows host, and `gallery/`, which depends on Ovel and `window/`, so `blood check` checks them all. The library itself has no program, so another workspace can take it as a git dependency without granting it any access.

## Known limits

- In a web page there is no accessibility tree yet: a screen reader finds a canvas and its label, not what is drawn on it.
- The GPU host runs on Windows only, one per process. Elsewhere Ovel has its CPU rasterizer and the headless host.
- Glass in a group or a posed card shows its tint without a blur.
- The GPU keeps up to 16 group layers open at once, each the size of the frame. A group past them draws child by child at its alpha, so its overlapping children show through each other, and it draws where its children are in the buffer, not where it ends: if it overlaps an earlier group that is still open, it shows under that group, where the CPU puts it above.
- A window covered by other windows keeps drawing; only a minimized window or a locked screen stops it.
- The bitmap font covers ASCII, Cyrillic and a few symbols; other scripts (CJK, Arabic, emoji) draw as a box per character, though editing and wrapping handle them. It takes no fallbacks.
- A path node draws in one color, the node's text color; a picture in several colors is several path nodes. A node wider or taller than 2047 px draws no path: its mask would not fit the atlas. A path's corners lie within 1023 units of its node's corner, so `Path.svg` fits a shape to a larger box within its first 1023 units each way. A fill and its stroke in one path add up, except where the fill's own contours turn against each other, as two that cut each other out do: there the stroke cuts into the fill, so draw such a fill and its stroke as two path nodes.
- TrueType: `glyf` outlines only (no CFF), kerning from `GPOS` pairs only, and no shaping: no ligatures, no bidi, no marks placed by `GPOS`. A character that neither the font nor its fallbacks have draws the font's missing glyph. A font of color emoji keeps them as pictures, which Ovel does not draw: they come from the next fallback, or as the box. Ovel does not look for the system's fonts: the app picks the fallback files, and a `.ttc` collection's first font or one by number (`Face.parse_nth`). Lines wrap at spaces, so a run of Chinese or Japanese is cut where the line is full. Whole font files stay in memory, one copy for each font that has them. A broken font file gives no font or wrong glyphs, never a read past its end.
- PNG: no interlaced pictures, gamma and color profiles are ignored, a 16-bit sample keeps its high byte, and the chunks' checksums are not checked.
