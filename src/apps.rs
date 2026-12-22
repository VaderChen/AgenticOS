use crate::store::{Desktop, null_default};
use anyhow::{Context, Result, bail, ensure};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{
    collections::{BTreeMap, BTreeSet},
    fs,
    path::{Path, PathBuf},
};
pub(crate) mod actions;
pub mod inspection;
pub mod catalog;

type Labels = BTreeMap<String, String>;
pub(crate) const DOCK_APP_LIMIT: usize = 6;
pub(crate) const CATALOG_WINDOW: usize = 40;
pub const MANIFEST_LIMIT: usize = 64 * 1024 * 1024;
pub(crate) const WEB_SCRIPT_LIMIT: usize = MANIFEST_LIMIT;

pub(crate) fn builtin_manifests() -> Result<Vec<Manifest>> {
    let mut manifests = crate::games::bundled()?;
    for &id in crate::agent::local_tools::APPS {
        manifests.push(crate::agent::local_tools::manifest(id)?);
    }
    manifests.push(crate::table_tools::manifest()?);
    manifests.push(crate::codec::manifest()?);
    manifests.push(crate::json_tools::manifest()?);
    manifests.push(crate::document_editor::manifest()?);
    for id in [crate::workbench_apps::PAINT, crate::workbench_apps::MAIL, crate::workbench_apps::CONTACTS, crate::workbench_apps::TASKS,
               crate::workbench_apps::DAYBOOK, crate::workbench_apps::SHOPPING, crate::workbench_apps::PACKING, crate::workbench_apps::OCCASIONS, crate::workbench_apps::HABITS, crate::workbench_apps::LENDING, crate::workbench_apps::INVENTORY, crate::workbench_apps::CALENDAR,
               crate::workbench_apps::WEATHER, crate::workbench_apps::MATTER, crate::workbench_apps::SPATIAL_AUDIO,
               crate::workbench_apps::SPREADSHEET, crate::workbench_apps::OFFICE,
               crate::workbench_apps::PRESENTATIONS, crate::workbench_apps::OFFICE_SUITE] {
        manifests.push(crate::workbench_apps::manifest(id)?);
    }
    Ok(manifests)
}

pub fn bundled_apps(root: &Path) -> Result<Vec<(Manifest, Option<PathBuf>)>> {
    let mut manifests: Vec<_> = builtin_manifests()?.into_iter().map(|m| (m, None)).collect();
    for entry in fs::read_dir(root.join("apps"))? {
        let path = Path::new("apps").join(entry?.file_name());
        if path.extension().is_some_and(|ext| ext == "aosapp") {
            manifests.push((parse(&fs::read_to_string(root.join(&path))?)?, Some(path)));
        }
    }
    manifests.sort_unstable_by(|(first, _), (second, _)| first.id.cmp(&second.id));
    ensure!(
        manifests.windows(2).all(|pair| pair[0].0.id != pair[1].0.id),
        "已有相同識別碼的內建應用程式"
    );
    Ok(manifests)
}

#[derive(Clone, Copy, Debug, Deserialize, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Category {
    Productivity,
    Utilities,
    Development,
    Media,
    Games,
    Other,
}

impl Category {
    pub(crate) const ALL: [Self; 6] = [
        Self::Productivity, Self::Utilities, Self::Development, Self::Media, Self::Games, Self::Other,
    ];
}
pub fn localized<'a>(labels: &'a BTreeMap<String, String>, language: &str) -> &'a str {
    labels
        .get(language)
        .or_else(|| labels.get("en"))
        .map(String::as_str)
        .unwrap_or_default()
}
impl Manifest {
    pub fn category(&self) -> Category {
        self.category.unwrap_or(match self.id.as_str() {
            "studio.notebook" => Category::Productivity,
            "system.calculator" => Category::Utilities,
            "system.solid" | "studio.counter" | "samples.system-ai" | "samples.hello-web" => Category::Development,
            "games.gomoku" | "games.go" | "games.minesweeper" | "games.starlight" | "games.tide" => Category::Games,
            _ => Category::Other,
        })
    }

    pub(crate) fn updates_bundled_view(&self, old: &Self) -> Result<bool> {
        let (Some(previous), Some(next)) = (&old.view, &self.view) else {
            return Ok(false);
        };
        let digest = |view: &AppView| -> Result<String> {
            Ok(format!("{:x}", Sha256::digest(serde_json::to_vec(view)?)))
        };
        let revision = format!("{}\t{}\t{}", self.id, digest(previous)?, digest(next)?);
        if !include_str!("../apps/bundled-view-updates.tsv")
            .lines()
            .any(|line| line == revision)
        {
            return Ok(false);
        }
        let mut comparable = self.clone();
        comparable.view.clone_from(&old.view);
        Ok(comparable.extends_translations(old))
    }

