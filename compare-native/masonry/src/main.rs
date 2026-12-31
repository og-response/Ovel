//! Masonry, the widget tree under Xilem: a retained tree that runs its passes for
//! what changed; the output is the paint scene for the GPU.

use masonry::app::{
    RenderRoot, RenderRootOptions, RenderRootSignal, VisualLayerKind, VisualLayerPlan, WindowSizePolicy,
};
use masonry::core::{NewWidget, PropertySet, StyleProperty, Widget, WidgetTag};
use masonry::dpi::PhysicalSize;
use masonry::imaging::Brush;
use masonry::imaging::record::{Command, Draw};
use masonry::kurbo::Shape;
use masonry::layout::Length;
use masonry::parley::FontFamily;
use masonry::peniko::{Blob, Color};
use masonry::properties::types::CrossAxisAlignment;
use masonry::properties::{Background, ContentColor, Gap, Padding};
use masonry::theme::default_property_set;
use masonry::widgets::{Button, Flex, Label, SizedBox, VirtualScroll, VirtualScrollAction};
use scene::*;
use std::cell::RefCell;
use std::rc::Rc;
use std::sync::Arc;

const FEED: WidgetTag<VirtualScroll> = WidgetTag::named("feed");

fn color(c: [u8; 3]) -> Color {
    Color::from_rgb8(c[0], c[1], c[2])
}

fn px(v: f32) -> Length {
    Length::px(v as f64)
}

fn label(s: &str) -> NewWidget<Label> {
    let label = Label::new(s)
        .with_style(StyleProperty::FontSize(FONT_PX))
        .with_style(StyleProperty::FontFamily(FontFamily::named("Inter")));
    NewWidget::new(label).with_props(PropertySet::one(ContentColor::new(color(TEXT))))
}

/// A row on its surface, and around it the gap to the row above.
fn feed_row(feed: &Feed, i: usize) -> NewWidget<dyn Widget> {
    let surface = SizedBox::new(label(feed.text(i))).width(px(552.0)).height(px(ROW_H));
    let props = PropertySet::new()
        .with(Background::Color(color(feed.color(i))))
        .with(Padding::horizontal(px(4.0)));
    let gap = SizedBox::new(NewWidget::new(surface).with_props(props)).height(px(STEP));
    NewWidget::new(gap)
        .with_props(PropertySet::one(Padding::top(px(GAP))))
        .erased()
}

struct App {
    feed: Feed,
    root: RenderRoot,
    signals: Rc<RefCell<Vec<RenderRootSignal>>>,
    plan: Option<VisualLayerPlan>,
}

impl App {
    /// Hands the list the rows it asked for, as an app's driver does.
    fn fetch(&mut self) {
        loop {
            let signals = std::mem::take(&mut *self.signals.borrow_mut());
            let mut fetched = false;
            for signal in signals {
                let RenderRootSignal::Action(action, _) = signal else {
                    continue;
                };
                let Ok(action) = action.downcast::<VirtualScrollAction>() else {
                    continue;
                };
                let VirtualScrollAction::Fetch(fetch) = *action else {
                    continue;
                };
                let feed = &self.feed;
                self.root.edit_widget_with_tag(FEED, |mut list| {
                    VirtualScroll::will_handle_action(&mut list, &fetch);
                    for i in fetch.old_active().clone().filter(|i| !fetch.target().contains(i)) {
                        VirtualScroll::remove_child(&mut list, i);
                    }
                    for i in fetch.target().clone().filter(|i| !fetch.old_active().contains(i)) {
                        VirtualScroll::add_child(&mut list, i, feed_row(feed, i));
                    }
                });
                fetched = true;
            }
            if !fetched {
                return;
            }
        }
    }

    fn draws(&self) -> impl Iterator<Item = &Draw> {
        let scenes = self
            .plan
            .iter()
            .flat_map(|plan| &plan.layers)
            .filter_map(|layer| match &layer.kind {
                VisualLayerKind::Scene(scene) => Some(scene),
                _ => None,
            });
        scenes.flat_map(|scene| {
            scene.commands().iter().filter_map(|command| match command {
                Command::Draw(id) => Some(scene.draw_op(*id)),
                _ => None,
            })
        })
    }

    /// Top of the hot row in the window, when the list holds that row.
    fn hot_top(&self) -> Option<f64> {
        let hot = Brush::Solid(color(self.feed.color(HOT)));
        self.draws().find_map(|draw| match draw {
            Draw::Fill {
                brush,
                shape,
                transform,
                ..
            } if *brush == hot => Some(transform.transform_rect_bbox(shape.to_path(0.1).bounding_box()).y0),
            _ => None,
        })
    }

