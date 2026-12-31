# Benchmarks

Every number of Ovel's comparisons, how it was measured, and what it does not show. The charts of the [README](../README.md) are drawn from the tables here: `sh gallery/readme.sh` draws them again after a new measurement.

- [Organza](#ovel-vs-organza-compare-organza), a UI framework in Rust: [whole scenes](#ovel-vs-organza-compare-organza), [single components](#single-components), [in a window](#in-a-window)
- [BamboUI](#ovel-and-bamboui), a UI framework in C++: what its source shows
- [`pkg/ui`](#ovel-vs-real-pkgui-compare), Blood's own UI package
- [Libraries in Rust, C and C++](#ovel-vs-ui-libraries-in-rust-c-and-c-compare-native): egui, iced, Masonry, GPUI, Slint, Clay, LVGL, Dear ImGui
- [A model of full rebuild](#ovel-vs-a-model-of-full-rebuild), counted by the tests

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
- The scene frame rates and CPU per frame in a window need the window on screen: while it is hidden, Windows holds back its presents, and Ovel draws nothing at all. They are not here yet.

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

The rebuild side here is a model written in this repo (`src/demo/bench.blood`), not `pkg/ui` itself. Verified by `blood test`:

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
