//! 從已提交的桌面快照查閱及追蹤計畫進度。
use super::{Plan, PlanQuestion, PlanSnapshot, State};
use crate::files::directory_watch::Changes;
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    io::{self, Write},
    path::PathBuf,
    time::{Duration, Instant},
};

const USAGE: &str = "用法  agenticos --plan-status [計畫識別碼] [--steps] [--watch [--until 條件 [--tool 工具名稱]] [--timeout 秒數]] [--json] [--data-dir 目錄]\n\
  指定識別碼可查看個別計畫，--steps 列出逐步狀態與證據參照，個別計畫的 JSON 預設含 steps。--watch 持續回報變更，直到指定計畫結束。\n\
  查清單時可加 --query 關鍵字與 --state 狀態。關鍵字比對目標、識別碼及步驟標題。用 tool:system_load 精確搜尋已回覆的工具。\n\
  支援 all、active、attention、resumable、limited、failures、unresolved、repeated、regressed、recovered、finished、retrying、drafting、ready、running、paused、question、done、cancelled。\n\
  resumable 只列出能立即接續的暫停計畫。limited 表示須先處理回合上限。等待回答時請用 question。\n\
  failures 只列有失敗工具證據的計畫。搭配 --json 可取得首筆失敗參照，標題只比對有失敗紀錄的步驟。\n\
  unresolved 只列未結束計畫的未完成步驟中，同一工具、路徑與參數最近一次可判定的結果仍失敗者。\n\
  repeated 列出未完成步驟中同一呼叫最近兩次明確結果皆失敗的計畫。\n\
  regressed 列出未完成步驟中同一呼叫曾成功、最新明確結果失敗的計畫。success_reference 指向最近成功，reading_reference 指向最新失敗。\n\
  recovered 列出同一步驟同一呼叫曾失敗、最近明確結果為成功的計畫。JSON 的 failure_reference 和 reading_reference 分別指向失敗和成功證據。\n\
  --watch --json 以每行一份快照的 JSONL 格式輸出。\n\
  指定計畫可用 --until reading 等到新增工具證據，--until attention 等到需要操作，或 --until step 等到完成步數增加或需要操作。計畫結束時皆會停止。\n\
  --until success 或 failure 只等待新增的成功或失敗證據。recovered 和 regressed 等待同一步驟、同一呼叫從失敗轉為成功或從成功轉為失敗。這五種條件可搭配 --tool system_load 精確指定工具。\n\
  篩選清單可用 --until match 等到有結果，或 --until empty 等到清單為空。第一次讀取即檢查條件。\n\
  --timeout 指定追蹤秒數（1 至 86400）。逾時以非零狀態離開，不會取消計畫。";

pub(crate) const PLAN_QUERY_BYTES: usize = 256;

pub(crate) struct PlanFilter {
    query: String,
    state: FilterState,
}

#[derive(Clone, Copy)]
pub(crate) struct PlanHit<'a> {
    pub(crate) plan: &'a Plan,
    step: Option<usize>,
    reading: Option<&'a super::Reading>,
    prior_reading: Option<&'a super::Reading>,
}

#[derive(Serialize)]
struct MatchedStep<'a> {
    step: usize,
    title: &'a str,
    reference: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    tool: Option<&'a str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    reading_reference: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    failure_reference: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    success_reference: Option<String>,
}

impl<'a> PlanHit<'a> {
    pub(crate) fn unfiltered(plan: &'a Plan) -> Self {
        Self { plan, step: None, reading: None, prior_reading: None }
    }

    fn matched_step(self) -> Option<MatchedStep<'a>> {
        let index = self.step?;
        let reading_reference = self.reading.map(|r| super::evidence::reading_reference(self.plan, index, r));
        Some(MatchedStep {
            tool: self.reading.map(|r| r.command.as_str()),
            success_reference: self.prior_reading.filter(|r| r.outcome() == Some(true))
                .map(|r| super::evidence::reading_reference(self.plan, index, r)),
            failure_reference: self.prior_reading.filter(|r| r.outcome() == Some(false))
                .map(|r| super::evidence::reading_reference(self.plan, index, r))
                .or_else(|| self.reading.filter(|r| r.outcome() == Some(false)).and(reading_reference.clone())),
            reading_reference,
            step: index + 1,
            title: &self.plan.steps[index].title,
            reference: format!("{}:{}", self.plan.id, index + 1),
        })
    }

    pub(crate) fn caption(self) -> String {
        caption(&self.plan.goal, self.step.map(|i| (i + 1, self.plan.steps[i].title.as_str())),
            self.reading.map(|r| r.command.as_str()))
    }
}

