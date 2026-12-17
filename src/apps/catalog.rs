use super::{CATALOG_WINDOW, Category, Labels, Package, localized};
use crate::store::null_default;
use anyhow::{Context, Result};
use serde::{Deserialize, Serialize};
use std::{
    collections::BTreeMap,
    fs::File,
    io::{self, BufReader, Write},
    path::PathBuf,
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
                || (id == crate::daily::ID && crate::daily::aliases().iter().any(|s| s.contains(word)))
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
    let query = Search::new(query).context("應用程式搜尋文字無效或超過 2048 位元組")?;
    let mut hits = apps
        .iter()
        .filter_map(|(id, app)| {
            let name = localized(&app.manifest.name, locale);
            if (installed_only && !app.installed)
                || query.rank(id, name, &app.manifest.name).is_none()
            {
                return None;
            }
            Some(Entry {
                id,
                name,
                category: app.manifest.category(),
                installed: app.installed,
                revision: app.manifest.revision,
            })
        })
        .skip(offset);
    let apps = hits.by_ref().take(CATALOG_WINDOW).collect();
    let next_offset = hits.next().map(|_| offset + CATALOG_WINDOW);
    Ok(Page { apps, next_offset })
}

#[derive(Deserialize)]
#[serde(rename_all = "PascalCase")]
struct SavedCatalog {
    #[serde(default)]
    language: String,
    #[serde(default, deserialize_with = "null_default")]
    apps: BTreeMap<String, Package>,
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
    let page = page(
        &snapshot.apps,
        &snapshot.language,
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
