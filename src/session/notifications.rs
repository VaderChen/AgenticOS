//! 將背景計畫的可操作狀態保存為桌面通知。
use super::Session;
use crate::{
    agent::utf8_prefix_len,
    plans::{Plan, State},
    wire::NOTIFICATIONS,
};
use anyhow::{Context, Result, ensure};
use chrono::{DateTime, Local, Utc};
use serde::{Deserialize, Serialize};
use std::{
    env,
    fmt::Write as _,
    fs::OpenOptions,
    io::{self, BufReader, Write},
    os::unix::fs::OpenOptionsExt,
    path::PathBuf,
};

const HISTORY_LIMIT: usize = 64;
const TITLE_BYTES: usize = 160;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Deserialize, Serialize)]
#[serde(rename_all = "snake_case")]
enum Kind {
    Ready,
    Paused,
    Done,
}

impl Kind {
    fn key(self) -> &'static str {
        match self {
            Self::Ready => "ready",
            Self::Paused => "paused",
            Self::Done => "done",
        }
    }
}

#[derive(Clone, Deserialize, Serialize)]
struct Notice {
    id: u64,
    time: String,
    kind: Kind,
    title: String,
    plan_id: String,
    read: bool,
}

impl Notice {
    fn write_wire(&self, out: &mut String) {
        let local_time = DateTime::parse_from_rfc3339(&self.time).ok().map(|time| {
            time.with_timezone(&Local)
                .format("%Y-%m-%d %H:%M")
                .to_string()
        });
        let _ = write!(
            out,
            "\n{}\t{}\t{}\t{}\t{}",
            self.id,
            u8::from(self.read),
            self.kind.key(),
            local_time.as_deref().unwrap_or("—"),
            self.title
        );
    }
}

#[derive(Clone, Copy, Default, Debug, PartialEq, Eq, Deserialize, Serialize)]
#[serde(rename_all = "snake_case")]
enum Focus {
    #[default]
    Off,
    Manual,
    Until(i64),
}

impl Focus {
    fn is_off(&self) -> bool {
        *self == Self::Off
    }

    fn current(self, now: i64) -> Self {
        match self {
            Self::Until(end) if end <= now => Self::Off,
            other => other,
        }
    }

    fn requested(value: &str, now: i64) -> Option<Self> {
        match value {
            "off" => Some(Self::Off),
            "manual" => Some(Self::Manual),
            "hour" => Some(Self::Until(now.checked_add(3600)?)),
            _ => None,
        }
    }

    fn frame(self) -> String {
        match self {
            Self::Off => "focus\t0".into(),
            Self::Manual => "focus\t1".into(),
            Self::Until(end) => format!("focus\t2\t{end}"),
        }
    }
}

#[derive(Clone, Default, Deserialize, Serialize)]
pub(crate) struct History {
    last_id: u64,
    items: Vec<Notice>,
    #[serde(default, skip_serializing_if = "Focus::is_off")]
    focus: Focus,
}

impl History {
    pub(crate) fn is_empty(&self) -> bool {
        self.last_id == 0 && self.items.is_empty() && self.focus.is_off()
    }

    pub(crate) fn record_plan(&mut self, before: Option<State>, plan: &Plan) -> bool {
        if !matches!(before, Some(State::Running | State::Drafting)) {
            return false;
        }
        let kind = match plan.state {
            State::Ready => Kind::Ready,
            State::Paused => Kind::Paused,
            State::Done => Kind::Done,
            _ => return false,
        };
        let Some(id) = self.last_id.checked_add(1) else {
            return false;
        };
        self.last_id = id;
        let line = plan.goal.replace(char::is_control, " ");
        self.items.push(Notice {
            id,
            time: Utc::now().to_rfc3339(),
            kind,
            title: line[..utf8_prefix_len(&line, TITLE_BYTES)].to_owned(),
            plan_id: plan.id.clone(),
            read: false,
        });
        let excess = self.items.len().saturating_sub(HISTORY_LIMIT);
        self.items.drain(..excess);
        true
    }

