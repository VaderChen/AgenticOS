//! 本機計畫報告保留正式證據與尚在收集的讀值。
use super::comparison::Comparison;
use super::{Inspection, Plan, PlanSnapshot, Reading, State};
use anyhow::{Context, Result, ensure};
use std::{
    fmt::Write as _,
    io::{self, Write as _},
    path::PathBuf,
};

mod handoff;
pub(crate) use handoff::{handoff, PlanCommand};

const LABELS: [[&str; 20]; 4] = [
    [
        "Plan report",
        "State",
        "Completed steps",
        "Rounds",
        "Goal",
        "Result",
        "Checkpoint",
        "Verification",
        "Tool evidence",
        "Cited readings",
        "Returned",
        "Failed",
        "Unknown",
        "Pending diagnostics",
        "Pending",
        "User clarification",
        "Plan ID",
        "Waiting reason",
        "Source plan",
        "Copied at",
    ],
    [
        "計畫報告",
        "狀態",
        "已完成步驟",
        "回合",
        "目標",
        "步驟成果",
        "檢查點",
        "驗收條件",
        "工具證據",
        "引用讀值",
        "已回傳",
        "失敗",
        "狀態不明",
        "待完成診斷",
        "等待回傳",
        "使用者補充",
        "計畫識別碼",
        "等待原因",
        "來源計畫",
        "建立副本時間",
    ],
    [
        "計画レポート",
        "状態",
        "完了した手順",
        "ラウンド",
        "目標",
        "結果",
        "チェックポイント",
        "確認条件",
        "ツールの証拠",
        "参照した測定結果",
        "返却済み",
        "失敗",
        "不明",
        "未完了の診断",
        "測定待ち",
        "ユーザーの補足",
        "計画 ID",
        "待機理由",
        "コピー元の計画",
        "コピー作成時刻",
    ],
    [
        "계획 보고서",
        "상태",
        "완료한 단계",
        "라운드",
        "목표",
        "결과",
        "체크포인트",
        "검증 조건",
        "도구 증거",
        "인용한 측정값",
        "반환됨",
        "실패",
        "알 수 없음",
        "미완료 진단",
        "응답 대기",
        "사용자 추가 설명",
        "계획 ID",
        "대기 사유",
        "원본 계획",
        "복사한 시각",
    ],
];
const STATES: [[&str; 6]; 4] = [
    [
        "Drafting",
        "Ready",
        "Running",
        "Paused",
        "Completed",
        "Cancelled",
    ],
    ["草擬中", "待執行", "執行中", "已暫停", "已完成", "已取消"],
    [
        "作成中",
        "実行待ち",
        "実行中",
        "一時停止",
        "完了",
        "キャンセル済み",
    ],
    [
        "작성 중",
        "실행 대기",
        "실행 중",
        "일시 중지",
        "완료",
        "취소됨",
    ],
];

pub(crate) fn heading_text(text: &str) -> String {
    let mut out = String::new();
    for ch in text.chars() {
        if ch.is_control() {
            out.push(' ');
        } else {
            if ch.is_ascii_punctuation() {
                out.push('\\');
            }
            out.push(ch);
        }
    }
    out
}

fn block(out: &mut String, text: &str) -> std::fmt::Result {
    let mut longest = 2;
    let mut length = 0;
    for byte in text.bytes() {
        length = if byte == b'`' { length + 1 } else { 0 };
        longest = longest.max(length);
    }
    let fence = "`".repeat(longest + 1);
    writeln!(out, "\n{fence}\n{text}")?;
    writeln!(out, "{fence}\n")
}

fn reading(out: &mut String, number: usize, read: &Reading, status: &str) -> Result<()> {
    writeln!(
        out,
        "#### #{number} {} · {status}",
        heading_text(&read.command)
    )?;
    if !read.arguments.is_empty() {
        block(out, &serde_json::to_string(&read.arguments)?)?;
    } else if !read.path.is_empty() {
        block(out, &read.path)?;
    }
    block(out, &read.output)?;
    Ok(())
}

fn pending_host(
    out: &mut String,
    number: usize,
    call: &crate::agent::HostInspection,
    status: &str,
) -> Result<()> {
    writeln!(
        out,
        "#### #{number} cli.{} · {status}",
        heading_text(call.name())
    )?;
    if !call.arguments().is_empty() {
        block(out, &serde_json::to_string(call.arguments())?)?;
    }
    Ok(())
}