    pub fn extends_translations(&self, old: &Self) -> bool {
        let mut comparable = self.clone();
        comparable
            .name
            .retain(|code, _| old.name.contains_key(code));
        for (new, previous) in comparable.fields.iter_mut().zip(&old.fields) {
            new.label
                .retain(|code, _| previous.label.contains_key(code));
        }
        for (new, previous) in comparable.actions.iter_mut().zip(&old.actions) {
            new.label
                .retain(|code, _| previous.label.contains_key(code));
        }
        comparable == *old
    }
}
#[derive(PartialEq, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Field {
    pub id: String,
    pub kind: String,
    pub label: Labels,
}
#[derive(PartialEq, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Action {
    pub id: String,
    pub label: Labels,
    pub op: String,
    pub target: String,
    #[serde(default)]
    pub value: String,
}
#[derive(PartialEq, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Manifest {
    pub format: u32,
    #[serde(default = "first_revision")]
    pub revision: u32,
    pub id: String,
    pub name: Labels,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub category: Option<Category>,
    pub fields: Vec<Field>,
    pub actions: Vec<Action>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub view: Option<AppView>,
}

fn first_revision() -> u32 {
    1
}

#[derive(PartialEq, Clone, Deserialize, Serialize)]
#[serde(tag = "type", rename_all = "lowercase", deny_unknown_fields)]
pub enum AppView {
    Web {
        html: String,
        #[serde(default)]
        script: String,
    },
    Vulkan {
        vertices: Vec<[f32; 6]>,
    },
    System {
        panel: SystemPanel,
    },
}
#[derive(PartialEq, Clone, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum SystemPanel {
    Freshwater,
    Marine,
    Video,
    Player,
    Netflix,
    Spotify,
    Yourdesk,
    #[serde(rename = "vnc-share")]
    VncShare,
    #[serde(rename = "vnc-viewer")]
    VncViewer,
}

pub(crate) const FRESHWATER_ID: &str = "media.aquarium-freshwater";
pub(crate) const MARINE_ID: &str = "media.aquarium-marine";
pub(crate) const H3_VIDEO_ID: &str = "media.h3-video";
pub(crate) const MEDIA_PLAYER_ID: &str = "media.player";
pub(crate) const NETFLIX_ID: &str = "media.netflix";
pub(crate) const SPOTIFY_ID: &str = "media.spotify";
pub(crate) const YOURDESK_ID: &str = "utilities.yourdesk";
pub(crate) const VNC_SHARE_ID: &str = "utilities.vnc-share";
pub(crate) const VNC_VIEWER_ID: &str = "utilities.vnc-viewer";

impl SystemPanel {
    pub(crate) fn app_id(&self) -> &'static str {
        match self {
            Self::Freshwater => FRESHWATER_ID,
            Self::Marine => MARINE_ID,
            Self::Video => H3_VIDEO_ID,
            Self::Player => MEDIA_PLAYER_ID,
            Self::Netflix => NETFLIX_ID,
            Self::Spotify => SPOTIFY_ID,
            Self::Yourdesk => YOURDESK_ID,
            Self::VncShare => VNC_SHARE_ID,
            Self::VncViewer => VNC_VIEWER_ID,
        }
    }
}

