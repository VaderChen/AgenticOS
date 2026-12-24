//! 內建 WebView 遊戲及受限的系統 AI 落子請求。
pub mod board_replay;
pub mod mines_hint;
pub mod starlight;
pub(crate) mod tide;
use crate::apps::{self, AppView, Manifest, Package};
use crate::models::responses::Model;
use base64::{Engine, engine::general_purpose::STANDARD};
use serde_json::json;
use std::collections::BTreeSet;
use std::time::{Duration, Instant};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Game {
    Gomoku,
    Go,
    Mines,
    Starlight,
    Tide,
    Sample,
}

const GAME_PAGE: &str = include_str!("../apps/games/game.html");
const GRID: &str = include_str!("../apps/games/grid.js");
const SAMPLE: &str = include_str!("../linux/sdk/samples/system-ai/system-ai.aosapp");

impl Game {
    pub(crate) const fn board_sizes(self) -> &'static [usize] {
        match self {
            Self::Gomoku => &[11, 13, 15],
            Self::Go => &[9, 13, 19],
            Self::Starlight => crate::games::starlight::SIZES,
            Self::Tide => &[],
            Self::Mines => &[9, 12, 16],
            Self::Sample => &[15],
        }
    }

    const fn data(self) -> (&'static str, &'static str, [&'static str; 4]) {
        match self {
            Self::Gomoku => (
                "games.gomoku",
                "gomoku",
                ["Gomoku", "五子棋", "五目並べ", "오목"],
            ),
            Self::Go => ("games.go", "go", ["Go", "圍棋", "囲碁", "바둑"]),
            Self::Starlight => (
                "games.starlight",
                "starlight",
                ["Starlight Circuit", "星光迴路", "星の回路", "별빛 회로"],
            ),
            Self::Tide => (
                "games.tide",
                "tide",
                ["Tide Crystals", "潮汐方晶", "潮の結晶", "파도 결정"],
            ),
            Self::Mines => (
                "games.minesweeper",
                "mines",
                ["Minesweeper", "踩地雷", "マインスイーパー", "지뢰찾기"],
            ),
            Self::Sample => (
                "samples.system-ai",
                "sample",
                [
                    "System AI sample",
                    "系統 AI 範例",
                    "システム AI のサンプル",
                    "시스템 AI 예제",
                ],
            ),
        }
    }

    fn manifest(self) -> anyhow::Result<Manifest> {
        if self == Self::Sample {
            return apps::parse(SAMPLE);
        }
        let (id, game, names) = self.data();
        let mut view = if self == Self::Tide {
            AppView::Web {
                html: include_str!("../apps/games/tide.html").replace("__SHAPES__", tide::SHAPES).into(),
                script: String::from(include_str!("../apps/games/tide.js")).into(),
            }
        } else {
            self.board_view(game)?
        };
        // 套件僅攜帶自己的場景。靜態底圖由 WebView 解碼，棋盤更新時不必重畫整張圖。
        let scene: &[u8] = match self {
            Self::Go | Self::Gomoku => include_bytes!("../apps/games/summit.webp"),
            Self::Mines => include_bytes!("../apps/games/mine.webp"),
            Self::Starlight => include_bytes!("../apps/games/orbit.webp"),
            Self::Tide => include_bytes!("../apps/games/reef.webp"),
            Self::Sample => unreachable!(),
        };
        if let AppView::Web { html, .. } = &mut view {
            *html = html.replacen("__SCENE__", &STANDARD.encode(scene), 1).into();
        }
        view.validate()?;
        Ok(Manifest {
            format: 1,
            revision: if self == Self::Starlight { 8 } else { 9 },
            id: id.into(),
            name: crate::LANGUAGES
                .into_iter()
                .zip(names)
                .map(|(locale, name)| (locale.into(), name.into()))
                .collect(),
            category: None,
            fields: vec![],
            actions: vec![],
            view: Some(view),
        })
    }

    fn board_view(self, game: &str) -> anyhow::Result<AppView> {
        let circuits;
        let (rules, controller, labels) = if self == Self::Starlight {
            circuits = crate::games::starlight::circuits().to_string();
            ("", include_str!("../apps/games/starlight.js"), circuits.as_str())
        } else if self == Self::Mines {
            (
                include_str!("../apps/games/mines-rules.js"),
                include_str!("../apps/games/mines.js"),
                "",
            )
        } else {
            (
                include_str!("../apps/games/chess-rules.js"),
                include_str!("../apps/games/chess.js"),
                include_str!("../apps/games/chess-text.json"),
            )
        };
        let sizes = self.board_sizes();
        let default_size = if self == Self::Gomoku { 15 } else { sizes[0] };
        let mut options = String::new();
        for &size in sizes {
            let selected = if size == default_size {
                " selected"
            } else {
                ""
            };
            use std::fmt::Write as _;
            write!(
                options,
                "<option value=\"{size}\"{selected}>{size} × {size}</option>"
            )?;
        }
        let view = AppView::Web {
            html: if self == Self::Starlight {
                GAME_PAGE.replace("</style>", concat!(include_str!("../apps/games/starlight.css"), "</style>"))
            } else if matches!(self, Self::Go | Self::Gomoku) {
                GAME_PAGE.replace("</style>", concat!(include_str!("../apps/games/chess.css"), "</style>"))
            } else {
                GAME_PAGE.replace("</style>", concat!(include_str!("../apps/games/mines.css"), "</style>"))
            }
                .replace("__GAME__", game)
                .replace("__LABELS__", labels)
                .replace("__BOARD_SIZES__", &options)
                .replace(
                    "__FLAG_ICON__",
                    if self == Self::Mines {
                        " data-aos-icon=\"flag\""
                    } else {
                        ""
                    },
                ).into(),
            script: [GRID, rules, controller].concat().into(),
        };
        Ok(view)
    }

    pub(crate) fn trusted(package: &Package) -> Option<Self> {
        if !package.installed || package.native.is_some() || package.rendered_view.is_some() {
            return None;
        }
        [Self::Gomoku, Self::Go, Self::Sample]
            .into_iter()
            .find(|game| {
                game.data().0 == package.manifest.id
                    && game.manifest().is_ok_and(|m| m == package.manifest)
            })
    }
}

