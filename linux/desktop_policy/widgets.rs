use super::Rect;

#[repr(C)]
pub struct WidgetGrid {
    shortcuts: Rect,
    cards: Rect,
    columns: i32,
    pitch: i32,
    list: bool,
}

#[derive(Clone, Copy)]
enum Arrangement {
    Classic,
    Workbench,
    Studio,
    TopBand,
}

impl Arrangement {
    fn grid(self, body: Rect, count: i32, font: i32) -> WidgetGrid {
        let pitch = 56 + 2 * font;
        let tile = 62 + font;
        let wide = body.w >= 620 && body.h >= 3 * pitch && font <= 30;
        let list = wide && matches!(self, Self::Workbench | Self::TopBand);
        let empty = WidgetGrid {
            shortcuts: body,
            cards: Rect::default(),
            columns: 0,
            list,
            pitch,
        };
        if count <= 0 || !wide {
            return empty;
        }
        if matches!(self, Self::TopBand) {
            let columns = (body.w / 162).clamp(1, 4);
            let height = ((count + columns - 1) / columns) * pitch;
            if body.h - height >= tile {
                return WidgetGrid {
                    shortcuts: Rect {
                        y: body.y + height,
                        h: body.h - height,
                        ..body
                    },
                    cards: Rect { h: height, ..body },
                    list,
                    columns,
                    pitch,
                };
            }
        }
        let fraction = match self {
            Self::Classic => 55,
            Self::Studio => 58,
            _ => 70,
        };
        let mut width = body.w * fraction / 100;
        let mut columns = (width / 155).clamp(1, 3);
        if matches!(self, Self::Classic) && body.h >= count * pitch {
            columns = 1;
            width = width.min(248);
        } else if matches!(self, Self::Studio) && body.h >= ((count + 1) / 2) * pitch && columns > 2
        {
            columns = 2;
            width = width.min(456);
        }
        let rows = ((count + columns - 1) / columns).max(1);
        let pitch = pitch.min(body.h / rows);
        if pitch < font + 49 {
            return empty;
        }
        let on_left = matches!(self, Self::Studio);
        WidgetGrid {
            shortcuts: Rect {
                x: if on_left { body.x + width + 8 } else { body.x },
                w: body.w - width - 8,
                ..body
            },
            cards: Rect {
                x: if on_left {
                    body.x
                } else {
                    body.x + body.w - width
                },
                w: width,
                ..body
            },
            columns,
            list,
            pitch,
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn desktop_widget_grid(
    layout: u32,
    body: Rect,
    count: i32,
    font: i32,
) -> WidgetGrid {
    let kind = match layout {
        2 => Arrangement::Workbench,
        3 => Arrangement::Studio,
        4 => Arrangement::TopBand,
        _ => Arrangement::Classic,
    };
    kind.grid(body, count, font)
}

const CELL: i32 = 64;

fn snap(px: i32) -> i32 {
    (px.saturating_add(CELL / 2)).div_euclid(CELL) * CELL
}

// 以工作區左上角為格線原點。縮放只移動被抓住的邊，另一側保持固定。
#[unsafe(no_mangle)]
pub extern "C" fn desktop_widget_snap(
    area: Rect,
    rect: Rect,
    dx: i32,
    dy: i32,
    edges: u32,
    min_width: i32,
) -> Rect {
    fn axis(
        start: i32,
        size: i32,
        limit: i32,
        delta: i32,
        low: bool,
        high: bool,
        moving: bool,
        min: i32,
    ) -> (i32, i32) {
        let size = snap(size).max(min).min(limit);
        let start = snap(start).max(0).min(limit - size);
        let end = start + size;
        let delta = snap(delta);
        if low {
            let next = (start + delta).max(0).min(end - min);
            (next, end - next)
        } else if high {
            (start, (size + delta).max(min).min(limit - start))
        } else if moving {
            ((start + delta).max(0).min(limit - size), size)
        } else {
            (start, size)
        }
    }
    let width = area.w / CELL * CELL;
    let height = area.h / CELL * CELL;
    if width < min_width || height < CELL {
        return Rect::default();
    }
    let (x, w) = axis(
        rect.x - area.x,
        rect.w,
        width,
        dx,
        edges & 1 != 0,
        edges & 2 != 0,
        edges == 0,
        min_width,
    );
    let (y, h) = axis(
        rect.y - area.y,
        rect.h,
        height,
        dy,
        edges & 4 != 0,
        edges & 8 != 0,
        edges == 0,
        CELL,
    );
    Rect {
        x: area.x + x,
        y: area.y + y,
        w,
        h,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn grid_drag_keeps_the_opposite_edge_and_snaps_within_bounds() {
        let area = Rect {
            x: 12,
            y: 8,
            w: 660,
            h: 390,
        };
        let tile = Rect {
            x: 140,
            y: 136,
            w: 192,
            h: 128,
        };
        assert_eq!(desktop_widget_snap(area, tile, 31, 0, 0, 2 * CELL), tile);
        assert_eq!(
            desktop_widget_snap(area, tile, 35, -70, 0, 2 * CELL),
            Rect {
                x: 204,
                y: 72,
                ..tile
            }
        );
        assert_eq!(
            desktop_widget_snap(area, tile, -65, 68, 1 | 8, 2 * CELL),
            Rect {
                x: 76,
                w: 256,
                h: 192,
                ..tile
            }
        );
        assert_eq!(
            desktop_widget_snap(area, tile, 999, -999, 2 | 4, 2 * CELL),
            Rect {
                y: 8,
                w: 512,
                h: 256,
                ..tile
            }
        );
    }

    #[test]
    fn themes_keep_shortcuts_and_visible_cards_apart() {
        let body = Rect {
            x: 15,
            y: 12,
            w: 950,
            h: 540,
        };
        for layout in 1..=4 {
            for count in 1..=7 {
                let grid = desktop_widget_grid(layout, body, count, 15);
                assert!(grid.columns > 0);
                assert!((count + grid.columns - 1) / grid.columns * grid.pitch <= grid.cards.h);
                let (s, c) = (grid.shortcuts, grid.cards);
                assert!(s.x + s.w <= c.x || c.x + c.w <= s.x || c.y + c.h <= s.y);
            }
        }
        assert_eq!(desktop_widget_grid(3, body, 0, 15).shortcuts, body);
    }
}
