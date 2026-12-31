//! GPUI: a changed view declares its elements again; the output is the scene of
//! quads and glyph sprites for the GPU. Text is shaped by GPUI's Linux text system.

use gpui::{
    Context, Entity, Hsla, Render, TestAppContext, TestDispatcher, UniformListScrollHandle, Window, WindowHandle, div,
    point, prelude::*, px, rgb, size, uniform_list,
};
use gpui_renderer_wgpu::CosmicTextSystem;
use scene::*;
use std::borrow::Cow;
use std::sync::Arc;

struct App {
    feed: Feed,
    scroll: UniformListScrollHandle,
    renders: usize,
}

fn hex(c: [u8; 3]) -> u32 {
    u32::from_be_bytes([0, c[0], c[1], c[2]])
}

impl Render for App {
    fn render(&mut self, _: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        self.renders += 1;
        let rows = uniform_list(
            "feed",
            self.feed.rows,
            cx.processor(|this, range: std::ops::Range<usize>, _, _| {
                range
                    .map(|i| {
                        div().h(px(STEP)).w_full().pt(px(GAP)).child(
                            div()
                                .h(px(ROW_H))
                                .w_full()
                                .px(px(4.0))
                                .bg(rgb(hex(this.feed.color(i))))
                                .child(this.feed.text(i).to_string()),
                        )
                    })
                    .collect::<Vec<_>>()
            }),
        )
        .track_scroll(&self.scroll)
        .size_full();
        let surface = rgb(hex(SURFACE));
        div()
            .size_full()
            .flex()
            .flex_col()
            .font_family("Inter")
            .text_size(px(FONT_PX))
            .line_height(px(ROW_H))
            .text_color(rgb(hex(TEXT)))
            .child(div().h(px(HEAD_H)).w_full().p(px(8.0)).bg(surface).child(TITLE))
            .child(
                div()
                    .flex()
                    .flex_1()
                    .min_h_0()
                    .child(
                        div().w(px(SIDE_W)).h_full().p(px(8.0)).bg(surface).child(
                            div()
                                .id("run")
                                .w(px(60.0))
                                .h(px(20.0))
                                .bg(rgb(0x3b82f6))
                                .child("Run")
                                .on_click(|_, _, _| ()),
                        ),
                    )
                    .child(div().flex_1().h_full().px(px(GAP)).child(rows)),
            )
    }
}

struct Headless {
    cx: TestAppContext,
    window: WindowHandle<App>,
    view: Entity<App>,
    frames: usize,
}

impl Bench for Headless {
    const NAME: &'static str = "GPUI 0.3";
    const UNIT: &'static str = "quads";

    fn build() -> Self {
        let text = Arc::new(CosmicTextSystem::new_without_system_fonts("Inter"));
        let mut cx = TestAppContext::build_with_text_system(TestDispatcher::new(0), None, text);
        cx.disable_accessibility();
        cx.text_system().add_fonts(vec![Cow::Borrowed(INTER)]).unwrap();
        cx.update(|cx| cx.text_system().add_fonts(vec![Cow::Borrowed(INTER)]).unwrap());
        let window = cx.open_window(size(px(WIN_W), px(WIN_H)), |_, _| App {
            feed: Feed::new(),
            scroll: UniformListScrollHandle::new(),
            renders: 0,
        });
        let view = window.root(&mut cx).unwrap();
        Headless {
            cx,
            window,
            view,
            frames: 1,
        }
    }

    /// Opening the window drew it.
    fn first(&mut self) {}

    fn frame(&mut self, kind: Kind, i: usize) {
        self.frames += 1;
        // The test platform draws a changed window at the end of `update`.
        self.cx.update(|cx| {
            self.view.update(cx, |app, cx| {
                app.feed.change(kind, i);
                if kind == Kind::Scroll {
                    app.scroll
                        .0
                        .borrow()
                        .base_handle
                        .set_offset(point(px(0.0), px(-app.feed.scroll)));
                }
                cx.notify();
            })
        });
    }

    fn written(&mut self) -> usize {
        self.window
            .update(&mut self.cx, |_, window, _| window.painted_quads().len())
            .unwrap()
    }

    fn check(&mut self) {
        let (hot, shown, renders) = self
            .window
            .update(&mut self.cx, |app, _, _| {
                (app.feed.color(HOT), app.feed.visible(), app.renders)
            })
            .unwrap();
        assert_eq!(renders, self.frames, "one render a frame");
        let hot = gpui::Background::from(Hsla::from(rgb(hex(hot))));
        let quads = self
            .window
            .update(&mut self.cx, |_, window, _| window.painted_quads())
            .unwrap();
        assert!(quads.len() >= shown.len(), "rows are missing");
        assert_eq!(quads.iter().any(|q| q.background == hot), shown.contains(&HOT));
        #[cfg(feature = "glyphs")]
        {
            let glyphs = |window: &mut Window| {
                let scene = window.rendered_scene();
                scene.monochrome_sprites.len() + scene.subpixel_sprites.len()
            };
            let glyphs = self.window.update(&mut self.cx, |_, window, _| glyphs(window)).unwrap();
            assert!(glyphs > 500, "{glyphs} glyphs");
        }
    }
}

fn main() {
    run::<Headless>();
}
