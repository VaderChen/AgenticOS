//! 從已提交的桌面快照查閱及追蹤計畫進度。
use super::{Plan, PlanQuestion, PlanSnapshot, State};
use crate::directory_watch::Changes;
use anyhow::{Context, Result, bail};
use serde::Serialize;
use std::{
    io::{self, Write},
    path::PathBuf,
};

const USAGE: &str = "用法  agenticos --plan-status [計畫識別碼] [--watch] [--json] [--data-dir 目錄]\n\
  指定識別碼可查看個別計畫。--watch 持續回報變更，直到指定計畫結束。\n\
  --watch --json 以每行一份快照的 JSONL 格式輸出。";

#[derive(Default)]
struct Options {
    id: Option<String>,
    directory: Option<PathBuf>,
    watch: bool,
    json: bool,
}

impl Options {
    fn parse(mut args: impl Iterator<Item = String>) -> Result<Option<Self>> {
        let mut options = Self::default();
        while let Some(arg) = args.next() {
            match arg.as_str() {
                "--watch" if !options.watch => options.watch = true,
                "--json" if !options.json => options.json = true,
                "--data-dir" if options.directory.is_none() => {
                    options.directory = Some(args.next().context("--data-dir 缺少路徑")?.into());
                }
                "--help" | "-h" => return Ok(None),
                id if options.id.is_none() && !id.is_empty() && !id.starts_with('-') => {
                    options.id = Some(arg);
                }
                _ => bail!("{USAGE}"),
            }
        }
        Ok(Some(options))
    }
}

#[derive(Serialize)]
struct ToolProgress {
    complete: usize,
    total: usize,
}

#[derive(Serialize)]
struct Status<'a> {
    id: &'a str,
    state: &'static str,
    goal: &'a str,
    steps_complete: usize,
    steps_total: usize,
    current_step: Option<&'a str>,
    rounds_used: u8,
    round_limit: u8,
    model_usage: Option<crate::prompt_usage::ReplyUsage>,
    pending_tools: Option<ToolProgress>,
    retry_at_ms: Option<i64>,
    waiting_reason: Option<&'a str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    host_diagnostic_issue: Option<&'a crate::agent::HostBatchIssue>,
    question: Option<&'a PlanQuestion>,
}

impl<'a> Status<'a> {
    fn from_plan(plan: &'a Plan, now: i64) -> Self {
        let steps_complete = plan.completed();
        Self {
            id: &plan.id,
            state: plan.key(),
            goal: &plan.goal,
            steps_complete,
            steps_total: plan.steps.len(),
            current_step: plan
                .steps
                .get(steps_complete)
                .map(|step| step.title.as_str()),
            rounds_used: plan.rounds,
            round_limit: plan.round_limit(),
            model_usage: plan.model_usage,
            pending_tools: plan
                .batch_progress()
                .map(|(complete, total)| ToolProgress { complete, total }),
            retry_at_ms: plan.retry_at(now),
            waiting_reason: (!plan.note.is_empty()).then_some(plan.note.as_str()),
            host_diagnostic_issue: plan.host_diagnostic_issue.as_ref(),
            question: plan.active_question(),
        }
    }

    fn write_text(&self, output: &mut impl Write) -> io::Result<()> {
        let tools = self
            .pending_tools
            .as_ref()
            .map(|p| format!("{}/{}", p.complete, p.total));
        let retry = self
            .retry_at_ms
            .and_then(chrono::DateTime::from_timestamp_millis)
            .map(|time| time.with_timezone(&chrono::Local).to_rfc3339());
        let reason = self
            .question
            .map(|q| q.prompt.as_str())
            .or(self.waiting_reason);
        writeln!(
            output,
            "{}\t{}\t{}/{}\t{}/{}\t{}\t{}\t{}\t{}\t{}",
            one_line(self.id),
            self.state,
            self.steps_complete,
            self.steps_total,
            self.rounds_used,
            self.round_limit,
            tools.as_deref().unwrap_or("-"),
            retry.as_deref().unwrap_or("-"),
            one_line(self.current_step.unwrap_or("-")),
            one_line(reason.unwrap_or("-")),
            one_line(self.goal)
        )
    }
}

fn one_line(input: &str) -> String {
    input.replace(char::is_control, " ")
}

pub(crate) fn for_conversation(
    plans: &[Plan],
    thread: &str,
    id: &str,
) -> Result<serde_json::Value> {
    let plan = plans
        .iter()
        .rev()
        .find(|plan| {
            !thread.is_empty() && plan.thread == thread && (id.is_empty() || plan.id == id)
        })
        .ok_or_else(|| crate::fault("plan_not_found"))?;
    Ok(serde_json::to_value(Status::from_plan(
        plan,
        chrono::Utc::now().timestamp_millis(),
    ))?)
}

fn render(
    snapshot: &PlanSnapshot,
    id: Option<&str>,
    json: bool,
    output: &mut Vec<u8>,
) -> Result<bool> {
    output.clear();
    let now = chrono::Utc::now().timestamp_millis();
    let finished = if let Some(id) = id {
        let plan = snapshot
            .plans
            .iter()
            .find(|plan| plan.id == id)
            .context("找不到計畫")?;
        let status = Status::from_plan(plan, now);
        if json {
            serde_json::to_writer(&mut *output, &status)?;
        } else {
            status.write_text(output)?;
        }
        matches!(plan.state, State::Done | State::Cancelled)
    } else {
        let statuses = snapshot
            .plans
            .iter()
            .rev()
            .map(|plan| Status::from_plan(plan, now));
        if json {
            serde_json::to_writer(&mut *output, &statuses.collect::<Vec<_>>())?;
        } else {
            for status in statuses {
                status.write_text(output)?;
            }
        }
        false
    };
    if json {
        output.push(b'\n');
    }
    Ok(finished)
}

fn run(options: Options, output: &mut impl Write) -> Result<()> {
    let directory = match options.directory {
        Some(path) => path,
        None => PlanSnapshot::default_directory()?,
    };
    // 先訂閱再讀第一份快照，讓初次輸出期間的變更也能喚醒追蹤。
    let mut watch = options
        .watch
        .then(|| Changes::new(&directory))
        .transpose()?;
    let mut previous = None;
    let mut current = Vec::new();
    loop {
        let finished = render(
            &PlanSnapshot::read(&directory)?,
            options.id.as_deref(),
            options.json,
            &mut current,
        )?;
        if previous.as_ref() != Some(&current) {
            output.write_all(&current)?;
            output.flush()?;
            current = previous.replace(current).unwrap_or_default();
        }
        match &mut watch {
            Some(watch) if !finished => watch.wait(|name| name == super::SNAPSHOT_NAME.as_bytes())?,
            _ => return Ok(()),
        }
    }
}

pub fn cli(args: impl Iterator<Item = String>) -> Result<()> {
    let mut output = io::stdout().lock();
    let result = match Options::parse(args)? {
        Some(options) => run(options, &mut output),
        None => writeln!(output, "{USAGE}").map_err(Into::into),
    };
    if result.as_ref().is_err_and(|error| {
        error
            .downcast_ref::<io::Error>()
            .is_some_and(|error| error.kind() == io::ErrorKind::BrokenPipe)
    }) {
        return Ok(());
    }
    result
}