    fn snapshot(&self) -> String {
        let mut out = String::from("list");
        for item in self.items.iter().rev() {
            item.write_wire(&mut out);
        }
        out
    }

    fn banner(&self, now: i64) -> Option<String> {
        let notice = self.items.last().filter(|notice| !notice.read)?;
        if !self.focus.current(now).is_off() {
            return None;
        }
        let mut out = String::from("banner");
        notice.write_wire(&mut out);
        Some(out)
    }

    fn mark_read(&mut self, id: u64) {
        if let Some(notice) = self.items.iter_mut().find(|notice| notice.id == id) {
            notice.read = true;
        }
    }

    fn read_through(&mut self, id: u64) {
        for notice in self.items.iter_mut().filter(|notice| notice.id <= id) {
            notice.read = true;
        }
    }
}

impl Session {
    pub(super) fn notifications_view(&mut self) -> Result<()> {
        let history = &self.store.desktop.notifications;
        let unread = history.items.iter().filter(|item| !item.read).count();
        self.wire.send(NOTIFICATIONS, &format!("badge\t{unread}"))?;
        self.wire.send(
            NOTIFICATIONS,
            &history.focus.current(Utc::now().timestamp()).frame(),
        )?;
        if self.notifications_open {
            self.wire.send(NOTIFICATIONS, &history.snapshot())?;
        }
        Ok(())
    }

    pub(super) fn notification_added(&mut self) -> Result<()> {
        self.notifications_view()?;
        if let Some(banner) = self
            .store
            .desktop
            .notifications
            .banner(Utc::now().timestamp())
        {
            self.wire.send(NOTIFICATIONS, &banner)?;
        }
        Ok(())
    }

    pub(super) fn notification_command(&mut self, value: &str) -> Result<()> {
        match value {
            "list" => {
                self.notifications_open = true;
                return self.notifications_view();
            }
            "close" => {
                self.notifications_open = false;
                return Ok(());
            }
            _ => {}
        }
        let Some((action, id)) = value.split_once('\t') else {
            return Ok(());
        };
        if action == "focus" {
            let Some(mode) = Focus::requested(id, Utc::now().timestamp()) else {
                return Ok(());
            };
            if self.store.desktop.notifications.focus != mode
                && self
                    .store
                    .update(|desktop| {
                        desktop.notifications.focus = mode;
                        Ok(())
                    })
                    .is_err()
            {
                return self.wire.send(NOTIFICATIONS, "focus-error");
            }
            return self.notifications_view();
        }
        let Ok(id) = id.parse::<u64>() else {
            return Ok(());
        };
        let items = &self.store.desktop.notifications.items;
        let Some(selected) = items.iter().find(|notice| notice.id == id) else {
            return self.notifications_view();
        };
        let changed = match action {
            "open" | "read" => !selected.read,
            "dismiss" | "dismiss-through" => true,
            "read-through" => items.iter().any(|item| item.id <= id && !item.read),
            _ => return self.notifications_view(),
        };
        let plan = if action == "open" {
            self.store
                .desktop
                .plans
                .iter()
                .find(|plan| plan.id == selected.plan_id)
                .map(|plan| plan.id.clone())
        } else {
            None
        };
        if changed {
            self.store.update(|desktop| {
                let history = &mut desktop.notifications;
                match action {
                    "open" | "read" => history.mark_read(id),
                    "dismiss" => history.items.retain(|item| item.id != id),
                    "dismiss-through" => history.items.retain(|item| item.id > id),
                    _ => history.read_through(id),
                }
                Ok(())
            })?;
        }
        self.notifications_view()?;
        if let Some(plan) = plan {
            self.plan_selected = plan;
            self.wire.send(b'{', "open")?;
            self.plan_view()?;
        }
        Ok(())
    }
}

