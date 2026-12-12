use super::{PendingReply, Store, replace_snapshot};
use crate::{session::valid_conversation_id, wire::valid_reply_instruction};
use anyhow::{Result, ensure};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{
    fs::OpenOptions,
    io::{self, BufReader},
    os::unix::fs::OpenOptionsExt,
    path::{Path, PathBuf},
};
use uuid::Uuid;

const FILE: &str = "reply-followups.json";
const LIMIT: usize = 8;

#[derive(Clone, Deserialize, Serialize)]
pub(crate) struct FollowUp {
    pub(super) thread_id: String,
    pub(super) run_id: String,
    after_run_id: String,
    pub(super) prompt: String,
}

pub(crate) fn valid_run(id: &str) -> bool {
    Uuid::parse_str(id).is_ok_and(|uuid| uuid.to_string() == id)
}

impl FollowUp {
    fn revision(&self) -> String {
        format!("{:x}", Sha256::digest(self.prompt.as_bytes()))
    }

    fn preview(&self) -> String {
        self.prompt
            .lines()
            .map(str::trim)
            .find(|line| !line.is_empty())
            .unwrap_or_default()
            .chars()
            .take(56)
            .map(|ch| if ch.is_whitespace() { ' ' } else { ch })
            .collect()
    }
}

pub(crate) fn read(directory: &Path) -> Result<Vec<FollowUp>> {
    let file = match OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(directory.join(FILE))
    {
        Ok(file) => file,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(Vec::new()),
        Err(error) => return Err(error.into()),
    };
    let meta = file.metadata()?;
    ensure!(
        meta.is_file() && meta.len() <= 64 * 1024,
        "後續提問佇列檔案無效"
    );
    let items: Vec<FollowUp> = serde_json::from_reader(BufReader::new(file))?;
    ensure!(
        items.len() <= LIMIT
            && items.iter().enumerate().all(|(index, item)| {
                valid_conversation_id(&item.thread_id)
                    && valid_run(&item.run_id)
                    && valid_run(&item.after_run_id)
                    && valid_reply_instruction(&item.prompt)
                    && items[..index]
                        .iter()
                        .all(|previous| previous.run_id != item.run_id)
            }),
        "後續提問佇列內容無效"
    );
    Ok(items)
}

pub(crate) struct FollowUps(PathBuf);

impl FollowUps {
    pub(crate) fn new(directory: &Path) -> Self {
        Self(directory.to_owned())
    }

    fn save(&self, items: &[FollowUp]) -> Result<()> {
        replace_snapshot(&self.0, FILE, &items)?.sync_all()?;
        Ok(())
    }

    pub(crate) fn enqueue(
        &self,
        thread: &str,
        after: &str,
        prompt: &str,
    ) -> Result<(String, Option<String>)> {
        let mut items = read(&self.0)?;
        if items.len() >= LIMIT {
            return Ok(("f".into(), None));
        }
        let run_id = Uuid::new_v4().to_string();
        items.push(FollowUp {
            thread_id: thread.into(),
            run_id: run_id.clone(),
            after_run_id: after.into(),
            prompt: prompt.into(),
        });
        self.save(&items)?;
        Ok((
            format!("s\t{run_id}"),
            Some(Self::state(thread, &items, false)),
        ))
    }

    pub(crate) fn cancel(&self, run: &str) -> Result<(String, Option<String>)> {
        let mut items = read(&self.0)?;
        let Some(index) = items.iter().position(|item| item.run_id == run) else {
            return Ok(("t".into(), None));
        };
        let removed = items.remove(index);
        self.save(&items)?;
        Ok((
            "s".into(),
            Some(Self::state(&removed.thread_id, &items, false)),
        ))
    }

    pub(crate) fn listing(&self, thread: &str) -> Result<String> {
        let mut reply = format!("s\t{thread}");
        for item in read(&self.0)?
            .iter()
            .filter(|item| item.thread_id == thread)
        {
            use std::fmt::Write;
            write!(reply, "\n{}\t{}", item.run_id, item.preview())?;
        }
        Ok(reply)
    }

    pub(crate) fn detail(&self, thread: &str, run: &str) -> Result<String> {
        Ok(read(&self.0)?
            .iter()
            .find(|item| item.thread_id == thread && item.run_id == run)
            .map_or_else(
                || "t".into(),
                |item| format!("s\t{run}\t{}\t{}", item.revision(), item.prompt),
            ))
    }

    pub(crate) fn edit(
        &self,
        run: &str,
        revision: &str,
        prompt: &str,
    ) -> Result<(String, Option<String>)> {
        let mut items = read(&self.0)?;
        let Some(item) = items.iter_mut().find(|item| item.run_id == run) else {
            return Ok(("t".into(), None));
        };
        if item.prompt == prompt {
            return Ok(("s".into(), None));
        }
        if item.revision() != revision {
            return Ok(("r".into(), None));
        }
        item.prompt = prompt.into();
        let thread = item.thread_id.clone();
        let state = Self::state(&thread, &items, false);
        self.save(&items)?;
        Ok(("s".into(), Some(state)))
    }

