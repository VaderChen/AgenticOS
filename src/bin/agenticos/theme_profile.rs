use super::{layout_storage, open};
use anyhow::{Context, Result, bail, ensure};
use rustix::fs::{FlockOperation, Mode, OFlags, flock};
use serde_json::{Map, Value, json};
use std::{ffi::OsString, fs, io::Read, path::Path};

const DEFAULT: &str = "classic";
const USAGE: &str = "用法 agenticos --theme list | status [--json] | apply 主題 | drawing 主題 | assets 素材 | effect translucency|shadow|glass on|off | widget ID on|off | order ID,ID,…|default | reset";
const PRESETS: &str = include_str!("../../../linux/theme-presets.def");
const WIDGETS: &str = include_str!("../../../linux/theme-widgets.def");
const DEFAULT_EFFECTS: u8 = 7;
const TRANSLUCENCY: u8 = 1;
const SHADOW: u8 = 2;
const GLASS: u8 = 4;

fn presets() -> impl Iterator<Item = &'static str> {
    PRESETS.lines().filter_map(|line| {
        line.strip_prefix("AOS_THEME(")?
            .split(',')
            .nth(1)
            .map(str::trim)
    })
}

fn parse(value: &str) -> Result<&'static str> {
    presets()
        .find(|preset| *preset == value)
        .with_context(|| format!("找不到主題 {value}"))
}

fn widgets() -> impl Iterator<Item = &'static str> {
    WIDGETS.lines().filter_map(|line| line.split('"').nth(1))
}

fn default_widgets() -> u32 {
    (1u32 << widgets().take_while(|id| *id != "mute").count()) - 1
}

fn all_widgets() -> u32 {
    (1u32 << widgets().count()) - 1
}

fn widget_order(value: &str) -> Result<String> {
    let mut seen = Vec::new();
    for id in value.split(',') {
        ensure!(
            widgets().any(|known| known == id) && !seen.contains(&id),
            "小工具順序含有未知或重複的項目"
        );
        seen.push(id);
    }
    Ok(seen.join(","))
}

#[derive(Clone, Debug, PartialEq, Eq)]
struct Profile {
    drawing: &'static str,
    assets: &'static str,
    effects: u8,
    widgets: u32,
    order: String,
}

impl Default for Profile {
    fn default() -> Self {
        Self {
            drawing: DEFAULT,
            assets: DEFAULT,
            effects: DEFAULT_EFFECTS,
            widgets: default_widgets(),
            order: String::new(),
        }
    }
}

impl Profile {
    fn load(path: &Path) -> Result<Self> {
        let Some(body) = layout_storage::load(path, 384)? else {
            return Ok(Self::default());
        };
        let mut fields = std::str::from_utf8(&body)?
            .strip_suffix('\n')
            .context("主題配置行尾無效")?
            .split('\t');
        ensure!(fields.next() == Some("v1"), "主題配置版本無效");
        let drawing = parse(fields.next().context("缺少繪圖配色")?)?;
        let assets = parse(fields.next().context("缺少主題素材")?)?;
        let effects = fields
            .next()
            .map(str::parse)
            .transpose()?
            .unwrap_or(DEFAULT_EFFECTS);
        let widgets = fields
            .next()
            .map(str::parse)
            .transpose()?
            .unwrap_or_else(default_widgets);
        let order = fields
            .next()
            .map(widget_order)
            .transpose()?
            .unwrap_or_default();
        ensure!(
            effects <= 7 && widgets <= all_widgets() && fields.next().is_none(),
            "主題配置欄位無效"
        );
        Ok(Self {
            drawing,
            assets,
            effects: if effects & GLASS != 0 {
                effects | TRANSLUCENCY
            } else {
                effects
            },
            widgets,
            order,
        })
    }

    fn wire(&self, include_widgets: bool) -> String {
        if include_widgets && !self.order.is_empty() {
            format!(
                "v1\t{}\t{}\t{}\t{}\t{}\n",
                self.drawing, self.assets, self.effects, self.widgets, self.order
            )
        } else if include_widgets && self.widgets != default_widgets() {
            format!(
                "v1\t{}\t{}\t{}\t{}\n",
                self.drawing, self.assets, self.effects, self.widgets
            )
        } else if self.effects == DEFAULT_EFFECTS {
            format!("v1\t{}\t{}\n", self.drawing, self.assets)
        } else {
            format!("v1\t{}\t{}\t{}\n", self.drawing, self.assets, self.effects)
        }
    }

