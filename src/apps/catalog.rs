use super::{CATALOG_WINDOW, Category, Labels, Package, localized};
use crate::store::null_default;
use anyhow::{Context, Result};
use serde::{Deserialize, Serialize};
use std::{
    collections::BTreeMap,
    fs::File,
    io::{self, BufReader, BufWriter, Write},
    path::{Path, PathBuf},
};

pub(crate) struct Search(String);

impl Search {
    pub(crate) fn new(query: &str) -> Option<Self> {
        (query.len() <= 2048 && !query.chars().any(|c| c.is_control() && !c.is_whitespace())).then(
            || {
                Self(
                    query
                        .split_whitespace()
                        .collect::<Vec<_>>()
                        .join(" ")
                        .to_lowercase(),
                )
            },
        )
    }

    pub(crate) fn rank(&self, id: &str, name: &str, names: &Labels) -> Option<u8> {
        if self.0.is_empty() {
            return Some(0);
        }
        let display = name.to_lowercase();
        let other: Vec<_> = names
            .values()
            .filter(|value| value.as_str() != name)
            .map(|value| value.to_lowercase())
            .collect();
        if !self.0.split(' ').all(|word| {
            display.contains(word)
                || crate::workspace::daily::matches_alias(id, word)
                || id.contains(word)
                || other.iter().any(|name| name.contains(word))
        }) {
            return None;
        }
        Some(if display == self.0 {
            0
        } else if display.starts_with(&self.0) {
            1
        } else if display.contains(&self.0) {
            2
        } else if other.iter().any(|name| name.starts_with(&self.0)) {
            3
        } else {
            4
        })
    }
}

#[derive(Serialize)]
struct Entry<'a> {
    id: &'a str,
    name: &'a str,
    category: Category,
    installed: bool,
    revision: u32,
}

#[derive(Serialize)]
pub(crate) struct Page<'a> {
    apps: Vec<Entry<'a>>,
    next_offset: Option<usize>,
}

pub(crate) fn page<'a>(
    apps: &'a BTreeMap<String, Package>,
    locale: &str,
    query: &str,
    installed_only: bool,
    offset: usize,
) -> Result<Page<'a>> {
    filter_page(
        apps.iter().map(|(id, app)| {
            let manifest = &app.manifest;
            (
                &manifest.name,
                Entry {
                    id,
                    name: localized(&manifest.name, locale),
                    category: manifest.category(),
                    installed: app.installed,
                    revision: manifest.revision,
                },
            )
        }),
        query,
        installed_only,
        offset,
    )
}

fn filter_page<'a>(
    apps: impl Iterator<Item = (&'a Labels, Entry<'a>)>,
    query: &str,
    installed_only: bool,
    offset: usize,
) -> Result<Page<'a>> {
    let query = Search::new(query).context("應用程式搜尋文字無效或超過 2048 位元組")?;
    let mut hits = apps
        .filter_map(|(names, entry)| {
            ((entry.installed || !installed_only)
                && query.rank(entry.id, entry.name, names).is_some())
            .then_some(entry)
        })
        .skip(offset);
    let apps = hits.by_ref().take(CATALOG_WINDOW).collect();
    let next_offset = hits.next().map(|_| offset + CATALOG_WINDOW);
    Ok(Page { apps, next_offset })
}

// 沿用完整 Package 的反序列化與格式檢查，每讀完一個套件就釋放畫面、腳本與資料。
#[derive(Deserialize)]
#[serde(from = "Package")]
struct SavedEntry {
    names: Labels,
    category: Category,
    installed: bool,
    revision: u32,
}

impl From<Package> for SavedEntry {
    fn from(app: Package) -> Self {
        Self {
            category: app.manifest.category(),
            names: app.manifest.name,
            installed: app.installed,
            revision: app.manifest.revision,
        }
    }
}

#[derive(Deserialize)]
#[serde(rename_all = "PascalCase")]
struct SavedCatalog {
    #[serde(default)]
    language: String,
    #[serde(default, deserialize_with = "null_default")]
    apps: BTreeMap<String, SavedEntry>,
}

impl SavedCatalog {
    fn page(&self, query: &str, installed_only: bool, offset: usize) -> Result<Page<'_>> {
        filter_page(
            self.apps.iter().map(|(id, app)| {
                (
                    &app.names,
                    Entry {
                        id,
                        name: localized(&app.names, &self.language),
                        category: app.category,
                        installed: app.installed,
                        revision: app.revision,
                    },
                )
            }),
            query,
            installed_only,
            offset,
        )
    }
}

// 欄位順序與原本 JSON 物件一致。直接移入套件字串，避免額外建立整份 JSON 樹。
#[derive(Serialize)]
struct ExportEntry {
    category: Category,
    id: String,
    name: Labels,
    package: String,
    revision: u32,
    source: Option<String>,
}

pub fn export_bundled(root: &Path, output: impl Write) -> Result<()> {
    // 先完成全部驗證，讓損壞的套件不會留下只有一半的 JSON 清單。
    let apps = super::bundled_apps(root)?;
    let mut entries = Vec::with_capacity(apps.len());
    for (manifest, source) in apps {
        super::validate_manifest(&manifest)?;
        // 大型網頁的主體長度已知，預留少量 JSON 跳脫空間，避免多次擴容搬移。
        let capacity = match &manifest.view {
            Some(super::AppView::Web { html, script }) => {
                let bytes = html.len() + script.len();
                bytes + bytes / 16 + 512
            }
            _ => 512,
        };
        let mut package = Vec::with_capacity(capacity.min(super::MANIFEST_LIMIT));
        serde_json::to_writer_pretty(&mut package, &manifest)?;
        package.push(b'\n');
        anyhow::ensure!(package.len() <= super::MANIFEST_LIMIT, "invalid_manifest");
        let package = String::from_utf8(package)?;
        entries.push(ExportEntry {
            category: manifest.category(),
            id: manifest.id,
            name: manifest.name,
            package,
            revision: manifest.revision,
            source: source
                .map(|path| {
                    path.into_os_string()
                        .into_string()
                        .map_err(|_| anyhow::anyhow!("應用程式路徑須使用 UTF-8"))
                })
                .transpose()?,
        });
    }
    let mut out = BufWriter::with_capacity(64 * 1024, output);
    serde_json::to_writer(&mut out, &entries)?;
    out.flush()?;
    Ok(())
}