fn caption(goal: &str, step: Option<(usize, &str)>, tool: Option<&str>) -> String {
    let prefix = tool.map(|name| format!("{} · ", one_line(name))).unwrap_or_default();
    match step {
        Some((number, title)) => format!("#{number} · {prefix}{} — {}", one_line(title), one_line(goal)),
        None => one_line(goal),
    }
}

// 與 Plan::command 和 answer_question 共用實際的回合判斷。
// 已計入的模型回合及尚未收尾的工具批次，即使額度用完仍可繼續。
#[derive(Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub(super) enum NextAction {
    Start,
    Resume,
    Answer,
    RaiseLimit,
    ReviewLimit,
    Wait,
    Finished,
}

impl Plan {
    pub(super) fn next_action(&self) -> NextAction {
        match self.state {
            State::Running | State::Drafting => NextAction::Wait,
            State::Done | State::Cancelled => NextAction::Finished,
            State::Paused if self.active_question().is_some() => NextAction::Answer,
            State::Ready | State::Paused if !self.can_resume_with_budget() => {
                if self.next_round_limit_minimum() <= super::MAX_ROUND_LIMIT {
                    NextAction::RaiseLimit
                } else {
                    NextAction::ReviewLimit
                }
            }
            State::Ready => NextAction::Start,
            State::Paused => NextAction::Resume,
        }
    }

    pub(crate) fn needs_round_limit(&self) -> bool {
        matches!(self.next_action(), NextAction::RaiseLimit | NextAction::ReviewLimit)
    }
}

