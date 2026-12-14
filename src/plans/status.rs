//! 從已提交的桌面快照查閱及追蹤計畫進度。
use super::{Plan, PlanQuestion, PlanSnapshot, State};
use crate::directory_watch::Changes;
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    io::{self, Write},
    path::PathBuf,
};

const USAGE: &str = "用法  agenticos --plan-status [計畫識別碼] [--steps] [--watch] [--json] [--data-dir 目錄]\n\
  指定識別碼可查看個別計畫，--steps 列出逐步狀態與證據參照，個別計畫的 JSON 預設含 steps。--watch 持續回報變更，直到指定計畫結束。\n\
  查清單時可加 --query 關鍵字與 --state 狀態。關鍵字比對目標、識別碼及步驟標題。\n\
  支援 all、active、attention、finished、retrying、drafting、ready、running、paused、question、done、cancelled。\n\
  --watch --json 以每行一份快照的 JSONL 格式輸出。";

pub(crate) const PLAN_QUERY_BYTES: usize = 256;

pub(crate) struct PlanFilter {
    query: String,
    state: FilterState,
}

#[derive(Clone, Copy)]
pub(crate) struct PlanHit<'a> {
    pub(crate) plan: &'a Plan,
    step: Option<usize>,
}

#[derive(Serialize)]
struct MatchedStep<'a> {
    step: usize,
    title: &'a str,
    reference: String,
}

impl<'a> PlanHit<'a> {
    pub(crate) fn unfiltered(plan: &'a Plan) -> Self {
        Self { plan, step: None }
    }

    fn matched_step(self) -> Option<MatchedStep<'a>> {
        let index = self.step?;
        Some(MatchedStep {
            step: index + 1,
            title: &self.plan.steps[index].title,
            reference: format!("{}:{}", self.plan.id, index + 1),
        })
    }

    pub(crate) fn caption(self) -> String {
        caption(&self.plan.goal, self.step.map(|i| (i + 1, self.plan.steps[i].title.as_str())))
    }
}

fn caption(goal: &str, step: Option<(usize, &str)>) -> String {
    match step {
        Some((number, title)) => format!("#{number} · {} — {}", one_line(title), one_line(goal)),
        None => one_line(goal),
    }
}

enum FilterState {
    All,
    Active,
    Attention,
    Finished,
    Retrying,
    Exact(&'static str),
}

impl PlanFilter {
    pub(crate) fn new(query: &str, state: &str) -> Result<Self> {
        ensure!(
            query.len() <= PLAN_QUERY_BYTES && !query.contains('\0'),
            "計畫搜尋文字須在 {PLAN_QUERY_BYTES} 個 UTF-8 位元組以內"
        );
        let state = match state {
            "" | "all" => FilterState::All,
            "active" => FilterState::Active,
            "attention" => FilterState::Attention,
            "finished" => FilterState::Finished,
            "retrying" => FilterState::Retrying,
            value => FilterState::Exact(
                [
                    "drafting",
                    "ready",
                    "running",
                    "paused",
                    "question",
                    "done",
                    "cancelled",
                ]
                .into_iter()
                .find(|key| *key == value)
                .context("無效的計畫狀態篩選")?,
            ),
        };
        Ok(Self {
            query: search_text(query),
            state,
        })
    }

    pub(crate) fn find<'a>(&self, plan: &'a Plan, now: i64) -> Option<PlanHit<'a>> {
        let status_matches = match self.state {
            FilterState::All => true,
            FilterState::Active => matches!(plan.state, State::Drafting | State::Running),
            FilterState::Attention => matches!(plan.state, State::Ready | State::Paused),
            FilterState::Finished => matches!(plan.state, State::Done | State::Cancelled),
            FilterState::Retrying => plan.retry_at(now).is_some(),
            FilterState::Exact(state) => state == plan.key(),
        };
        if !status_matches {
            return None;
        }
        if self.query.is_empty() || plan.id.contains(&self.query)
            || search_text(&plan.goal).contains(&self.query)
        {
            return Some(PlanHit::unfiltered(plan));
        }
        // 只搜尋標題。每份計畫取最早的命中，讓分頁游標仍對應唯一的計畫。
        let index = plan.steps.iter().position(|s| search_text(&s.title).contains(&self.query))?;
        Some(PlanHit { plan, step: Some(index) })
    }
}

fn search_text(text: &str) -> String {
    text.split_whitespace()
        .collect::<Vec<_>>()
        .join(" ")
        .to_lowercase()
}

#[derive(Default)]
struct Options {
    id: Option<String>,
    directory: Option<PathBuf>,
    watch: bool,
    steps: bool,
    json: bool,
    filter: Option<PlanFilter>,
}