    fn draw(&mut self) {
        self.fetch();
        let (plan, _) = self.root.redraw();
        self.plan = Some(plan);
        self.fetch();
    }
}

impl Bench for App {
    const NAME: &'static str = "Masonry 0.5 (Xilem)";
    const UNIT: &'static str = "glyphs";

    fn build() -> Self {
        let surface = || {
            PropertySet::new()
                .with(Background::Color(color(SURFACE)))
                .with(Padding::all(px(8.0)))
        };
        let head = SizedBox::new(label(TITLE)).width(px(WIN_W)).height(px(HEAD_H));
        let button = SizedBox::new(NewWidget::new(Button::new(label("Run"))))
            .width(px(60.0))
            .height(px(20.0));
        let side = SizedBox::new(NewWidget::new(button))
            .width(px(SIDE_W))
            .height(px(FEED_H));
        let list = NewWidget::new(VirtualScroll::new(0, ROWS)).with_tag(FEED);
        let body = Flex::row()
            .cross_axis_alignment(CrossAxisAlignment::Start)
            .with_fixed(NewWidget::new(side).with_props(surface()))
            .with(list, 1.0);
        let root = Flex::column()
            .with_fixed(NewWidget::new(head).with_props(surface()))
            .with(NewWidget::new(body), 1.0);
        let mut properties = default_property_set();
        properties.insert::<Flex, _>(Gap::ZERO);
        let signals = Rc::new(RefCell::new(Vec::new()));
        let sink = signals.clone();
        let root = RenderRoot::new(
            NewWidget::new(root),
            move |signal| sink.borrow_mut().push(signal),
            RenderRootOptions {
                default_properties: Arc::new(properties),
                use_system_fonts: false,
                size_policy: WindowSizePolicy::User,
                size: PhysicalSize::new(WIN_W as u32, WIN_H as u32),
                scale_factor: 1.0,
                test_font: Some(Blob::new(Arc::new(INTER))),
            },
        );
        App {
            feed: Feed::new(),
            root,
            signals,
            plan: None,
        }
    }

    fn first(&mut self) {
        self.draw();
        self.draw();
    }

    fn frame(&mut self, kind: Kind, i: usize) {
        self.feed.change(kind, i);
        let feed = &self.feed;
        self.root.edit_widget_with_tag(FEED, |mut list| match kind {
            Kind::Color => {
                let mut gap = VirtualScroll::child_mut(&mut list, HOT);
                let mut gap = gap.downcast::<SizedBox>();
                let mut surface = SizedBox::child_mut(&mut gap).unwrap();
                surface.insert_prop(Background::Color(color(feed.color(HOT))));
            }
            Kind::Text | Kind::Grow => {
                let mut gap = VirtualScroll::child_mut(&mut list, STREAM_ROW);
                let mut gap = gap.downcast::<SizedBox>();
                let mut surface = SizedBox::child_mut(&mut gap).unwrap();
                let mut surface = surface.downcast::<SizedBox>();
                let mut label = SizedBox::child_mut(&mut surface).unwrap();
                Label::set_text(&mut label.downcast::<Label>(), feed.text(STREAM_ROW));
            }
            Kind::Append => VirtualScroll::set_len(&mut list, feed.rows),
            Kind::Scroll => {
                // As the list does for a wheel: down is negative, and only some frames lay it out.
                if list.widget.scroll_by(-2.0) {
                    list.ctx.request_layout();
                }
                list.ctx.request_compose();
            }
        });
        self.draw();
    }

    fn written(&mut self) -> usize {
        self.draws()
            .map(|draw| {
                if let Draw::GlyphRun(run) = draw {
                    run.glyphs.len()
                } else {
                    0
                }
            })
            .sum()
    }

    fn check(&mut self) {
        assert!(self.written() > 500, "too few glyphs");
        let shown = self.feed.visible();
        if shown.contains(&HOT) {
            assert!(self.hot_top().is_some(), "the hot row shows its color");
        }
        if let Some(top) = self.hot_top() {
            let want = HEAD_H + GAP + HOT as f32 * STEP - self.feed.scroll;
            assert!((top - want as f64).abs() < 1.0, "the hot row is at {top}, not {want}");
        }
        // `child_mut` panics for a row the list does not hold.
        self.root.edit_widget_with_tag(FEED, |mut list| {
            for i in shown {
                VirtualScroll::child_mut(&mut list, i);
            }
        });
    }
}

fn main() {
    run::<App>();
}