enum FilterState {
    All,
    Active,
    Attention,
    Resumable,
    Limited,
    Failures,
    Unresolved,
    Repeated,
    Regressed,
    Recovered,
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
            "resumable" => FilterState::Resumable,
            "failures" => FilterState::Failures,
            "recovered" => FilterState::Recovered,
            "regressed" => FilterState::Regressed,
            "repeated" => FilterState::Repeated,
            "unresolved" => FilterState::Unresolved,
            "limited" => FilterState::Limited,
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
            FilterState::Failures | FilterState::Recovered | FilterState::All => true,
            FilterState::Unresolved | FilterState::Repeated | FilterState::Regressed => !matches!(plan.state, State::Done | State::Cancelled),
            FilterState::Active => matches!(plan.state, State::Drafting | State::Running),
            FilterState::Attention => matches!(plan.state, State::Ready | State::Paused),
            FilterState::Resumable => plan.next_action() == NextAction::Resume,
            FilterState::Limited => plan.needs_round_limit(),
            FilterState::Finished => matches!(plan.state, State::Done | State::Cancelled),
            FilterState::Retrying => plan.retry_at(now).is_some(),
            FilterState::Exact(state) => state == plan.key(),
        };
        if !status_matches {
            return None;
        }
        let tool = self.query.strip_prefix("tool:").map(str::trim);
        let repeated = matches!(self.state, FilterState::Repeated);
        let regressed = matches!(self.state, FilterState::Regressed);
        let unresolved = repeated || regressed || matches!(self.state, FilterState::Unresolved);
        let recovered = matches!(self.state, FilterState::Recovered);
        let failures_only = unresolved || recovered || matches!(self.state, FilterState::Failures);
        if tool.is_some() || failures_only {
            let match_plan = tool.is_some() || self.matches_plan(plan);
            return plan.steps.iter().enumerate().find_map(|(index, step)| {
                if unresolved && step.result.is_some() {
                    return None;
                }
                if !match_plan && !search_text(&step.title).contains(&self.query) {
                    return None;
                }
                // 批次中已回覆但尚未合併的證據也要能查到。兩個條件必須落在同一筆。
                let mut readings = super::evidence::readings(plan, index)
                    .filter(|r| tool.is_none_or(|name| matches_tool(&r.command, name)));
                let (reading, prior_reading) = if repeated {
                    // 逆序找同一呼叫的最近兩筆明確結果。遇到成功就封住更舊的失敗。
                    let mut latest = std::collections::BTreeMap::new();
                    readings.rev().find_map(|r| {
                        let ok = r.outcome()?;
                        let key = (&r.command, &r.path, &r.arguments);
                        if ok {
                            latest.insert(key, None);
                            return None;
                        }
                        match latest.entry(key) {
                            std::collections::btree_map::Entry::Vacant(entry) => {
                                entry.insert(Some(r));
                                None
                            }
                            std::collections::btree_map::Entry::Occupied(entry) => {
                                (*entry.get()).map(|reply| (reply, Some(r)))
                            }
                        }
                    })?
                } else if regressed {
                    // 多組參數交錯時，依失敗時間選取，避免較晚成功過的舊問題搶先命中。
                    let mut calls = std::collections::BTreeMap::new();
                    for (order, r) in readings.enumerate() {
                        let Some(ok) = r.outcome() else { continue };
                        let key = (&r.command, &r.path, &r.arguments);
                        let (success, failure) = calls.entry(key).or_insert((None, None));
                        if ok {
                            *success = Some(r);
                            *failure = None;
                        } else if success.is_some() {
                            *failure = Some((order, r));
                        }
                    }
                    let (success, (_, failure)) = calls.into_values()
                        .filter_map(|(success, failure)| Some((success, failure?)))
                        .max_by_key(|(_, (order, _))| *order)?;
                    (failure, success)
                } else if unresolved || recovered {
                    // 每個呼叫只記住最新明確結果。若成功後又失敗，較早的成功不能當作恢復證據。
                    let mut latest = std::collections::BTreeMap::new();
                    readings.rev().find_map(|r| {
                        let ok = r.outcome()?;
                        let key = (&r.command, &r.path, &r.arguments);
                        let success = *latest.entry(key).or_insert(ok.then_some(r));
                        match (ok, success) {
                            (false, Some(reply)) if recovered => Some((reply, Some(r))),
                            (false, None) if unresolved => Some((r, None)),
                            _ => None,
                        }
                    })?
                } else {
                    (readings.find(|r| !failures_only || r.outcome() == Some(false))?, None)
                };
                Some(PlanHit { plan, step: Some(index), reading: Some(reading), prior_reading })
            });
        }
        if self.matches_plan(plan) {
            return Some(PlanHit::unfiltered(plan));
        }
        // 只搜尋標題。每份計畫取最早的命中，讓分頁游標仍對應唯一的計畫。
        let index = plan.steps.iter().position(|s| search_text(&s.title).contains(&self.query))?;
        Some(PlanHit { plan, step: Some(index), reading: None, prior_reading: None })
    }

    fn matches_plan(&self, plan: &Plan) -> bool {
        self.query.is_empty() || plan.id.contains(&self.query)
            || search_text(&plan.goal).contains(&self.query)
    }
}

fn search_text(text: &str) -> String {
    text.split_whitespace()
        .collect::<Vec<_>>()
        .join(" ")
        .to_lowercase()
}

fn matches_tool(command: &str, name: &str) -> bool {
    !name.is_empty() && (command.eq_ignore_ascii_case(name)
        || command.strip_prefix("cli.").is_some_and(|key| key.eq_ignore_ascii_case(name)))
}

#[derive(Clone, Copy)]
enum Until {
    Attention,
    Step,
    Reading,
    Success,
    Failure,
    Recovered,
    Regressed,
    Match,
    Empty,
}

