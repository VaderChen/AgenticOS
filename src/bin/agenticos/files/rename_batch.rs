use super::{hex, label, rename_undo, validate_batch_names, write_batch};
use chrono::{DateTime, Datelike, Local};
use rustix::{
    fs::{self, AtFlags, FileType, RenameFlags, Stat},
    io::Errno,
};
use sha2::{Digest, Sha256};
use std::{
    collections::HashMap,
    ffi::{OsStr, OsString},
    io::{self, ErrorKind, Write},
    os::unix::ffi::{OsStrExt, OsStringExt},
    path::Path,
};

enum Rule<'a> {
    Date {
        created: bool,
        pattern: &'static str,
        separator: &'a [u8],
        before: bool,
    },
    Extension(&'a [u8]),
    StripPrefix(&'a [u8]),
    StripSuffix(&'a [u8]),
    Prefix(&'a [u8]),
    Suffix(&'a [u8]),
    Replace(&'a [u8], &'a [u8]),
    Number {
        base: &'a [u8],
        separator: &'a [u8],
        start: u64,
        digits: usize,
        before: bool,
    },
}

impl<'a> Rule<'a> {
    fn parse(args: &'a [OsString]) -> io::Result<(Self, &'a [OsString])> {
        let invalid = || io::Error::new(ErrorKind::InvalidInput, "批次更名規則無效");
        let fragment = |part: &'a OsStr| {
            let bytes = part.as_bytes();
            (bytes.len() <= 255 && !bytes.contains(&b'/') && !bytes.contains(&0))
                .then_some(bytes)
                .ok_or_else(invalid)
        };
        let [kind, first, rest @ ..] = args else {
            return Err(invalid());
        };
        let first = fragment(first)?;
        let before = |position: &OsStr| match position.to_str() {
            Some("before") => Ok(true),
            Some("after") => Ok(false),
            _ => Err(invalid()),
        };
        if first.is_empty() && kind != "number" && kind != "number-with" && kind != "extension" {
            return Err(invalid());
        }
        match (kind.to_str(), rest) {
            (Some("date"), [format, position, separator, names @ ..]) => {
                let created = match first {
                    b"modified" => false,
                    b"created" => true,
                    _ => return Err(invalid()),
                };
                let pattern = match format.to_str() {
                    Some("iso") => "%Y-%m-%d",
                    Some("compact") => "%Y%m%d",
                    Some("datetime") => "%Y-%m-%d_%H%M%S",
                    _ => return Err(invalid()),
                };
                Ok((
                    Self::Date {
                        created,
                        pattern,
                        separator: fragment(separator)?,
                        before: before(position)?,
                    },
                    names,
                ))
            }
            (Some("extension"), _) => {
                let ext = first.strip_prefix(b".").unwrap_or(first);
                if (!first.is_empty() && ext.is_empty())
                    || ext.contains(&b'.')
                    || std::str::from_utf8(ext).map_or(true, |s| {
                        s.chars().any(|c| c.is_control() || c.is_whitespace())
                    })
                {
                    return Err(invalid());
                }
                Ok((Self::Extension(ext), rest))
            }
            (Some("strip_prefix"), _) => Ok((Self::StripPrefix(first), rest)),
            (Some("strip_suffix"), _) => Ok((Self::StripSuffix(first), rest)),
            (Some("prefix"), _) => Ok((Self::Prefix(first), rest)),
            (Some("suffix"), _) => Ok((Self::Suffix(first), rest)),
            (Some("replace"), [replacement, names @ ..]) => {
                Ok((Self::Replace(first, fragment(replacement)?), names))
            }
            (Some("number" | "number-with"), [start, position, rest @ ..]) => {
                let (separator, names) = if kind == "number-with" {
                    let (separator, names) = rest.split_first().ok_or_else(invalid)?;
                    (fragment(separator)?, names)
                } else {
                    (b"-".as_slice(), rest)
                };
                let start = start
                    .to_str()
                    .filter(|n| n.len() <= 10 && n.bytes().all(|digit| digit.is_ascii_digit()))
                    .ok_or_else(invalid)?;
                Ok((
                    Self::Number {
                        base: first,
                        separator,
                        start: start.parse().map_err(|_| invalid())?,
                        digits: start.len(),
                        before: before(position)?,
                    },
                    names,
                ))
            }
            _ => Err(invalid()),
        }
    }

    fn name(
        &self,
        dir: &impl std::os::fd::AsFd,
        old: &OsStr,
        stat: &Stat,
        index: usize,
    ) -> Result<OsString, State> {
        let kind = FileType::from_raw_mode(stat.st_mode);
        let path = Path::new(old);
        let stem = if kind == FileType::Directory {
            old
        } else {
            path.file_stem().ok_or(State::Invalid)?
        }
        .as_bytes();
        let mut tail = &old.as_bytes()[stem.len()..];
        let mut name = Vec::with_capacity(old.len());
        match *self {
            Self::Date {
                created,
                pattern,
                separator,
                before,
            } => {
                if kind != FileType::RegularFile {
                    return Ok(old.to_owned());
                }
                let seconds = if created {
                    // 釘住同一個檔案查詢出生時間，不跟隨連結，也不以狀態變動時間替代。
                    let fd = fs::openat(
                        dir,
                        old,
                        fs::OFlags::PATH | fs::OFlags::NOFOLLOW,
                        fs::Mode::empty(),
                    )
                    .map_err(|_| State::DateUnavailable)?;
                    let pinned = fs::fstat(&fd).map_err(|_| State::DateUnavailable)?;
                    if pinned.st_dev != stat.st_dev || pinned.st_ino != stat.st_ino {
                        return Err(State::DateUnavailable);
                    }
                    super::creation_time(fd)
                        .ok()
                        .flatten()
                        .ok_or(State::DateUnavailable)?
                        .0
                } else {
                    stat.st_mtime
                };
                let utc = DateTime::from_timestamp(seconds, 0).ok_or(State::DateUnavailable)?;
                let local = utc
                    .naive_utc()
                    .checked_add_offset(*utc.with_timezone(&Local).offset())
                    .filter(|date| (1..=9999).contains(&date.year()))
                    .ok_or(State::DateUnavailable)?;
                let stamp = local.format(pattern).to_string();
                let stamp = stamp.as_bytes();
                // 只略過指定位置已含完整日期和分隔符號的檔案，方便重複整理同一批。
                let (left, right) = if before {
                    if stem
                        .strip_prefix(stamp)
                        .is_some_and(|s| s.starts_with(separator))
                    {
                        return Ok(old.to_owned());
                    }
                    (stamp, stem)
                } else {
                    if stem
                        .strip_suffix(stamp)
                        .is_some_and(|s| s.ends_with(separator))
                    {
                        return Ok(old.to_owned());
                    }
                    (stem, stamp)
                };
                name.extend_from_slice(left);
                name.extend_from_slice(separator);
                name.extend_from_slice(right);
            }
            Self::Extension(ext) => {
                // 僅變更一般檔案的最後一段，保留目錄、連結和單一點檔名的主體。
                if kind != FileType::RegularFile {
                    return Ok(old.to_owned());
                }
                tail = &[];
                name.extend_from_slice(stem);
                if !ext.is_empty() {
                    name.push(b'.');
                    name.extend_from_slice(ext);
                }
            }
            Self::StripPrefix(text) => {
                name.extend_from_slice(stem.strip_prefix(text).unwrap_or(stem))
            }
            Self::StripSuffix(text) => {
                name.extend_from_slice(stem.strip_suffix(text).unwrap_or(stem))
            }
            Self::Prefix(text) => {
                name.extend_from_slice(text);
                name.extend_from_slice(stem);
            }
            Self::Suffix(text) => {
                name.extend_from_slice(stem);
                name.extend_from_slice(text);
            }
            Self::Replace(find, replacement) => {
                let mut left = stem;
                while let Some(offset) = left.windows(find.len()).position(|part| part == find) {
                    name.extend_from_slice(&left[..offset]);
                    name.extend_from_slice(replacement);
                    if name.len() > 255 {
                        return Err(State::Invalid);
                    }
                    left = &left[offset + find.len()..];
                }
                name.extend_from_slice(left);
            }
            Self::Number {
                base,
                separator,
                start,
                digits,
                before,
            } => {
                // 留空時沿用原始檔名字節，不經 UTF-8 轉換，副檔名仍由下方統一接回。
                let base = if base.is_empty() { stem } else { base };
                let number = start + index as u64;
                let number = format!("{number:0digits$}");
                let (left, right) = if before {
                    (number.as_bytes(), base)
                } else {
                    (base, number.as_bytes())
                };
                name.extend_from_slice(left);
                name.extend_from_slice(separator);
                name.extend_from_slice(right);
            }
        }
        if name.is_empty() || name.len() + tail.len() > 255 {
            return Err(State::Invalid);
        }
        name.extend_from_slice(tail);
        if matches!(name.as_slice(), b"." | b"..") {
            return Err(State::Invalid);
        }
        Ok(OsString::from_vec(name))
    }
}

#[derive(Clone, Copy, PartialEq)]
enum State {
    Change,
    Same,
    Conflict,
    Invalid,
    Missing,
    DateUnavailable,
}

impl State {
    fn code(self) -> &'static str {
        match self {
            Self::Change => "r",
            Self::Same => "s",
            Self::Conflict => "c",
            Self::Invalid => "i",
            Self::Missing => "m",
            Self::DateUnavailable => "d",
        }
    }
    fn description(self) -> &'static str {
        match self {
            Self::Change => "更名",
            Self::Same => "名稱相同",
            Self::Conflict => "名稱已被占用",
            Self::Invalid => "名稱無效",
            Self::Missing => "來源已移除",
            Self::DateUnavailable => "無法取得日期",
        }
    }
    fn blocked(self) -> bool {
        !matches!(self, Self::Change | Self::Same)
    }
}

struct Change<'a> {
    old: &'a OsStr,
    new: Option<OsString>,
    stat: Option<Stat>,
    state: State,
}

