use super::Rect;
use core::ffi::{CStr, c_char};

#[repr(C)]
pub struct Geometry {
    frame: Rect,
    min_w: i32,
    min_h: i32,
}

#[derive(Clone, Copy)]
enum Anchor {
    Left(i32),
    Right(i32),
    Center,
}

use Anchor::{Center, Left, Right};

struct Rule {
    size: (i32, i32),
    minimum: (i32, i32),
    horizontal: Anchor,
    top: Option<i32>,
}

impl Rule {
    fn panel(w: i32, h: i32) -> Self {
        Self {
            size: (w, h),
            minimum: (w, h),
            horizontal: Right(72),
            top: Some(12),
        }
    }

    fn minimum(mut self, w: i32, h: i32) -> Self {
        self.minimum = (w, h);
        self
    }

    fn anchor(mut self, horizontal: Anchor, top: Option<i32>) -> Self {
        self.horizontal = horizontal;
        self.top = top;
        self
    }

    fn fit(self, area: Rect) -> Geometry {
        let w = self.size.0.max(1).min(area.w.max(1));
        let h = self.size.1.max(1).min(area.h.max(1));
        let dx = (area.w - w).max(0);
        let dy = (area.h - h).max(0);
        let x = match self.horizontal {
            Left(gap) => gap,
            Right(gap) => dx - gap,
            Center => dx / 2,
        };
        Geometry {
            frame: Rect {
                x: area.x + x.clamp(0, dx),
                y: area.y + self.top.unwrap_or(dy / 2).clamp(0, dy),
                w,
                h,
            },
            min_w: self.minimum.0.clamp(1, w),
            min_h: self.minimum.1.clamp(1, h),
        }
    }
}