    pub(crate) fn move_item(
        &self,
        run: &str,
        anchor: &str,
        after: bool,
    ) -> Result<(String, Option<String>)> {
        let mut items = read(&self.0)?;
        let Some(item) = items.iter().find(|item| item.run_id == run) else {
            return Ok(("t".into(), None));
        };
        let thread = item.thread_id.clone();
        let slots: Vec<_> = items
            .iter()
            .enumerate()
            .filter_map(|(index, item)| (item.thread_id == thread).then_some(index))
            .collect();
        let from = slots
            .iter()
            .position(|&index| items[index].run_id == run)
            .unwrap();
        let Some(to) = slots
            .iter()
            .position(|&index| items[index].run_id == anchor)
        else {
            return Ok(("t".into(), None));
        };
        if from == to {
            return Ok(("i".into(), None));
        }
        let destination = to + usize::from(after) - usize::from(from < to);
        if from == destination {
            return Ok(("s".into(), None));
        }
        if from < destination {
            for pair in slots[from..=destination].windows(2) {
                items.swap(pair[0], pair[1]);
            }
        } else {
            for pair in slots[destination..=from].windows(2).rev() {
                items.swap(pair[0], pair[1]);
            }
        }
        self.save(&items)?;
        Ok(("s".into(), Some(Self::state(&thread, &items, false))))
    }

    fn reconcile(&self, store: &Store) -> Result<Vec<FollowUp>> {
        let mut items = read(&self.0)?;
        let before = items.len();
        items.retain(|item| {
            !store
                .desktop
                .threads
                .iter()
                .any(|thread| thread.id == item.thread_id && thread.recorded_run(&item.run_id))
        });
        if items.len() != before {
            self.save(&items)?;
        }
        Ok(items)
    }

    fn next<'a>(store: &Store, items: &'a [FollowUp]) -> Option<(&'a FollowUp, bool)> {
        let thread = store.desktop.active().ok()?;
        let item = items.iter().find(|item| item.thread_id == thread.id)?;
        let ready = !thread.archived
            && thread
                .messages
                .last()
                .is_some_and(|message| message.role == "assistant")
            && thread.completed_question(&item.after_run_id);
        Some((item, ready))
    }

    fn state(thread: &str, items: &[FollowUp], ready: bool) -> String {
        let mut pending = items.iter().filter(|item| item.thread_id == thread);
        let Some(item) = pending.next() else {
            return format!("state\t{thread}\t0\t\t0\t");
        };
        let preview = item.preview();
        format!(
            "state\t{thread}\t{}\t{}\t{}\t{preview}",
            1 + pending.count(),
            item.run_id,
            u8::from(ready)
        )
    }

    pub(crate) fn summary(&self, store: &Store, allow: bool) -> Result<String> {
        let items = self.reconcile(store)?;
        let ready = allow && Self::next(store, &items).is_some_and(|(_, ready)| ready);
        Ok(Self::state(&store.desktop.current, &items, ready))
    }

    pub(crate) fn start(&self, store: &mut Store, id: &str) -> Result<Option<PendingReply>> {
        // 先復原前一次提交。若提問已進入回覆紀錄，會從佇列移除且只復原一次。
        store.recover_reply()?;
        let mut items = self.reconcile(store)?;
        let Some((item, true)) = Self::next(store, &items).filter(|(item, _)| item.run_id == id)
        else {
            return Ok(None);
        };
        let pending = store.begin_followup(item)?;
        items.retain(|item| item.run_id != id);
        self.save(&items)?;
        Ok(Some(pending))
    }
}