fn snapshot(hash: &mut Sha256, stat: &Stat) {
    hash.update(stat.st_dev.to_le_bytes());
    hash.update(stat.st_ino.to_le_bytes());
    hash.update(stat.st_ctime.to_le_bytes());
    hash.update(stat.st_ctime_nsec.to_le_bytes());
}

pub(super) enum Output {
    Text,
    Ui,
    Json,
}

pub(super) fn run_json(dir: &Path, token: Option<&OsStr>, out: &mut impl Write) -> io::Result<()> {
    use std::io::Read;
    fn default_separator() -> String {
        "-".into()
    }
    #[derive(serde::Deserialize)]
    #[serde(tag = "mode", rename_all = "lowercase", deny_unknown_fields)]
    enum Request {
        Extension {
            text: String,
            names: Vec<String>,
        },
        #[serde(rename = "strip_prefix")]
        StripPrefix {
            text: String,
            names: Vec<String>,
        },
        #[serde(rename = "strip_suffix")]
        StripSuffix {
            text: String,
            names: Vec<String>,
        },
        Prefix {
            text: String,
            names: Vec<String>,
        },
        Suffix {
            text: String,
            names: Vec<String>,
        },
        Replace {
            text: String,
            replacement: String,
            names: Vec<String>,
        },
        Number {
            #[serde(default)]
            text: String,
            #[serde(default = "default_separator")]
            separator: String,
            start: String,
            position: String,
            names: Vec<String>,
        },
        Date {
            source: String,
            format: String,
            position: String,
            #[serde(default = "default_separator")]
            separator: String,
            names: Vec<String>,
        },
    }

    let mut data = Vec::new();
    io::stdin().lock().take(32769).read_to_end(&mut data)?;
    if data.len() > 32768 {
        return Err(ErrorKind::InvalidInput.into());
    }
    let (parts, names) = match serde_json::from_slice(&data)? {
        Request::Date {
            source,
            format,
            position,
            separator,
            names,
        } => (
            vec!["date".into(), source, format, position, separator],
            names,
        ),
        Request::Extension { text, names } => (vec!["extension".into(), text], names),
        Request::StripPrefix { text, names } => (vec!["strip_prefix".into(), text], names),
        Request::StripSuffix { text, names } => (vec!["strip_suffix".into(), text], names),
        Request::Prefix { text, names } => (vec!["prefix".into(), text], names),
        Request::Suffix { text, names } => (vec!["suffix".into(), text], names),
        Request::Replace {
            text,
            replacement,
            names,
        } => (vec!["replace".into(), text, replacement], names),
        Request::Number {
            text,
            separator,
            start,
            position,
            names,
        } => (
            vec!["number-with".into(), text, start, position, separator],
            names,
        ),
    };
    if !dir.is_absolute() || names.len() > 64 || names.iter().any(|name| name.contains('\0')) {
        return Err(ErrorKind::InvalidInput.into());
    }
    let args: Vec<OsString> = token
        .into_iter()
        .map(OsStr::to_owned)
        .chain(parts.into_iter().chain(names).map(OsString::from))
        .collect();
    run(dir, &args, token.is_some(), out, Output::Json)
}