    // 設定檔只儲存使用者覆寫的順序。送往桌面的快照才展開所有已登錄的小工具。
    fn effective_order(&self) -> Vec<&'static str> {
        let defaults = match self.assets {
            "workbench" => "plans,agent,recent,clipboard,clock,network,device",
            "studio" => "recent,clipboard,agent,plans,clock,device,network",
            "midnight" => "network,device,clock,agent,plans,clipboard,recent",
            _ => "clock,network,device,agent,plans,recent,clipboard",
        };
        let mut order = Vec::new();
        for id in self.order.split(',').chain(defaults.split(',')) {
            if let Some(known) = widgets().find(|known| *known == id) {
                if !order.contains(&known) {
                    order.push(known);
                }
            }
        }
        for id in widgets() {
            if !order.contains(&id) {
                order.push(id);
            }
        }
        order
    }

    fn desktop_wire(&self) -> String {
        format!(
            "v1\t{}\t{}\t{}\t{}\t{}\n",
            self.drawing,
            self.assets,
            self.effects,
            self.widgets,
            self.effective_order().join(",")
        )
    }

    fn json(&self) -> Value {
        let states: Map<String, Value> = widgets()
            .enumerate()
            .map(|(index, id)| (id.to_owned(), Value::Bool(self.widgets & (1 << index) != 0)))
            .collect();
        json!({"drawing": self.drawing, "assets": self.assets, "effects": self.effects, "widgets": states, "effective_order": self.effective_order(), "order": self.order.split(',').filter(|id| !id.is_empty()).collect::<Vec<_>>()})
    }
}

fn update(path: &Path, args: &[OsString]) -> Result<Profile> {
    enum Change<'a> {
        Reset,
        Preset(&'a str, &'static str),
        Effect(u8, bool),
        Widget(u32, bool),
        Order(String),
    }
    let change = match args {
        [action] if action == "reset" => Change::Reset,
        [action, preset] if action == "apply" || action == "drawing" || action == "assets" => {
            Change::Preset(
                action.to_str().context(USAGE)?,
                parse(preset.to_str().context(USAGE)?)?,
            )
        }
        [action, effect, state] if action == "effect" && (state == "on" || state == "off") => {
            let bit = match effect.to_str() {
                Some("translucency") => TRANSLUCENCY,
                Some("shadow") => SHADOW,
                Some("glass") => GLASS,
                _ => bail!(USAGE),
            };
            Change::Effect(bit, state == "on")
        }
        [action, id, state] if action == "widget" && (state == "on" || state == "off") => {
            let index = widgets().position(|widget| widget == id).context(USAGE)?;
            Change::Widget(1 << index, state == "on")
        }
        [action, ids] if action == "order" && ids == "default" => Change::Order(String::new()),
        [action, ids] if action == "order" => {
            Change::Order(widget_order(ids.to_str().context(USAGE)?)?)
        }
        _ => bail!(USAGE),
    };
    let dir = path.parent().context("找不到主題配置目錄")?;
    fs::create_dir_all(dir)?;
    let lock = rustix::fs::open(
        dir.join(".theme.lock"),
        OFlags::CREATE | OFlags::RDWR | OFlags::NOFOLLOW | OFlags::NONBLOCK | OFlags::CLOEXEC,
        Mode::RUSR | Mode::WUSR,
    )?;
    let metadata = rustix::fs::fstat(&lock)?;
    ensure!(
        rustix::fs::FileType::from_raw_mode(metadata.st_mode) == rustix::fs::FileType::RegularFile
            && metadata.st_uid == rustix::process::geteuid().as_raw()
            && metadata.st_mode & 0o077 == 0,
        "主題鎖定檔權限不符"
    );
    flock(&lock, FlockOperation::LockExclusive)?;
    let mut selection = Profile::default();
    match change {
        Change::Reset => {}
        Change::Preset(action, preset) => {
            selection = Profile::load(path)?;
            if action != "assets" {
                selection.drawing = preset;
            }
            if action != "drawing" {
                selection.assets = preset;
            }
        }
        Change::Effect(bit, on) => {
            selection = Profile::load(path)?;
            if on {
                selection.effects |= if bit == GLASS {
                    GLASS | TRANSLUCENCY
                } else {
                    bit
                };
            } else {
                selection.effects &= !(if bit == TRANSLUCENCY {
                    TRANSLUCENCY | GLASS
                } else {
                    bit
                });
            }
        }
        Change::Order(order) => {
            selection = Profile::load(path)?;
            selection.order = order;
        }
        Change::Widget(bit, on) => {
            selection = Profile::load(path)?;
            if on {
                selection.widgets |= bit;
            } else {
                selection.widgets &= !bit;
            }
        }
    }
    layout_storage::save(path, selection.wire(true).as_bytes())?;
    Ok(selection)
}