pub fn render(plan: &Plan, language: &str) -> Result<String> {
    let lang = crate::LANGUAGES
        .iter()
        .position(|&lang| lang == language)
        .unwrap_or(0);
    let [
        title,
        state,
        completed,
        rounds,
        goal,
        result,
        checkpoint,
        verification,
        evidence,
        cited,
        returned,
        failed,
        unknown,
        batch,
        pending,
        feedback,
        id,
        wait_reason,
        source,
        copied_at,
    ] = LABELS[lang];
    let state_index = match plan.state {
        State::Drafting => 0,
        State::Ready => 1,
        State::Running => 2,
        State::Paused => 3,
        State::Done => 4,
        State::Cancelled => 5,
    };
    let status = |read: &Reading| match read.outcome() {
        Some(true) => returned,
        Some(false) => failed,
        None => unknown,
    };
    let mut out = String::new();
    writeln!(out, "# {title}\n\n- {id} · {}", heading_text(&plan.id))?;
    if let Some(origin) = &plan.origin {
        writeln!(out, "- {source} · {}", heading_text(&origin.id))?;
        if let Some(time) = origin.copied_at() {
            writeln!(out, "- {copied_at} · {}", time.to_rfc3339())?;
        }
    }
    writeln!(out, "- {state} · {}", STATES[lang][state_index])?;
    writeln!(
        out,
        "- {completed} · {} / {}",
        plan.completed(),
        plan.steps.len()
    )?;
    writeln!(out, "- {rounds} · {} / {}", plan.rounds, plan.round_limit())?;
    if let Some(usage) = &plan.model_usage {
        let [input, coverage, cache] = [
            ["Reported input tokens", "Rounds reporting input", "Cache reads / input tokens in rounds reporting cache"],
            ["已回報的輸入 token", "回報輸入用量的回合", "快取讀取／有回報快取的回合輸入 token"],
            ["報告された入力トークン", "入力を報告したラウンド", "キャッシュ読み取り／キャッシュ報告対象の入力トークン"],
            ["보고된 입력 토큰", "입력 사용량을 보고한 라운드", "캐시 읽기 / 캐시가 보고된 라운드의 입력 토큰"],
        ][lang];
        writeln!(out, "- {coverage} · {} / {}", usage.reported_rounds, usage.rounds)?;
        if usage.reported_rounds > 0 {
            writeln!(out, "- {input} · {}", usage.input_tokens)?;
        }
        if let Some(read) = usage.output {
            let [output, reasoning] = [
                ["Output tokens", "Reasoning / output in reporting rounds"],
                ["輸出 token", "推理／有回報推理的回合輸出 token"],
                ["出力トークン", "推論／推論報告対象の出力トークン"],
                ["출력 토큰", "추론 / 추론이 보고된 라운드의 출력 토큰"],
            ][lang];
            writeln!(out, "- {output} · {} ({}/{})", read.output_tokens, read.reported_rounds, usage.rounds)?;
            if read.reasoning_rounds > 0 {
                writeln!(out, "- {reasoning} · {} / {} ({}/{})", read.reasoning_tokens, read.reasoning_base_tokens, read.reasoning_rounds, usage.rounds)?;
            }
        }
        if let Some(read) = usage.cache {
            write!(out, "- {cache} · {} / {}", read.cached_tokens, read.input_tokens)?;
            if read.input_tokens > 0 {
                write!(out, " ({}%)", u128::from(read.cached_tokens) * 100 / u128::from(read.input_tokens))?;
            }
            writeln!(out)?;
        } else {
            writeln!(out, "- {cache} · —")?;
        }
    }
    writeln!(out, "\n## {goal}")?;
    block(&mut out, &plan.goal)?;
    if !plan.feedback.is_empty() {
        writeln!(out, "## {feedback}")?;
        block(&mut out, &plan.feedback)?;
    }
    if let Some(reason) = &plan.wait_reason {
        writeln!(out, "## {wait_reason}")?;
        block(&mut out, reason)?;
    }
    let current = plan.completed();
    let [question, answer, options, unanswered] = [
        ["Question", "Answer", "Choices", "Unanswered"],
        ["問題", "回答", "選項", "尚未回答"],
        ["質問", "回答", "選択肢", "未回答"],
        ["질문", "답변", "선택지", "미응답"],
    ][lang];
    for (i, step) in plan.steps.iter().enumerate() {
        writeln!(out, "## {}. {}\n", i + 1, heading_text(&step.title))?;
        for q in plan.questions.iter().filter(|q| q.step == i + 1) {
            writeln!(out, "### {question}")?;
            block(&mut out, &q.prompt)?;
            if !q.options.is_empty() {
                writeln!(out, "**{options}**\n")?;
                for option in &q.options {
                    writeln!(out, "- {}", heading_text(option))?;
                }
                writeln!(out)?;
            }
            if let Some((value, _)) = q.answer() {
                writeln!(out, "**{answer}**")?;
                block(&mut out, value)?;
            } else {
                writeln!(out, "{unanswered}\n")?;
            }
        }
        if let Some(text) = &step.result {
            writeln!(out, "### {result}")?;
            block(&mut out, text)?;
        }
        if let Some(progress) = &step.checkpoint {
            writeln!(out, "### {checkpoint}")?;
            block(&mut out, &progress.display(language))?;
        }
        if let Some(criteria) = step.criterion_detail(language) {
            writeln!(out, "### {verification}")?;
            block(&mut out, &criteria)?;
            if let Some(check) = &step.verification
                && !check.evidence.is_empty()
            {
                write!(out, "{cited} ·")?;
                for index in &check.evidence {
                    write!(out, " #{index}")?;
                }
                writeln!(out, "\n")?;
            }
        }
        if !step.readings.is_empty() {
            writeln!(out, "### {evidence}\n")?;
            for (index, read) in step.readings.iter().enumerate() {
                reading(&mut out, index + 1, read, status(read))?;
            }
        }
        if i == current
            && let Some(inspection) = &plan.inspection
        {
            writeln!(out, "### {batch}\n")?;
            match inspection {
                Inspection::Guest { command, path } => {
                    writeln!(out, "#### #1 {} · {pending}", heading_text(command))?;
                    if !path.is_empty() {
                        block(&mut out, path)?;
                    }
                }
                Inspection::Host(call) => pending_host(&mut out, 1, call, pending)?,
                Inspection::HostBatch { calls, readings } => {
                    for (index, call) in calls.iter().enumerate() {
                        if let Some(Some(read)) = readings.get(index) {
                            reading(&mut out, index + 1, read, status(read))?;
                        } else {
                            pending_host(&mut out, index + 1, call, pending)?;
                        }
                    }
                }
            }
        }
    }
    Ok(out)
}

