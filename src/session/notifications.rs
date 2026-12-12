//! 保存計畫與一般回覆的桌面通知。
use super::Session;
use crate::{
    agent::utf8_prefix_len,
    plans::{Plan, State},
    store::AttemptState,
    wire::NOTIFICATIONS,
};
use anyhow::{Context, Result, ensure};
use chrono::{DateTime, Local, NaiveDate, Utc};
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
    ReplyCompleted,
    ReplyFailed,
    ReplyRecovered,
}

impl Kind {
    fn key(self) -> &'static str {
        match self {
            Self::Ready => "ready",
            Self::Paused => "paused",
            Self::Done => "done",
            Self::ReplyCompleted => "reply_completed",
            Self::ReplyFailed => "reply_failed",
            Self::ReplyRecovered => "reply_recovered",
        }
    }
}

#[derive(Clone, Deserialize, Serialize)]
#[serde(untagged)]
enum Target {
    Plan { plan_id: String },
    Reply { thread_id: String, run_id: String },
}

#[derive(Clone, Deserialize, Serialize)]
struct Notice {
    id: u64,
    time: String,
    kind: Kind,
    title: String,
    #[serde(flatten)]
    target: Target,
    read: bool,
}

impl Notice {
    fn visible(&self, replies: bool) -> bool {
        replies || matches!(self.target, Target::Plan { .. })
    }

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
        if let Target::Reply { thread_id, .. } = &self.target {
            let _ = write!(out, "\t{thread_id}");
        }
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

#[derive(Clone, Copy, Debug, PartialEq, Eq, Deserialize, Serialize)]
struct QuietSchedule {
    start: u16,
    end: u16,
    days: u8,
}

impl QuietSchedule {
    fn valid(self) -> bool {
        self.start < 1440
            && self.end < 1440
            && self.start != self.end
            && (1..=127).contains(&self.days)
    }
}

#[derive(Clone, Default, Deserialize, Serialize)]
pub(crate) struct History {
    last_id: u64,
    items: Vec<Notice>,
    // 讓舊版桌面仍能讀取原本的計畫通知。
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    reply_items: Vec<Notice>,
    #[serde(default, skip_serializing_if = "Focus::is_off")]
    focus: Focus,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    quiet_schedule: Option<QuietSchedule>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    quiet_skipped: Option<i32>,
}

impl History {
    pub(crate) fn is_empty(&self) -> bool {
        self.last_id == 0
            && self.items.is_empty()
            && self.reply_items.is_empty()
            && self.focus.is_off()
            && self.quiet_schedule.is_none()
    }

    pub(crate) fn last_id(&self) -> u64 {
        self.last_id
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
        self.record(
            kind,
            &plan.goal,
            Target::Plan {
                plan_id: plan.id.clone(),
            },
        )
    }

    pub(crate) fn record_reply(
        &mut self,
        state: AttemptState,
        title: &str,
        thread: &str,
        run: &str,
    ) -> Option<Self> {
        let kind = match state {
            AttemptState::Completed => Kind::ReplyCompleted,
            AttemptState::Failed => Kind::ReplyFailed,
            AttemptState::Recovered => Kind::ReplyRecovered,
            AttemptState::Interrupted | AttemptState::Steered => return None,
        };
        let previous = self.clone();
        self.record(
            kind,
            title,
            Target::Reply {
                thread_id: thread.into(),
                run_id: run.into(),
            },
        )
        .then_some(previous)
    }

    fn record(&mut self, kind: Kind, title: &str, target: Target) -> bool {
        let Some(id) = self.last_id.checked_add(1) else {
            return false;
        };
        self.last_id = id;
        let line = title.replace(char::is_control, " ");
        let destination = if matches!(target, Target::Reply { .. }) {
            &mut self.reply_items
        } else {
            &mut self.items
        };
        destination.push(Notice {
            id,
            time: Utc::now().to_rfc3339(),
            kind,
            title: line[..utf8_prefix_len(&line, TITLE_BYTES)].to_owned(),
            target,
            read: false,
        });
        while self.items.len() + self.reply_items.len() > HISTORY_LIMIT {
            if self.reply_items.is_empty()
                || self
                    .items
                    .first()
                    .zip(self.reply_items.first())
                    .is_some_and(|(plan, reply)| plan.id < reply.id)
            {
                self.items.remove(0);
            } else {
                self.reply_items.remove(0);
            }
        }
        true
    }

