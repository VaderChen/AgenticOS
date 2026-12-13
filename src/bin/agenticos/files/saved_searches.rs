//! 以本機檔案帳號保存搜尋條件，開啟時重新執行掃描。
use super::{favorites, hex, label, search};
use serde::{Deserialize, Serialize};
use std::{
    collections::HashSet,
    ffi::OsStr,
    fs::{self, File},
    io::{self, ErrorKind, Read, Write},
    path::{Path, PathBuf},
};

const DB: &str = "file-searches.json";
const FILE_LIMIT: usize = 1024 * 1024;
const NAME_LIMIT: usize = 96;

#[derive(Clone, Copy, Deserialize, Eq, PartialEq, Serialize)]
#[serde(rename_all = "lowercase")]
enum Mode {
    Name,
    Content,
    Criteria,
    #[serde(rename = "content-case")]
    ContentCase,
    #[serde(rename = "content-regex")]
    ContentRegex,
    #[serde(rename = "content-regex-case")]
    ContentRegexCase,
    #[serde(rename = "content-word")]
    ContentWord,
    #[serde(rename = "content-word-case")]
    ContentWordCase,
}

impl Mode {
    fn label(self) -> &'static str {
        match self {
            Self::Name => "name",
            Self::Criteria => "criteria",
            mode => mode.text_mode().expect("內容搜尋模式").key(),
        }
    }

    fn text_mode(self) -> Option<search::TextMode> {
        match self {
            Self::Name | Self::Criteria => None,
            Self::Content => Some(search::TextMode::Folded),
            Self::ContentCase => Some(search::TextMode::Exact),
            Self::ContentRegex => Some(search::TextMode::Regex),
            Self::ContentRegexCase => Some(search::TextMode::RegexExact),
            Self::ContentWord => Some(search::TextMode::Word),
            Self::ContentWordCase => Some(search::TextMode::WordExact),
        }
    }
}

#[derive(Deserialize, Eq, PartialEq, Serialize)]
#[serde(deny_unknown_fields)]
struct Preset {
    name: String,
    mode: Mode,
    scope: String,
    query: String,
    hidden: bool,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    filter: Option<String>,
}

#[derive(Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Database {
    version: u8,
    searches: Vec<Preset>,
}

fn name(value: &OsStr) -> io::Result<&str> {
    value
        .to_str()
        .map(str::trim)
        .filter(|s| valid_text(s, NAME_LIMIT))
        .ok_or(ErrorKind::InvalidInput.into())
}

fn valid_text(s: &str, limit: usize) -> bool {
    !s.trim().is_empty() && s.len() <= limit && !s.chars().any(char::is_control)
}

impl Preset {
    fn path(&self) -> io::Result<PathBuf> {
        favorites::decode(&self.scope).ok_or(ErrorKind::InvalidData.into())
    }
}