// 對話只能比較同一對話內保存的兩次執行。CLI 的本機報告仍依資料目錄選取。
pub(crate) fn conversation_comparison<'a>(
    plans: &'a [Plan], thread: &str, id: &str, language: &str,
) -> Result<(&'a Plan, &'a Plan, String)> {
    let current = super::status::conversation_plan(plans, thread, id)?;
    let pair = Comparison::new(plans, current)
        .ok().filter(|pair| pair.source.thread == thread)
        .ok_or_else(|| crate::fault("plan_not_found"))?;
    Ok((pair.source, current, render_comparison(&pair, language, false)?))
}

fn render_comparison(comparison: &Comparison, language: &str, include_results: bool) -> Result<String> {
    let [title, condition, source, current] = match language {
        "zh-TW" => ["比較驗收", "項目", "來源計畫", "本次計畫"],
        "ja" => ["確認結果を比較", "項目", "コピー元の計画", "今回の計画"],
        "ko" => ["검증 비교", "항목", "원본 계획", "이번 계획"],
        _ => [
            "Compare verification",
            "Item",
            "Source plan",
            "Current plan",
        ],
    };
    let mut out = String::new();
    writeln!(out, "# {title}\n")?;
    writeln!(out, "- {source} · {}", heading_text(&comparison.source.id))?;
    writeln!(
        out,
        "- {current} · {}\n",
        heading_text(&comparison.current.id)
    )?;
    writeln!(
        out,
        "| {condition} | {source} | {current} |\n| --- | --- | --- |"
    )?;
    for section in comparison.report_sections(language, include_results) {
        for row in section {
            let label = heading_text(&row.label);
            let label = if row.section {
                format!("**{label}**")
            } else {
                label
            };
            writeln!(
                out,
                "| {label} | {} | {} |",
                heading_text(&row.source),
                heading_text(&row.current)
            )?;
        }
    }
    Ok(out)
}