    fn entries(&self, replies: bool) -> impl Iterator<Item = &Notice> {
        self.items
            .iter()
            .chain(self.reply_items.iter().filter(move |_| replies))
    }

    fn recent(&self, replies: bool) -> Vec<&Notice> {
        let mut entries: Vec<_> = self.entries(replies).collect();
        entries.sort_unstable_by_key(|notice| std::cmp::Reverse(notice.id));
        entries
    }

    fn snapshot(&self, replies: bool) -> String {
        let mut out = String::from("list");
        for item in self.recent(replies) {
            item.write_wire(&mut out);
        }
        out
    }

    fn schedule_frame(&self) -> String {
        let Some(schedule) = self.quiet_schedule.filter(|value| value.valid()) else {
            return "schedule\t0\t0\t0\t0".into();
        };
        format!(
            "schedule\t{}\t{}\t{}\t{}",
            schedule.start,
            schedule.end,
            schedule.days,
            self.quiet_skipped.unwrap_or(0)
        )
    }

    fn banner(&self, now: i64, replies: bool) -> Option<String> {
        let notice = self
            .entries(true)
            .max_by_key(|notice| notice.id)
            .filter(|notice| !notice.read && notice.visible(replies))?;
        if !self.focus.current(now).is_off() {
            return None;
        }
        let mut out = String::from("banner");
        notice.write_wire(&mut out);
        Some(out)
    }

    fn mark_read(&mut self, id: u64) {
        if let Some(notice) = self
            .items
            .iter_mut()
            .chain(&mut self.reply_items)
            .find(|notice| notice.id == id)
        {
            notice.read = true;
        }
    }

    fn read_through(&mut self, id: u64, replies: bool) {
        for notice in self
            .items
            .iter_mut()
            .chain(&mut self.reply_items)
            .filter(|notice| notice.id <= id && notice.visible(replies))
        {
            notice.read = true;
        }
    }
}

impl Session {
    pub(super) fn notifications_view(&mut self) -> Result<()> {
        let history = &self.store.desktop.notifications;
        let replies = self.reply_notices;
        let unread = history.entries(replies).filter(|item| !item.read).count();
        self.wire.send(NOTIFICATIONS, &format!("badge\t{unread}"))?;
        self.wire.send(
            NOTIFICATIONS,
            &history.focus.current(Utc::now().timestamp()).frame(),
        )?;
        self.wire.send(NOTIFICATIONS, &history.schedule_frame())?;
        if self.notifications_open {
            self.wire.send(NOTIFICATIONS, &history.snapshot(replies))?;
        }
        Ok(())
    }

    pub(super) fn notification_added(&mut self) -> Result<()> {
        self.notifications_view()?;
        if let Some(banner) = self
            .store
            .desktop
            .notifications
            .banner(Utc::now().timestamp(), self.reply_notices)
        {
            self.wire.send(NOTIFICATIONS, &banner)?;
        }
        Ok(())
    }

