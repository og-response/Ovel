//! egui: the app declares the window every frame; the output is the triangles for the GPU.

use egui::{Color32, FontData, FontDefinitions, FontFamily, FontId, RichText, pos2, vec2};
use scene::*;
use std::sync::Arc;

struct App {
    ctx: egui::Context,
    feed: Feed,
    out: Vec<egui::ClippedPrimitive>,
}

fn rgb(c: [u8; 3]) -> Color32 {
    Color32::from_rgb(c[0], c[1], c[2])
}

fn text(s: &str) -> RichText {
    RichText::new(s).size(FONT_PX).color(rgb(TEXT))
}

fn draw(ui: &mut egui::Ui, feed: &Feed) {
    let full = ui.max_rect();
    let painter = ui.painter();
    painter.rect_filled(
        egui::Rect::from_min_size(full.min, vec2(WIN_W, HEAD_H)),
        0.0,
        rgb(SURFACE),
    );
    painter.text(
        full.min + vec2(8.0, 12.0),
        egui::Align2::LEFT_TOP,
        TITLE,
        FontId::proportional(FONT_PX),
        rgb(TEXT),
    );
    let side = egui::Rect::from_min_max(pos2(0.0, HEAD_H), pos2(SIDE_W, WIN_H));
    painter.rect_filled(side, 0.0, rgb(SURFACE));
    ui.put(
        egui::Rect::from_min_size(pos2(8.0, 48.0), vec2(60.0, 20.0)),
        egui::Button::new(text("Run")),
    );
    let area = egui::Rect::from_min_max(pos2(SIDE_W + GAP, HEAD_H + GAP), pos2(WIN_W - GAP, WIN_H));
    let mut ui = ui.new_child(egui::UiBuilder::new().max_rect(area));
    ui.spacing_mut().item_spacing.y = GAP;
    egui::ScrollArea::vertical()
        .vertical_scroll_offset(feed.scroll)
        .auto_shrink(false)
        .show_rows(&mut ui, ROW_H, feed.rows, |ui, range| {
            for i in range {
                let (rect, _) = ui.allocate_exact_size(vec2(ui.available_width(), ROW_H), egui::Sense::hover());
                ui.painter().rect_filled(rect, 0.0, rgb(feed.color(i)));
                ui.painter().text(
                    rect.min + vec2(4.0, 1.0),
                    egui::Align2::LEFT_TOP,
                    feed.text(i),
                    FontId::proportional(FONT_PX),
                    rgb(TEXT),
                );
            }
        });
}

impl App {
    fn draw(&mut self) {
        let input = egui::RawInput {
            screen_rect: Some(egui::Rect::from_min_size(pos2(0.0, 0.0), vec2(WIN_W, WIN_H))),
            ..Default::default()
        };
        let feed = &self.feed;
        let out = self.ctx.run_ui(input, |ui| draw(ui, feed));
        self.out = self.ctx.tessellate(out.shapes, out.pixels_per_point);
    }

    fn vertices(&self) -> impl Iterator<Item = &egui::epaint::Vertex> {
        self.out.iter().flat_map(|p| match &p.primitive {
            egui::epaint::Primitive::Mesh(m) => m.vertices.iter(),
            egui::epaint::Primitive::Callback(_) | egui::epaint::Primitive::Clear(_) => [].iter(),
        })
    }
}

impl Bench for App {
    const NAME: &'static str = "egui 0.38";
    const UNIT: &'static str = "vertices";

    fn build() -> Self {
        let ctx = egui::Context::default();
        let mut fonts = FontDefinitions::empty();
        fonts
            .font_data
            .insert("inter".into(), Arc::new(FontData::from_static(INTER)));
        fonts.families.insert(FontFamily::Proportional, vec!["inter".into()]);
        fonts.families.insert(FontFamily::Monospace, vec!["inter".into()]);
        ctx.set_fonts(fonts);
        App {
            ctx,
            feed: Feed::new(),
            out: Vec::new(),
        }
    }

    fn first(&mut self) {
        self.draw();
    }

    fn frame(&mut self, kind: Kind, i: usize) {
        self.feed.change(kind, i);
        self.draw();
    }

    fn written(&mut self) -> usize {
        self.vertices().count()
    }

    fn check(&mut self) {
        assert!(self.vertices().count() > 2000, "too few glyphs");
        let hot = rgb(self.feed.color(HOT));
        assert_eq!(
            self.vertices().any(|v| v.color == hot),
            self.feed.visible().contains(&HOT)
        );
    }
}

fn main() {
    run::<App>();
}