pub fn cli(mut args: impl Iterator<Item = String>) -> Result<()> {
    const USAGE: &str =
        "用法：agenticos --plan-report --list|計畫識別碼|--handoff 計畫識別碼|--compare 計畫識別碼 [資料目錄]";
    let action = args.next().context(USAGE)?;
    let compare = action == "--compare";
    let brief = action == "--handoff";
    let id = if compare || brief {
        args.next().context(USAGE)?
    } else {
        action
    };
    let directory = if let Some(path) = args.next() {
        PathBuf::from(path)
    } else {
        PlanSnapshot::default_directory()?
    };
    ensure!(args.next().is_none(), "{USAGE}");
    let desktop = PlanSnapshot::read(&directory)?;
    let mut out = io::stdout().lock();
    if !compare && !brief && id == "--list" {
        for p in desktop.plans.iter().rev() {
            writeln!(
                out,
                "{}\t{}\t{}",
                p.id,
                p.key(),
                p.goal.replace(['\r', '\n', '\t'], " ")
            )?;
        }
    } else {
        let plan = desktop
            .plans
            .iter()
            .find(|p| p.id == id)
            .context("找不到計畫")?;
        let report = if brief {
            handoff(plan, &desktop.language)?
        } else if compare {
            render_comparison(&Comparison::new(&desktop.plans, plan)?, &desktop.language, true)?
        } else {
            render(plan, &desktop.language)?
        };
        out.write_all(report.as_bytes())?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
mod local_file;
#[cfg(target_os = "linux")]
pub(crate) use local_file::export_memory_backup;
#[cfg(target_os = "linux")]
pub use local_file::save_memory_backup_from_stdin;
#[cfg(target_os = "linux")]
pub(crate) use local_file::{LocalReport, REPORT_LIMIT, export, export_guest_file, export_guest_folder, export_report, guest_folder_data};
#[cfg(target_os = "linux")]
pub use local_file::{save_conversation_from_stdin, save_from_stdin, save_guest_file_from_stdin, save_guest_folder_from_stdin, save_hardware_report, save_tool_audit_from_stdin, save_tool_result_from_stdin};

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn report_keeps_original_evidence_and_order_of_unfinished_diagnostics() -> Result<()> {
        let original = "原始多語讀值\n``````\n".repeat(350);
        let mut snapshot = serde_json::to_value(Plan::new("盤點設備", "", "zh-TW", true)?)?;
        snapshot["state"] = json!("running");
        snapshot["steps"] = json!([
            {
                "title": "確認 # 磁碟",
                "result": "已完成",
                "verification":{"criterion":"確認空間","after":0,"evidence":[1]},
                "readings":[
                    {"command":"df","path":"/","output":original},
                    {"command":"cli.example","path":"","output":"{\"error\":\"讀取失敗\"}"}
                ]
            },
            {
                "title":"確認程序",
                "result":null,
                "checkpoint":{"progress":"已讀取 CPU","next":"核對程序"},
            },
        ]);
        snapshot["inspection"] = json!({
            "target":"host_batch",
            "calls":[{"name":"system_load","arguments":{}},
                     {"name":"process_identity","arguments":{"pid":"17"}}],
            "readings":[null,{"command":"cli.process_identity","path":"","arguments":{"pid":"17"},
                "output":"{\"exit_code\":0,\"output\":\"程序還在執行\"}"}],
        });
        let plan = serde_json::from_value(snapshot)?;
        let text = render(&plan, "zh-TW")?;
        assert!(text.starts_with("# 計畫報告\n"));
        assert!(text.contains("## 1. 確認 \\# 磁碟"));
        assert!(text.contains("引用讀值 · #1"));
        assert!(text.contains(&format!("```````\n{original}\n```````")));
        assert!(text.contains("#### #2 cli\\.example · 失敗"));
        assert!(text.contains("已讀取 CPU"));
        assert!(text.contains("### 待完成診斷"));
        let pending = text.find("#### #1 cli.system\\_load · 等待回傳").unwrap();
        let completed = text
            .find("#### #2 cli\\.process\\_identity · 已回傳")
            .unwrap();
        assert!(pending < completed && text[completed..].contains(r#"{"pid":"17"}"#));
        for (lang, title) in crate::LANGUAGES.iter().zip(LABELS.map(|labels| labels[0])) {
            assert!(render(&plan, lang)?.starts_with(&format!("# {title}\n")));
        }
        Ok(())
    }
}