fn rule(key: &[u8], area: Rect) -> Rule {
    let panel = Rule::panel;
    let dialog = |w, h| panel(w, h).anchor(Center, None);
    let inset = |w: i32, h: i32| panel(w.min(area.w - 24), h.min(area.h - 24));
    let work = || {
        panel(area.w - 88, area.h - 68)
            .minimum(590, 398)
            .anchor(Left(44), Some(24))
    };
    match key {
        b"wifi" => panel(
            (area.w * 3 / 5).clamp(590, 760),
            (area.h * 2 / 3).clamp(432, 548),
        )
        .minimum(590, 398)
        .anchor(Right(12), Some(8)),
        b"pdf-reader" | b"image-viewer" => inset(860, 760).minimum(340, 300).anchor(Center, None),
        b"files" => panel(
            (area.w * 5 / 6).clamp(720, 1180),
            (area.h * 5 / 6).clamp(470, 820),
        )
        .minimum(540, 358)
        .anchor(Center, None),
        b"settings" => inset(900, 678).minimum(338, 302).anchor(Center, None),
        b"about" => inset(546, 412).minimum(392, 336).anchor(Center, None),
        b"battery" => panel(340, 225),
        b"voice" => panel(340, 365),
        b"language" => panel(340, 240),
        b"development" | b"software-update" => inset(540, 345).anchor(Center, None),
        b"ai-provider" => inset(780, 656).minimum(530, 410).anchor(Center, None),
        b"power-actions" => dialog(340, 280),
        b"installer" => inset(782, 574).minimum(624, 474).anchor(Center, None),
        b"vault" => work().minimum(864, 474),
        b"browser" | b"terminal" => work().minimum(340, 240),
        b"app" | [b'a', b'p', b'p', b'.', ..] => {
            // 只決定初始浮動範圍，使用者先前儲存的配置由視窗管理器還原。
            let (w, h) = match key {
                b"app.system.calculator" => (396, 520),
                b"app.games.minesweeper" => (520, 610),
                b"app.games.tide" => (560, 724),
                b"app.games.starlight" => (580, 706),
                b"app.games.go" => (640, 734),
                b"app.games.gomoku" | b"app.samples.system-ai" => (640, 720),
                b"app.office.text-stats" | b"app.development.timestamp" | b"app.utilities.units" => (640, 480),
                b"app.utilities.archive" => (880, 580),
                b"app.development.uart" => (900, 560),
                b"app.development.rea" => (960, 680),
                b"app.development.regex" => (840, 640),
                b"app.development.checksums" => (720, 560),
                b"app.office.list-compare" => (860, 660),
                b"app.utilities.meal-plan" => (940, 680),
                b"app.utilities.recipe" => (780, 600),
                b"app.utilities.daily" | b"app.office.calculators" | b"app.utilities.system-calc"
                | b"app.development.image-calc" => (900, 710),
                b"app.office.percentage" => (740, 530),
                b"app.office.weighted-average" => (820, 620),
                b"app.utilities.trip-cost" => (840, 620),
                b"app.office.print-plan" => (880, 640),
                b"app.office.expense-claim" => (1000, 720),
                b"app.office.sales-quote" => (1000, 720),
                b"app.office.team-plan" | b"app.office.table-stack" => (1024, 720),
                b"app.office.decision-matrix" => (1080, 760),
                b"app.office.shift-plan" => (1000, 720),
                b"app.office.purchase-plan" => (968, 700),
                b"app.office.restock" => (840, 620),
                b"app.utilities.disk-allocation" => (840, 620),
                b"app.office.gantt" => (940, 670),
                b"app.development.frame-report" => (940, 670),
                b"app.development.trace-report" | b"app.development.har-report" | b"app.development.coverage-report" | b"app.development.test-stability" | b"app.development.junit-report" | b"app.development.env-compare" | b"app.development.schema-migration" | b"app.development.output-eval" | b"app.office.reconcile" | b"app.office.budget" | b"app.office.aging" | b"app.development.output-check" | b"app.office.table-profile" | b"app.office.cashflow" => (960, 680),
                b"app.utilities.storage-report" => (960, 680),
                b"app.development.flow-studio" => (1024, 704),
                b"app.development.tool-check" => (960, 680),
                b"app.office.mail-merge" => (940, 650),
                b"app.office.table-compare" => (980, 720),
                b"app.development.inference-report" => (880, 650),
                b"app.development.usage-report" => (840, 620),
                b"app.development.tool-profile" => (924, 648),
                b"app.development.agent-workflows" => (936, 672),
                b"app.development.log-viewer" => (960, 680),
                b"app.development.version-compare" => (840, 620),
                b"app.utilities.raid-capacity" => (840, 620),
                b"app.utilities.subscriptions" => (940, 680),
                b"app.utilities.energy-cost" => (840, 620),
                b"app.development.url-inspect" => (840, 620),
                b"app.development.xml-inspect" => (940, 660),
                b"app.office.table-mask" => (1024, 720),
                b"app.office.meeting-windows" => (1024, 720),
                b"app.office.meeting-poll" => (940, 660),
                b"app.utilities.unit-price" => (800, 600),
                b"app.utilities.bill-split" => (740, 620),
                b"app.office.timesheet" => (780, 580),
                b"app.utilities.image-size" => (760, 600),
                b"app.utilities.subnet" => (720, 640),
                b"app.development.permissions" => (720, 580),
                b"app.development.color-contrast" | b"app.development.uuid" => (720, 540),
                b"app.development.text-diff" => (920, 640),
                b"app.development.table" | b"app.development.codec" | b"app.development.json" => (820, 580),
                b"app.utilities.weather" => (680, 520),
                b"app.office.calendar" => (800, 600),
                b"app.office.mail" => (940, 640),
                b"app.office.suite" => (760, 540),
                b"app.office.documents" => (940, 748),
                b"app.office.spreadsheet" => (1060, 682),
                b"app.office.presentations" => (1024, 660),
                b"app.studio.document-editor" => (800, 620),
                b"app.studio.paint" => (960, 690),
                b"app.utilities.spatial-audio" => (1080, 736),
                b"app.system.solid" => (720, 560),
                _ => (800, 600),
            };
            dialog(w.min(area.w * 9 / 10), h.min(area.h * 9 / 10)).minimum(340, 240)
        }
        b"text-editor" => work().minimum(423, 296),
        b"apps" | b"console" | b"plans" | b"monitor" | b"hardware" | b"bluetooth" => work(),
        b"tool-log" => inset(640, 440).minimum(460, 270).anchor(Center, None),
        b"screenshot" => dialog(468, 412),
        b"usage" => panel(456, 454),
        b"global-memory" => inset(576, 436).minimum(400, 308),
        b"account" => panel(440, 337),
        b"display" => panel(780, 596).minimum(410, 368),
        b"mouse" => panel(440, 285),
        b"touchpad" => panel(450, 350).minimum(390, 336),
        b"mouse-keys" => panel(444, 368),
        b"input" => inset(680, 426).minimum(410, 385).anchor(Center, Some(12)),
        b"startup-apps" => panel(446, 434),
        b"power-profile" => panel(460, 470),
        b"audio-devices" => panel(552, 496).minimum(320, 316),
        b"clock" => panel(684, 390)
            .minimum(342, 354)
            .anchor(Right(12), Some(12)),
        b"dock-settings" => dialog(398, 324),
        b"widget-gallery" => inset(742, 486).minimum(448, 340).anchor(Center, None),
        b"reply-question" => inset(560, 430).minimum(420, 280).anchor(Center, None),
        b"reply-followups" => inset(560, 446).minimum(360, 254).anchor(Center, None),
        b"video" => inset(760, 468).minimum(510, 430).anchor(Center, None),
        b"media" => inset(760, 488).minimum(510, 340).anchor(Center, None),
        b"vnc-share" => panel(560, 275).minimum(456, 260),
        b"yourdesk-sharing" => dialog(700, 580).minimum(520, 350),
        b"yourdesk" => panel(952, 632).minimum(620, 340),
        b"android" => {
            // 新視窗的初始顯示器為 540 × 960。扣除標題列及邊框後等比縮放。
            let units = ((area.h - 40) / 16).min((area.w - 4) / 9).clamp(1, 60);
            dialog(9 * units + 4, 16 * units + 40).minimum(184, 360)
        }
        b"vnc-viewer" => panel(768, 540).minimum(400, 240),
        b"quick-launch" => inset(592, 426).minimum(430, 300).anchor(Center, Some(12)),
        b"notifications" => inset(480, 580)
            .minimum(345, 345)
            .anchor(Right(12), Some(12)),
        b"clipboard-history" => inset(500, 420).minimum(398, 275).anchor(Center, Some(40)),
        b"characters" => inset(610, 400).minimum(484, 276).anchor(Center, Some(28)),
        b"calculator" => dialog(392, 502).minimum(342, 456),
        b"color-meter" => dialog(430, 292).minimum(365, 268),
        b"svn" => panel(760, 520).minimum(470, 320),
        b"git-status" => panel(640, 454).minimum(480, 378),
        b"print-center" => panel(580, 438).minimum(420, 310),
        b"desktop-name" => dialog(448, 222).minimum(320, 214).anchor(Center, Some(42)),
        b"thread-options" => inset(440, 396).anchor(Center, Some(40)),
        b"file-picker" => inset(660, 450).minimum(496, 340).anchor(Center, None),
        b"file-transfers" => inset(520, 426).minimum(338, 258),
        b"app-review" => inset(672, 346).minimum(584, 342).anchor(Center, None),
        _ => panel(340, 195),
    }
}