#[cfg(target_os = "linux")]
pub fn list_cli(args: &[String]) -> Result<()> {
    let mut json = false;
    let mut directory = None;
    let mut thread = None;
    let mut args = args.iter();
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--json" if !json => json = true,
            "--data-dir" if directory.is_none() => {
                directory = Some(PathBuf::from(
                    args.next()
                        .ok_or_else(|| anyhow::anyhow!("請指定資料目錄"))?,
                ));
            }
            "--thread" if thread.is_none() => {
                thread = Some(
                    args.next()
                        .filter(|id| valid_conversation_id(id))
                        .ok_or_else(|| anyhow::anyhow!("對話識別碼無效"))?,
                );
            }
            _ => anyhow::bail!(
                "用法 agenticos --reply-followup list [--thread 對話識別碼] [--json] [--data-dir 目錄]"
            ),
        }
    }
    let directory = directory.map_or_else(crate::session::default_data_directory, Ok)?;
    let mut items = read(&directory)?;
    if let Some(thread) = thread {
        items.retain(|item| &item.thread_id == thread);
    }
    if json {
        #[derive(Serialize)]
        struct Entry<'a> {
            #[serde(flatten)]
            item: &'a FollowUp,
            revision: String,
        }
        let entries: Vec<_> = items
            .iter()
            .map(|item| Entry {
                item,
                revision: item.revision(),
            })
            .collect();
        println!("{}", serde_json::to_string(&entries)?);
    } else {
        for item in items {
            println!("{}\t{}\n{}", item.run_id, item.thread_id, item.prompt);
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::store::Message;

    #[test]
    fn followup_edits_keep_identity_and_moves_keep_other_threads_in_place() -> Result<()> {
        let directory = tempfile::tempdir()?;
        let queue = FollowUps::new(directory.path());
        let original = Uuid::new_v4().to_string();
        let add = |thread, prompt| -> Result<String> {
            Ok(queue.enqueue(thread, &original, prompt)?.0[2..].to_owned())
        };
        let first = add("current", "第一則")?;
        let other = add("other", "其他對話")?;
        let second = add("current", "第二則")?;
        let third = add("current", "第三則")?;
        assert_eq!(queue.detail("other", &first)?, "t");
        let detail = queue.detail("current", &first)?;
        let revision = detail.split('\t').nth(2).unwrap();
        assert_eq!(
            queue.edit(&first, revision, "第一則已更新\n\t保留縮排")?.0,
            "s"
        );
        assert_eq!(queue.edit(&first, revision, "其他編輯內容")?.0, "r");
        assert!(
            queue
                .edit(&first, revision, "第一則已更新\n\t保留縮排")?
                .1
                .is_none()
        );
        assert_eq!(queue.move_item(&first, &other, true)?.0, "t");
        assert_eq!(queue.move_item(&third, &first, false)?.0, "s");
        assert_eq!(queue.move_item(&second, &first, false)?.0, "s");
        assert_eq!(queue.move_item(&third, &first, true)?.0, "s");
        assert!(queue.move_item(&third, &first, true)?.1.is_none());
        let items = read(directory.path())?;
        assert_eq!(
            items
                .iter()
                .map(|item| item.run_id.as_str())
                .collect::<Vec<_>>(),
            [&second, &other, &first, &third]
        );
        assert_eq!(
            (&items[2].prompt[..], &items[2].after_run_id[..]),
            ("第一則已更新\n\t保留縮排", &original[..])
        );
        assert_eq!(
            queue.listing("current")?,
            format!("s\tcurrent\n{second}\t第二則\n{first}\t第一則已更新\n{third}\t第三則")
        );
        Ok(())
    }

    #[test]
    fn followups_retain_order_and_reconcile_a_crashed_dispatch() -> Result<()> {
        let directory = tempfile::tempdir()?;
        let queue = FollowUps::new(directory.path());
        let mut store = Store::open(directory.path())?;
        let thread = store.desktop.current.clone();
        let question = Message {
            role: "user".into(),
            content: "先查版本".into(),
        };
        let first = store.begin_reply(thread.clone(), question)?;
        let prior = first.run.clone();
        let add = |prompt| -> Result<String> {
            let (receipt, state) = queue.enqueue(&thread, &prior, prompt)?;
            assert!(state.is_some());
            Ok(receipt.strip_prefix("s\t").unwrap().to_owned())
        };
        let second = add("再查記憶體")?;
        let third = add("最後查磁碟\n\t略過外接裝置")?;
        assert!(queue.start(&mut store, &third)?.is_none());
        assert!(queue.start(&mut store, &second)?.is_none());
        let recovered = store.begin_reply_resume(&thread, &prior)?.unwrap();
        store.finish_reply(recovered, "版本資訊".into())?;
        assert!(
            queue
                .summary(&store, true)?
                .contains(&format!("\t2\t{second}\t1\t"))
        );
        assert!(queue.start(&mut store, &third)?.is_none());

        // 模擬待回覆紀錄已同步，佇列還來不及移除該項就中斷。
        let items = read(directory.path())?;
        store.begin_followup(&items[0])?;
        drop(store);
        let mut store = Store::open(directory.path())?;
        assert!(
            queue
                .summary(&store, true)?
                .contains(&format!("\t1\t{third}\t0\t"))
        );
        assert_eq!(
            store.desktop.active()?.resumable_run(),
            Some(second.as_str())
        );
        assert!(queue.start(&mut store, &second)?.is_none());
        assert!(queue.start(&mut store, &third)?.is_none());

        let pending = store.begin_reply_resume(&thread, &second)?.unwrap();
        store.finish_reply(pending, "記憶體資訊".into())?;
        store.update(|desktop| {
            desktop.new_thread();
            Ok(())
        })?;
        assert!(queue.start(&mut store, &third)?.is_none());
        store.select_thread(&thread)?;
        let pending = queue.start(&mut store, &third)?.unwrap();
        assert_eq!(pending.identity(), (thread.as_str(), third.as_str()));
        assert_eq!(pending.question.content, "最後查磁碟\n\t略過外接裝置");
        assert!(read(directory.path())?.is_empty());
        Ok(())
    }
}