const BUNDLED: [Game; 5] = [Game::Gomoku, Game::Go, Game::Mines, Game::Starlight, Game::Tide];

pub(crate) fn titles() -> impl Iterator<Item = (&'static str, apps::titles::Names)> {
    BUNDLED.into_iter().map(|game| {
        let (id, _, names) = game.data();
        (id, names)
    })
}

pub(crate) fn bundled() -> anyhow::Result<Vec<Manifest>> {
    BUNDLED.into_iter()
        .map(Game::manifest)
        .collect()
}

pub(crate) struct MoveRequest {
    pub id: u32,
    game: Game,
    size: usize,
    board: String,
    choices: Vec<i16>,
}

impl MoveRequest {
    pub(crate) fn parse(game: Game, input: &str) -> Option<Self> {
        if input.len() > 512 || matches!(game, Game::Mines | Game::Starlight | Game::Tide) {
            return None;
        }
        let (id, message) = input.split_once('|')?;
        let id = id.parse::<u32>().ok().filter(|id| *id > 0)?;
        let (board, picks) = message.split_once('|')?;
        let size = game
            .board_sizes()
            .iter()
            .copied()
            .find(|size| board.len() == size * size)?;
        if !board.bytes().all(|b| matches!(b, b'0'..=b'2')) {
            return None;
        }
        let choices: Vec<i16> = picks
            .split(',')
            .map(str::parse)
            .collect::<Result<_, _>>()
            .ok()?;
        if !(1..=12).contains(&choices.len())
            || choices.iter().copied().collect::<BTreeSet<_>>().len() != choices.len()
            || choices.iter().any(|&at| {
                if at == -1 {
                    game != Game::Go
                } else {
                    usize::try_from(at)
                        .ok()
                        .and_then(|at| board.as_bytes().get(at))
                        != Some(&b'0')
                }
            })
        {
            return None;
        }
        Some(Self {
            id,
            game,
            size,
            board: board.into(),
            choices,
        })
    }