impl AppView {
    pub fn validate(&self) -> Result<()> {
        match self {
            Self::Web { html, script } => ensure!(
                !html.trim().is_empty()
                    && html.len() <= MANIFEST_LIMIT
                    && script.len() <= WEB_SCRIPT_LIMIT
                    && !html.contains('\0')
                    && !script.contains('\0'),
                "invalid_webview"
            ),
            Self::Vulkan { vertices } => {
                ensure!(
                    (3..=384).contains(&vertices.len())
                        && vertices.len().is_multiple_of(3)
                        && vertices
                            .iter()
                            .all(|v| v[..2].iter().all(|n| (-1.0..=1.0).contains(n))
                                && v[2..].iter().all(|n| (0.0..=1.0).contains(n))),
                    "invalid_scene"
                );
            }
            Self::System { .. } => {}
        }
        Ok(())
    }
}
#[derive(Default, Clone, Deserialize, Serialize)]
#[serde(default, rename_all = "PascalCase")]
pub struct FieldValue {
    pub text: String,
    pub number: i64,
    #[serde(deserialize_with = "null_default")]
    pub list: Vec<String>,
}
#[derive(Clone, Deserialize, Serialize)]
#[serde(rename_all = "PascalCase")]
pub struct Package {
    pub manifest: Manifest,
    pub installed: bool,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub native: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub rendered_view: Option<AppView>,
    #[serde(default, deserialize_with = "null_default")]
    pub values: BTreeMap<String, FieldValue>,
}
pub fn valid_id(id: &str) -> bool {
    id.len() <= 48
        && id.as_bytes().first().is_some_and(u8::is_ascii_lowercase)
        && id
            .bytes()
            .all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b"_.-".contains(&b))
}
fn labels_valid(labels: &Labels) -> bool {
    labels.contains_key("en")
        && labels.contains_key("zh-TW")
        && labels.values().all(|s| {
            !s.trim().is_empty() && s.chars().count() <= 40 && !s.chars().any(char::is_control)
        })
}
fn number(s: &str) -> Result<i64> {
    let digits = s.strip_prefix('-').unwrap_or(s);
    ensure!(
        (1..=12).contains(&digits.len()) && digits.bytes().all(|x| x.is_ascii_digit()),
        "invalid_number"
    );
    Ok(s.parse()?)
}
pub fn parse(raw: &str) -> Result<Manifest> {
    ensure!(raw.len() <= MANIFEST_LIMIT, "invalid_manifest");
    let m: Manifest = serde_json::from_str(raw).context("invalid_manifest")?;
    ensure!(
        m.format == 1
            && m.revision > 0
            && valid_id(&m.id)
            && labels_valid(&m.name)
            && m.fields.len() <= 12
            && m.actions.len() <= 12
            && (m.view.is_some() || (!m.fields.is_empty() && !m.actions.is_empty())),
        "invalid_manifest"
    );
    if let Some(view) = &m.view {
        view.validate()?;
        if let AppView::System { panel } = view {
            ensure!(
                m.id == panel.app_id() && m.fields.is_empty() && m.actions.is_empty(),
                "invalid_manifest"
            );
        }
    }
    let mut fields = BTreeMap::new();
    for f in &m.fields {
        ensure!(
            valid_id(&f.id)
                && labels_valid(&f.label)
                && matches!(f.kind.as_str(), "number" | "text" | "list")
                && fields.insert(&f.id, f.kind.as_str()).is_none(),
            "invalid_manifest"
        );
    }
    let mut actions = BTreeSet::new();
    for a in &m.actions {
        ensure!(
            valid_id(&a.id)
                && actions.insert(&a.id)
                && labels_valid(&a.label)
                && a.value.len() <= 256,
            "invalid_manifest"
        );
        let kind = fields.get(&a.target).context("invalid_manifest")?;
        let allowed = matches!(
            (*kind, a.op.as_str()),
            ("number", "add" | "set" | "clear")
                | ("text", "set" | "clear")
                | ("list", "append" | "pop" | "clear")
        );
        ensure!(allowed, "invalid_manifest");
        if matches!(a.op.as_str(), "clear" | "pop") {
            ensure!(a.value.is_empty(), "invalid_manifest");
        } else if *kind == "number" && a.value != "$input" {
            number(&a.value).context("invalid_manifest")?;
        }
    }
    Ok(m)
}
impl Desktop {
    pub fn design(&mut self, m: Manifest) -> Result<String> {
        let id = m.id.clone();
        if let Some(old) = self.apps.get_mut(&id) {
            if old.manifest == m {
                return Ok(id);
            }
            if let Some(reason) = old.upgrade_conflict(&m) {
                anyhow::bail!(reason);
            }
            old.manifest = m;
            old.rendered_view = None;
        } else {
            self.apps.insert(
                id.clone(),
                Package {
                    manifest: m,
                    installed: false,
                    native: None,
                    rendered_view: None,
                    values: BTreeMap::new(),
                },
            );
        }
        Ok(id)
    }
    pub fn install(&mut self, id: &str, status: bool) -> Result<()> {
        self.apps.get_mut(id).context("unknown_package")?.installed = status;
        if !status {
            self.dock_apps.retain(|pinned| pinned != id);
        }
        Ok(())
    }

    pub(crate) fn set_dock_pin(&mut self, id: &str, pin: bool) -> Result<()> {
        ensure!(valid_id(id), crate::fault("app_error"));
        if !pin {
            self.dock_apps.retain(|pinned| pinned != id);
            return Ok(());
        }
        ensure!(
            self.apps.get(id).is_some_and(|package| package.installed),
            crate::fault("app_error")
        );
        self.dock_apps.retain(|pinned| {
            self.apps
                .get(pinned)
                .is_some_and(|package| package.installed)
        });
        if !self.dock_apps.iter().any(|pinned| pinned == id) {
            ensure!(
                self.dock_apps.len() < DOCK_APP_LIMIT,
                crate::fault("dock_full")
            );
            self.dock_apps.push(id.into());
        }
        Ok(())
    }

