//! 交接時只帶進度、待辦及查閱參照，避免將工具原文複製到新對話。
use super::{LABELS, Plan, STATES, State, block, heading_text};
use crate::plans::{evidence, status::NextAction};
use anyhow::Result;
use std::fmt::Write;

const TEXT: [[&str; 12]; 4] = [
    [
        "Plan handoff",
        "Next action",
        "Start",
        "Resume",
        "Answer the question",
        "Raise round limit to at least",
        "Review round limit",
        "Wait",
        "No further action",
        "Steps",
        "Current step",
        "Next at checkpoint",
    ],
    [
        "計畫交接摘要",
        "下一步",
        "開始執行",
        "接續執行",
        "回答問題",
        "回合上限至少調高至",
        "檢視回合上限",
        "等待執行結果",
        "已結束，無需接續",
        "步驟",
        "目前步驟",
        "檢查點建議的下一步",
    ],
    [
        "計画の引き継ぎ",
        "次の操作",
        "開始",
        "再開",
        "質問に回答",
        "ラウンド上限の最低値",
        "ラウンド上限を確認",
        "結果待ち",
        "終了済み",
        "ステップ",
        "現在のステップ",
        "チェックポイントの次の作業",
    ],
    [
        "계획 인계 요약",
        "다음 작업",
        "시작",
        "재개",
        "질문에 답변",
        "최소 라운드 한도",
        "라운드 한도 검토",
        "결과 대기",
        "종료됨",
        "단계",
        "현재 단계",
        "체크포인트의 다음 작업",
    ],
];

// 正常參照直接保留在行內程式碼中，純文字和 Markdown 皆可複製。
fn reference(text: &str) -> String {
    if text
        .bytes()
        .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'-' | b':' | b'_'))
    {
        format!("`{text}`")
    } else {
        heading_text(text)
    }
}

fn labels_for(plan: &Plan, lang: usize) -> (&'static str, String) {
    let state = match plan.state {
        State::Drafting => 0,
        State::Ready => 1,
        State::Running => 2,
        State::Paused => 3,
        State::Done => 4,
        State::Cancelled => 5,
    };
    let action = plan.next_action();
    let next = match action {
        NextAction::Start => 2,
        NextAction::Resume => 3,
        NextAction::Answer => 4,
        NextAction::RaiseLimit => 5,
        NextAction::ReviewLimit => 6,
        NextAction::Wait => 7,
        NextAction::Finished => 8,
    };
    let mut description = TEXT[lang][next].to_owned();
    if action == NextAction::RaiseLimit {
        description.push_str(&format!(" {}", plan.next_round_limit_minimum()));
    }
    (STATES[lang][state], description)
}

pub(crate) fn handoff(plan: &Plan, language: &str) -> Result<String> {
    let lang = crate::LANGUAGES
        .iter()
        .position(|&l| l == language)
        .unwrap_or(0);
    let labels = LABELS[lang];
    let words = TEXT[lang];
    let (state, next) = labels_for(plan, lang);
    let action = plan.next_action();
    let current = plan.completed();
    let mut out = String::new();
    writeln!(
        out,
        "# {}\n\n- {} · {}",
        words[0],
        labels[16],
        reference(&plan.id)
    )?;
    writeln!(out, "- {} · {}", labels[4], heading_text(&plan.goal))?;
    writeln!(out, "- {} · {}", labels[1], state)?;
    writeln!(out, "- {} · {} / {}", labels[2], current, plan.steps.len())?;
    writeln!(
        out,
        "- {} · {} / {}",
        labels[3],
        plan.rounds,
        plan.round_limit()
    )?;
    writeln!(out, "- {} · {}", words[1], next)?;
    if let Some((done, total)) = plan.batch_progress() {
        writeln!(out, "- {} · {} / {}", labels[13], done, total)?;
    }
    if !plan.note.is_empty() {
        writeln!(out, "- {} · {}", labels[17], heading_text(&plan.note))?;
    }
    if let Some(q) = plan.active_question() {
        writeln!(out, "\n## {}", words[4])?;
        block(&mut out, &q.prompt)?;
        for option in &q.options {
            writeln!(out, "- {}", heading_text(option))?;
        }
    }
    if !plan.steps.is_empty() {
        writeln!(out, "\n## {}\n", words[9])?;
    }
    for (i, item) in evidence::checklist(plan, chrono::Utc::now().timestamp_millis())
        .iter()
        .enumerate()
    {
        let mark = if item.status == "completed" { "x" } else { " " };
        write!(
            out,
            "- [{mark}] {}. {}",
            item.step,
            heading_text(&plan.steps[i].title)
        )?;
        if current == i && action != NextAction::Finished {
            write!(out, " · {}", words[10])?;
        }
        writeln!(out, " · {}", reference(&item.reference))?;
        for entry in &item.batch {
            let label = match entry.state {
                "pending" => ["Pending", "待回覆", "未受信", "응답 대기"],
                "ok" => ["Succeeded", "成功", "成功", "성공"],
                "failed" => ["Failed", "失敗", "失敗", "실패"],
                _ => ["Unknown outcome", "結果未確認", "結果未確認", "결과 미확인"],
            };
            write!(
                out,
                "  - {}. {} · {}",
                entry.position,
                reference(&entry.tool),
                label[lang]
            )?;
            if let Some(r) = &entry.reference {
                write!(out, " · {}", reference(r))?;
            }
            writeln!(out)?;
        }
        if let Some(f) = &item.failures {
            writeln!(
                out,
                "  - {} · {} · {}",
                labels[11],
                f.count,
                reference(&f.reference)
            )?;
        }
    }
    if action != NextAction::Finished
        && let Some(cp) = plan.steps.get(current).and_then(|s| s.checkpoint.as_ref())
    {
        writeln!(out, "\n## {}", labels[6])?;
        block(&mut out, &cp.progress)?;
        writeln!(out, "## {}", words[11])?;
        block(&mut out, &cp.next)?;
    }
    Ok(out)
}