    pub(crate) fn play(self, model: &mut dyn Model, locale: &str) -> Option<i16> {
        let game = if self.game == Game::Go {
            "Go"
        } else {
            "freestyle Gomoku"
        };
        let size = self.size;
        let board: Vec<_> = self
            .board
            .as_bytes()
            .chunks(size)
            .map(|row| std::str::from_utf8(row).unwrap_or_default())
            .collect();
        let prompt = format!(
            "Play one move as white in {size}x{size} {game}. Board uses row-major zero-based indices, with 0 empty, 1 black and 2 white. Return exactly one integer from the supplied candidate indices. -1 is pass if supplied. No markdown and no commentary. Board rows: {board:?}. Candidates: {:?}.",
            self.choices
        );
        let history = [json!({"type":"message","role":"user","content":prompt})];
        model.set_deadline(Some(Instant::now() + Duration::from_secs(12)));
        let answer = model.round(&history, &[], locale, &mut |_| Ok(())).ok()?;
        if answer
            .items
            .iter()
            .any(|item| item["type"] == "function_call")
        {
            return None;
        }
        answer
            .text
            .trim()
            .parse()
            .ok()
            .filter(|at| self.choices.contains(at))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn bundled_manifests_fit_the_webview_and_only_trusted_games_offer_ai() {
        for game in [Game::Gomoku, Game::Go, Game::Mines, Game::Starlight, Game::Tide] {
            let manifest = game.manifest().unwrap();
            apps::parse(&serde_json::to_string(&manifest).unwrap()).unwrap();
            let Some(AppView::Web { html, .. }) = &manifest.view else {
                panic!("棋類套件缺少 WebView");
            };
            assert_eq!(html.matches("data:image/webp;base64,UklGR").count(), 1);
            assert!(!html.contains("__SCENE__"));
            for size in game.board_sizes() {
                assert!(html.contains(&format!("<option value=\"{size}\"")));
            }
            let package = Package {
                installed: true,
                native: None,
                rendered_view: None,
                values: Default::default(),
                manifest,
            };
            assert_eq!(
                Game::trusted(&package).is_some(),
                matches!(game, Game::Gomoku | Game::Go)
            );
        }
        assert_eq!(Game::Sample.manifest().unwrap().id, "samples.system-ai");
        let hello = apps::parse(include_str!(
            "../linux/sdk/samples/webview/hello-web.aosapp"
        ))
        .unwrap();
        assert!(matches!(hello.view, Some(AppView::Web { .. })));
    }

    #[test]
    fn move_requests_only_accept_distinct_available_points() {
        let board = format!("1{}", "0".repeat(80));
        assert!(MoveRequest::parse(Game::Go, &format!("17|{board}|1,3,-1")).is_some());
        for invalid in ["0", "1,1", "-2", "81", "nan"] {
            assert!(MoveRequest::parse(Game::Go, &format!("17|{board}|{invalid}")).is_none());
        }
        assert!(MoveRequest::parse(Game::Gomoku, &format!("17|{}|-1", "0".repeat(225))).is_none());
        for game in [Game::Go, Game::Gomoku] {
            for &size in game.board_sizes() {
                let cells = size * size;
                let request =
                    MoveRequest::parse(game, &format!("17|{}|{}", "0".repeat(cells), cells - 1))
                        .unwrap();
                assert_eq!(request.size, size);
            }
            assert!(MoveRequest::parse(game, &format!("17|{}|0", "0".repeat(100))).is_none());
        }
    }
}
