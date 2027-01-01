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

Nodes are painted in the order they were added, and `paint_after` puts those that a view adds later under what already lies over it, such as a menu; dirty-only patch queue, no-op write elision, and O(1) layer-cached scrolling (0 child nodes re-encoded).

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

## Content

### Charts

[`src/content/charts.blood`](../src/content/charts.blood)

`chart` draws series of bars, lines and areas over one axis that ends at round numbers, with a legend, and shows the values of a place under the pointer or by the arrow keys; `ring_chart` cuts a ring into shares with a list beside it. New values write only what looks different and allocate nothing.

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

### Code editor

[`src/content/editor.blood`](../src/content/editor.blood)

Colored code with line numbers. It indents a new line, closes brackets and quotes, marks a pair of brackets, and moves, indents, comments and deletes whole lines; undo takes back a step at a time. A line is one text node with colors in it (`Tree.set_inks`), and only the lines in view have nodes, so a file of 20,000 lines draws as fast as one of 50. `on_key` answers with a `KeyReply`, as `text_input` does; after Escape the next Tab leaves the editor.

### Diff

[`src/content/diff.blood`](../src/content/diff.blood)

What changed between two texts, in one column or side by side. Of two lines that are alike the words that differ stand out, and lines far from any change are folded into a row that opens. Alt+Down and Alt+Up go from change to change; lines can be selected and copied.

### Code text

[`src/content/code.blood`](../src/content/code.blood)

What both stand on: a text with its lines, selection and history, and the colors for strings, comments, numbers and words of Blood, Rust, Python, SQL, Lua, shell and the languages that look like C. After an edit only the lines whose colors can change are read again.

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

### Around a sound

[`src/effects/player.blood`](../src/effects/player.blood)

`waveform` shows and seeks the place in a sound, and while it plays writes only the bars at that place; `play_button` turns its triangle into two bars; `round_toggle` stays pressed; `pulse_line` is written on all the time, and fades before its head.

### On the way

[`src/effects/route.blood`](../src/effects/route.blood)

`journey` is a bow with a mark that leans as it goes; `route_map` follows a route over parks, houses, water and streets. The route bends at its corners, and the arrow turns with it, evenly at any speed. Its streets are a scroll layer, so on the way one offset changes and the route's own line is written, however large the map is.

### Small things of a day

[`src/effects/glance.blood`](../src/effects/glance.blood)

`countdown` rolls only the digits that change, writes nothing between two seconds and says once that it ended; `day_strip` slides a pill along days of a real calendar; `pick_bars` has bars with names of which one is picked; `dot_columns` shows weeks as columns of dots, which are drawn once and only covered; `avatar_group` lays round faces over each other and counts the rest; `eyes` look at the pointer and blink.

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
