//! The scene of `compare/main.blood`, for the Rust frameworks: an 800x600
//! window with a header, a sidebar with a button, and a feed of 1,000 text rows.
//! Every program runs the same frame kinds and prints the same table rows.

use std::time::Instant;

pub const ROWS: usize = 1000;
pub const FRAMES: usize = 200;
pub const WIN_W: f32 = 800.0;
pub const WIN_H: f32 = 600.0;
pub const HEAD_H: f32 = 40.0;
pub const SIDE_W: f32 = 240.0;
pub const ROW_H: f32 = 18.0;
pub const GAP: f32 = 4.0;
/// A row and the gap below it.
pub const STEP: f32 = ROW_H + GAP;
pub const FEED_H: f32 = WIN_H - HEAD_H;
pub const HOT: usize = 10;
pub const STREAM_ROW: usize = 11;
pub const TITLE: &str = "Ovel workspace";
pub const BACK: [u8; 3] = [13, 15, 23];
pub const SURFACE: [u8; 3] = [30, 34, 48];
pub const TEXT: [u8; 3] = [225, 230, 240];
pub const FONT_PX: f32 = 13.0;
pub static INTER: &[u8] = include_bytes!("../../../fonts/Inter-Regular.ttf");

const STREAM_A: &str = "Streaming answer, token A";
const STREAM_B: &str = "Streaming answer, token B";
const LONG: &str = "Streaming answer arrives token by token, and the row keeps growing until it fills its line";

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Kind {
    Color,
    Text,
    Grow,
    Append,
    Scroll,
}

/// What an app that draws this window keeps.
pub struct Feed {
    texts: Vec<String>,
    pub rows: usize,
    pub tick: usize,
    stream: usize,
    grow: usize,
    pub scroll: f32,
}

impl Feed {
    pub fn new() -> Self {
        let texts = (0..ROWS + FRAMES)
            .map(|i| format!("Message {i}: retained glass UI"))
            .collect();
        Feed {
            texts,
            rows: ROWS,
            tick: 0,
            stream: 0,
            grow: 0,
            scroll: 0.0,
        }
    }

    pub fn text(&self, i: usize) -> &str {
        if i != STREAM_ROW {
            &self.texts[i]
        } else if self.grow > 0 {
            &LONG[..self.grow]
        } else if self.stream % 2 == 0 {
            STREAM_A
        } else {
            STREAM_B
        }
    }

    pub fn color(&self, i: usize) -> [u8; 3] {
        if i == HOT {
            [(40 + self.tick % 200) as u8, 80, 200]
        } else {
            SURFACE
        }
    }

    /// The change an app makes before frame `i` of `kind`.
    pub fn change(&mut self, kind: Kind, i: usize) {
        match kind {
            Kind::Color => self.tick += 1,
            Kind::Text => self.stream += 1,
            Kind::Grow => self.grow = 4 + (i % 22) * 4,
            Kind::Append => self.rows += 1,
            Kind::Scroll => self.scroll += 2.0,
        }
    }

    /// The rows in view, for frameworks where the app picks them.
    pub fn visible(&self) -> std::ops::Range<usize> {
        let first = ((self.scroll - GAP).max(0.0) / STEP) as usize;
        let last = ((self.scroll + FEED_H) / STEP).ceil() as usize;
        first..last.min(self.rows)
    }
}

/// Stops unless every row in view sits where the scroll offset puts it, with
/// its own color, below a gap in the color of the window.
pub fn check_rows(feed: &Feed, pixel: impl Fn(usize, usize) -> [u8; 3]) {
    let x = (SIDE_W + 300.0) as usize;
    let mut seen = 0;
    for i in feed.visible().filter(|&i| i != STREAM_ROW) {
        let top = HEAD_H + GAP + i as f32 * STEP - feed.scroll;
        if top - 2.0 < HEAD_H || top + 2.0 >= WIN_H {
            continue;
        }
        assert_eq!(pixel(x, (top - 2.0) as usize), BACK, "the gap above row {i}");
        assert_eq!(pixel(x, (top + 2.0) as usize), feed.color(i), "row {i}");
        seen += 1;
    }
    assert!(seen > 20, "{seen} rows in view");
}

impl Default for Feed {
    fn default() -> Self {
        Self::new()
    }
}

/// One framework under test. `frame` does the whole work of one frame: it
/// applies the change to the app's state and brings the output up to date.
pub trait Bench {
    const NAME: &'static str;
    const UNIT: &'static str;
    fn build() -> Self;
    fn first(&mut self);
    fn frame(&mut self, kind: Kind, i: usize);
    /// How much the last frame put out, to show that it drew.
    fn written(&mut self) -> usize;
    /// Panics when the output does not show the state.
    fn check(&mut self);
}

fn row(frame: &str, name: &str, mut ns: Vec<u128>, written: usize, unit: &str) {
    ns.sort_unstable();
    let us = |v: u128| format!("{:.2}", v as f64 / 1000.0);
    let (median, p95) = (ns[ns.len() / 2], ns[ns.len() * 95 / 100]);
    println!(
        "| {frame} | {name} | {} | {} | - | {written} {unit} |",
        us(median),
        us(p95)
    );
}

pub fn run<B: Bench>() {
    let t = Instant::now();
    let mut b = B::build();
    b.first();
    let cold = t.elapsed().as_nanos();
    row("cold", B::NAME, vec![cold], b.written(), B::UNIT);
    b.check();
    for (name, kind) in [
        ("color", Kind::Color),
        ("text", Kind::Text),
        ("grow", Kind::Grow),
        ("append", Kind::Append),
        ("scroll", Kind::Scroll),
    ] {
        let ns = (0..FRAMES)
            .map(|i| {
                let t = Instant::now();
                b.frame(kind, i);
                t.elapsed().as_nanos()
            })
            .collect();
        row(name, B::NAME, ns, b.written(), B::UNIT);
        b.check();
    }
}

/// Saves the window as `$PPM_DIR/<name>.ppm`, to compare the scenes by eye.
pub fn save_ppm(name: &str, rgb: impl Iterator<Item = [u8; 3]>) {
    let Ok(dir) = std::env::var("PPM_DIR") else { return };
    let mut out = format!("P6 {} {} 255\n", WIN_W as u32, WIN_H as u32).into_bytes();
    out.extend(rgb.flatten());
    std::fs::write(format!("{dir}/{name}.ppm"), out).unwrap();
}