pub fn cli(mut args: impl Iterator<Item = String>) -> Result<()> {
    const USAGE: &str = "用法  agenticos --notifications [--unread] [--json] [--data-dir 目錄]";
    let mut directory = None;
    let mut unread = false;
    let mut json = false;
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--unread" if !unread => unread = true,
            "--json" if !json => json = true,
            "--data-dir" if directory.is_none() => {
                directory = Some(PathBuf::from(args.next().context(USAGE)?))
            }
            "--help" => {
                println!("{USAGE}");
                return Ok(());
            }
            _ => anyhow::bail!("{USAGE}"),
        }
    }
    let explicit_directory = directory.is_some();
    let directory = match directory {
        Some(value) => value,
        None => PathBuf::from(env::var_os("HOME").context("找不到本機使用者目錄")?)
            .join(".local/share/agenticos"),
    };
    #[derive(Default, Deserialize)]
    #[serde(default, rename_all = "PascalCase")]
    struct Snapshot {
        notifications: History,
    }
    let snapshot: Snapshot = match OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(directory.join("desktop.json"))
    {
        Ok(file) => {
            ensure!(file.metadata()?.is_file(), "桌面快照須為一般檔案");
            serde_json::from_reader(BufReader::new(file))?
        }
        Err(error) if error.kind() == io::ErrorKind::NotFound && !explicit_directory => {
            Snapshot::default()
        }
        Err(error) => return Err(error).context("無法開啟桌面通知存檔"),
    };
    let items = snapshot
        .notifications
        .items
        .iter()
        .rev()
        .filter(|item| !unread || !item.read);
    let mut out = io::stdout().lock();
    if json {
        serde_json::to_writer(&mut out, &items.collect::<Vec<_>>())?;
        writeln!(out)?;
    } else {
        for item in items {
            writeln!(
                out,
                "{}\t{}\t{}\t{}\t{}\t{}",
                item.id,
                item.time,
                item.kind.key(),
                u8::from(item.read),
                item.plan_id,
                item.title
            )?;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn timed_focus_survives_reload_and_keeps_silenced_notices() -> Result<()> {
        let now = 1_700_000_000;
        let mut history: History = serde_json::from_str(r#"{"last_id":0,"items":[]}"#)?;
        assert!(history.is_empty());
        assert_eq!(history.focus.current(now), Focus::Off);
        history.focus = Focus::requested("hour", now).unwrap();
        assert!(!history.is_empty());
        let mut plan = Plan::new("檢查檔案", "", "zh-TW", false)?;
        plan.state = State::Done;
        assert!(history.record_plan(Some(State::Running), &plan));
        let restored: History = serde_json::from_value(serde_json::to_value(history)?)?;
        assert_eq!(restored.focus.current(now + 3599), Focus::Until(now + 3600));
        assert_eq!(restored.focus.current(now + 3600), Focus::Off);
        assert!(restored.banner(now + 3599).is_none());
        assert!(restored.snapshot().contains("\n1\t0\tdone\t"));
        assert!(
            restored
                .banner(now + 3600)
                .unwrap()
                .starts_with("banner\n1\t0\tdone\t")
        );
        Ok(())
    }

    #[test]
    fn history_stays_within_one_frame_and_does_not_reuse_dismissed_ids() -> Result<()> {
        let mut history = History::default();
        let mut plan = Plan::new(&format!("報告\n\t{}", "字".repeat(500)), "", "zh-TW", false)?;
        plan.state = State::Ready;
        assert!(!history.record_plan(None, &plan));
        for _ in 0..HISTORY_LIMIT + 2 {
            assert!(history.record_plan(Some(State::Drafting), &plan));
        }
        assert_eq!(history.items.len(), HISTORY_LIMIT);
        assert_eq!(history.items[0].id, 3);
        assert!(!history.items[0].title.contains(['\n', '\t']));
        let text = history.snapshot();
        let mut wire = Vec::new();
        crate::wire::write_frame(&mut wire, NOTIFICATIONS, &text)?;
        assert_eq!(crate::wire::read_frame(&mut wire.as_slice())?.1, text);

        let id = history.last_id;
        history.items.clear();
        assert!(!history.is_empty());
        let mut history: History = serde_json::from_value(serde_json::to_value(history)?)?;
        assert!(history.record_plan(Some(State::Drafting), &plan));
        assert_eq!(history.items[0].id, id + 1);
        Ok(())
    }
}