impl Options {
    fn parse(mut args: impl Iterator<Item = String>) -> Result<Option<Self>> {
        let mut options = Self::default();
        let mut query = None;
        let mut state = None;
        while let Some(arg) = args.next() {
            match arg.as_str() {
                "--steps" if !options.steps => options.steps = true,
                "--watch" if !options.watch => options.watch = true,
                "--json" if !options.json => options.json = true,
                "--data-dir" if options.directory.is_none() => {
                    options.directory = Some(args.next().context("--data-dir 缺少路徑")?.into());
                }
                "--query" if query.is_none() => {
                    query = Some(args.next().context("--query 缺少關鍵字")?);
                }
                "--state" if state.is_none() => {
                    state = Some(args.next().context("--state 缺少狀態")?);
                }
                "--help" | "-h" => return Ok(None),
                id if options.id.is_none() && !id.is_empty() && !id.starts_with('-') => {
                    options.id = Some(arg);
                }
                _ => bail!("{USAGE}"),
            }
        }
        ensure!(!options.steps || options.id.is_some(), "--steps 需要計畫識別碼");
        if query.is_some() || state.is_some() {
            ensure!(options.id.is_none(), "狀態或關鍵字篩選適用於計畫清單");
            options.filter = Some(PlanFilter::new(
                query.as_deref().unwrap_or_default(),
                state.as_deref().unwrap_or_default(),
            )?);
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
    #[serde(skip_serializing_if = "Option::is_none")]
    matched_step: Option<MatchedStep<'a>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    steps: Option<Vec<super::evidence::StepStatus>>,
    rounds_used: u8,
    round_limit: u8,
    model_usage: Option<&'a crate::prompt_usage::ReplyUsage>,
    pending_tools: Option<ToolProgress>,
    retry_at_ms: Option<i64>,
    waiting_reason: Option<&'a str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    host_diagnostic_issue: Option<&'a crate::agent::HostBatchIssue>,
    question: Option<&'a PlanQuestion>,
}

impl<'a> Status<'a> {
    fn from_plan(plan: &'a Plan, now: i64, details: bool) -> Self {
        let steps_complete = plan.completed();
        Self {
            id: &plan.id,
            state: plan.key(),
            goal: &plan.goal,
            steps: details.then(|| super::evidence::checklist(plan, now)),
            steps_complete,
            steps_total: plan.steps.len(),
            matched_step: None,
            current_step: plan
                .steps
                .get(steps_complete)
                .map(|step| step.title.as_str()),
            rounds_used: plan.rounds,
            round_limit: plan.round_limit(),
            model_usage: plan.model_usage.as_ref(),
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
            caption(self.goal, self.matched_step.as_ref().map(|s| (s.step, s.title)))
        )?;
        for item in self.steps.iter().flatten() {
            writeln!(output, "{}\t{}\t{}\t{}\t{}\t{}",
                item.step, item.status, item.readings, one_line(&item.title),
                one_line(&item.reference), item.checkpoint_reference.as_deref().unwrap_or("-"))?;
        }
        Ok(())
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
        true,
    ))?)
}

pub(crate) fn search_conversation(
    plans: &[Plan],
    thread: &str,
    query: &str,
    state: &str,
    after: &str,
) -> Result<serde_json::Value> {
    const PAGE: usize = 12;
    let filter = PlanFilter::new(query, state)?;
    let before = if after.is_empty() {
        plans.len()
    } else {
        plans
            .iter()
            .rposition(|plan| plan.id == after && plan.thread == thread)
            .ok_or_else(|| crate::fault("stale_plan_cursor"))?
    };
    let now = chrono::Utc::now().timestamp_millis();
    let mut matches = plans[..before]
        .iter()
        .rev()
        .filter(|plan| !thread.is_empty() && plan.thread == thread)
        .filter_map(|plan| filter.find(plan, now));
    let rows: Vec<_> = matches.by_ref().take(PAGE).map(|hit| {
        let plan = hit.plan;
        let end = plan.goal.floor_char_boundary(plan.goal.len().min(224));
        let mut row = serde_json::json!({
            "id": plan.id, "goal": &plan.goal[..end], "goal_truncated": end < plan.goal.len(),
            "state": plan.key(), "steps_complete": plan.completed(), "steps_total": plan.steps.len(),
            "retry_at_ms": plan.retry_at(now),
        });
        if let Some(step) = hit.matched_step() {
            row["matched_step"] = serde_json::json!(step);
        }
        row
    }).collect();
    let next_after = matches
        .next()
        .and_then(|_| rows.last())
        .map(|last| &last["id"]);
    Ok(serde_json::json!({"plans":rows, "next_after":next_after}))
}

fn render(
    snapshot: &PlanSnapshot,
    id: Option<&str>,
    filter: Option<&PlanFilter>,
    json: bool,
    steps: bool,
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
        let status = Status::from_plan(plan, now, json || steps);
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
            .filter_map(|plan| match filter {
                Some(filter) => filter.find(plan, now),
                None => Some(PlanHit::unfiltered(plan)),
            })
            .map(|hit| Status {
                matched_step: hit.matched_step(),
                ..Status::from_plan(hit.plan, now, false)
            });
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
            options.filter.as_ref(),
            options.json,
            options.steps,
            &mut current,
        )?;
        if previous.as_ref() != Some(&current) {
            output.write_all(&current)?;
            output.flush()?;
            current = previous.replace(current).unwrap_or_default();
        }
        match &mut watch {
            Some(watch) if !finished => {
                watch.wait(|name| name == super::SNAPSHOT_NAME.as_bytes())?
            }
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