fn load(path: &Path) -> io::Result<Database> {
    let mut data = Vec::new();
    match favorites::open_regular(path, false) {
        Ok(file) => {
            file.take((FILE_LIMIT + 1) as u64).read_to_end(&mut data)?;
        }
        Err(err) if err.kind() == ErrorKind::NotFound => {
            return Ok(Database {
                version: 1,
                searches: Vec::new(),
            });
        }
        Err(err) => return Err(err),
    }
    if data.len() > FILE_LIMIT {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let db: Database = serde_json::from_slice(&data).map_err(|_| ErrorKind::InvalidData)?;
    let mut names = HashSet::new();
    if db.version != 1
        || db.searches.len() > favorites::ITEM_LIMIT
        || db.searches.iter().any(|preset| {
            !valid_text(&preset.name, NAME_LIMIT)
                || preset.name.trim() != preset.name
                || !names.insert(preset.name.as_str())
                || !valid_text(&preset.query, favorites::PATH_LIMIT - 1)
                || preset.path().is_err()
                || preset.filter.as_ref().is_some_and(|filter| {
                    preset.mode.text_mode().is_none() || search::Criteria::for_content(OsStr::new(filter)).is_err()
                })
                || (preset.mode == Mode::Criteria
                    && search::Criteria::parse(OsStr::new(&preset.query)).is_err())
        })
    {
        return Err(ErrorKind::InvalidData.into());
    }
    Ok(db)
}

fn store(path: &Path, db: &Database) -> io::Result<()> {
    let dir = path.parent().ok_or(ErrorKind::InvalidInput)?;
    let mut pending = tempfile::NamedTempFile::new_in(dir)?;
    serde_json::to_writer(&mut pending, db).map_err(io::Error::other)?;
    pending.as_file().sync_all()?;
    pending.persist(path).map_err(|err| err.error)?;
    File::open(dir)?.sync_all()
}

fn add_to(dir: &Path, preset: Preset) -> io::Result<()> {
    favorites::with_lock(dir, DB, |path| {
        let mut db = load(path)?;
        if let Some(old) = db.searches.iter().find(|old| old.name == preset.name) {
            return if old == &preset {
                Ok(())
            } else {
                Err(ErrorKind::AlreadyExists.into())
            };
        }
        if db.searches.len() >= favorites::ITEM_LIMIT {
            return Err(ErrorKind::FileTooLarge.into());
        }
        db.searches.push(preset);
        db.searches.sort_unstable_by(|a, b| a.name.cmp(&b.name));
        store(path, &db)
    })
}

pub(super) fn add(
    title: &OsStr,
    mode: &OsStr,
    root: &Path,
    query: &OsStr,
    visibility: &OsStr,
    filter: Option<&OsStr>,
) -> io::Result<()> {
    let title = name(title)?;
    let query = query
        .to_str()
        .filter(|s| valid_text(s, favorites::PATH_LIMIT - 1))
        .ok_or(ErrorKind::InvalidInput)?;
    let mode = match mode.to_str() {
        Some("name") => Mode::Name,
        Some("criteria") => {
            search::Criteria::parse(OsStr::new(query))?;
            Mode::Criteria
        }
        _ => {
            let mode = search::TextMode::from_key(mode).ok_or(ErrorKind::InvalidInput)?;
            search::TextQuery::compile(OsStr::new(query), mode)?;
            match mode {
                search::TextMode::Folded => Mode::Content,
                search::TextMode::Exact => Mode::ContentCase,
                search::TextMode::Regex => Mode::ContentRegex,
                search::TextMode::RegexExact => Mode::ContentRegexCase,
                search::TextMode::Word => Mode::ContentWord,
                search::TextMode::WordExact => Mode::ContentWordCase,
            }
        }
    };
    if let Some(filter) = filter {
        if mode.text_mode().is_none() { return Err(ErrorKind::InvalidInput.into()); }
        search::Criteria::for_content(filter)?;
    }
    let hidden = match visibility.to_str() {
        Some("visible") => false,
        Some("all") => true,
        _ => return Err(ErrorKind::InvalidInput.into()),
    };
    let root = fs::canonicalize(root)?;
    if root.as_os_str().len() >= favorites::PATH_LIMIT {
        return Err(ErrorKind::InvalidInput.into());
    }
    fs::read_dir(&root)?;
    add_to(
        &favorites::config_dir()?,
        Preset {
            name: title.to_owned(),
            mode,
            scope: hex(root.as_os_str()),
            query: query.to_owned(),
            hidden,
            filter: filter.map(|filter| filter.to_string_lossy().into_owned()),
        },
    )
}

pub(super) fn remove(title: &OsStr) -> io::Result<()> {
    let title = name(title)?;
    favorites::with_lock(&favorites::config_dir()?, DB, |path| {
        let mut db = load(path)?;
        let before = db.searches.len();
        db.searches.retain(|preset| preset.name != title);
        if db.searches.len() == before {
            return Ok(());
        }
        store(path, &db)
    })
}

fn scope_label(path: &Path) -> String {
    let display = label(path.as_os_str());
    let mut chars = display.chars();
    let mut short: String = chars.by_ref().take(64).collect();
    if chars.next().is_some() {
        short.push('…');
    }
    short
}

pub(super) fn list(out: &mut impl Write, ui: bool) -> io::Result<()> {
    let db = load(&favorites::config_dir()?.join(DB))?;
    if ui {
        writeln!(out, "L")?;
    }
    for preset in db.searches {
        let path = preset.path()?;
        let scope = if ui {
            scope_label(&path)
        } else {
            label(path.as_os_str())
        };
        writeln!(out, "{}\t{}\t{}", preset.name, preset.mode.label(), scope)?;
    }
    Ok(())
}

pub(super) fn run(title: &OsStr, out: &mut impl Write, ui: bool) -> io::Result<()> {
    let title = name(title)?;
    let db = load(&favorites::config_dir()?.join(DB))?;
    let preset = db
        .searches
        .iter()
        .find(|preset| preset.name == title)
        .ok_or(ErrorKind::NotFound)?;
    let path = preset.path()?;
    let query = OsStr::new(&preset.query);
    let text_query = preset.mode.text_mode()
        .map(|mode| search::TextQuery::compile(query, mode))
        .transpose()?;
    let criteria = preset.filter.as_deref().map(|filter| search::Criteria::for_content(OsStr::new(filter))).transpose()?;
    if ui {
        writeln!(
            out,
            "G\t{}\t{}\t{}\t{}\t{}",
            preset.mode.label(),
            u8::from(preset.hidden),
            preset.scope,
            hex(query),
            scope_label(&path)
        )?;
        if let Some(filter) = &preset.filter {
            writeln!(out, "F\t{}", hex(OsStr::new(filter)))?;
        }
        out.flush()?;
    }
    let output = if ui { search::Output::Desktop } else { search::Output::Terminal };
    match preset.mode {
        Mode::Name => search::name(&path, query, !preset.hidden, output, None, out),
        Mode::Criteria => search::filtered(
            &path,
            query,
            !preset.hidden,
            output,
            None,
            out,
        ),
        _ => search::content(
            &path,
            text_query.as_ref().expect("內容搜尋模式"),
            criteria.as_ref(),
            !preset.hidden,
            output,
            None,
            out,
        ),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::{ffi::OsStrExt, fs::PermissionsExt};

    fn preset(name: &str, folder: &Path, query: &str) -> Preset {
        Preset {
            name: name.to_owned(),
            mode: Mode::Content,
            scope: hex(folder.as_os_str()),
            query: query.to_owned(),
            hidden: false,
            filter: None,
        }
    }

    #[test]
    fn concurrent_saves_keep_both_presets_and_raw_scope() -> io::Result<()> {
        let tmp = tempfile::tempdir()?;
        let root = tmp.path().join(OsStr::from_bytes(b"folder-\xff"));
        let dir = tmp.path().join("config");
        std::thread::scope(|scope| {
            let first = scope.spawn(|| add_to(&dir, preset("一", &root, "alpha")));
            add_to(&dir, preset("二", &root, "beta"))?;
            first.join().unwrap()
        })?;
        add_to(&dir, preset("一", &root, "alpha"))?;
        assert_eq!(
            add_to(&dir, preset("一", &root, "different"))
                .unwrap_err()
                .kind(),
            ErrorKind::AlreadyExists
        );
        let db = load(&dir.join(DB))?;
        assert_eq!(db.searches.len(), 2);
        assert_eq!(db.searches[0].path()?, root);
        assert_eq!(
            fs::metadata(dir.join(DB))?.permissions().mode() & 0o777,
            0o600
        );
        Ok(())
    }
}
