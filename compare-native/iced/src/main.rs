//! iced: the app declares the window every frame and iced diffs it with the last one.
//! `Layers` stops at the quads and paragraphs a renderer takes, `Pixels` goes on to
//! draw the damaged area with iced's software renderer, as its window does.

use iced_runtime::core::widget::operation::scrollable::{AbsoluteOffset, scroll_to};
use iced_runtime::core::{
    Background, Color, Element, Event, Font, Length, Pixels as Px, Rectangle, Size, clipboard, mouse, renderer, window,
};
use iced_runtime::user_interface::{Cache, UserInterface};
use iced_tiny_skia::graphics::{Viewport, damage, text::font_system};
use iced_tiny_skia::{Layer, Renderer};
use iced_widget::{Theme, button, column, container, keyed, row, scrollable, space, text};
use scene::*;
use std::borrow::Cow;
use std::time::Instant;

const SIZE: Size = Size::new(WIN_W, WIN_H);
const FONT: Font = Font::with_name("Inter");

fn rgb(c: [u8; 3]) -> Color {
    Color::from_rgb8(c[0], c[1], c[2])
}

fn view(feed: &Feed) -> Element<'_, (), Theme, Renderer> {
    let label = |s| text(s).size(FONT_PX).color(rgb(TEXT));
    let range = feed.visible();
    let above = range.start as f32 * STEP;
    let below = (feed.rows - range.end) as f32 * STEP;
    let rows = range.fold(keyed::Column::new().spacing(GAP).width(Length::Fill), |col, i| {
        let color = rgb(feed.color(i));
        let row = container(label(feed.text(i)))
            .width(Length::Fill)
            .height(ROW_H)
            .padding([0, 4])
            .style(move |_| container::background(color));
        col.push(i, row)
    });
    let head = container(label(TITLE))
        .width(Length::Fill)
        .height(HEAD_H)
        .padding(8)
        .style(|_| container::background(rgb(SURFACE)));
    let side = container(button(label("Run")).width(60).height(20).padding(0))
        .width(SIDE_W)
        .height(Length::Fill)
        .padding(8)
        .style(|_| container::background(rgb(SURFACE)));
    let list = scrollable(column![space().height(above), rows, space().height(below)].padding(GAP))
        .id("feed")
        .width(Length::Fill)
        .height(Length::Fill);
    column![head, row![side, list]].into()
}

struct Layers {
    feed: Feed,
    cache: Cache,
    renderer: Renderer,
    theme: Theme,
}

impl Layers {
    fn draw(&mut self, scrolled: bool) {
        let mut ui = UserInterface::build(
            view(&self.feed),
            SIZE,
            std::mem::take(&mut self.cache),
            &mut self.renderer,
        );
        if scrolled {
            let to = AbsoluteOffset {
                x: None,
                y: Some(self.feed.scroll),
            };
            ui.operate(&self.renderer, &mut scroll_to::<()>("feed".into(), to));
        }
        let cursor = mouse::Cursor::Unavailable;
        let redraw = [Event::Window(window::Event::RedrawRequested(Instant::now()))];
        ui.update(
            &redraw,
            cursor,
            &mut self.renderer,
            &mut clipboard::Null,
            &mut Vec::new(),
        );
        ui.draw(
            &mut self.renderer,
            &self.theme,
            &renderer::Style { text_color: rgb(TEXT) },
            cursor,
        );
        self.cache = ui.into_cache();
    }

    fn quads(&mut self) -> usize {
        self.renderer.layers().iter().map(|l| l.quads.len()).sum()
    }

    fn texts(&mut self) -> usize {
        self.renderer
            .layers()
            .iter()
            .flat_map(|l| &l.text)
            .map(|t| t.as_slice().len())
            .sum()
    }
}

impl Bench for Layers {
    const NAME: &'static str = "iced 0.14";
    const UNIT: &'static str = "quads and texts";

    fn build() -> Self {
        font_system().write().unwrap().load_font(Cow::Borrowed(INTER));
        Layers {
            feed: Feed::new(),
            cache: Cache::new(),
            renderer: Renderer::new(FONT, Px(FONT_PX)),
            theme: Theme::Dark,
        }
    }

    fn first(&mut self) {
        self.draw(false);
    }

    fn frame(&mut self, kind: Kind, i: usize) {
        self.feed.change(kind, i);
        self.draw(kind == Kind::Scroll);
    }

    fn written(&mut self) -> usize {
        self.quads() + self.texts()
    }

    fn check(&mut self) {
        let shown = self.feed.visible();
        assert!(self.texts() >= shown.len(), "rows are missing");
        let hot = Background::Color(rgb(self.feed.color(HOT)));
        let painted = self
            .renderer
            .layers()
            .iter()
            .any(|l| l.quads.iter().any(|(_, b)| *b == hot));
        assert_eq!(painted, shown.contains(&HOT));
    }
}

struct Pixels {
    ui: Layers,
    last: Vec<Layer>,
    pixels: tiny_skia::Pixmap,
    mask: tiny_skia::Mask,
    viewport: Viewport,
    painted: f32,
}

impl Pixels {
    fn present(&mut self) {
        let full = Rectangle::with_size(SIZE);
        let layers = self.ui.renderer.layers();
        let damage = if self.last.is_empty() {
            vec![full]
        } else {
            damage::diff(&self.last, layers, |l| vec![l.bounds], Layer::damage)
        };
        self.painted = 0.0;
        if damage.is_empty() {
            return;
        }
        self.last = layers.to_vec();
        let damage = damage::group(damage, full);
        self.painted = damage.iter().map(|r| r.width * r.height).sum();
        self.ui.renderer.draw(
            &mut self.pixels.as_mut(),
            &mut self.mask,
            &self.viewport,
            &damage,
            rgb(BACK),
        );
    }
}

impl Bench for Pixels {
    const NAME: &'static str = "iced 0.14, tiny-skia";
    const UNIT: &'static str = "px";

    fn build() -> Self {
        let (w, h) = (WIN_W as u32, WIN_H as u32);
        Pixels {
            ui: Layers::build(),
            last: Vec::new(),
            pixels: tiny_skia::Pixmap::new(w, h).unwrap(),
            mask: tiny_skia::Mask::new(w, h).unwrap(),
            viewport: Viewport::with_physical_size(Size::new(w, h), 1.0),
            painted: 0.0,
        }
    }

    fn first(&mut self) {
        self.ui.first();
        self.present();
    }

    fn frame(&mut self, kind: Kind, i: usize) {
        self.ui.frame(kind, i);
        self.present();
    }

    fn written(&mut self) -> usize {
        self.painted as usize
    }

    fn check(&mut self) {
        self.ui.check();
        // The software renderer keeps blue first, as its windows want it.
        let rgb = |p: &tiny_skia::PremultipliedColorU8| [p.blue(), p.green(), p.red()];
        check_rows(&self.ui.feed, |x, y| {
            rgb(&self.pixels.pixel(x as u32, y as u32).unwrap())
        });
        save_ppm("iced", self.pixels.pixels().iter().map(rgb));
    }
}

fn main() {
    // Reads every font on the computer, once a process.
    font_system();
    run::<Layers>();
    run::<Pixels>();
}