/// 呼叫端傳入視窗登錄表內的 NUL 結尾識別碼。
#[unsafe(no_mangle)]
pub unsafe extern "C" fn desktop_window_geometry(key: *const c_char, area: Rect) -> Geometry {
    let key = unsafe { CStr::from_ptr(key) }.to_bytes();
    rule(key, area).fit(area)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn android_content_fits_portrait() {
        for (w,h) in [(1280,608),(600,960),(320,420),(1920,1080)] {
            let area = Rect {x:0,y:0,w,h};
            let frame = rule(b"android",area).fit(area).frame;
            assert_eq!((frame.w-4)*16,(frame.h-40)*9);
            assert!(frame.w <= w && frame.h <= h);
        }
    }
    #[test]
    fn web_content_uses_centered_app_defaults() {
        for (key, width, height) in [
            ("app.system.calculator", 396, 520),
            ("app.games.go", 640, 734),
            ("app.office.text-stats", 640, 480),
            ("app.development.timestamp", 640, 480),
            ("app.utilities.units", 640, 480),
            ("app.development.regex", 840, 640),
            ("app.development.checksums", 720, 560),
            ("app.office.list-compare", 860, 660),
            ("app.utilities.meal-plan", 940, 680),
            ("app.utilities.recipe", 780, 600),
            ("app.utilities.daily", 900, 710),
            ("app.office.calculators", 900, 710),
            ("app.utilities.system-calc", 900, 710),
            ("app.development.image-calc", 900, 710),
            ("app.office.percentage", 740, 530),
            ("app.office.weighted-average", 820, 620),
            ("app.utilities.trip-cost", 840, 620),
            ("app.office.print-plan", 880, 640),
            ("app.office.expense-claim", 1000, 720),
            ("app.office.sales-quote", 1000, 720),
            ("app.office.table-stack", 1024, 720),
            ("app.office.team-plan", 1024, 720),
            ("app.office.decision-matrix", 1080, 760),
            ("app.office.shift-plan", 1000, 720),
            ("app.office.purchase-plan", 968, 700),
            ("app.office.restock", 840, 620),
            ("app.utilities.disk-allocation", 840, 620),
            ("app.office.gantt", 940, 670),
            ("app.development.frame-report", 940, 670),
            ("app.development.trace-report", 960, 680),
            ("app.development.har-report", 960, 680),
            ("app.development.coverage-report", 960, 680),
            ("app.development.junit-report", 960, 680),
            ("app.development.test-stability", 960, 680),
            ("app.development.env-compare", 960, 680),
            ("app.development.schema-migration", 960, 680),
            ("app.development.output-eval", 960, 680),
            ("app.office.reconcile", 960, 680),
            ("app.office.budget", 960, 680),
            ("app.office.aging", 960, 680),
            ("app.development.output-check", 960, 680),
            ("app.office.table-profile", 960, 680),
            ("app.office.cashflow", 960, 680),
            ("app.utilities.storage-report", 960, 680),
            ("app.development.flow-studio", 1024, 704),
            ("app.development.tool-check", 960, 680),
            ("app.office.mail-merge", 940, 650),
            ("app.office.table-compare", 980, 720),
            ("app.development.inference-report", 880, 650),
            ("app.development.usage-report", 840, 620),
            ("app.development.tool-profile", 924, 648),
            ("app.development.agent-workflows", 936, 672),
            ("app.development.log-viewer", 960, 680),
            ("app.development.version-compare", 840, 620),
            ("app.utilities.raid-capacity", 840, 620),
            ("app.utilities.subscriptions", 940, 680),
            ("app.utilities.energy-cost", 840, 620),
            ("app.development.url-inspect", 840, 620),
            ("app.development.xml-inspect", 940, 660),
            ("app.office.table-mask", 1024, 720),
            ("app.office.meeting-windows", 1024, 720),
            ("app.office.meeting-poll", 940, 660),
            ("app.utilities.unit-price", 800, 600),
            ("app.utilities.bill-split", 740, 620),
            ("app.office.timesheet", 780, 580),
            ("app.utilities.image-size", 760, 600),
            ("app.utilities.subnet", 720, 640),
            ("app.development.permissions", 720, 580),
            ("app.development.color-contrast", 720, 540),
            ("app.development.uuid", 720, 540),
            ("app.development.text-diff", 920, 640),
            ("app.development.table", 820, 580),
            ("app.development.codec", 820, 580),
            ("app.development.json", 820, 580),
            ("app.utilities.spatial-audio", 1080, 736),
            ("app.studio.paint", 960, 690),
            ("app.custom.example", 800, 600),
        ] {
            for (w, h) in [(1920, 1080), (800, 480)] {
                let area = Rect { x: 44, y: 22, w, h };
                let frame = rule(key.as_bytes(), area).fit(area).frame;
                assert_eq!(frame.w, width.min(w * 9 / 10));
                assert_eq!(frame.h, height.min(h * 9 / 10));
                assert_eq!(frame.x, area.x + (w - frame.w) / 2);
                assert_eq!(frame.y, area.y + (h - frame.h) / 2);
            }
        }
    }

    #[test]
    fn dock_insets_and_small_workspaces() {
        for area in [
            Rect {
                x: 65,
                y: 32,
                w: 1230,
                h: 700,
            },
            Rect {
                x: 8,
                y: 16,
                w: 176,
                h: 130,
            },
        ] {
            let wifi = rule(b"wifi", area).fit(area);
            assert_eq!(
                wifi.frame.x + wifi.frame.w,
                area.x + area.w - 12.min(area.w - wifi.frame.w)
            );
            let files = rule(b"files", area).fit(area);
            assert_eq!(files.frame.x, area.x + (area.w - files.frame.w) / 2);
            let audio = rule(b"audio-devices", area).fit(area);
            // 扣掉視窗邊框、音量、空間音訊與狀態列後，預設可見四列。
            if area.h >= 496 {
                assert!(audio.frame.h - 40 - 196 - 40 >= 4 * 52);
            }
            for g in [wifi, files, audio, rule(b"unknown", area).fit(area)] {
                assert!(g.min_w <= g.frame.w && g.min_h <= g.frame.h);
                assert!(g.frame.y >= area.y && g.frame.y + g.frame.h <= area.y + area.h);
            }
        }
    }
}
