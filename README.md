<p align="center">
  <a href="https://og-response.github.io/ovel-site/"><img src="docs/images/hero.webp" width="840" alt="Ovel: a UI framework that repaints only what changed. Written in Blood. On the right, two pages of its components: a map, a player, a calendar and a code editor."></a>
</p>

<p align="center">
  <a href="https://og-response.github.io/ovel-site/"><b>Site</b></a> &nbsp;·&nbsp;
  <a href="https://og-response.github.io/ovel-site/components/"><b>117 components, live</b></a> &nbsp;·&nbsp;
  <a href="https://og-response.github.io/ovel-site/#film"><b>Film</b></a> &nbsp;·&nbsp;
  <a href="docs/guide.md"><b>How it works</b></a> &nbsp;·&nbsp;
  <a href="docs/benchmarks.md"><b>Every number</b></a>
</p>

**Ovel** is a retained UI framework written in [Blood](https://github.com/anomalyco/blood). It keeps the tree between frames, and a change costs what changed, not what is on the screen. The library has no C code and needs no GPU: the same scene is drawn by the CPU, by Direct3D 11, or in a browser. Every picture on this page is drawn by Ovel itself.

[![ci](https://github.com/og-response/Ovel/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/og-response/Ovel/actions/workflows/ci.yml)

## Really fast

<p align="center">
  <img src="docs/images/race.webp" width="840" alt="A race, slowed down 400,000 times. One row of a list gets another color: Ovel has prepared the frame after 0.2 microseconds, pkg/ui after 19.4.">
</p>

One row of a list gets another color. Ovel has the frame ready for the GPU in 0.2 µs, Blood's own `pkg/ui` in 19.4 µs. The other kinds of frame:

<p align="center">
  <img src="docs/images/fast.webp" width="840" alt="Ovel and pkg/ui, median time to prepare a frame. Change a row's color: 0.2 and 19.4 microseconds, 97 times faster. Change its text: 0.4 and 19.2, 48 times. Stream into a row: 0.5 and 19.2, 38.4 times. Append a row: 0.2 and 19.1, 95.5 times. Scroll 2 pixels: 0.2 and 20.4, 102 times. Build and first frame: 40 and 99, 2.5 times. 90 KB of heap to the first frame, not 21,111 KB. 46 bytes a node. No allocations on a warm frame.">
</p>

## Why it is fast

Many UI libraries declare the visible page again for every frame. In Ovel the app changes the node itself, and nothing else is touched.

<p align="center">
  <img src="docs/images/how.webp" width="840" alt="Three steps. One: the tree stays, a change marks one node. Two: one run is rewritten, each node owns a run of 32-byte instances. Three: one box is painted, the pixels around it stay as they are.">
</p>

- **The tree stays.** A widget is a node that lives until you remove it. A node takes 46 bytes, and all nodes lie in flat arrays, one after another, which is what a processor reads fastest.
- **A change writes its own run.** Each node owns a run of instances, the 32-byte records the GPU draws from. A new color or a new text rewrites that run where it is, and nothing around it.
- **Only the damage is painted.** Up to 8 boxes hold what looks different. Everything outside them keeps its pixels.
- **A scroll moves a layer.** While it stays near what is already laid out, it writes no instance at all. On the CPU the pixels that are there are moved, and only what came into view is drawn.
- **A warm frame allocates nothing.** The buffers of the last frame are the buffers of this one. An idle window does not draw.

[How each part works →](docs/guide.md)

## Compared with others

| | How a frame is made |
|---|---|
| **Ovel** | The app changes a node. Its run is rewritten and its box painted. |
| [Organza](https://github.com/og-response/organza) in Rust | Keeps a tree as well, and caches layers on the GPU. |
| egui, iced and GPUI in Rust, Clay in C, Dear ImGui in C++, `pkg/ui` in Blood | The app declares the visible page again, so it does not have to track what changed. |

### Libraries in Rust, C and C++

<p align="center">
  <img src="docs/images/libraries.webp" width="840" alt="One of 1,000 rows changes its color, microseconds until the GPU has its data. Ovel 0.17, Clay 6.2, iced 6.2, Dear ImGui 7.3, pkg/ui 21.4, egui 25.1, Masonry 30.2, GPUI 114.">
</p>

The same list of 1,000 rows, written once for each library and measured on one machine. With the pixels painted on the CPU as well, the same change takes Ovel 4.3 µs, LVGL 8.8, Slint 50.8 and iced 139.

### Organza

<p align="center">
  <img src="docs/images/organza.webp" width="840" alt="Median microseconds a frame, Ovel and Organza, in Organza's own six benchmark scenes. A spinner: 4.5 and 16.4. Scroll a sidebar: 1.5 and 21. Scroll a page: 1.5 and 20.1. Scroll a table: 8.6 and 76.8. Refresh a table: 13.7 and 38.8. Scroll a list: 2.3 and 38.2.">
</p>

Organza is retained too. In its own scenes Ovel's median frame is 2.8× to 16.6× shorter; the slowest frames are closer, 1.1× to 2.9× at p95. Ovel's process takes 12.5 MiB at its peak, Organza's 42.4, which holds a GPU device.

### Read this before you quote a number

- These are times to **prepare** a frame, until the GPU has its data. Drawing comes on top.
- One row changes at a time, and that is what Ovel is built for. The numbers say nothing about a page where everything changes at once.
- The work is not equal. `pkg/ui` also does accessibility, hit regions and motion in that frame, and Organza shapes text where Ovel has only kerning. Clay, iced and `pkg/ui` hand over strings that still have to become glyphs; Ovel hands over glyphs.
- All of these fit into the 16,667 µs of a frame at 60 Hz. The gain is CPU time, not smoothness.
- Ovel is not always first. It draws a card that opens to a page in 5.5 ms, on one thread; Organza takes 2.8, through Vulkan in software on four. The [full tables](docs/benchmarks.md) have every such place, and how each number was measured.

## Components

117 of them, from a checkbox to a code editor. Each one runs live [on the site](https://og-response.github.io/ovel-site/components/), with the code that builds it.

<table>
  <tr>
    <td width="50%"><a href="https://og-response.github.io/ovel-site/components/dashboard/"><img src="docs/images/glance.webp" alt="A dashboard: a progress ring, a dial, a chart of readers, two upright sliders and switches"></a></td>
    <td width="50%"><a href="https://og-response.github.io/ovel-site/components/dock/"><img src="docs/images/work.webp" alt="A sidebar, a chat, a chart and a log in a dock"></a></td>
  </tr>
  <tr>
    <td><a href="https://og-response.github.io/ovel-site/components/code-editor/"><img src="docs/images/code.webp" alt="A code editor, and a diff in one column and side by side"></a></td>
    <td><a href="https://og-response.github.io/ovel-site/components/chart/"><img src="docs/images/charts.webp" alt="Bars and lines, a ring chart, a color panel, a carousel, a rating and a one-time code"></a></td>
  </tr>
  <tr>
    <td><a href="https://og-response.github.io/ovel-site/components/route-map/"><img src="docs/images/way.webp" alt="A map with a route, a journey, a countdown, a player, days of a week and a pulse line"></a></td>
    <td><a href="https://og-response.github.io/ovel-site/components/glass/"><img src="docs/images/glass.webp" alt="Panes of frosted glass over a picture of mountains, a raised button and a loading screen"></a></td>
  </tr>
  <tr>
    <td><a href="https://og-response.github.io/ovel-site/components/assistant/"><img src="docs/images/assistant.webp" alt="An assistant: a ball that moves with a voice, steps of thinking and a box to ask in"></a></td>
    <td><a href="https://og-response.github.io/ovel-site/components/backdrop/"><img src="docs/images/backdrops.webp" alt="Twelve moving backgrounds, from satin to dunes"></a></td>
  </tr>
  <tr>
    <td><a href="docs/guide.md#money"><img src="docs/images/money.webp" alt="Three screens of an app about money: what one has, what is left of a month's limits, and a keypad for what was just paid"></a></td>
    <td><a href="docs/guide.md#money"><img src="docs/images/money-dark.webp" alt="The same three screens in the dark, with the month in a large ring"></a></td>
  </tr>
  <tr>
    <td><a href="docs/guide.md#one-look-for-everything"><img src="docs/images/look.webp" alt="Buttons, fields, sliders, a calendar and a table as white cards without edges, under a blue light"></a></td>
    <td><a href="docs/guide.md#one-look-for-everything"><img src="docs/images/look-dark.webp" alt="A sidebar, a chat, a chart and a log in the same look in the dark, with a violet accent"></a></td>
  </tr>
</table>

And for a whole app: [the calm look](docs/guide.md#the-calm-look), pages that are drawn from their state, by day and at night, in a window and in a browser.

<p align="center">
  <a href="docs/guide.md#the-calm-look"><img src="docs/images/calm.webp" width="840" alt="Two pages of a made-up bakery in the calm look. By day: the phrase Oven 2 stopped under a red light, and cards of what needs someone. At night: three ovens with bars of what they baked since 06:00."></a>
</p>

## Quick start

With [Blood](https://github.com/anomalyco/blood) 0.0.30:

```sh
git clone https://github.com/og-response/Ovel
cd Ovel
blood run ovel_gallery.main --release -- --window
```

That opens all the pages above in a window, where they work. A window with a button that counts is this much code ([`gallery/counter.blood`](gallery/counter.blood)):

```blood
fn run() needs { ovel_window.Native } {
    let theme = ovel.visual.Theme.graphite()
    let spec = ovel.host.WindowSpec {
        width: 480u32, height: 240u32, clear_rgba: theme.bg, transparent_glass: false,
    }
    let .Some(window) = ovel_window.WindowHost.open(spec, "Hello") else { return }
    window.host.tree.set_zoom(2.0)

    // The tree is built once and stays.
    let add = ovel.widgets.button(mut window.host.tree, ovel.core.NO_NODE, 0u16, theme, "Add one", 60.0, 15.0)
    window.host.tree.move_to(add.node_id, 16.0, 16.0)
    let sum = ovel.widgets.label(mut window.host.tree, ovel.core.NO_NODE, 0u16, theme, "0", 90.0, 18.0)
    let count: u64 = 0u64

    let _ = window.frame()
    loop {
        for e in window.poll(true) {
            match e {
                .CloseRequest => { window.close(); return }
                .PointerDown { x, y, .. } => {
                    if ovel.input.hit_test(window.host.tree, x, y) == add.node_id {
                        // One node changes, so only its pixels are painted.
                        count = count + 1u64
                        window.host.tree.set_text(sum.node_id, "${count}")
                    }
                }
                _ => {}
            }
        }
        let _ = window.frame()
    }
}
```

How all of it looks is that one `theme`. With `ovel.ledger.look(ovel.ledger.SAPPHIRE, false).theme()` in its place every component has [the look of the last two pictures](docs/guide.md#one-look-for-everything), in one of six colors, light or dark.

For an app of your own, clone Ovel next to it and put both in one workspace: `Workspace { members: ["app", "Ovel", "Ovel/window"] }`. In the app's `package.blood`:

```blood
deps: [
    Dep { name: "ovel" }
    Dep { name: "ovel_window", allow_ffi: true }
]
```

Without a window the library alone is enough, and it can be a git dependency: `ovel.host.HeadlessHost` draws into pixels.

## What is where

| Folder | What is in it |
|---|---|
| [`src/core/`](src/core) | the tree, layout, input, themes, the host without a window |
| [`src/text/`](src/text) | fonts, TrueType, wrapping and editing, icons |
| [`src/render/`](src/render) | instances, damage, the CPU rasterizer, the glyph atlas, paths, images, PNG, glass, depth |
| [`src/widgets/`](src/widgets) | buttons, fields, pickers, menus, lists, tables, dialogs, sidebar, dock, files and signatures, ranges of days, notices |
| [`src/content/`](src/content) | charts, dashboard, chat, Markdown, editors of text and code, diff, assistant, sheet, week, board, cards with links, pictures, a terminal, a showcase grid, radar, funnel and treemap |
| [`src/ledger/`](src/ledger) | an app about money: figures, tiles, bars and rings against time, a keypad |
| [`src/effects/`](src/effects) | moving backgrounds, cards in depth, living text, player, map, a tour, light round borders, beams, a globe |
| [`src/demo/`](src/demo) | whole scenes the tests and the benchmarks run |
| [`tests/`](tests) | the tests, one file for each part |
| [`window/`](window) | a window on Windows, macOS and Linux, one C file for each |
| [`win/`](win) | a window drawn with Direct3D 11, one C file |
| [`gallery/`](gallery) | the pages above, and the program that draws this README's pictures |
| [`benchmark/`](benchmark), [`compare/`](compare), [`compare-organza/`](compare-organza), [`compare-native/`](compare-native) | the measurements |
| [`docs/`](docs) | [how it works](docs/guide.md), [every number](docs/benchmarks.md) |

`blood check` and `blood test` run everything; every pull request goes through both on Linux, macOS and Windows. The site has [its own repository](https://github.com/og-response/ovel-site), in Blood too. [Working on Ovel →](docs/guide.md#working-on-ovel)

## Good to know

Ovel is young. The GPU host is Direct3D 11 on Windows only; on macOS and Linux the window shows the CPU's frame. There is no host for phones yet. Text has kerning but no shaping, so no Arabic and no ligatures. [All known limits →](docs/guide.md#known-limits)

## License

Ovel is under the [MIT License](LICENSE). The fonts in `fonts/` are not: Inter and JetBrains Mono are under the SIL Open Font License, whose text is next to them.