#[derive(Default)]
struct Options {
    until: Option<Until>,
    tool: Option<String>,
    timeout: Option<Duration>,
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
                "--until" if options.until.is_none() => {
                    options.until = Some(match args.next().as_deref() {
                        Some("attention") => Until::Attention,
                        Some("step") => Until::Step,
                        Some("reading") => Until::Reading,
                        Some("success") => Until::Success,
                        Some("failure") => Until::Failure,
                        Some("recovered") => Until::Recovered,
                        Some("regressed") => Until::Regressed,
                        Some("match") => Until::Match,
                        Some("empty") => Until::Empty,
                        _ => bail!("--until 需要 attention、step、reading、success、failure、recovered、regressed、match 或 empty"),
                    });
                }
                "--tool" if options.tool.is_none() => {
                    let name = args.next().context("--tool 缺少工具名稱")?;
                    ensure!(!name.is_empty() && !name.starts_with('-') && !name.contains(char::is_whitespace),
                        "--tool 需要單一工具名稱");
                    options.tool = Some(name);
                }
                "--timeout" if options.timeout.is_none() => {
                    let seconds = args.next().and_then(|s| s.parse::<u64>().ok())
                        .filter(|n| (1..=86400).contains(n))
                        .context("--timeout 需要 1 至 86400 秒")?;
                    options.timeout = Some(Duration::from_secs(seconds));
                }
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
        ensure!(options.watch || (options.timeout.is_none() && options.until.is_none()),
            "--until 和 --timeout 需搭配 --watch");
        ensure!(options.tool.is_none() || matches!(options.until,
            Some(Until::Reading | Until::Success | Until::Failure | Until::Recovered | Until::Regressed)),
            "--tool 需搭配 --until reading、success、failure、recovered 或 regressed");
        match options.until {
            Some(Until::Step | Until::Reading | Until::Success | Until::Failure | Until::Recovered | Until::Regressed | Until::Attention) => ensure!(options.id.is_some(), "請提供計畫識別碼"),
            Some(Until::Match | Until::Empty) => ensure!(options.filter.is_some(), "請用 --query 或 --state 篩選清單"),
            None => {}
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
    next_action: NextAction,
    #[serde(skip_serializing_if = "Option::is_none")]
    minimum_round_limit: Option<u8>,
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
    model_usage: Option<&'a crate::models::prompt_usage::ReplyUsage>,
    pending_tools: Option<ToolProgress>,
    #[serde(skip_serializing_if = "Vec::is_empty")]
    new_readings: Vec<String>,
    retry_at_ms: Option<i64>,
    waiting_reason: Option<&'a str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    host_diagnostic_issue: Option<&'a crate::agent::HostBatchIssue>,
    question: Option<&'a PlanQuestion>,
}

impl<'a> Status<'a> {
    fn from_plan(plan: &'a Plan, now: i64, details: bool) -> Self {
        let steps_complete = plan.completed();
        let next_action = plan.next_action();
        Self {
            id: &plan.id,
            state: plan.key(),
            next_action,
            minimum_round_limit: (next_action == NextAction::RaiseLimit)
                .then(|| plan.next_round_limit_minimum()),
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
            new_readings: Vec::new(),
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
            caption(self.goal, self.matched_step.as_ref().map(|s| (s.step, s.title)),
                self.matched_step.as_ref().and_then(|s| s.tool))
        )?;
        if !self.new_readings.is_empty() && let Some(hit) = &self.matched_step {
            if let Some(prior) = hit.success_reference.as_ref().or(hit.failure_reference.as_ref()) {
                writeln!(output, "prior\t{}", one_line(prior))?;
            }
        }
        for reference in &self.new_readings {
            writeln!(output, "reading\t{}", one_line(reference))?;
        }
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

pub(crate) fn conversation_plan<'a>(plans: &'a [Plan], thread: &str, id: &str) -> Result<&'a Plan> {
    plans.iter().rev()
        .find(|plan| !thread.is_empty() && plan.thread == thread && (id.is_empty() || plan.id == id))
        .ok_or_else(|| crate::fault("plan_not_found"))
}

pub(crate) fn for_conversation(
    plans: &[Plan],
    thread: &str,
    id: &str,
) -> Result<serde_json::Value> {
    let plan = conversation_plan(plans, thread, id)?;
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
    let now = chrono::Utc::now().timestamp_millis();
    let (hits, next_after) = conversation_page(plans, thread, query, state, after, now)?;
    let rows: Vec<_> = hits.into_iter().map(|hit| {
        let plan = hit.plan;
        let end = plan.goal.floor_char_boundary(plan.goal.len().min(224));
        let mut row = serde_json::json!({
            "id": plan.id, "goal": &plan.goal[..end], "goal_truncated": end < plan.goal.len(),
            "state": plan.key(), "steps_complete": plan.completed(), "steps_total": plan.steps.len(),
            "retry_at_ms": plan.retry_at(now), "next_action": plan.next_action(),
        });
        if let Some(step) = hit.matched_step() {
            row["matched_step"] = serde_json::json!(step);
        }
        row
    }).collect();
    Ok(serde_json::json!({"plans":rows, "next_after":next_after}))
}

// 聊天指令和模型工具共用對話範圍、篩選規則與游標。
pub(super) fn conversation_page<'a>(
    plans: &'a [Plan], thread: &str, query: &str, state: &str, after: &str, now: i64,
) -> Result<(Vec<PlanHit<'a>>, Option<&'a str>)> {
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
    let mut matches = plans[..before]
        .iter()
        .rev()
        .filter(|plan| !thread.is_empty() && plan.thread == thread)
        .filter_map(|plan| filter.find(plan, now));
    let hits: Vec<_> = matches.by_ref().take(PAGE).collect();
    let next_after = matches.next().and_then(|_| hits.last()).map(|hit| hit.plan.id.as_str());
    Ok((hits, next_after))
}