    pub(crate) fn move_dock_pin(&mut self, id: &str, anchor: &str, after: bool) -> Result<()> {
        ensure!(id != anchor, crate::fault("app_error"));
        let locate = |name: &str| {
            self.apps
                .get(name)
                .filter(|package| package.installed)
                .and_then(|_| self.dock_apps.iter().position(|pinned| pinned == name))
                .ok_or_else(|| crate::fault("app_error"))
        };
        let source = locate(id)?;
        let target = locate(anchor)?;
        let destination = target - usize::from(source < target) + usize::from(after);
        if source != destination {
            let pinned = self.dock_apps.remove(source);
            self.dock_apps.insert(destination, pinned);
        }
        Ok(())
    }
}
impl Package {
    pub(crate) fn upgrade_conflict(&self, next: &Manifest) -> Option<&'static str> {
        if self.native.is_some() || next.revision <= self.manifest.revision {
            return Some("package_id_in_use");
        }
        // 欄位值依 ID 保存。含資料的欄位須沿用原型別，直到有明確的資料移轉。
        for field in &self.manifest.fields {
            if self.values.contains_key(&field.id)
                && !next.fields.iter().any(|n| n.id == field.id && n.kind == field.kind)
            {
                return Some("incompatible_app_fields");
            }
        }
        None
    }

    pub fn display(&self, f: &Field) -> String {
        let default = FieldValue::default();
        let v = self.values.get(&f.id).unwrap_or(&default);
        match f.kind.as_str() {
            "number" => v.number.to_string(),
            "list" => {
                // 保留最新的完整列，避免為單一桌面封包組裝整份清單。
                use std::fmt::Write;
                let label = f.label.values().map(String::len).max().unwrap_or_default();
                let limit = crate::wire::payload_limit(b'w').saturating_sub(label + 1);
                let mut start = v.list.len();
                let mut size = 0;
                for (i, row) in v.list.iter().enumerate().rev() {
                    let length = (i + 1).ilog10() as usize + 3 + row.len() + usize::from(size > 0);
                    if size + length + usize::from(i > 0) * "…\n".len() > limit {
                        break;
                    }
                    start = i;
                    size += length;
                }
                let mut text = String::with_capacity(size + "…\n".len());
                if start > 0 { text.push('…'); }
                for (i, row) in v.list.iter().enumerate().skip(start) {
                    if !text.is_empty() { text.push('\n'); }
                    write!(text, "{}. {}", i + 1, row).unwrap();
                }
                text
            }
            _ => v.text.clone(),
        }
    }
    pub fn invoke(&mut self, id: &str, input: &str) -> Result<bool> {
        ensure!(self.installed, "not_installed");
        let a = self
            .manifest
            .actions
            .iter()
            .find(|a| a.id == id)
            .context("unknown_action")?;
        let kind = &self
            .manifest
            .fields
            .iter()
            .find(|f| f.id == a.target)
            .context("unknown_field")?
            .kind;
        let uses_input = a.value == "$input";
        let value = if uses_input { input } else { &a.value };
        ensure!(value.len() <= 2048, "input_too_long");
        ensure!(!value.contains('\0'), "invalid_input");
        // 驗證失敗時不能把暫存的空欄位寫入桌面。
        let mut initial = FieldValue::default();
        let v = self.values.get_mut(&a.target).unwrap_or(&mut initial);
        match (kind.as_str(), a.op.as_str()) {
            (_, "clear") => *v = FieldValue::default(),
            ("list", "pop") => {
                v.list.pop();
            }
            ("list", "append") => {
                ensure!(
                    !value.trim().is_empty() && v.list.len() < 1000,
                    "invalid_input"
                );
                v.list.push(value.into());
            }
            ("number", "add" | "set") => {
                let mut n = number(value)?;
                if a.op == "add" {
                    n = n.checked_add(v.number).context("number_range")?;
                }
                ensure!((-999999999999..=999999999999).contains(&n), "number_range");
                v.number = n;
            }
            ("text", "set") => v.text = value.into(),
            _ => bail!("unknown_action"),
        }
        self.values.entry(a.target.clone()).or_insert(initial);
        Ok(uses_input)
    }
}