pub fn cli(mut args: impl Iterator<Item = String>) -> Result<()> {
    const USAGE: &str = "用法  agenticos --apps [--all] [--query 關鍵字] [--offset 索引] [--json] [--data-dir 目錄]";
    let (mut all, mut json, mut query, mut offset, mut directory) =
        (false, false, None, None, None);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--all" if !all => all = true,
            "--json" if !json => json = true,
            "--query" if query.is_none() => query = Some(args.next().context(USAGE)?),
            "--offset" if offset.is_none() => offset = Some(args.next().context(USAGE)?.parse()?),
            "--data-dir" if directory.is_none() => {
                directory = Some(PathBuf::from(args.next().context(USAGE)?))
            }
            "--help" | "-h" => {
                println!("{USAGE}");
                return Ok(());
            }
            _ => anyhow::bail!("{USAGE}"),
        }
    }
    let directory = match directory {
        Some(path) => path,
        None => crate::session::default_data_directory()?,
    };
    let path = directory.join("desktop.json");
    let snapshot: SavedCatalog = serde_json::from_reader(BufReader::new(
        File::open(&path).with_context(|| format!("無法開啟 {}", path.display()))?,
    ))?;
    let page = snapshot.page(
        query.as_deref().unwrap_or_default(),
        !all,
        offset.unwrap_or_default(),
    )?;
    let mut out = io::stdout().lock();
    if json {
        serde_json::to_writer(&mut out, &page)?;
        writeln!(out)?;
    } else {
        for entry in page.apps {
            writeln!(
                out,
                "{}\t{}\t{}\t{}",
                entry.id,
                entry.name,
                entry.revision,
                if entry.installed {
                    "已安裝"
                } else {
                    "可安裝"
                }
            )?;
        }
        if let Some(next) = page.next_offset {
            eprintln!("下一批可加上 --offset {next}");
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{Value, json};
    use std::fs;

    #[test]
    fn saved_pages_match_live_catalog() -> Result<()> {
        let mut packages = BTreeMap::new();
        for i in 0..87 {
            let id = format!("demo.app{i:02}");
            let app = serde_json::from_value::<Package>(json!({
                "Manifest":{"format":1,"id":id,"name":{"en":"Office","zh-TW":format!("測試 {i}")},
                    "fields":[],"actions":[],"view":{"type":"web","html":"<p>測試</p>","script":"run()"}},
                "Installed":i%3!=0,"RenderedView":{"type":"web","html":"<p>快取</p>"},
                "Values":{"memo":{"Text":"私人筆記"}}
            }))?;
            packages.insert(id, app);
        }
        let saved = json!({"Apps":packages,"Language":"zh-TW"});
        let catalog: SavedCatalog =
            serde_json::from_reader(serde_json::to_vec(&saved)?.as_slice())?;
        for (query, installed, offset) in [
            ("", false, 0),
            ("", true, 40),
            ("office", false, 80),
            ("測試 6", true, 0),
            ("私人筆記", false, 0),
            ("", false, 90),
        ] {
            let live = page(&packages, "zh-TW", query, installed, offset)?;
            let disk = catalog.page(query, installed, offset)?;
            assert_eq!(serde_json::to_vec(&live)?, serde_json::to_vec(&disk)?);
        }
        let mut malformed = saved;
        malformed["Apps"]["demo.app86"]["Manifest"]["view"]["html"] = json!(123);
        assert!(serde_json::from_value::<SavedCatalog>(malformed).is_err());
        let empty: SavedCatalog = serde_json::from_value(json!({"Apps":null}))?;
        assert!(empty.page("", false, 0)?.apps.is_empty());
        Ok(())
    }

    #[test]
    fn bundled_export_matches_pretty_packages_and_rejects_bad_files_before_writing() -> Result<()> {
        let root = tempfile::tempdir()?;
        let dir = root.path().join("apps");
        fs::create_dir(&dir)?;
        let sample = dir.join("test.aosapp");
        fs::write(&sample, include_bytes!("../../apps/calculator.aosapp"))?;
        let mut out = Vec::new();
        export_bundled(root.path(), &mut out)?;
        let exported: Vec<Value> = serde_json::from_slice(&out)?;
        let expected = super::super::bundled_apps(root.path())?;
        assert_eq!(expected.len(), exported.len());
        for ((manifest, source), entry) in expected.into_iter().zip(exported) {
            let serialized = serde_json::to_string_pretty(&manifest)? + "\n";
            assert!(super::super::parse(&serialized)? == manifest);
            assert_eq!(
                entry,
                json!({"id":manifest.id, "category":manifest.category(),
                "name":manifest.name, "source":source, "revision":manifest.revision, "package":serialized})
            );
        }
        fs::write(&sample, b"{}")?;
        out.clear();
        assert!(export_bundled(root.path(), &mut out).is_err());
        assert!(out.is_empty());
        Ok(())
    }
}
