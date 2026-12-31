//! Slint: a retained window whose properties follow the model; the output is the
//! repainted pixels of its software renderer.

use scene::*;
use slint::platform::software_renderer::{MinimalSoftwareWindow, PremultipliedRgbaColor, RepaintBufferType};
use slint::platform::{Platform, PlatformError, WindowAdapter, update_timers_and_animations};
use slint::{Color, ComponentHandle, Model, PhysicalSize, VecModel};
use std::rc::Rc;
use std::time::{Duration, Instant};

slint::include_modules!();

struct Headless {
    window: Rc<MinimalSoftwareWindow>,
    start: Instant,
}

impl Platform for Headless {
    fn create_window_adapter(&self) -> Result<Rc<dyn WindowAdapter>, PlatformError> {
        Ok(self.window.clone())
    }

    fn duration_since_start(&self) -> Duration {
        self.start.elapsed()
    }
}

struct App {
    feed: Feed,
    rows: Rc<VecModel<Row>>,
    ui: FeedWindow,
    window: Rc<MinimalSoftwareWindow>,
    pixels: Vec<PremultipliedRgbaColor>,
    painted: usize,
}

fn model_row(feed: &Feed, i: usize) -> Row {
    let [r, g, b] = feed.color(i);
    Row {
        label: feed.text(i).into(),
        tint: Color::from_rgb_u8(r, g, b),
    }
}

impl App {
    fn draw(&mut self) {
        update_timers_and_animations();
        self.painted = 0;
        self.window.draw_if_needed(|renderer| {
            let region = renderer.render(&mut self.pixels, WIN_W as usize);
            self.painted = region.iter().map(|(_, size)| (size.width * size.height) as usize).sum();
        });
    }
}

impl Bench for App {
    const NAME: &'static str = "Slint 1.19, software";
    const UNIT: &'static str = "px";

    fn build() -> Self {
        let window = MinimalSoftwareWindow::new(RepaintBufferType::ReusedBuffer);
        slint::platform::set_platform(Box::new(Headless {
            window: window.clone(),
            start: Instant::now(),
        }))
        .unwrap();
        let feed = Feed::new();
        let rows = Rc::new(VecModel::from_iter((0..feed.rows).map(|i| model_row(&feed, i))));
        let ui = FeedWindow::new().unwrap();
        ui.set_rows(rows.clone().into());
        window.set_size(PhysicalSize::new(WIN_W as u32, WIN_H as u32));
        ui.show().unwrap();
        let pixels = vec![PremultipliedRgbaColor::default(); (WIN_W * WIN_H) as usize];
        App {
            feed,
            rows,
            ui,
            window,
            pixels,
            painted: 0,
        }
    }

    fn first(&mut self) {
        self.draw();
    }

    fn frame(&mut self, kind: Kind, i: usize) {
        self.feed.change(kind, i);
        match kind {
            Kind::Color => self.rows.set_row_data(HOT, model_row(&self.feed, HOT)),
            Kind::Text | Kind::Grow => self.rows.set_row_data(STREAM_ROW, model_row(&self.feed, STREAM_ROW)),
            Kind::Append => self.rows.push(model_row(&self.feed, self.feed.rows - 1)),
            Kind::Scroll => self.ui.set_top(-self.feed.scroll),
        }
        self.draw();
    }

    fn written(&mut self) -> usize {
        self.painted
    }

    fn check(&mut self) {
        let rgb = |p: &PremultipliedRgbaColor| [p.red, p.green, p.blue];
        check_rows(&self.feed, |x, y| rgb(&self.pixels[y * WIN_W as usize + x]));
        save_ppm("slint", self.pixels.iter().map(rgb));
    }
}

fn main() {
    run::<App>();
}
