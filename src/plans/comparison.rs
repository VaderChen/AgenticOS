//! 依保存的計畫快照對照驗收，各次執行只使用自己的讀值。
use super::{CheckObservation, Plan, STEP_LIMIT, State, Step, VERIFICATION_CHECK_LIMIT};
use anyhow::{Context, Result, ensure};
use std::fmt::Write as _;

pub(crate) struct Comparison<'a> {
    pub(crate) source: &'a Plan,
    pub(crate) current: &'a Plan,
}

pub(crate) struct Row {
    pub(crate) section: bool,
    pub(crate) label: String,
    pub(crate) source: String,
    pub(crate) current: String,
}

const LABELS: [[&str; 9]; 4] = [
    [
        "Completed",
        "Verifying",
        "Pending",
        "Paused",
        "Cancelled",
        "Evidence used",
        "Step definitions differ",
        "Reading",
        "Verification",
    ],
    [
        "已完成",
        "驗證中",
        "待執行",
        "已暫停",
        "已取消",
        "已引用證據",
        "步驟定義不同",
        "讀值",
        "驗收",
    ],
    [
        "完了",
        "確認中",
        "開始待ち",
        "一時停止中",
        "キャンセル済み",
        "参照済み",
        "手順の定義が異なります",
        "測定結果",
        "確認",
    ],
    [
        "완료",
        "검증 중",
        "시작 대기",
        "일시 중지",
        "취소됨",
        "증거 인용됨",
        "단계 정의가 다릅니다",
        "측정값",
        "검증",
    ],
];

impl<'a> Comparison<'a> {
    pub(crate) fn new(plans: &'a [Plan], current: &'a Plan) -> Result<Self> {
        let id = &current.origin.as_ref().context("此計畫沒有來源")?.id;
        let source = plans
            .iter()
            .find(|plan| plan.id == *id && plan.id != current.id)
            .context("找不到來源計畫")?;
        ensure!(
            [source, current]
                .into_iter()
                .all(|plan| !plan.steps.is_empty()
                    && plan.steps.len() <= STEP_LIMIT
                    && plan
                        .steps
                        .iter()
                        .all(|step| step.verification.as_ref().is_none_or(
                            |definition| definition.checks.len() <= VERIFICATION_CHECK_LIMIT
                        ))),
            "計畫步驟無效"
        );
        Ok(Self { source, current })
    }

    pub(crate) fn sections(&self, language: &str) -> impl Iterator<Item = Vec<Row>> + '_ {
        self.report_sections(language, true)
    }

    pub(super) fn report_sections(&self, language: &str, include_results: bool) -> impl Iterator<Item = Vec<Row>> + '_ {
        let language = crate::LANGUAGES
            .iter()
            .position(|&lang| lang == language)
            .unwrap_or(0);
        let count = self.source.steps.len().max(self.current.steps.len());
        (0..count).map(move |index| self.section(index, language, include_results))
    }

    fn section(&self, index: usize, language: usize, include_results: bool) -> Vec<Row> {
        let left = self.source.steps.get(index);
        let right = self.current.steps.get(index);
        let title = right.or(left).map_or("—", |step| step.title.as_str());
        let mut rows = vec![Row {
            section: true,
            label: format!("{}. {title}", index + 1),
            source: step_status(left, self.source.state, language, include_results),
            current: step_status(right, self.current.state, language, include_results),
        }];
        if let (Some(left), Some(right)) = (left, right)
            && left.title == right.title
        {
            match (&left.verification, &right.verification) {
                (None, None) => return rows,
                (Some(l), Some(r)) if l.criterion == r.criterion && l.checks == r.checks => {
                    rows[0].label.push_str(" · ");
                    rows[0].label.push_str(&r.criterion);
                    if r.checks.is_empty() {
                        rows.push(Row {
                            section: false,
                            label: LABELS[language][8].into(),
                            source: cited_readings(&l.evidence, language),
                            current: cited_readings(&r.evidence, language),
                        });
                    }
                    let locale = crate::LANGUAGES[language];
                    for check in &r.checks {
                        let observe = |step: &Step, after: Option<usize>| {
                            after
                                .map_or(CheckObservation::Missing, |after| {
                                    check.observe(&step.readings, after)
                                })
                                .display(locale)
                        };
                        rows.push(Row {
                            section: false,
                            label: check.display(),
                            source: observe(left, l.after),
                            current: observe(right, r.after),
                        });
                    }
                    return rows;
                }
                _ => {}
            }
        }
        rows.push(Row {
            section: false,
            label: LABELS[language][6].into(),
            source: definition(left),
            current: definition(right),
        });
        rows
    }
}