    pub(super) fn notification_command(&mut self, value: &str) -> Result<()> {
        match value {
            "reply-notices-v1" => {
                self.reply_notices = true;
                return self.notifications_view();
            }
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
            let (choice, date) = id
                .split_once('\t')
                .map_or((id, None), |(choice, date)| (choice, Some(date)));
            let Some(mode) = Focus::requested(choice, Utc::now().timestamp()) else {
                return Ok(());
            };
            let current = &self.store.desktop.notifications;
            // 依桌面時區判定這次排程的開始日期。
            let skip = if let Some(date) = date {
                let valid_date = date.parse::<i32>().ok().filter(|key| {
                    date.len() == 8
                        && date.bytes().all(|byte| byte.is_ascii_digit())
                        && NaiveDate::from_ymd_opt(
                            key / 10_000,
                            (key / 100 % 100) as u32,
                            (key % 100) as u32,
                        )
                        .is_some()
                });
                if !mode.is_off() || valid_date.is_none() || current.quiet_schedule.is_none() {
                    return self.wire.send(NOTIFICATIONS, "focus-error");
                }
                valid_date
            } else {
                None
            };
            if (current.focus != mode || skip.is_some())
                && self
                    .store
                    .update(|desktop| {
                        desktop.notifications.focus = mode;
                        if skip.is_some() {
                            desktop.notifications.quiet_skipped = skip;
                        }
                        Ok(())
                    })
                    .is_err()
            {
                return self.wire.send(NOTIFICATIONS, "focus-error");
            }
            return self.notifications_view();
        }
        if action == "schedule" {
            return self.notification_schedule_request(id);
        }
        let Ok(id) = id.parse::<u64>() else {
            return Ok(());
        };
        let history = &self.store.desktop.notifications;
        let replies = self.reply_notices;
        let Some(selected) = history.entries(replies).find(|notice| notice.id == id) else {
            return self.notifications_view();
        };
        let changed = match action {
            "open" | "read" => !selected.read,
            "dismiss" | "dismiss-through" => true,
            "read-through" => history
                .entries(replies)
                .any(|item| item.id <= id && !item.read),
            _ => return self.notifications_view(),
        };
        let target = (action == "open").then(|| selected.target.clone());
        if changed {
            self.store.update(|desktop| {
                let history = &mut desktop.notifications;
                match action {
                    "open" | "read" => history.mark_read(id),
                    "dismiss" => {
                        history.items.retain(|item| item.id != id);
                        history.reply_items.retain(|item| item.id != id);
                    }
                    "dismiss-through" => {
                        history.items.retain(|item| item.id > id);
                        if replies {
                            history.reply_items.retain(|item| item.id > id);
                        }
                    }
                    _ => history.read_through(id, replies),
                }
                Ok(())
            })?;
        }
        self.notifications_view()?;
        match target {
            Some(Target::Plan { plan_id })
                if self
                    .store
                    .desktop
                    .plans
                    .iter()
                    .any(|plan| plan.id == plan_id) =>
            {
                self.plan_selected = plan_id;
                self.wire.send(b'{', "open")?;
                self.plan_view()?;
            }
            Some(Target::Reply { thread_id, run_id }) => {
                let Some(thread) = self
                    .store
                    .desktop
                    .sidebar_threads()
                    .find(|thread| thread.id == thread_id)
                    .filter(|thread| super::conversation_search::valid_id(&thread.id))
                else {
                    return self.wire.send(b'S', "chat_search_missing");
                };
                let message = thread.reply_notification_position(&run_id);
                self.open_conversation_hit(&format!("{thread_id}\t{message}"), true)?;
                self.wire.send(NOTIFICATIONS, "reveal-reply")?;
            }
            _ => (),
        }
        Ok(())
    }

    fn notification_schedule_request(&mut self, text: &str) -> Result<()> {
        let Some((ticket, fields)) = text.split_once('\t') else {
            return Ok(());
        };
        let Ok(ticket) = ticket.parse::<u32>() else {
            return Ok(());
        };
        if ticket == 0 {
            return Ok(());
        }
        let mut fields = fields.split('\t');
        let parsed = (|| {
            let start = fields.next()?.parse().ok()?;
            let end = fields.next()?.parse().ok()?;
            let days = fields.next()?.parse().ok()?;
            if fields.next().is_some() {
                return None;
            }
            let value = QuietSchedule { start, end, days };
            match (start, end, days) {
                (0, 0, 0) => Some(None),
                _ => value.valid().then_some(Some(value)),
            }
        })();
        let ok = match parsed {
            Some(schedule) => {
                let current = &self.store.desktop.notifications;
                (current.quiet_schedule == schedule && current.quiet_skipped.is_none())
                    || self
                        .store
                        .update(|desktop| {
                            desktop.notifications.quiet_schedule = schedule;
                            desktop.notifications.quiet_skipped = None;
                            Ok(())
                        })
                        .is_ok()
            }
            None => false,
        };
        if ok {
            self.wire.send(
                NOTIFICATIONS,
                &self.store.desktop.notifications.schedule_frame(),
            )?;
        }
        self.wire.send(
            NOTIFICATIONS,
            &format!("schedule-result\t{ticket}\t{}", u8::from(ok)),
        )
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
        .recent(true)
        .into_iter()
        .filter(|item| !unread || !item.read);
    let mut out = io::stdout().lock();
    if json {
        serde_json::to_writer(&mut out, &items.collect::<Vec<_>>())?;
        writeln!(out)?;
    } else {
        for item in items {
            let destination = match &item.target {
                Target::Plan { plan_id } => plan_id,
                Target::Reply { thread_id, .. } => thread_id,
            };
            writeln!(
                out,
                "{}\t{}\t{}\t{}\t{}\t{}",
                item.id,
                item.time,
                item.kind.key(),
                u8::from(item.read),
                destination,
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
        assert!(restored.banner(now + 3599, true).is_none());
        assert!(restored.snapshot(true).contains("\n1\t0\tdone\t"));
        assert!(
            restored
                .banner(now + 3600, true)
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
        let text = history.snapshot(true);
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