pub(super) fn run(
    dir: &Path,
    args: &[OsString],
    apply: bool,
    out: &mut impl Write,
    output: Output,
) -> io::Result<()> {
    let ui = matches!(output, Output::Ui);
    let (token, rules) = if apply {
        let (token, rules) = args.split_first().ok_or(ErrorKind::InvalidInput)?;
        (Some(token.as_os_str()), rules)
    } else {
        (None, args)
    };
    let (rule, names) = Rule::parse(rules)?;
    let (dir, fd, folder) = rename_undo::open_folder(dir)?;
    validate_batch_names(&dir, names)?;
    let mut plan = Vec::with_capacity(names.len());
    let mut targets = HashMap::new();
    for (index, old) in names.iter().enumerate() {
        let stat = match fs::statat(&fd, old, AtFlags::SYMLINK_NOFOLLOW) {
            Ok(stat) => Some(stat),
            Err(Errno::NOENT) => None,
            Err(error) => return Err(error.into()),
        };
        let target = stat
            .as_ref()
            .ok_or(State::Missing)
            .and_then(|stat| rule.name(&fd, old, stat, index));
        let state = match target.as_deref() {
            Ok(new) if new == old => State::Same,
            Ok(new) => {
                *targets.entry(new.to_owned()).or_insert(0) += 1;
                State::Change
            }
            Err(state) => *state,
        };
        plan.push(Change {
            old,
            new: target.ok(),
            stat,
            state,
        });
    }
    for row in &mut plan {
        if row.state == State::Change && targets[row.new.as_deref().unwrap()] > 1 {
            row.state = State::Conflict;
        }
    }
    let mut moves = Vec::new();
    for (index, row) in plan
        .iter()
        .enumerate()
        .filter(|(_, row)| row.state == State::Change)
    {
        let target = row.new.as_deref().unwrap();
        let occupied = match fs::statat(&fd, target, AtFlags::SYMLINK_NOFOLLOW) {
            Ok(_) => true,
            Err(Errno::NOENT) => false,
            Err(error) => return Err(error.into()),
        };
        moves.push(rename_undo::RenameMove {
            index,
            source: row.old,
            target,
            occupied,
        });
    }
    let order = rename_undo::schedule(moves);
    let mut scheduled = vec![false; plan.len()];
    for step in &order {
        scheduled[step.index] = true;
    }
    let mut hash = Sha256::new();
    hash.update(dir.as_os_str().as_bytes());
    hash.update([0]);
    hash.update(folder.st_dev.to_le_bytes());
    hash.update(folder.st_ino.to_le_bytes());
    for (row, scheduled) in plan.iter_mut().zip(scheduled) {
        if row.state == State::Change && !scheduled {
            row.state = State::Conflict;
        }
        hash.update(row.old.as_bytes());
        hash.update([0]);
        if let Some(new) = &row.new {
            hash.update(new.as_bytes());
        }
        hash.update([0]);
        hash.update(row.state.code());
        if let Some(stat) = &row.stat {
            snapshot(&mut hash, stat);
        }
    }
    let fingerprint = hex(OsStr::from_bytes(&hash.finalize()));
    let changes = order.len();
    let blocked = plan.iter().filter(|row| row.state.blocked()).count();
    if let Some(token) = token {
        if token != OsStr::new(&fingerprint) {
            return Err(io::Error::new(
                ErrorKind::StaleNetworkFileHandle,
                "項目或名稱已變更，請重新預覽",
            ));
        }
        if blocked > 0 || changes == 0 {
            return Err(io::Error::new(
                ErrorKind::InvalidInput,
                "請先處理預覽中的名稱衝突或無效項目",
            ));
        }
        let mut failures = Vec::new();
        let mut done = Vec::with_capacity(changes);
        let mut completed = vec![false; plan.len()];
        for step in order {
            let index = step.index;
            let row = &plan[index];
            if step.requires.is_some_and(|required| !completed[required]) {
                failures.push((index, ErrorKind::AlreadyExists));
                continue;
            }
            let expected = row.stat.as_ref().unwrap();
            let result = fs::statat(&fd, row.old, AtFlags::SYMLINK_NOFOLLOW).and_then(|current| {
                if current.st_dev != expected.st_dev
                    || current.st_ino != expected.st_ino
                    || (matches!(rule, Rule::Date { created: false, .. })
                        && (current.st_mtime, current.st_mtime_nsec)
                            != (expected.st_mtime, expected.st_mtime_nsec))
                {
                    return Err(Errno::STALE);
                }
                fs::renameat_with(
                    &fd,
                    row.old,
                    &fd,
                    row.new.as_deref().unwrap(),
                    RenameFlags::NOREPLACE,
                )
            });
            if let Err(error) = result {
                failures.push((index, io::Error::from(error).kind()));
            } else {
                completed[index] = true;
                done.push((row.old, row.new.as_deref().unwrap(), expected));
            }
        }
        failures.sort_unstable_by_key(|&(index, _)| index);
        let entries: Vec<_> = done
            .into_iter()
            .filter_map(|(old, new, expected)| rename_undo::changed(&fd, old, new, expected))
            .collect();
        let recorded = entries.len();
        let undo_id = rename_undo::remember(&dir, &folder, entries);
        if matches!(output, Output::Json) {
            let errors: Vec<_> = failures.iter().map(|&(index, kind)| {
                serde_json::json!({"index": index, "error": super::file_error(kind)})
            }).collect();
            let result = serde_json::json!({
                "renamed": changes - failures.len(),
                "unchanged": plan.len() - changes,
                "failures": errors,
                "recorded": if undo_id.is_some() { recorded } else { 0 },
                "undo_id": undo_id,
            });
            return writeln!(out, "{result}");
        }
        if ui {
            return write_batch(out, plan.len(), &failures);
        }
        writeln!(
            out,
            "已更名 {} 項，{} 項維持原名，{} 項失敗。",
            changes - failures.len(),
            plan.len() - changes,
            failures.len()
        )?;
        for (index, kind) in &failures {
            writeln!(
                out,
                "{}\t{}",
                plan[*index].old.to_string_lossy().escape_debug(),
                io::Error::from(*kind)
            )?;
        }
        out.flush()?;
        return if failures.is_empty() {
            Ok(())
        } else {
            Err(io::Error::other("部分項目更名失敗"))
        };
    }

    if matches!(output, Output::Json) {
        let rows: Vec<_> = plan
            .iter()
            .map(|row| {
                let state = match row.state {
                    State::Change => "change",
                    State::Same => "same",
                    State::Conflict => "conflict",
                    State::Invalid => "invalid",
                    State::Missing => "missing",
                    State::DateUnavailable => "date_unavailable",
                };
                serde_json::json!({
                    "old": row.old.to_str(),
                    "new": row.new.as_deref().and_then(OsStr::to_str),
                    "state": state,
                })
            })
            .collect();
        let result = serde_json::json!({
            "rows": rows, "changes": changes, "blocked": blocked,
            "unchanged": plan.len() - changes - blocked,
            "token": (blocked == 0 && changes > 0).then_some(fingerprint),
        });
        return writeln!(out, "{result}");
    }
    if ui {
        writeln!(
            out,
            "M\t{fingerprint}\t{}\t{changes}\t{blocked}",
            plan.len()
        )?;
    } else {
        writeln!(out, "{fingerprint}\t{}\t{changes}\t{blocked}", plan.len())?;
    }
    for row in plan {
        let state = if ui {
            row.state.code()
        } else {
            row.state.description()
        };
        if ui {
            writeln!(
                out,
                "{state}\t{}\t{}",
                label(row.old),
                row.new.as_deref().map(label).unwrap_or_default()
            )?;
        } else {
            let new = row.new.as_deref().unwrap_or_default().to_string_lossy();
            writeln!(
                out,
                "{state}\t{}\t{}",
                row.old.to_string_lossy().escape_debug(),
                new.escape_debug()
            )?;
        }
    }
    Ok(())
}