#[derive(Default)]
struct Observation {
    stop: bool,
    retry_at_ms: Option<i64>,
}

impl Observation {
    fn observe(&mut self, status: &Status<'_>) {
        if let Some(at) = status.retry_at_ms {
            self.retry_at_ms = Some(self.retry_at_ms.map_or(at, |old| old.min(at)));
        }
    }
}

#[derive(Default)]
struct Baseline {
    steps: Option<usize>,
    readings: Option<std::collections::BTreeSet<String>>,
}

// 同一次呼叫可能恢復到早先完全相同的值。以結果轉換次數和轉換時的
// 證據辨識事件，忽略同狀態的新數值、重送以及批次合併造成的位置變動。
fn observe_transitions<'a>(
    plan: &'a Plan, baseline: usize, tool: Option<&str>, want_success: bool,
    initial: &mut Baseline, status: &mut Status<'a>,
) {
    let first = initial.readings.is_none();
    let seen = initial.readings.get_or_insert_with(Default::default);
    for index in baseline..plan.steps.len() {
        let mut calls = std::collections::BTreeMap::new();
        for (order, r) in super::evidence::readings(plan, index).enumerate() {
            if tool.is_some_and(|name| !matches_tool(&r.command, name)) {
                continue;
            }
            let Some(ok) = r.outcome() else { continue };
            let key = (&r.command, &r.path, &r.arguments);
            let (last_ok, last, count, change) = calls.entry(key).or_insert((ok, r, 0usize, None));
            if *last_ok != ok {
                *count += 1;
                *last_ok = ok;
                let reference = super::evidence::reading_reference(plan, index, r);
                *change = if ok == want_success && seen.insert(format!("{count}:{reference}")) && !first {
                    Some((order, *last, r))
                } else {
                    None
                };
            }
            *last = r;
        }
        // 同一快照中若又反轉，先前的狀態已失效。其餘按證據出現順序回報。
        let mut changes: Vec<_> = calls.into_values().filter_map(|(_, _, _, change)| change).collect();
        changes.sort_by_key(|&(order, _, _)| order);
        for (_, prior, reading) in changes {
            status.new_readings.push(super::evidence::reading_reference(plan, index, reading));
            if status.matched_step.is_none() {
                status.matched_step = PlanHit {
                    plan, step: Some(index), reading: Some(reading), prior_reading: Some(prior),
                }.matched_step();
            }
        }
    }
}