pub(super) fn command(args: &[OsString]) -> Result<()> {
    let ui = args.first().is_some_and(|arg| arg == "--ui");
    let args = &args[usize::from(ui)..];
    match args {
        [] => println!("{USAGE}"),
        [arg] if arg == "--help" => println!("{USAGE}"),
        [arg] if arg == "list" => println!("{}", presets().collect::<Vec<_>>().join("\n")),
        [arg, flags @ ..] if arg == "status" && (flags.is_empty() || flags == ["--json"]) => {
            let selection = Profile::load(&layout_storage::location("theme")?)?;
            if flags.is_empty() {
                print!(
                    "{}",
                    if ui {
                        selection.desktop_wire()
                    } else {
                        selection.wire(false)
                    }
                );
            } else {
                println!("{}", selection.json());
            }
        }
        _ => {
            let selection = update(&layout_storage::location("theme")?, args)?;
            if ui {
                print!("{}", selection.desktop_wire());
            } else if let Ok(mut channel) = open::desktop_channel(b'h', b"theme") {
                let _ = channel.read_exact(&mut [0]);
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn each_theme_section_survives_independent_application_and_invalid_input() -> Result<()> {
        let home = tempfile::tempdir()?;
        let path = home.path().join("theme");
        let args = |action: &str, preset: &str| [OsString::from(action), OsString::from(preset)];
        assert_eq!(Profile::load(&path)?, Profile::default());
        update(&path, &args("drawing", "midnight"))?;
        update(&path, &args("assets", "classic"))?;
        assert!(update(&path, &args("drawing", "../../classic")).is_err());
        assert_eq!(
            Profile::load(&path)?,
            Profile {
                drawing: "midnight",
                assets: "classic",
                ..Profile::default()
            }
        );
        let effect = ["effect", "glass", "on"].map(OsString::from);
        assert_eq!(update(&path, &effect)?.effects, 7);
        assert_eq!(update(&path, &args("apply", "studio"))?.effects, 7);
        assert_eq!(
            update(&path, &[OsString::from("reset")])?,
            Profile::default()
        );
        assert_eq!(
            update(&path, &args("apply", "classic"))?,
            Profile::default()
        );
        Ok(())
    }

    #[test]
    fn theme_defaults_and_user_order_are_resolved_at_display_time() -> Result<()> {
        let root = tempfile::tempdir()?;
        let path = root.path().join("theme");
        let set = |a: &[&str]| update(&path, &a.iter().map(OsString::from).collect::<Vec<_>>());
        for (theme, first) in [
            ("classic", "clock"),
            ("studio", "recent"),
            ("workbench", "plans"),
            ("midnight", "network"),
        ] {
            let profile = set(&["assets", theme])?;
            assert_eq!(profile.effective_order()[0], first);
            assert_eq!(profile.effective_order().len(), widgets().count());
            assert!(Profile::load(&path)?.order.is_empty());
            assert!(
                profile
                    .desktop_wire()
                    .ends_with(&format!("{}\n", profile.effective_order().join(",")))
            );
        }
        set(&["order", "device,clock"])?;
        set(&["widget", "agent", "off"])?;
        let studio = set(&["assets", "studio"])?;
        assert_eq!(
            &studio.effective_order()[..3],
            &["device", "clock", "recent"]
        );
        let automatic = set(&["order", "default"])?;
        assert_eq!(automatic.effective_order()[0], "recent");
        assert_eq!(automatic.widgets, studio.widgets);
        Ok(())
    }

    #[test]
    fn widget_changes_survive_palette_switches_and_reset_to_legacy_defaults() -> Result<()> {
        let home = tempfile::tempdir()?;
        let path = home.path().join("theme");
        layout_storage::save(&path, b"v1\tmidnight\tclassic\t7\n")?;
        assert_eq!(Profile::load(&path)?.widgets, default_widgets());
        let change =
            |parts: &[&str]| update(&path, &parts.iter().map(OsString::from).collect::<Vec<_>>());
        change(&["order", "plans,clock,network,device,agent,recent,clipboard"])?;
        assert!(change(&["order", "clock,clock"]).is_err());
        change(&["widget", "agent", "off"])?;
        change(&["widget", "clock", "off"])?;
        change(&["effect", "shadow", "off"])?;
        let profile = change(&["apply", "workbench"])?;
        assert_eq!(profile.drawing, "workbench");
        assert_eq!(profile.assets, "workbench");
        assert_eq!(profile.json()["widgets"]["agent"], false);
        assert_eq!(profile.json()["widgets"]["clock"], false);
        assert_eq!(profile.json()["widgets"]["network"], true);
        assert_eq!(profile.effects, 5);
        assert!(profile.order.starts_with("plans,clock,"));
        assert!(change(&["widget", "unknown", "off"]).is_err());
        assert_eq!(Profile::load(&path)?, profile);
        assert_eq!(profile.wire(false), "v1\tworkbench\tworkbench\t5\n");
        assert_eq!(change(&["reset"])?, Profile::default());
        Ok(())
    }
}