fn definition(step: Option<&Step>) -> String {
    let Some(step) = step else {
        return "—".into();
    };
    let mut text = step.title.clone();
    if let Some(verification) = &step.verification {
        text.push('\n');
        text.push_str(&verification.criterion);
        for check in &verification.checks {
            text.push('\n');
            text.push_str(&check.display());
        }
    }
    text
}

fn step_status(step: Option<&Step>, state: State, language: usize, include_results: bool) -> String {
    let Some(step) = step else {
        return "—".into();
    };
    let [completed, verifying, pending, paused, cancelled, ..] = LABELS[language];
    if let Some(result) = &step.result {
        if include_results { format!("{completed} · {result}") } else { completed.into() }
    } else {
        match state {
            State::Cancelled => cancelled,
            State::Paused => paused,
            _ if step
                .verification
                .as_ref()
                .is_some_and(|definition| definition.after.is_some()) =>
            {
                verifying
            }
            _ => pending,
        }
        .into()
    }
}

fn cited_readings(evidence: &[usize], language: usize) -> String {
    if evidence.is_empty() {
        return "—".into();
    }
    let mut text = LABELS[language][5].to_owned();
    for id in evidence {
        let _ = write!(text, " · {} #{id}", LABELS[language][7]);
    }
    text
}

fn field(text: &str, limit: usize) -> String {
    let mut flat: String = text
        .chars()
        .map(|ch| if ch.is_control() { ' ' } else { ch })
        .collect();
    if flat.len() > limit {
        flat.truncate(crate::agent::utf8_prefix_len(&flat, limit));
        flat.push('…');
    }
    flat
}

pub(crate) fn wire_section(nonce: u32, rows: &[Row]) -> String {
    let mut packet = format!("{nonce}\ts\n");
    for row in rows {
        let _ = writeln!(
            packet,
            "{}\t{}\t{}\t{}",
            if row.section { 'h' } else { 'r' },
            field(&row.label, 640),
            field(&row.source, 480),
            field(&row.current, 480)
        );
    }
    packet
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::plans::Reading;
    use serde_json::json;

    fn sample(value: u64, code: i32) -> Reading {
        Reading {
            command: "cli.filesystem_capacity_for_path".into(),
            path: String::new(),
            arguments: [("path".into(), "/".into())].into(),
            output: json!({
                "exit_code": code,
                "stdout": json!({"bytes":{"available":value}}).to_string()
            })
            .to_string(),
        }
    }

    #[test]
    fn comparison_uses_the_latest_sample_of_each_matching_condition() -> Result<()> {
        let mut source = Plan::new("檢查磁碟", "disk", "zh-TW", false)?;
        source.steps.push(serde_json::from_value(json!({
            "title":"核對磁碟",
            "result":"初次讀值",
            "verification":{"criterion":"至少 100 位元組","after":0,"evidence":[1],
                "checks":[{"tool":{"name":"filesystem_capacity_for_path","arguments":{"path":"/"}},
                    "pointer":"/bytes/available","operator":"gte","value":100}]}
        }))?);
        source.steps[0].readings.push(sample(200, 0));
        let mut current = source.copy_outline("zh-TW")?;
        // 驗收開始前的讀值不能出現在任何一側的判定內。
        current.steps[0].readings.push(sample(999, 0));
        let mut plans = vec![source, current];
        let rows = Comparison::new(&plans, &plans[1])?
            .sections("zh-TW")
            .next()
            .unwrap();
        assert_eq!(rows[1].source, "符合 · 讀值 #1 · 200");
        assert!(rows[0].source.contains("初次讀值"));
        for language in crate::LANGUAGES {
            let (_, _, report) = crate::plans::report::conversation_comparison(
                &plans, "disk", "", language,
            )?;
            assert!(report.contains("200") && !report.contains("初次讀值"));
        }
        assert_eq!(rows[1].current, "尚待取樣");

        let step = &mut plans[1].steps[0];
        step.verification.as_mut().unwrap().after = Some(1);
        step.readings.extend([sample(99, 0), sample(150, 1)]);
        let rows = Comparison::new(&plans, &plans[1])?
            .sections("zh-TW")
            .next()
            .unwrap();
        assert_eq!(rows[1].current, "無法判讀 · 讀值 #3");
        plans[1].steps[0].readings.pop();
        let rows = Comparison::new(&plans, &plans[1])?
            .sections("zh-TW")
            .next()
            .unwrap();
        assert_eq!(rows[1].current, "未符合 · 讀值 #2 · 99");

        plans[1].steps[0].verification.as_mut().unwrap().checks[0].value = json!(80);
        let rows = Comparison::new(&plans, &plans[1])?
            .sections("zh-TW")
            .next()
            .unwrap();
        assert_eq!(rows[1].label, "步驟定義不同");
        assert!(rows[1].source.contains("≥ 100") && rows[1].current.contains("≥ 80"));
        Ok(())
    }
}