// 僅處理一般對話的獨立指令。由已保存的提問取得對話識別碼，不能改查其他對話。
pub(crate) enum PlanCommand<'a> {
    List(&'a str),
    Handoff(&'a str),
    Compare(&'a str),
}

const CHAT_LABELS: [[&str; 5]; 4] = [
    [
        "Plans in this chat",
        "No matching plans in this chat.",
        "Next page",
        "Plan not found in this chat.",
        "Check the filter or cursor.",
    ],
    [
        "本對話的計畫",
        "本對話沒有符合條件的計畫。",
        "下一頁",
        "本對話找不到這份計畫。",
        "請檢查篩選條件或分頁游標。",
    ],
    [
        "この会話の計画",
        "該当する計画はありません。",
        "次のページ",
        "この会話に指定の計画はありません。",
        "条件またはカーソルを確認してください。",
    ],
    [
        "이 대화의 계획",
        "일치하는 계획이 없습니다.",
        "다음 페이지",
        "이 대화에서 계획을 찾을 수 없습니다.",
        "필터 또는 커서를 확인하세요.",
    ],
];

fn argument(text: &str) -> (&str, &str) {
    let (first, rest) = text.split_once(char::is_whitespace).unwrap_or((text, ""));
    (first, rest.trim_start())
}

impl<'a> PlanCommand<'a> {
    pub(crate) fn parse(prompt: &'a str) -> Option<Self> {
        let prompt = prompt.trim();
        if prompt.contains(['\r', '\n']) {
            return None;
        }
        match argument(prompt) {
            ("/plans", args) => Some(Self::List(args)),
            ("/compare", id) => Some(Self::Compare(id)),
            ("/handoff", id) => Some(Self::Handoff(id)),
            _ => None,
        }
    }

    pub(crate) fn reply(self, plans: &[Plan], thread: &str, language: &str) -> Result<String> {
        use crate::plans::status::{conversation_page, conversation_plan};
        let lang = crate::LANGUAGES
            .iter()
            .position(|&l| l == language)
            .unwrap_or(0);
        let words = CHAT_LABELS[lang];
        let args = match self {
            Self::List(args) => args,
            Self::Compare(id) => {
                return match super::conversation_comparison(plans, thread, id, language) {
                    Ok((_, _, report)) => Ok(report),
                    Err(_) => Ok(format!("{} `/plans`", [
                        "Choose a copied plan whose source is in this chat.",
                        "請選擇來源也在本對話中的計畫副本。",
                        "元の計画もこの会話にあるコピーを選んでください。",
                        "원본도 이 대화에 있는 계획 사본을 선택하세요.",
                    ][lang])),
                };
            }
            Self::Handoff(id) => {
                return match conversation_plan(plans, thread, id) {
                    Ok(plan) => handoff(plan, language),
                    Err(_) => Ok(format!("{} `/plans`", words[3])),
                };
            }
        };
        let (state, rest) = argument(args);
        let (after, query) = if let ("--after", tail) = argument(rest) {
            if tail.is_empty() {
                return Ok(words[4].to_owned());
            }
            argument(tail)
        } else {
            ("", rest)
        };
        let Ok((rows, cursor)) = conversation_page(
            plans,
            thread,
            query,
            state,
            after,
            chrono::Utc::now().timestamp_millis(),
        ) else {
            return Ok(format!(
                "{}\n\n`/plans all` · `/plans attention` · `/plans resumable` · `/plans failures`",
                words[4]
            ));
        };
        if rows.is_empty() {
            return Ok(words[1].to_owned());
        }
        let mut out = format!("# {}\n\n", words[0]);
        for hit in rows {
            let plan = hit.plan;
            let (status, next) = labels_for(plan, lang);
            let title = hit.caption();
            let end = title.floor_char_boundary(title.len().min(224));
            let suffix = if end < title.len() { "…" } else { "" };
            writeln!(
                out,
                "- {}{} · {} · {} / {} · {}  \n  {}",
                heading_text(&title[..end]),
                suffix,
                status,
                plan.completed(),
                plan.steps.len(),
                next,
                format_args!("`/handoff {}`", plan.id)
            )?;
            if plan.origin.as_ref().is_some_and(|origin| !origin.id.is_empty()
                && conversation_plan(plans, thread, &origin.id).is_ok()) {
                writeln!(out, "  `/compare {}`", plan.id)?;
            }
        }
        if let Some(id) = cursor {
            let state = if state.is_empty() { "all" } else { state };
            let command = format!("/plans {state} --after {id} {query}");
            writeln!(out, "\n{}", words[2])?;
            block(&mut out, command.trim_end())?;
        }
        Ok(out)
    }
}