fn render(
    snapshot: &PlanSnapshot,
    options: &Options,
    initial: &mut Baseline,
    now: i64,
    output: &mut Vec<u8>,
) -> Result<Observation> {
    output.clear();
    let mut observed = Observation::default();
    if let Some(id) = options.id.as_deref() {
        let plan = snapshot.plans.iter().find(|plan| plan.id == id).context("找不到計畫")?;
        let mut status = Status::from_plan(plan, now, options.json || options.steps);
        observed.observe(&status);
        let baseline = *initial.steps.get_or_insert(status.steps_complete);
        if let Some(condition @ (Until::Recovered | Until::Regressed)) = options.until {
            observe_transitions(plan, baseline, options.tool.as_deref(),
                matches!(condition, Until::Recovered), initial, &mut status);
        } else if let Some(condition @ (Until::Reading | Until::Success | Until::Failure)) = options.until {
            // 批次結果合併後位置會改變。依步驟和內容去重，只判讀新增證據。
            let first = initial.readings.is_none();
            let seen = initial.readings.get_or_insert_with(Default::default);
            for index in baseline..plan.steps.len() {
                for reading in super::evidence::readings(plan, index) {
                    if options.tool.as_deref().is_some_and(|name| !matches_tool(&reading.command, name)) {
                        continue;
                    }
                    let reference = super::evidence::reading_reference(plan, index, reading);
                    if !seen.insert(reference.clone()) || first {
                        continue;
                    }
                    let matched = match condition {
                        Until::Success => reading.outcome() == Some(true),
                        Until::Failure => reading.outcome() == Some(false),
                        _ => true,
                    };
                    if matched {
                        status.new_readings.push(reference);
                    }
                }
            }
        }
        observed.stop = !status.new_readings.is_empty()
            || status.next_action == NextAction::Finished
            || (options.until.is_some() && status.next_action != NextAction::Wait)
            || (matches!(options.until, Some(Until::Step)) && status.steps_complete > baseline);
        if options.json {
            serde_json::to_writer(&mut *output, &status)?;
        } else {
            status.write_text(output)?;
        }
    } else {
        let mut found = false;
        let statuses = snapshot.plans.iter().rev()
            .filter_map(|plan| match &options.filter {
                Some(filter) => filter.find(plan, now),
                None => Some(PlanHit::unfiltered(plan)),
            })
            .map(|hit| Status {
                matched_step: hit.matched_step(),
                ..Status::from_plan(hit.plan, now, false)
            })
            .inspect(|status| {
                found = true;
                observed.observe(status);
            });
        if options.json {
            serde_json::to_writer(&mut *output, &statuses.collect::<Vec<_>>())?;
        } else {
            for status in statuses {
                status.write_text(output)?;
            }
        }
        observed.stop = match options.until {
            Some(Until::Match) => found,
            Some(Until::Empty) => !found,
            _ => false,
        };
    }
    if options.json {
        output.push(b'\n');
    }
    Ok(observed)
}

fn run(mut options: Options, output: &mut impl Write) -> Result<()> {
    let directory = match options.directory.take() {
        Some(path) => path,
        None => PlanSnapshot::default_directory()?,
    };
    // 先訂閱再讀第一份快照，讓初次輸出期間的變更也能喚醒追蹤。
    let mut watch = options.watch.then(|| Changes::new(&directory)).transpose()?;
    let deadline = options.timeout.map(|timeout| Instant::now() + timeout);
    let mut initial = Baseline::default();
    let mut previous = None;
    let mut current = Vec::new();
    loop {
        let snapshot = PlanSnapshot::read(&directory)?;
        let start = Instant::now();
        let now = chrono::Utc::now().timestamp_millis();
        let observed = render(&snapshot, &options, &mut initial, now, &mut current)?;
        drop(snapshot);
        if previous.as_ref() != Some(&current) {
            output.write_all(&current)?;
            output.flush()?;
            current = previous.replace(current).unwrap_or_default();
        }
        let Some(watch) = &mut watch else { return Ok(()) };
        if observed.stop {
            return Ok(());
        }
        ensure!(deadline.is_none_or(|end| Instant::now() < end), "計畫追蹤逾時");
        // 重試到期會改變清單與步驟狀態，即使桌面尚未寫入新快照。
        let retry = observed.retry_at_ms.and_then(|at| start.checked_add(Duration::from_millis(at.abs_diff(now))));
        let wake = deadline.into_iter().chain(retry).min();
        watch.wait_until(|name| name == super::SNAPSHOT_NAME.as_bytes(), wake)?;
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
