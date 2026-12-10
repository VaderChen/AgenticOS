//! 讀取 Linux 的本機使用者和群組，供桌面、命令列和 Agent 共用。
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    collections::BTreeSet, fs::OpenOptions, io::Read, os::unix::fs::OpenOptionsExt, path::Path,
};

const DATABASE_LIMIT: u64 = 4 * 1024 * 1024;
const LIST_LIMIT: usize = 256;
const NAME_BYTES: usize = 119;

#[derive(Clone, Copy)]
pub enum Query<'a> {
    Users,
    Groups,
    User(&'a str),
    Group(&'a str),
}

impl<'a> Query<'a> {
    pub fn new(mode: &str, name: Option<&'a str>) -> Result<Self> {
        Ok(match (mode, name) {
            ("users", None) => Self::Users,
            ("groups", None) => Self::Groups,
            ("user", Some(name)) if valid_name(name) => Self::User(name),
            ("group", Some(name)) if valid_name(name) => Self::Group(name),
            _ => bail!("請指定 users、groups、user 帳號或 group 群組"),
        })
    }
}

#[derive(Serialize)]
pub struct List<T> {
    pub total: usize,
    pub items: Vec<T>,
}

impl<T> List<T> {
    fn new(mut values: Vec<T>) -> Self {
        let total = values.len();
        values.truncate(LIST_LIMIT);
        Self {
            total,
            items: values,
        }
    }

    pub fn limited(&self) -> bool {
        self.total > self.items.len()
    }
}

#[derive(Serialize)]
pub struct Identity {
    pub name: String,
    pub uid: u32,
    pub gid: u32,
}

#[derive(Serialize)]
pub struct GroupId {
    pub name: String,
    pub gid: u32,
}

struct User {
    identity: Identity,
    home: String,
    shell: String,
}

struct Group {
    identity: GroupId,
    members: BTreeSet<String>,
}

#[derive(Serialize)]
pub struct UserDetails {
    #[serde(flatten)]
    pub identity: Identity,
    pub home: String,
    pub shell: String,
    pub primary_groups: List<GroupId>,
    pub supplementary_groups: List<GroupId>,
}

#[derive(Serialize)]
pub struct GroupDetails {
    #[serde(flatten)]
    pub identity: GroupId,
    pub primary_members: List<String>,
    pub supplementary_members: List<String>,
}

#[derive(Serialize)]
#[serde(untagged)]
pub enum Report {
    Users(List<Identity>),
    Groups(List<GroupId>),
    User(UserDetails),
    Group(GroupDetails),
}

fn valid_name(name: &str) -> bool {
    !name.is_empty()
        && name.len() <= NAME_BYTES
        && !name
            .chars()
            .any(|ch| ch.is_whitespace() || ch.is_control() || matches!(ch, ':' | ','))
}

fn parse_name(raw: &[u8]) -> Option<&str> {
    let name = std::str::from_utf8(raw).ok()?;
    valid_name(name).then_some(name)
}

fn number(raw: &[u8]) -> Option<u32> {
    if raw.is_empty() || !raw.iter().all(u8::is_ascii_digit) {
        return None;
    }
    std::str::from_utf8(raw).ok()?.parse().ok()
}

fn path_text(raw: &[u8]) -> String {
    String::from_utf8_lossy(raw)
        .chars()
        .map(|ch| if ch.is_control() { '\u{fffd}' } else { ch })
        .collect()
}

fn user_row(row: &[u8]) -> Option<User> {
    let fields: Vec<_> = row.splitn(8, |&byte| byte == b':').collect();
    let [name, _, uid, gid, _, home, shell] = fields.as_slice() else {
        return None;
    };
    Some(User {
        identity: Identity {
            name: parse_name(name)?.into(),
            uid: number(uid)?,
            gid: number(gid)?,
        },
        home: path_text(home),
        shell: path_text(shell),
    })
}

fn group_row(row: &[u8]) -> Option<Group> {
    let fields: Vec<_> = row.splitn(5, |&byte| byte == b':').collect();
    let [name, _, gid, members] = fields.as_slice() else {
        return None;
    };
    Some(Group {
        identity: GroupId {
            name: parse_name(name)?.into(),
            gid: number(gid)?,
        },
        members: members
            .split(|&byte| byte == b',')
            .filter_map(parse_name)
            .map(str::to_owned)
            .collect(),
    })
}

fn database(path: &Path) -> Result<Vec<u8>> {
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK)
        .open(path)
        .with_context(|| format!("無法讀取 {}", path.display()))?;
    ensure!(file.metadata()?.is_file(), "帳號資料庫不是一般檔案");
    let mut body = Vec::new();
    file.take(DATABASE_LIMIT + 1).read_to_end(&mut body)?;
    ensure!(
        body.len() as u64 <= DATABASE_LIMIT,
        "帳號資料庫超出大小限制"
    );
    Ok(body)
}

fn records<T>(path: &Path, parse: impl Fn(&[u8]) -> Option<T>) -> Result<Vec<T>> {
    let bytes = database(path)?;
    Ok(bytes
        .split(|&byte| byte == b'\n')
        .filter_map(|line| parse(line.strip_suffix(b"\r").unwrap_or(line)))
        .collect())
}

pub fn read(query: Query<'_>) -> Result<Report> {
    read_at(Path::new("/etc"), query)
}

fn read_at(directory: &Path, query: Query<'_>) -> Result<Report> {
    let users = || records(&directory.join("passwd"), user_row);
    let groups = || records(&directory.join("group"), group_row);
    match query {
        Query::Users => {
            let mut entries = users()?
                .into_iter()
                .map(|user| user.identity)
                .collect::<Vec<_>>();
            entries.sort_by(|a, b| (a.uid, &a.name).cmp(&(b.uid, &b.name)));
            Ok(Report::Users(List::new(entries)))
        }
        Query::Groups => {
            let mut entries = groups()?
                .into_iter()
                .map(|group| group.identity)
                .collect::<Vec<_>>();
            entries.sort_by(|a, b| (a.gid, &a.name).cmp(&(b.gid, &b.name)));
            Ok(Report::Groups(List::new(entries)))
        }
        Query::User(name) => {
            let User {
                identity,
                home,
                shell,
            } = users()?
                .into_iter()
                .find(|user| user.identity.name == name)
                .context("找不到本機使用者")?;
            let mut primary = Vec::new();
            let mut supplementary = Vec::new();
            for group in groups()? {
                if group.identity.gid == identity.gid {
                    primary.push(group.identity);
                } else if group.members.contains(name) {
                    supplementary.push(group.identity);
                }
            }
            Ok(Report::User(UserDetails {
                identity,
                home,
                shell,
                primary_groups: List::new(primary),
                supplementary_groups: List::new(supplementary),
            }))
        }
        Query::Group(name) => {
            let Group {
                identity,
                mut members,
            } = groups()?
                .into_iter()
                .find(|group| group.identity.name == name)
                .context("找不到本機群組")?;
            let primary: BTreeSet<_> = users()?
                .into_iter()
                .filter(|user| user.identity.gid == identity.gid)
                .map(|user| user.identity.name)
                .collect();
            members.retain(|name| !primary.contains(name));
            Ok(Report::Group(GroupDetails {
                identity,
                primary_members: List::new(primary.into_iter().collect()),
                supplementary_members: List::new(members.into_iter().collect()),
            }))
        }
    }
}
