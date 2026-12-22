//! 本機工具共用 Agent 目錄與參數驗證。桌面操作經由已解鎖的工作階段處理。
#[path = "local_tools/deferred.rs"]
mod deferred;
#[path = "local_tools/eval.rs"]
pub(crate) mod eval;
#[path = "local_tools/expect.rs"]
mod expect;
#[path = "local_tools/flow.rs"]
mod flow;
#[path = "local_tools/preflight.rs"]
mod preflight;
#[path = "local_tools/frequency.rs"]
pub(super) mod frequency;
#[path = "local_tools/prompts.rs"]
mod prompts;
pub(crate) use prompts::workflow_tools;
#[path = "local_tools/transport.rs"]
mod transport;
use std::sync::atomic::{AtomicBool, Ordering};
use super::{Tool, cli as catalog};
use anyhow::{Context, Result, bail, ensure};
use chrono::{DateTime, Datelike, SecondsFormat, Utc};
use serde_json::{Value, json};
use std::io::{self, Read, Write};

pub(crate) const APPS: &[&str] = &[
    "utilities.archive",
    "development.uart",
    crate::rea::ID,
    crate::regex_lab::ID,
    "development.checksums",
    "development.uuid",
    "development.text-diff",
    "office.text-stats",
    "development.timestamp",
    "utilities.units",
    crate::bill_split::ID,
    crate::timesheet::ID,
    crate::workdays::ID,
    crate::break_even::ID,
    crate::image_size::FRAME_ID,
    crate::image_size::ID,
    crate::subnet::ID,
    crate::permission_mode::ID,
    crate::color_contrast::ID,
    crate::list_compare::ID,
    crate::weighted_average::ID,
    crate::recipe::ID,
    crate::unit_price::ID,
    crate::cron_preview::ID,
    crate::trip_cost::ID,
    crate::table_reports::DISK,
    crate::table_reports::STOCK,
    crate::table_reports::PRINT,
    crate::gantt::ID,
    crate::frame_report::ID,
    crate::json_tools::schema::migration::ID,
    crate::json_tools::schema::ID,
    eval::ID,
    crate::reports::RECONCILE,
    crate::reports::BUDGET,
    crate::reports::AGING,
    crate::reports::PROFILE,
    crate::reports::stack::ID,
    crate::reports::trace::ID,
    crate::reports::har::ID,
    crate::reports::coverage::ID,
    crate::reports::junit::ID,
    crate::reports::junit::stability::ID,
    crate::reports::env_compare::ID,
    crate::reports::claim::ID,
    crate::reports::quote::ID,
    crate::reports::teams::ID,
    crate::reports::shifts::ID,
    crate::reports::purchase::ID,
    crate::reports::subscriptions::ID,
    crate::reports::CASH,
    crate::reports::STORAGE,
    crate::reports::STUDIO,
    crate::reports::CHECK,
    crate::mail_merge::ID,
    crate::table_compare::ID,
    crate::inference_report::ID,
    crate::usage_report::ID,
    crate::tool_profile::ID,
    WORKFLOWS_APP,
    crate::log_viewer::ID,
    crate::version_compare::ID,
    crate::raid_capacity::ID,
    crate::batch_plan::MEETING,
    crate::batch_plan::BACKUP,
    crate::batch_plan::PACK,
    crate::batch_plan::CONTEXT,
    crate::energy_cost::ID,
    crate::percentage::ID,
    crate::daily::ID,
    crate::daily::OFFICE,
    crate::daily::SYSTEM,
    crate::daily::IMAGE,
    crate::url_inspect::ID,
    crate::xml_inspect::ID,
    crate::table_mask::ID,
    crate::world_time::windows::ID,
    crate::meeting_poll::ID,
];
pub(crate) fn manifest(id: &str) -> Result<crate::apps::Manifest> {
    if let Some(group) = crate::daily::group(id) { return crate::daily::manifest(group); }
    if id == "utilities.archive" {
        return crate::apps::parse(&json!({"format":1,"revision":3,"id":id,"category":"utilities",
            "name":{"en":"Archive Manager","zh-TW":"壓縮檔管理員","ja":"アーカイブ管理","ko":"압축 파일 관리자"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/archive/index.html"),
            "script":include_str!("../apps/archive/app.js")}
        }).to_string());
    }
    if id == "development.uart" {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"development",
            "name":{"en":"UART Serial Monitor","zh-TW":"UART 串列埠工具","ja":"UART シリアルモニター","ko":"UART 직렬 모니터"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/uart/index.html"),
            "script":include_str!("../apps/uart/app.js")}
        }).to_string());
    }
    if id == crate::rea::ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"development",
            "name":{"en":"REA Disassembler","zh-TW":"REA 反組譯工具","ja":"REA 逆アセンブラ","ko":"REA 디스어셈블러"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/rea/index.html"),
            "script":include_str!("../apps/rea/app.js")}
        }).to_string());
    }
    if id == crate::regex_lab::ID {
        return crate::apps::parse(&json!({"format":1,"revision":7,"id":id,"category":"development",
            "name":{"en":"Regex Lab","zh-TW":"正規表示式測試","ja":"正規表現テスト","ko":"정규식 테스트"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/regex/index.html"),
            "script":include_str!("../apps/regex/app.js")}
        }).to_string());
    }
    if id == "development.checksums" {
        return crate::apps::parse(&json!({"format":1,"revision":7,"id":id,"category":"development",
            "name":{"en":"Checksums","zh-TW":"校驗碼工具","ja":"チェックサム","ko":"체크섬"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/checksums/index.html"),
            "script":concat!(include_str!("../apps/codec/base32.js"), "\n", include_str!("../apps/codec/base58.js"), "\n", include_str!("../apps/codec/base85.js"), "\n", include_str!("../apps/checksums/app.js"))}
        }).to_string());
    }
    if id == crate::cron_preview::ID {
        return crate::apps::parse(&json!({"format":1,"revision":5,"id":id,"category":"development",
            "name":{"en":"Cron Preview","zh-TW":"排程預覽","ja":"Cron 実行予定","ko":"Cron 실행 일정"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/cron-preview/index.html"),
            "script":include_str!("../apps/cron-preview/app.js")}
        }).to_string());
    }
    if id == crate::list_compare::ID {
        return crate::apps::parse(&json!({"format":1,"revision":4,"id":id,"category":"productivity",
            "name":{"en":"Compare Lists","zh-TW":"清單核對","ja":"リスト照合","ko":"목록 대조"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/list-compare/index.html"),
            "script":include_str!("../apps/list-compare/app.js")}
        }).to_string());
    }
    if id == crate::recipe::ID {
        return crate::apps::parse(&json!({"format":1,"revision":5,"id":id,"category":"utilities",
            "name":{"en":"Recipe Scaler","zh-TW":"食譜份量換算","ja":"レシピの分量調整","ko":"레시피 분량 조절"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/recipe/index.html"),
            "script":include_str!("../apps/recipe/app.js")}
        }).to_string());
    }
    if id == crate::percentage::ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"productivity",
            "name":{"en":"Percentage Calculator","zh-TW":"百分比試算","ja":"割合計算","ko":"백분율 계산"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/percentage/index.html"),
            "script":include_str!("../apps/percentage/app.js")}
        }).to_string());
    }
    if id == crate::weighted_average::ID {
        return crate::apps::parse(&json!({"format":1,"revision":3,"id":id,"category":"productivity",
            "name":{"en":"Weighted Average","zh-TW":"加權平均","ja":"加重平均","ko":"가중 평균"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/weighted-average/index.html"),
            "script":include_str!("../apps/weighted-average/app.js")}
        }).to_string());
    }
    if id == crate::unit_price::ID {
        return crate::apps::parse(&json!({"format":1,"revision":5,"id":id,"category":"utilities",
            "name":{"en":"Unit Price Comparison","zh-TW":"單價比較","ja":"単価比較","ko":"단가 비교"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/unit-price/index.html"),
            "script":include_str!("../apps/unit-price/app.js")}
        }).to_string());
    }
    if id == crate::trip_cost::ID {
        return crate::apps::parse(&json!({"format":1,"revision":3,"id":id,"category":"utilities",
            "name":{"en":"Trip Cost","zh-TW":"行車費用","ja":"ドライブ費用","ko":"주행 비용"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/trip-cost/index.html"),
            "script":include_str!("../apps/trip-cost/app.js")}
        }).to_string());
    }
    if matches!(id, crate::table_reports::DISK | crate::table_reports::STOCK) {
        let disk = id == crate::table_reports::DISK;
        let (category, name) = if disk {
            ("utilities", json!({"en":"Disk Allocation","zh-TW":"磁碟空間估算","ja":"ディスク使用量試算","ko":"디스크 할당량"}))
        } else {
            ("productivity", json!({"en":"Restock","zh-TW":"整箱補貨","ja":"発注計算","ko":"재고 보충"}))
        };
        return crate::apps::parse(&json!({"format":1,"revision":1,"id":id,"category":category,
            "name":name,"fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/table-reports/index.html"),
            "script":format!("'use strict'; const disk={disk};\n{}",include_str!("../apps/table-reports/app.js"))}
        }).to_string());
    }
    if id == crate::table_reports::PRINT {
        return crate::apps::parse(&json!({"format":1,"revision":1,"id":id,"category":"productivity",
            "name":{"en":"Print Planner","zh-TW":"列印用紙估算","ja":"印刷用紙の見積もり","ko":"인쇄 용지 계산"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/print-plan/index.html"),
            "script":include_str!("../apps/print-plan/app.js")}
        }).to_string());
    }
    if id == crate::gantt::ID {
        return crate::apps::parse(&json!({"format":1,"revision":1,"id":id,"category":"productivity",
            "name":{"en":"Project Schedule","zh-TW":"專案甘特圖","ja":"プロジェクト工程表","ko":"프로젝트 일정"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/gantt/index.html"),
            "script":include_str!("../apps/gantt/app.js")}
        }).to_string());
    }
    if id == crate::frame_report::ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"development",
            "name":{"en":"Frame Timing","zh-TW":"畫格分析","ja":"フレーム分析","ko":"프레임 분석"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/frame-report/index.html"),
            "script":include_str!("../apps/frame-report/app.js")}
        }).to_string());
    }
    if crate::reports::analysis_view(id) {
        return crate::reports::manifest(id);
    }
    if id == crate::mail_merge::ID {
        return crate::apps::parse(&json!({"format":1,"revision":1,"id":id,"category":"productivity",
            "name":{"en":"Mail Merge","zh-TW":"批次套版","ja":"差し込み作成","ko":"일괄 문서 작성"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/mail-merge/index.html"),
            "script":include_str!("../apps/mail-merge/app.js")}
        }).to_string());
    }
    if id == crate::table_compare::ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"productivity",
            "name":{"en":"Table Compare","zh-TW":"表格比對","ja":"表の比較","ko":"표 비교"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/table-compare/index.html"),
            "script":include_str!("../apps/table-compare/app.js")}
        }).to_string());
    }
    if id == crate::inference_report::ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"development",
            "name":{"en":"Inference Performance","zh-TW":"推論效能報表","ja":"推論パフォーマンス","ko":"추론 성능"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/inference-report/index.html"),
            "script":include_str!("../apps/inference-report/app.js")}
        }).to_string());
    }
    if id == WORKFLOWS_APP {
        return crate::apps::parse(&json!({"format":1,"revision":12,"id":id,"category":"development",
            "name":{"en":"Agent Workflows","zh-TW":"Agent 工作範本","ja":"エージェントの作業テンプレート","ko":"에이전트 작업 템플릿"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/agent-workflows/index.html"),
            "script":include_str!("../apps/agent-workflows/app.js")}
        }).to_string());
    }
    if id == crate::tool_profile::ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"development",
            "name":{"en":"Tool Performance","zh-TW":"工具效能","ja":"ツールの性能","ko":"도구 성능"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/tool-profile/index.html"),
            "script":include_str!("../apps/tool-profile/app.js")}
        }).to_string());
    }
    if id == crate::usage_report::ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"development",
            "name":{"en":"Token Usage","zh-TW":"模型用量報表","ja":"トークン使用量","ko":"토큰 사용량"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/usage-report/index.html"),
            "script":include_str!("../apps/usage-report/app.js")}
        }).to_string());
    }
    if id == crate::log_viewer::ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"development",
            "name":{"en":"Log Viewer","zh-TW":"日誌檢視器","ja":"ログビューア","ko":"로그 뷰어"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/log-viewer/index.html"),
            "script":include_str!("../apps/log-viewer/app.js")}
        }).to_string());
    }
    if id == crate::version_compare::ID {
        return crate::apps::parse(&json!({"format":1,"revision":3,"id":id,"category":"development",
            "name":{"en":"Compare Versions","zh-TW":"版本比較","ja":"バージョン比較","ko":"버전 비교"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/version-compare/index.html"),
            "script":include_str!("../apps/version-compare/app.js")}
        }).to_string());
    }
    if id == crate::raid_capacity::ID {
        return crate::apps::parse(&json!({"format":1,"revision":4,"id":id,"category":"utilities",
            "name":{"en":"RAID Capacity","zh-TW":"磁碟陣列容量","ja":"RAID 容量","ko":"RAID 용량"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/raid-capacity/index.html"),
            "script":include_str!("../apps/raid-capacity/app.js")}
        }).to_string());
    }
    if matches!(id, crate::batch_plan::MEETING | crate::batch_plan::BACKUP | crate::batch_plan::PACK | crate::batch_plan::CONTEXT) {
        return crate::batch_plan::manifest(id);
    }
    if id == crate::energy_cost::ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"utilities",
            "name":{"en":"Appliance Energy","zh-TW":"家電用電估算","ja":"家電の電気代","ko":"가전 전기 요금"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/energy-cost/index.html"),
            "script":include_str!("../apps/energy-cost/app.js")}
        }).to_string());
    }
    if id == crate::url_inspect::ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"development",
            "name":{"en":"URL Inspector","zh-TW":"網址檢視器","ja":"URL インスペクター","ko":"URL 검사기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/url-inspect/index.html"),
            "script":include_str!("../apps/url-inspect/app.js")}
        }).to_string());
    }
    if id == crate::meeting_poll::ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"productivity",
            "name":{"en":"Meeting Poll","zh-TW":"時段投票","ja":"日程投票","ko":"일정 투표"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/meeting-poll/index.html"),
            "script":include_str!("../apps/meeting-poll/app.js")}
        }).to_string());
    }
    if id == crate::xml_inspect::ID {
        return crate::apps::parse(&json!({"format":1,"revision":1,"id":id,"category":"development",
            "name":{"en":"XML Inspector","zh-TW":"XML 檢視器","ja":"XML インスペクター","ko":"XML 검사기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/xml-inspect/index.html"),
            "script":include_str!("../apps/xml-inspect/app.js")}
        }).to_string());
    }
    if id == crate::bill_split::ID {
        return crate::apps::parse(&json!({"format":1,"revision":3,"id":id,"category":"utilities",
            "name":{"en":"Bill Splitter","zh-TW":"分帳計算機","ja":"割り勘計算","ko":"더치페이 계산기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/bill-split/index.html"),
            "script":include_str!("../apps/bill-split/app.js")}
        }).to_string());
    }
    if id == crate::workdays::ID {
        return crate::apps::parse(&json!({"format":1,"revision":7,"id":id,"category":"productivity",
            "name":{"en":"Workday Calculator","zh-TW":"工作日計算機","ja":"営業日計算","ko":"영업일 계산기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/workdays/index.html"),
            "script":include_str!("../apps/workdays/app.js")}
        }).to_string());
    }
    if id == crate::timesheet::ID {
        return crate::apps::parse(&json!({"format":1,"revision":7,"id":id,"category":"productivity",
            "name":{"en":"Timesheet","zh-TW":"工時計算機","ja":"勤務時間計算","ko":"근무 시간 계산기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/timesheet/index.html"),
            "script":include_str!("../apps/timesheet/app.js")}
        }).to_string());
    }
    if id == crate::break_even::ID {
        return crate::apps::parse(&json!({"format":1,"revision":1,"id":id,"category":"productivity",
            "name":{"en":"Break-even Calculator","zh-TW":"損益兩平試算","ja":"損益分岐点計算","ko":"손익분기점 계산기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/break-even/index.html"),
            "script":include_str!("../apps/break-even/app.js")}
        }).to_string());
    }
    if id == crate::image_size::FRAME_ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"development",
            "name":{"en":"Frame Memory","zh-TW":"畫格記憶體估算器","ja":"フレームメモリ計算","ko":"프레임 메모리 계산기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/frame-memory/index.html"),
            "script":include_str!("../apps/frame-memory/app.js")}
        }).to_string());
    }
    if id == crate::image_size::ID {
        return crate::apps::parse(&json!({"format":1,"revision":3,"id":id,"category":"utilities",
            "name":{"en":"Image Size Calculator","zh-TW":"圖片尺寸計算器","ja":"画像サイズ計算機","ko":"이미지 크기 계산기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/image-size/index.html"),
            "script":include_str!("../apps/image-size/app.js")}
        }).to_string());
    }
    if id == crate::subnet::ID {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"utilities",
            "name":{"en":"Subnet Calculator","zh-TW":"子網計算器","ja":"サブネット計算機","ko":"서브넷 계산기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/subnet/index.html"),
            "script":include_str!("../apps/subnet/app.js")}
        }).to_string());
    }
    if id == crate::permission_mode::ID {
        return crate::apps::parse(&json!({"format":1,"revision":3,"id":id,"category":"development",
            "name":{"en":"File Permissions","zh-TW":"檔案權限計算器","ja":"ファイル権限","ko":"파일 권한"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/permissions/index.html"),
            "script":include_str!("../apps/permissions/app.js")}
        }).to_string());
    }
    if id == crate::color_contrast::ID {
        return crate::apps::parse(&json!({"format":1,"revision":3,"id":id,"category":"development",
            "name":{"en":"Color Contrast","zh-TW":"色彩對比","ja":"色のコントラスト","ko":"색상 대비"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/color-contrast/index.html"),
            "script":include_str!("../apps/color-contrast/app.js")}
        }).to_string());
    }
    if id == "development.uuid" {
        return crate::apps::parse(&json!({"format":1,"revision":4,"id":id,"category":"development",
            "name":{"en":"UUID Tools","zh-TW":"UUID 工具","ja":"UUID ツール","ko":"UUID 도구"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/uuid/index.html"),
            "script":include_str!("../apps/uuid/app.js")}
        }).to_string());
    }
    if id == "development.text-diff" {
        return crate::apps::parse(&json!({"format":1,"revision":7,"id":id,"category":"development",
            "name":{"en":"Text Diff","zh-TW":"文字比對","ja":"テキスト比較","ko":"텍스트 비교"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/text-diff/index.html"),
            "script":include_str!("../apps/text-diff/app.js")}
        }).to_string());
    }
    let (category, names) = match id {
        "office.text-stats" => (
            "productivity",
            ["Text Statistics", "文字統計", "文字数カウント", "글자 수"],
        ),
        "development.timestamp" => (
            "development",
            [
                "Timestamp Converter",
                "時間戳轉換",
                "タイムスタンプ変換",
                "타임스탬프 변환",
            ],
        ),
        "utilities.units" => (
            "utilities",
            ["Unit Converter", "單位換算", "単位換算", "단위 변환"],
        ),
        _ => bail!("未知的本機工具"),
    };
    let mut html = include_str!("../apps/local-tools/index.html")
        .replace("@APP@", id)
        .replace("@NAMES@", &serde_json::to_string(&names)?);
    if id == "development.timestamp" {
        let cities = crate::world_time::cities().collect::<Vec<_>>();
        html = html.replace("@GROUPS@", &serde_json::to_string(&cities)?);
    }
    if id == "utilities.units" {
        html = html.replace(
            "@GROUPS@",
            &serde_json::to_string(&crate::calculator::GROUPS.iter()
                .map(serde_json::to_value)
                .chain(crate::calculator::ECONOMY.iter().map(serde_json::to_value))
                .collect::<Result<Vec<_>, _>>()?)?,
        );
    }
    crate::apps::parse(&json!({"format":1,"revision":if id == "utilities.units" { 9 } else { 8 },"id":id,"category":category,
        "name":{"en":names[0],"zh-TW":names[1],"ja":names[2],"ko":names[3]},
        "fields":[],"actions":[],"view":{"type":"web","html":html,"script":include_str!("../apps/local-tools/tools.js")}
    }).to_string())
}

pub(super) fn stats(input: &str) -> Value {
    let mut paragraphs = 0;
    let mut lines = 0;
    let mut inside = false;
    let (mut lf, mut crlf, mut cr) = (0, 0, 0);
    for (line, ending) in crate::codec::lines_with_endings(input) {
        match ending {
            "\n" => lf += 1,
            "\r\n" => crlf += 1,
            "\r" => cr += 1,
            _ => {}
        }
        lines += 1;
        let nonempty = !line.trim().is_empty();
        if nonempty && !inside {
            paragraphs += 1
        }
        inside = nonempty;
    }
    json!({"bytes":input.len(),"characters":input.chars().count(),"non_space":input.chars().filter(|c|!c.is_whitespace()).count(),"words":input.split_whitespace().count(),"lines":lines,"paragraphs":paragraphs,"line_endings":{"lf":lf,"crlf":crlf,"cr":cr}})
}

// 高精度時間戳以字串輸出，避免 JSON 用戶端將 19 位數整數轉成浮點數。
fn timestamp_decimal(ns: i128, places: u32) -> String {
    let scale = 10i128.pow(places);
    let sign = if ns < 0 { "-" } else { "" };
    let value = ns.abs();
    let whole = value / scale;
    let fraction = value % scale;
    if fraction == 0 {
        return format!("{sign}{whole}");
    }
    let suffix = format!("{fraction:0width$}", width = places as usize);
    format!("{sign}{whole}.{}", suffix.trim_end_matches('0'))
}

pub(super) fn timestamp_zoned(input: &str, from: &str, zone: &str) -> Result<Value> {
    let mut result = timestamp(input, from)?;
    let utc = result["utc"].as_str().context("缺少 UTC 時間")?;
    let local = utc.parse::<jiff::Timestamp>()?.to_zoned(crate::world_time::resolve(zone)?);
    ensure!((1..=9999).contains(&local.year()), "當地年份須在 1 至 9999 年之間");
    // 沿用 UTC 小數秒，避免換算時丟失精度或省略尾端的零。
    let offset = local.offset().seconds();
    let n = offset.unsigned_abs();
    let mut value = format!("{}{}{}{:02}:{:02}", local.strftime("%Y-%m-%dT%H:%M:%S"),
        &utc[19..utc.len()-1], if offset < 0 { '-' } else { '+' }, n / 3600, n / 60 % 60);
    if n % 60 != 0 {
        value.push_str(&format!(":{:02}", n % 60));
    }
    result["local"] = json!(value);
    result["zone"] = json!(local.time_zone().iana_name().unwrap_or(zone));
    Ok(result)
}

pub(super) fn timestamp(input: &str, from: &str) -> Result<Value> {
    let text = input.trim();
    let t = match from {
        "s" | "ms" | "us" | "ns" => {
            let scale = match from {
                "s" => 1_000_000_000,
                "ms" => 1_000_000,
                "us" => 1_000,
                _ => 1,
            };
            let ns = text.parse::<i128>()?.checked_mul(scale).context("時間超出範圍")?;
            let seconds = i64::try_from(ns.div_euclid(1_000_000_000))?;
            DateTime::<Utc>::from_timestamp(seconds, ns.rem_euclid(1_000_000_000) as u32)
                .context("時間超出範圍")?
        }
        "iso_week" | "ordinal" => {
            let pattern = if from == "iso_week" { "%G-W%V-%u" } else { "%Y-%j" };
            let date = chrono::NaiveDate::parse_from_str(text, pattern)?;
            ensure!(date.format(pattern).to_string() == text, "日期格式錯誤");
            date.and_time(chrono::NaiveTime::MIN).and_utc()
        }
        "rfc3339" => {
            let t = DateTime::parse_from_rfc3339(text)?;
            ensure!(t.timestamp_subsec_nanos() < 1_000_000_000, "不支援閏秒");
            if let Some((_, rest)) = text.split_once('.') {
                ensure!(rest.bytes().take_while(u8::is_ascii_digit).skip(9).all(|c| c == b'0'),
                    "小數秒精度不可超過奈秒");
            }
            t.with_timezone(&Utc)
        }
        _ => bail!("時間格式錯誤"),
    };
    ensure!((1..=9999).contains(&t.year()), "UTC 年份須在 1 至 9999 年之間");
    let mut result = json!({"iso_week":t.format("%G-W%V-%u").to_string(),
        "ordinal":t.format("%Y-%j").to_string()});
    if matches!(from, "us" | "ns") || t.timestamp_subsec_nanos() % 1_000_000 != 0 {
        let ns = i128::from(t.timestamp()) * 1_000_000_000 + i128::from(t.timestamp_subsec_nanos());
        result["utc"] = json!(t.to_rfc3339_opts(SecondsFormat::Nanos, true));
        result["seconds"] = json!(timestamp_decimal(ns, 9));
        result["milliseconds"] = json!(timestamp_decimal(ns, 6));
        result["microseconds"] = json!(timestamp_decimal(ns, 3));
        result["nanoseconds"] = json!(ns.to_string());
    } else {
        result["utc"] = json!(t.to_rfc3339_opts(SecondsFormat::Millis, true));
        result["milliseconds"] = json!(t.timestamp_millis());
        result["seconds"] = json!(t.timestamp_millis() as f64 / 1000.0);
    }
    Ok(result)
}

#[test]
fn timestamp_calendar_roundtrip() {
    for (utc, week, ordinal) in [
        ("0001-01-01", "0001-W01-1", "0001-001"),
        ("2019-12-30", "2020-W01-1", "2019-364"),
        ("2021-01-01", "2020-W53-5", "2021-001"),
        ("2024-12-31", "2025-W01-2", "2024-366"),
        ("9999-12-31", "9999-W52-5", "9999-365"),
    ] {
        let value = timestamp(week, "iso_week").unwrap();
        assert_eq!(value, timestamp(ordinal, "ordinal").unwrap());
        assert_eq!(value["utc"], format!("{utc}T00:00:00.000Z"));
        assert_eq!(value["iso_week"], week);
        assert_eq!(value["ordinal"], ordinal);
    }
    for input in ["2021-W53-1", "2020-W01-0", "2024-W1-1", "9999-W52-6"] {
        assert!(timestamp(input, "iso_week").is_err());
    }
    for input in ["2023-366", "0000-001", "2024-1", "2024-000"] {
        assert!(timestamp(input, "ordinal").is_err());
    }
    assert_eq!(timestamp("2021-01-01T01:00:00+08:00", "rfc3339").unwrap()["ordinal"], "2020-366");
}

// CLI 保留原工具名。桌面和客體有獨立名稱空間，避免同名工具互相遮蔽。
fn name(t: &Tool) -> String {
    if t.namespace == "cli" {
        t.name.clone()
    } else {
        format!("{}.{}", t.namespace, t.name())
    }
}
fn mcp_schema(tool: &Tool, schema_only: bool) -> Value {
    let mut schema = json!({"name":name(tool)});
    schema["inputSchema"] = tool.input_schema();
    if !schema_only {
        schema["description"] = Value::String(tool.description.clone());
    }
    schema
}

// 僅在工具已獲授權且可用時提供修正資訊，不回傳輸入值或未知欄名。
#[derive(Debug)]
struct ArgumentFailure(Value);

impl std::fmt::Display for ArgumentFailure {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        self.0.fmt(f)
    }
}

impl std::error::Error for ArgumentFailure {}

fn checked_arguments(tool: &Tool, input: Value) -> Result<std::collections::BTreeMap<String, String>> {
    let mut args = std::collections::BTreeMap::new();
    let mut non_string = Vec::new();
    let mut unexpected = 0;
    let object = input.is_object();
    if let Value::Object(fields) = input {
        for (key, value) in fields {
            if !tool.params.contains_key(&key) {
                unexpected += 1;
            } else if let Value::String(text) = value {
                args.insert(key, text);
            } else {
                non_string.push(key);
            }
        }
    }
    if object && unexpected == 0 && non_string.is_empty() && tool.accepts(&args) {
        return Ok(args);
    }
    let mut issues = tool.argument_issues(&args);
    issues.missing.retain(|key| !non_string.contains(key));
    issues.unexpected_count = unexpected;
    let mut details = json!(issues);
    details["non_string"] = json!(non_string);
    details["expected_object"] = json!(!object);
    Err(ArgumentFailure(json!({
        "error":"invalid_tool_arguments", "execution_state":"not_dispatched", "dispatched":false,
        "tool":name(tool), "inputSchema":tool.input_schema(),
        "argument_issues":details,
        "hint":"請依 inputSchema 提供字串物件，補齊缺少的欄位、移除多餘欄位並修正型別或選項。若有 invalid_json，請核對內層 JSON 格式、同一物件的重複鍵及重複編碼，再用新請求送出。"
    })).into())
}

// 一般通道只接收客體讀值與純資料運算。背景桌面另用受限的工具清單。
#[cfg(target_os = "linux")]
pub(crate) const APPLE_TOOL_FRAME: u8 = 0x8a;

#[cfg(any(target_os = "linux", test))]
pub(crate) fn apple_tool_reply(request: &str) -> Option<String> {
    let (id, payload) = request.split_once('\t')?;
    uuid::Uuid::parse_str(id).ok()?;
    // 固定順序，讓只讀第一頁的舊版 Apple App 優先取得原有工具。
    const NAMES: &[&str] = &[
        "system_pressure", "memory_status", "calculate", "convert_all_units", "estimate_transfer", "calculate_integer",
        "text_stats", "text_diff", "text_patch", "text_patch_reverse", "data_codec",
        "data_checksums", "timestamp_convert", "find_meeting_time", "convert_world_time", "json_pointer",
        "json_tools", "table_query", "uuid_inspect", "uuid_convert", "regex_test",
        "table_tools", "table_join", "json_keys", "json_merge", "json_patch",
        "json_apply", "json_compare_records", "text_frequency", "color_contrast", "json_find_key", "data_pipeline", "text_diff_select", "text_diff_whitespace", "text_lines", "json_zip", "json_concat",
        "split_bill",
        "board_replay", "board_variation", "mines_hint", "starlight_hint", "starlight_play", "tide_drop", "tide_hint", "timesheet_total", "subnet_calc", "permission_mode", "permission_compare", "permission_umask", "permission_apply_umask", "workday_calc", "json_rank", "json_pointer_page", "json_set", "text_diff_ranges", "image_size_calc", "image_print_size", "weighted_average", "compare_unit_prices", "compare_lists", "cron_preview", "cron_overlap", "cron_windows", "recipe_scale", "trip_cost", "raid_capacity", "energy_cost", "url_inspect", "json_rank_grouped",
        "data_verify_checksum_entry", "uuid_filter", "timestamp_zoned", "percentage_calc", "table_compare", "frame_memory", "break_even", "mail_merge", "budget_report", "aging_report", "reconcile_report", "output_check", "table_profile", "cashflow_report", "purchase_plan", "subscription_calendar", "storage_report", "output_eval", "batch_plan", "usage_report",
        "xml_inspect", "meeting_poll", "meeting_windows", "table_mask", "table_stack", "trace_report", "har_report", "coverage_report", "junit_report", "test_stability", "schema_migration", "expense_claim", "sales_quote", "team_plan", "shift_plan", "env_compare", "context_preview",
    ];
    const LIMIT: usize = 16384;
    let (payload, names) = match payload.strip_prefix("workspace\t") {
        // 舊版 Apple App 僅接受兩項工具，保留原目錄。
        Some("list") => ("list", &["desktop_workspaces", "desktop_open_background"][..]),
        Some(request) => (if request == "list-v2" { "list" } else { request },
            &["desktop_workspaces", "desktop_open_background", "desktop_open_group"][..]),
        None => (payload, NAMES),
    };
    let policy = Policy {
        allow: names.iter().copied().map(str::to_owned).collect(),
        ..Policy::default()
    };
    let result = if payload == "list" || payload.starts_with("list\t") {
        let page = || -> Option<Value> {
            let offset = match payload.strip_prefix("list\t") {
                Some(raw) => raw.parse::<usize>().ok()?,
                None => 0,
            };
            let catalog = catalog::tools();
            let available: Vec<_> = names.iter().filter_map(|&name| {
                catalog.iter().find(|tool| tool.name == name && policy.permits(tool) && catalog::available(tool))
            }).collect();
            let mut tools = Vec::new();
            // 預留識別碼、分隔符號、JSON 外框及最大續頁位置的空間。
            let mut bytes = id.len() + 1 + json!({"tools":[],"next_offset":available.len()}).to_string().len();
            for tool in available.get(offset..)? {
                let schema = tool.schema();
                bytes += schema.to_string().len() + usize::from(!tools.is_empty());
                if bytes > LIMIT { break; }
                tools.push(schema);
            }
            if tools.is_empty() { return None; }
            let next = offset + tools.len();
            let mut result = json!({"tools":tools});
            if next < available.len() { result["next_offset"] = json!(next); }
            Some(result)
        };
        page().unwrap_or_else(|| json!({"error":"工具清單位置無效或單項超過通道上限"}))
    } else {
        let (name, args) = payload.split_once('\t')?;
        let service = Service::new(Bridge {
            manifest: || None,
            dispatch: |_| bail!("客體工具不可派送桌面操作"),
        }, policy);
        let invoke = || -> Result<Value> {
            ensure!(service.policy.allow.contains(name), "未開放此工具");
            service.invoke(name, serde_json::from_str(args)?)
        };
        invoke().unwrap_or_else(|error| match error.downcast::<ArgumentFailure>() {
            Ok(ArgumentFailure(details)) => details,
            Err(_) => json!({"error":"工具不可用或參數錯誤，請檢查工具定義。"}),
        })
    };
    let reply = format!("{id}\t{result}");
    Some(if reply.len() > LIMIT {
        format!("{id}\t{}", json!({"error":"工具結果超過 16 KiB，請縮小範圍。"}))
    } else {
        reply
    })
}

#[test]
fn apple_guest_tools_are_scoped_and_share_mcp_schemas() -> Result<()> {
    let id = uuid::Uuid::new_v4();
    let invoke = |payload: &str| -> Result<Value> {
        let reply = apple_tool_reply(&format!("{id}\t{payload}")).unwrap();
        let (tag, body) = reply.split_once('\t').unwrap();
        assert_eq!(tag, id.to_string());
        Ok(serde_json::from_str(body)?)
    };
    let mut entries = Vec::new();
    let mut request = "list".to_owned();
    loop {
        let page = invoke(&request)?;
        assert!(page.to_string().len() + 37 <= 16384);
        let tools = page["tools"].as_array().unwrap();
        assert!(!tools.is_empty());
        entries.extend_from_slice(tools);
        let Some(offset) = page["next_offset"].as_u64() else { break };
        assert_eq!(offset as usize, entries.len());
        request = format!("list\t{offset}");
    }
    let names: std::collections::HashSet<_> = entries.iter().map(|t| t["name"].as_str().unwrap()).collect();
    assert_eq!(names.len(), entries.len());
    assert!(names.contains("json_compare_records") && names.contains("table_join"));
    assert!(names.contains("json_pointer_page"));
    let paged=json!({"text":"[9007199254740993]","pointer":"/0","page":"1"});
    assert_eq!(invoke(&format!("json_pointer_page\t{paged}"))?["chunk"],"9007199254740993");
    let invalid = invoke(concat!("json_tools\t", r#"{"mode":"SORT","text":"private-input"}"#))?;
    assert_eq!(invalid["argument_issues"]["suggested_choices"]["mode"], "sort");
    assert_eq!(invalid["dispatched"], false);
    assert!(!invalid.to_string().contains("private-input"));
    assert!(names.contains("data_verify_checksum_entry"));
    let checksum = json!({"text":"abc","from":"utf8","manifest":format!("{}  sample","0".repeat(64)),"filename":"sample"});
    assert_eq!(invoke(&format!("data_verify_checksum_entry\t{checksum}"))?["matches"], false);
    assert!(names.contains("json_rank_grouped"));
    let grouped = json!({"text":"[2,3,2,1]","from":"array","rows_pointer":"","pointer":"","group_pointer":"","order":"asc","limit":"1"});
    assert_eq!(invoke(&format!("json_rank_grouped\t{grouped}"))?["text"], "[2,3,1]");
    assert!(names.contains("json_rank"));
    let rank = json!({"text":"[2,3,1]","from":"array","rows_pointer":"","pointer":"","order":"asc","limit":"2"});
    assert_eq!(invoke(&format!("json_rank\t{rank}"))?["text"], "[1,2]");
    assert!(names.contains("image_size_calc"));
    let dimensions = json!({"source":"4032x3024","target":"1920x1080","anchor":"center"});
    assert_eq!(invoke(&format!("image_size_calc\t{dimensions}"))?["crop_in_source"]["y"],378);
    assert!(names.contains("cron_preview"));
    let cron = json!({"expression":"@monthly","after":"2026-12-31T12:00","count":"1"});
    assert_eq!(invoke(&format!("cron_preview\t{cron}"))?["runs"][0],"2027-01-01T00:00");
    assert!(names.contains("workday_calc"));
    let broken = invoke(&format!("workday_calc\t{}", json!({"request":"{\"private-input\":"})))?;
    assert_eq!(broken["argument_issues"]["invalid_json"]["request"]["reason"], "invalid_syntax");
    assert_eq!(broken["dispatched"], false);
    assert!(!broken.to_string().contains("private-input"));
    let work = json!({"request":r#"{"start":"2024-02-28","offset":2,"holidays":["2024-02-29"]}"#});
    assert_eq!(invoke(&format!("workday_calc\t{work}"))?["end"], "2024-03-04");
    assert!(names.contains("split_bill"));
    let bill = json!({"request":r#"{"decimals":0,"people":[{"name":"甲","paid":"101"},{"name":"乙","paid":"0"}]}"#});
    assert_eq!(invoke(&format!("split_bill\t{bill}"))?["transfers"][0]["amount"], "50");
    assert!(names.contains("permission_compare"));
    assert_eq!(invoke("permission_compare\t{\"before\":\"0644\",\"after\":\"2750\"}")?["added"]["octal"], "2110");
    assert!(names.contains("permission_apply_umask"));
    assert_eq!(invoke("permission_apply_umask\t{\"mode\":\"2775\",\"mask\":\"027\"}")?["result"]["octal"], "2750");
    assert!(names.contains("permission_mode") && names.contains("permission_umask"));
    assert_eq!(invoke("permission_mode\t{\"mode\":\"rwsr-x--T\"}")?["octal"], "5750");
    assert_eq!(invoke("permission_umask\t{\"mask\":\"027\"}")?["file"]["octal"], "0640");
    assert!(names.contains("text_diff_ranges"));
    let args = json!({"left":"保留\n","right":"保留\n新增","context":"2"});
    let locations = invoke(&format!("text_diff_ranges\t{args}"))?;
    assert_eq!(serde_json::from_str::<Value>(locations["text"].as_str().unwrap())?,
        json!({"hunk":1,"old_start":2,"old_count":0,"new_start":2,"new_count":1}));
    assert!(names.contains("text_diff_whitespace"));
    let args = json!({"left":" a\t\r\n","right":"a\n","context":"3","whitespace":"edges"});
    assert_eq!(invoke(&format!("text_diff_whitespace\t{args}"))?["equal"], true);
    assert!(names.contains("text_diff_select"));
    let args = json!({"left":"a\nb\n","right":"x\na\nc\n","context":"0","hunks":"2"});
    let selected = invoke(&format!("text_diff_select\t{args}"))?;
    assert_eq!(crate::text_diff::apply("a\nb\n",selected["text"].as_str().unwrap(),false)?["text"],"a\nc\n");
    assert!(names.contains("data_pipeline"));
    let pipeline = |steps: Value| invoke(&format!("data_pipeline\t{}", json!({
        "text":"{\"rows\":[{\"id\":\"001\",\"n\":3},{\"id\":\"002\",\"n\":12}]}",
        "steps":steps.to_string()
    })));
    let result = pipeline(json!([
        {"op":"select","pointer":"/rows"},
        {"op":"filter","pointer":"/n","test":"gt","value":"5"},
        {"op":"table","from":"records","to":"csv","action":"convert"}
    ]))?;
    assert_eq!(result, json!({"text":"id,n\n002,12","bytes":11,"steps":3}));
    for bad in [json!([]), json!([{"op":"shell"}]),
                json!([{"op":"json_merge","patch":{"pointer":"","call_id":"other"}}])] {
        assert!(pipeline(bad)?["error"].is_string());
    }
    assert!(!names.contains("desktop_workspaces") && !names.contains("desktop_open_background"));
    for denied in ["desktop_open_background\t{}", "workspace\tdesktop_switch_workspace\t{}",
                   "workspace\tcalculate\t{}", "workspace\tdesktop_move_window\t{}"] {
        assert!(invoke(denied)?["error"].is_string());
    }
    #[cfg(target_os = "linux")]
    {
        assert_eq!(invoke("workspace\tlist")?["tools"].as_array().unwrap().len(), 2);
        let page = invoke("workspace\tlist-v2")?;
        let entries = page["tools"].as_array().unwrap();
        assert_eq!(entries.iter().map(|t| t["name"].as_str().unwrap()).collect::<Vec<_>>(),
                   ["desktop_workspaces", "desktop_open_background", "desktop_open_group"]);
        assert!(entries[1]["parameters"]["properties"]["id"]["enum"].as_array().unwrap().contains(&json!("calculator")));
    }
    for bad in ["list\t-1", "list\t{}", "list\t99999", "list\t1\t2"] {
        assert!(invoke(bad)?["error"].is_string());
    }
    assert!(entries.iter().any(|t| t["name"] == "calculate"));
    assert!(entries.iter().all(|t| t["strict"] == true));
    let delta = crate::text_diff::compare("舊文", "新版", 0)?;
    for (tool, text, expected) in [("text_patch", "舊文", "新版"), ("text_patch_reverse", "新版", "舊文")] {
        assert!(entries.iter().any(|t| t["name"] == tool));
        let args = json!({"text":text, "patch":delta["text"]});
        assert_eq!(invoke(&format!("{tool}\t{args}"))?["text"], expected);
    }
    assert!(invoke("calculate\t{\"expression\":\"6*7\"}")?.to_string().contains("42"));
    for invalid in ["desktop.open_app\t{}", "host_file_open\t{}", "calculate\t{}", "text_stats\t[]"] {
        assert!(invoke(invalid)?["error"].is_string());
    }
    assert!(apple_tool_reply("wrong-id\tlist").is_none());
    Ok(())
}

pub struct Bridge {
    pub manifest: fn() -> Option<String>,
    pub dispatch: fn(&str) -> Result<Value>,
}
// 開啟視窗需要前景 Session，背景 Agent 不應收到此工具。
static OPEN: std::sync::LazyLock<Tool> = std::sync::LazyLock::new(|| {
    Tool::new(
        "desktop",
        "open_app",
        "Open an installed app by ID on the unlocked desktop when requested. Use search_apps first. Confirmation means the view was sent, not that loading finished.",
        &["id"],
    )
});
// 這些本機工具的規格不需要桌面清單。搜尋和列舉在執行時才依要求查詢桌面。
fn local_definition(key: &str) -> bool {
    matches!(key, "desktop.local_time" | "desktop.find_tools" | "desktop.list_tools" | "desktop.calculate_flow")
}

static FLOW: std::sync::LazyLock<Tool> = std::sync::LazyLock::new(|| {
    Tool::new(
        "desktop",
        "calculate_flow",
        r#"多步純計算，將前一步的結果直接交給下一步，減少資料往返。request 是 JSON 字串，例如 {"calls":[{"name":"calculate","arguments":{"expression":"137*2"}},{"name":"text_stats","arguments":{"text":{"from":0,"pointer":"/result"}}}],"outputs":{"digits":{"from":1,"pointer":"/characters"}}}。限 1 至 16 步，僅限本連線允許的 CLI 純計算工具，不讀檔、不開啟程式。from 從 0 起算，pointer 是 JSON Pointer。每步可加 "when":{"from":0,"expect":[{"pointer":"/count","gt":0}],"otherwise":null}，from 可填 "inputs" 或先前步驟。全部符合才呼叫，否則以 otherwise 常值代替，預設 null，成功報告或批次結果列的 skipped 列出略過的索引。可將共用資料放入 inputs 物件，參數或 bindings 用 {"from":"inputs","pointer":"/text"} 讀取，input_schema 可在計算前核對輸入。加 "batch":{"pointer":"/rows","id":"/key"} 可對 inputs.rows 逐筆套用同一流程，每筆物件當作 inputs，id 選填，須指向唯一字串。可在 batch 內加 "shared":"/設定" 及選填 shared_schema。參數、bindings 和 when 可用 "from":"shared" 讀取該共用物件，路徑不可與逐筆陣列重疊。先整批預檢，含續頁總計最多 16 次呼叫。result 依序列出 index、選填 id 和 result，預設出錯即停止且不交付結果，failed_row 從 0 起算。批次可在最外層加 "continue_on_error":true，整批預檢通過後，單筆資料錯誤仍繼續。若有失敗會回傳 ok=false、error=batch_rows_failed、batch.failed 及逐筆 result，失敗列只有 index、error、failed_index 和選用的 stopped。修正失敗資料後保留原陣列，在最外層加 "row_indices":[1,3] 可只重跑原第 2、4 筆。索引從 0 起算且不得重複，全表識別碼仍須唯一。只回傳選中列，依原次序保留原 index。限制或權限錯誤仍停止。可加 "plan_only":true 只檢查流程規格，不執行計算或讀取對話結果。plan 逐步列出 index、tool、depends_on（直接相依索引）、deferred（執行時才可核對的參數數量）及 max_calls 上限。ok 僅表示通過靜態檢查。最外層可加 "timeout_ms":5000 設定整個流程的時限（1 至 600000 毫秒），含整批預檢和續頁。單獨預檢只查格式。工具返回後若已逾時，回報 flow_timeout 且不交付部分結果。可加 "profile":true 取得每步的 elapsed_us 和 calls（含續頁）。陣列可加 each 逐項取值，例如 {"from":0,"pointer":"/changes","each":"/key/0"}，也可用 "each":{"id":"/key/0","kind":"/kind"} 為每列選取 1 至 16 個具名欄位，保留型別。用 "each":["/key/0","/kind"] 依序取 1 至 16 欄成二維陣列，保留型別。三種形式都可用於 collect、outputs、bindings 或加上 format=json 的直接參數。參數可用 {"json":{"text":null},"bindings":{"/text":{"from":0,"pointer":"/text"}}} 組裝 JSON 字串。每步可加 expect 條件，例如 [{"pointer":"/bytes","lte":4096}]，支援數值 lt、lte、gt、gte 及 contains，可加 each 逐列驗證，例如 {"pointer":"/items","each":"/count","gt":0}。分頁工具可在單步加 "collect":{"pointer":"/changes","each":"/key/0","max_pages":3}，自動續查 request.offset 到 next_offset 為 null，合併為 items。collect 可加 "metadata":{"摘要":"/summary"}，指定 1 至 16 個具名 JSON Pointer，逐頁相同才在 metadata 保留一份，缺欄或值不一致即失敗。含續頁最多 16 次計算，超頁失敗。省略 outputs 時只回傳最後結果。可加 output_schema 檢查最終結果，例如 {"type":"object","required":["digits"]}，不符時不回傳資料。失敗時檢查 failed_index 和 error。可加 "failure_context":true，失敗時另回傳 stopped.stage、已完成的步數 completed 和適用時從 1 起算的 page，不含部分結果。"#,
        &["request"],
    )
});
// 原生對話共用 MCP 的計算引擎及子工具驗證。對話紀錄只能由此次 Agent 解析。
pub(super) fn conversation_flow_tool() -> Tool {
    let mut tool = FLOW.clone();
    tool.description.push_str(
        r#"用 is:checkable 尋找可串接工具。僅限原生對話的參數或 bindings，可將 from 改為 {"call_id":"呼叫 ID 或 result_ref","source":"result"}，直接取用本對話成功的非私密結果。例如 {"from":{"call_id":"log","source":"result"},"pointer":"/stdout"} 取原文。source 選 stdout 則先將 stdout 解析為 JSON。不能在 outputs 直接引用紀錄。"#,
    );
    tool.description_terms = Default::default();
    tool
}

pub(super) fn conversation_flow(agent: &super::Agent<'_>, request: &str) -> Result<Value> {
    let params = serde_json::from_str(request)
        .map_err(|_| anyhow::anyhow!("request 須為有效的流程 JSON"))?;
    let service = Service::new(
        Bridge {
            manifest: || None,
            dispatch: |_| bail!("純計算流程不能派送桌面操作"),
        },
        Policy::default(),
    );
    let deadline = |_: f64, _: usize, _: &str| {
        ensure!(!agent.temporary.is_some_and(|until| std::time::Instant::now() >= until), "臨時對話已逾時");
        Ok(())
    };
    let run = Execution {
        stop: agent.stop.map(AsRef::as_ref),
        notify: Some(&deadline),
        ..Execution::default()
    };
    service.run_flow(&params, run, false, &agent.tools, Some(&|id| agent.result_observation(id).ok()))
}

static FIND: std::sync::LazyLock<Tool> = std::sync::LazyLock::new(|| {
    Tool::new(
        "desktop",
        "find_tools",
        "搜尋此連線可用的工具及參數。前加 ids: 只列完整 ID 字串，options: 列必填字串參數和選項（空陣列表示沒有列舉），schema: 只查輸入規格 inputSchema。查詢前加 brief: 只列 id、mcp_name 和參數名 params，選定後以 id 重新查完整規格。可用 app:套件ID、app:完整顯示名稱或 app:前綴*，如 app:development.*（可接參數條件及用途，例如 app:development.json param:mode=sort，單一套件也可用操作簡稱如 app:development.json list keys）、完整工具名稱、用途或 cli:、desktop:、system: 前綴。用 multi:文字統計 | 計算機 同查最多六個用途，結果交錯去重。將 multi: 換成 first: 可只取各項首選，重複的工具只列一次。task_offsets 依序列出每項首個候選從 0 起算的全域位置，無符合項為 null。用 is:checkable 篩選支援數值預檢的工具，is:transformable 篩選支援結果轉換的工具，is:core 篩選 Agent 核心工具。用 name:json_*,table_query 比對任一短名稱，逗號分隔最多 16 項，每項最多一個星號。用 exclude:json_tools,table_* 依相同規則排除工具。用 inputs:text,mode=sort 找出只需其中部分或全部欄位的工具（至少一欄）。用 args:text,mode=sort 精確指定全部參數，args:() 查無參數工具。可在用途前加 param:參數、param:參數=選項 或 param:*=選項（任一參數）。呼叫時使用 mcp_name。",
        &["query"],
    )
});
static LIST: std::sync::LazyLock<Tool> = std::sync::LazyLock::new(|| {
    Tool::new(
        "desktop",
        "list_tools",
        "前加 ids: 只列完整 ID 並省略 mcp_names，options: 取得與工具同序的參數選項，schema: 取得與工具同序的 inputSchemas。依 app:套件ID、app:完整顯示名稱或 app:前綴*，如 app:development.*（可接參數條件及用途，例如 app:development.json param:mode=sort，單一套件也可用操作簡稱如 app:development.json list keys）、關鍵字或命名空間列出此連線可用的工具。用 multi:文字統計 | 計算機 同查最多六個用途，結果交錯去重。將 multi: 換成 first: 可只取各項首選，重複的工具只列一次。task_offsets 依序列出每項首個候選從 0 起算的全域位置，無符合項為 null。用 is:checkable 篩選支援數值預檢的工具，is:transformable 篩選支援結果轉換的工具，is:core 篩選 Agent 核心工具。用 name:json_*,table_query 比對任一短名稱，逗號分隔最多 16 項，每項最多一個星號。用 exclude:json_tools,table_* 依相同規則排除工具。用 inputs:text,mode=sort 找出只需其中部分或全部欄位的工具（至少一欄）。用 args:text,mode=sort 精確指定全部參數，args:() 查無參數工具。可用 param:參數、param:參數=選項 或 param:*=選項（任一參數）篩選。query 可留空，offset 從 0 開始。用 next_offset 續查，mcp_names 可直接用於 tools/call。查詢前加 brief: 會附上與 tools 順序相同的參數名稱陣列 params。",
        &["query", "offset"],
    )
});

fn local_catalog(kernel: &[Tool]) -> super::ToolCatalog<'_> {
    let mut tools = super::tool_catalog(kernel, !kernel.is_empty(), false);
    // 探索留在本機，和派送共用同一份篩選規則，無需建立對話紀錄。
    tools.desktop.retain(|t| {
        !matches!(t.name(), "find_tools" | "list_tools" | "calculate_flow")
            && (!kernel.is_empty() || t.name() == "local_time")
    });
    tools.desktop.extend([&*FIND, &*LIST, &*FLOW]);
    if !kernel.is_empty() {
        tools.desktop.push(&OPEN);
    }
    tools.desktop.sort_unstable_by_key(|t| t.name());
    tools
}
impl Bridge {
    // 不讀取系統帳號的私密設定。離線測試與獨立設定檔沿用原本的資料來源。
    #[cfg(target_os = "linux")]
    fn public_query(&self, name: &str, arguments: Value) -> Result<Value> {
        let raw = json!({"namespace":"provider","name":name,"arguments":arguments});
        let value = (self.dispatch)(&raw.to_string())?;
        ensure!(value.get("error").is_none(), "桌面無法提供這項公開查詢");
        Ok(value)
    }

    #[cfg(target_os = "linux")]
    fn provider_job(&self, tool: &str, args: Value, run: &Execution<'_>) -> Result<Value> {
        let call = |name: &str, arguments: &Value| -> Result<Value> {
            let request = json!({"namespace":"provider","name":name,"arguments":arguments});
            let value = (self.dispatch)(&request.to_string())?;
            if let Some(message) = value["error"].as_str() {
                if name == "image_result"
                    && let Some(failure) = value["code"].as_str().and_then(crate::session::images::tool_failure)
                {
                    return Err(failure.into_error());
                }
                anyhow::bail!("{message}");
            }
            Ok(value)
        };
        let benchmark = tool == "local_ai_benchmark";
        let tokens = tool == "local_ai_tokens";
        let (poll, cancel, limit) = if tokens {
            ("tokens_result","tokens_cancel",35)
        } else if benchmark {
            ("benchmark_result","benchmark_cancel",615)
        } else {
            ("image_result","image_cancel",1810)
        };
        let ticket = call(tool, &args)?;
        let job = ticket["job"].as_str().context("桌面沒有回傳工作識別碼")?;
        let start = std::time::Instant::now();
        loop {
            std::thread::sleep(std::time::Duration::from_millis(if tokens { 50 } else { 750 }));
            if run.stop.is_some_and(|flag| flag.load(Ordering::Acquire)) || start.elapsed().as_secs() > limit {
                let _ = call(cancel, &ticket);
                anyhow::bail!("背景工作已取消或逾時");
            }
            let result = call(poll, &ticket)?;
            if result["job"].as_str() == Some(job) { continue; }
            if tokens {
                ensure!(result["model"].is_string() && (result["count"].is_u64() || result["content"].is_string()), "分詞結果未確認");
            } else if benchmark {
                ensure!(result["summary"].is_object() && result["samples"].is_array(), "測速結果未確認");
            } else {
                ensure!(result["path"].is_string() && result["backend"].is_string(), "生圖結果未確認");
            }
            return Ok(result);
        }
    }

    #[cfg(target_os = "linux")]
    pub fn local_tokens(&self, input: &str, stop: Option<&AtomicBool>) -> Result<Value> {
        if unsafe { libc::geteuid() } != 0 && crate::local_ai_api::engine_key().is_err() {
            return self.provider_job("local_ai_tokens", json!({"request":input}),
                &Execution { stop, ..Default::default() });
        }
        crate::local_ai_api::tokens::run(input, stop, None)
    }

    pub fn provider_profile(&self) -> Result<Value> {
        #[cfg(target_os = "linux")]
        if unsafe { libc::geteuid() } != 0 && std::env::var_os("AGENTICOS_PROVIDER_FILE").is_none()
            && crate::provider::path().try_exists().unwrap_or(true)
        {
            let profile = self.public_query("provider_profile", json!({}))?;
            ensure!(profile["configured"].is_boolean(), "供應商回覆格式無效");
            return Ok(profile);
        }
        crate::provider::reply_profile()
    }

    fn kernel(&self) -> Result<Vec<Tool>> {
        Ok((self.manifest)()
            .as_deref()
            .map(super::kernel_tools)
            .transpose()?
            .unwrap_or_default())
    }
}

#[derive(Default)]
struct Policy {
    allow: std::collections::BTreeSet<String>,
    deny: std::collections::BTreeSet<String>,
    page_size: Option<usize>,
    deferred: bool,
    parallel_queries: bool,
    desktop_agent: bool,
    calculations_only: bool,
}

const DESKTOP_TOOLS: &str = concat!(
    "desktop.calculate_flow,desktop.find_tools,desktop.list_tools,desktop.local_time,desktop.system_info,",
    "desktop.list_apps,desktop.list_hardware,desktop.local_ai_status,",
    "lscpu,cpu_activity,memory_status,gpu_status,gpu_activity,gpu_adapter_status,",
    "hardware_sensors,system_pressure,boot_status,clock_status,filesystem_usage,",
    "power_status,provider_profile,chat_web_status,local_ai_pool_status,",
    "local_ai_tokens,local_image_generate,host_file_present,terminal_open,terminal_tabs,terminal_focus_tab,terminal_place_tab,",
    "file_manager_tabs,file_closed_tabs,terminal_reopen_status,desktop_browser_open,desktop_browser_open_tabs,desktop_browser_status,desktop_browser_wait,desktop_browser_performance,desktop_webview_performance,desktop_render_performance,desktop_frame_report,frame_report,frame_memory,desktop_gpu_clients,",
    "calculate,convert_all_units,estimate_transfer,timestamp_convert,timestamp_zoned,text_stats,data_codec,cron_preview,cron_overlap,cron_windows,log_query,",
    "compare_lists,json_compare_records,table_compare,mail_merge,budget_report,aging_report,reconcile_report,output_check,output_eval,schema_migration,junit_report,test_stability,table_stack,trace_report,har_report,coverage_report,env_compare,table_profile,cashflow_report,purchase_plan,expense_claim,sales_quote,team_plan,shift_plan,subscription_calendar,storage_report,table_tools,table_query,table_join,print_plan,disk_allocation,break_even,split_bill,recipe_scale,weighted_average,percentage_calc,compare_unit_prices,trip_cost,raid_capacity,energy_cost,batch_plan,usage_report,context_preview,url_inspect,xml_inspect,meeting_poll,meeting_windows,table_mask,workday_calc,timesheet_total"
);

impl Policy {
    fn parse(args: &[String], server: bool) -> Result<Self> {
        Self::parse_scoped(args, server, false)
    }
    fn matter(args: &[String], server: bool) -> Result<Self> {
        // 智慧家庭僅能啟用這組工具。不可用空清單或其他入口放寬 Mac 的純計算模式。
        ensure!(server && !args.iter().any(|s| s == "--desktop-agent"), "智慧家庭僅提供 Matter 工具");
        let mut policy = Self::parse(args, server)?;
        if policy.allow.is_empty() {
            policy.allow.extend(["matter_status".to_owned(), "matter_devices".to_owned()]);
        }
        ensure!(policy.allow.iter().all(|id| crate::matter::TOOLS.contains(&id.as_str())),
            "智慧家庭僅接受 Matter 工具");
        Ok(policy)
    }
    fn calculations(args: &[String], server: bool) -> Result<Self> {
        Self::parse_scoped(args, server, true)
    }
    fn parse_scoped(args: &[String], server: bool, calculations: bool) -> Result<Self> {
        if server && !calculations && args == ["--desktop-agent"] {
            // 此模式不可與其他選項合併，避免放寬帳號 Agent 的權限。
            // 各平台編入的工具不同。只公開本機具備的允許項目，空集合不能退回全開。
            let catalog = super::tool_catalog(&[], true, false);
            let allow: std::collections::BTreeSet<String> = DESKTOP_TOOLS.split(',')
                .filter(|id| {
                    let (namespace, tool) = id.split_once('.').unwrap_or(("cli", id));
                    catalog.get(namespace, tool).is_some()
                })
                .map(str::to_owned)
                .collect();
            ensure!(!allow.is_empty(), "此平台沒有可用的桌面查詢工具");
            return Ok(Self { allow, desktop_agent: true, ..Self::default() });
        }
        let mut policy = Self { calculations_only: calculations, ..Self::default() };
        let known = std::cell::OnceCell::new();
        let mut args = args.iter();
        while let Some(flag) = args.next() {
            if flag == "--parallel-queries" {
                ensure!(server && !policy.parallel_queries, "--parallel-queries 限 MCP 服務指定一次");
                policy.parallel_queries = true;
                continue;
            }
            if flag == "--defer-tools" {
                ensure!(!policy.deferred, "重複的 --defer-tools");
                policy.deferred = true;
                continue;
            }
            let value = args.next().context("工具選項缺少值")?;
            let set = match flag.as_str() {
                "--allow" => &mut policy.allow,
                "--deny" => &mut policy.deny,
                "--page-size" if server && policy.page_size.is_none() => {
                    let n = super::retrieval::catalog_offset(value)
                        .filter(|n| (1..=128).contains(n))
                        .context("每頁工具數須為 1 至 128")?;
                    policy.page_size = Some(n);
                    continue;
                }
                _ => bail!("未知或重複的工具選項 {flag}"),
            };
            for raw in value.split(',') {
                let id = raw.trim();
                let (namespace, tool) = id.split_once('.').unwrap_or(("cli", id));
                ensure!(
                    crate::apps::valid_id(tool)
                        && matches!(namespace, "cli" | "desktop" | "system")
                        && (namespace == "system" || !tool.contains('.')),
                    "無效的工具識別碼 {id}"
                );
                // 核心工具會隨登入狀態改變。其他工具可在啟動時先檢查拼字。
                if namespace != "system" {
                    ensure!(
                        (namespace, tool) == OPEN.id() || (namespace, tool) == FLOW.id()
                            || known
                                .get_or_init(|| super::tool_catalog(&[], true, false))
                                .get(namespace, tool)
                                .is_some(),
                        "未知的本機工具 {id}"
                    );
                }
                set.insert(if namespace == "cli" {
                    tool.to_owned()
                } else {
                    id.to_owned()
                });
            }
        }
        if calculations {
            // 從純計算派送表推導範圍。不能讓空交集退回全部開放。
            let mut allowed: std::collections::BTreeSet<_> = catalog::tools().iter()
                .filter(|t| catalog::calculation(t.name()).is_some())
                .map(name).collect();
            allowed.insert(name(&FLOW));
            if policy.allow.is_empty() {
                policy.allow = allowed;
            } else {
                ensure!(policy.allow.is_subset(&allowed), "本機工具僅接受純計算");
            }
        }
        if policy.deferred {
            ensure!(policy.allow.iter().any(|id| !policy.deny.contains(id)),
                "按需模式須用 --allow 明列至少一個未排除的工具");
            ensure!(!policy.allow.contains("desktop.find_tools") && !policy.allow.contains("desktop.list_tools"),
                "按需模式已提供 agenticos.search，請移除允許清單中的 desktop.find_tools 和 desktop.list_tools");
        }
        Ok(policy)
    }
    fn needs_desktop(&self) -> bool {
        self.allow.is_empty()
            || self.allow.iter().any(|id| {
                id.contains('.')
                    && !self.deny.contains(id)
                    && !local_definition(id)
            })
    }
    fn permits(&self, t: &Tool) -> bool {
        if self.allow.is_empty() && self.deny.is_empty() {
            return true;
        }
        let id = name(t);
        (self.allow.is_empty() || self.allow.contains(&id)) && !self.deny.contains(&id)
    }
}

#[derive(Clone, Copy, Default)]
struct Execution<'a> {
    preview: Option<&'a std::cell::OnceCell<String>>,
    office_images: Option<&'a std::cell::Cell<bool>>,
    stop: Option<&'a AtomicBool>,
    notify: Option<&'a dyn Fn(f64, usize, &str) -> Result<()>>,
    steps: usize,
}

impl Execution<'_> {
    fn report(&self, completed: f64, message: &str) -> Result<()> {
        ensure!(!self.stop.is_some_and(|flag| flag.load(Ordering::Acquire)), "工具要求已取消");
        if let Some(notify) = self.notify {
            notify(completed, self.steps + 1, message)?;
        }
        Ok(())
    }
}

struct Service {
    bridge: Bridge,
    policy: Policy,
    session: uuid::Uuid,
}
impl Service {
    fn catalog<'a>(&self, kernel: &'a [Tool]) -> super::ToolCatalog<'a> {
        let mut tools = local_catalog(kernel);
        if self.policy.desktop_agent {
            // 在建立目錄時套用桌面限制，讓查詢、參數比對、提示及派送使用同一份規格。
            static DESKTOP_CLI: std::sync::LazyLock<Vec<Tool>> = std::sync::LazyLock::new(|| {
                let names: std::collections::BTreeSet<_> = DESKTOP_TOOLS.split(',').collect();
                catalog::tools().iter().filter(|tool| names.contains(tool.name())).cloned()
                    .map(|mut tool| {
                        if tool.name() == "host_file_present" {
                            tool.description = "使用者要求開啟圖片（含 SVG）或 PDF 時，在本機桌面以看圖軟體或 PDF 閱讀器顯示。action 固定為 preview，path 為桌面帳號個人目錄下的檔案絕對路徑。".into();
                            tool.description_terms = Default::default();
                            tool.params.insert("action".into(), vec!["preview".into()]);
                        }
                        tool
                    }).collect()
            });
            tools.cli = &DESKTOP_CLI;
        }
        tools
    }


    fn new(bridge: Bridge, policy: Policy) -> Self {
        Self {
            bridge,
            policy,
            session: uuid::Uuid::new_v4(),
        }
    }

    fn kernel(&self) -> Result<Vec<Tool>> {
        if self.policy.needs_desktop() {
            self.bridge.kernel()
        } else {
            Ok(vec![])
        }
    }
    // 不保存舊目錄。登入狀態、可用執行檔或工具定義改變時要求重新列舉。
    fn cursor(&self, tools: &[&Tool], offset: usize) -> String {
        use sha2::{Digest, Sha256};
        let mut digest = Sha256::new();
        digest.update(self.session.as_bytes());
        digest.update(offset.to_le_bytes());
        for t in tools {
            // CLI 和桌面參數在行程內固定，核心可在連線中重新公告欄位。
            digest.update(t.params.len().to_le_bytes());
            for field in [t.namespace, t.name(), &t.description]
                .into_iter()
                .chain(t.params.keys().map(String::as_str))
            {
                digest.update(field.len().to_le_bytes());
                digest.update(field.as_bytes());
            }
        }
        format!("{offset}.{:x}", digest.finalize())
    }
    // 依本次連線與目前桌面狀態查詢。即使知道工具名稱也不能越過允許清單。
    fn schema(&self, tool: &Tool) -> Value {
        self.describe_schema(tool, false)
    }
    fn describe_schema(&self, tool: &Tool, schema_only: bool) -> Value {
        let mut value = mcp_schema(tool, schema_only);
        if tool.namespace == "cli" && tool.name().starts_with("matter_") {
            let change = tool.name().starts_with("matter_set_");
            value["annotations"] = json!({"readOnlyHint": !change, "destructiveHint": change,
                "openWorldHint": true, "idempotentHint": true});
        } else if matches!(tool.id(), ("cli", "selected_files" | "desktop_file_selection"
            | "desktop_file_select_filter" | "desktop_file_refine_selection")) {
            // 勾選會改變桌面狀態，不會修改檔案。只有列出勾選結果的工具保證唯讀。
            value["annotations"] = json!({
                "readOnlyHint":tool.name()=="selected_files", "destructiveHint":false, "openWorldHint":false
            });
        } else if matches!(tool.id(), ("cli", "desktop_clipboard_history_status"
            | "desktop_pause_clipboard_history" | "desktop_resume_clipboard_history"
            | "desktop_open_clipboard_history" | "desktop_prepare_clipboard_merge")) {
            // 定時暫停重送會延長期限。查詢與恢復不會重設任何倒數。
            value["annotations"] = json!({
                "readOnlyHint":tool.name()=="desktop_clipboard_history_status",
                "destructiveHint":false, "openWorldHint":false,
                "idempotentHint":matches!(tool.name(), "desktop_clipboard_history_status" | "desktop_resume_clipboard_history")
            });
        } else if tool.namespace == "cli" && let Some(op) = crate::daily_workspace::operation(tool.name()) {
            value["annotations"] = json!({
                "readOnlyHint":op.read_only(), "destructiveHint":op.changes_existing(), "openWorldHint":false
            });
        } else if tool.namespace == "cli" && let Some(read_only) = catalog::rename_read_only(tool.name()) {
            value["annotations"] = json!({
                "readOnlyHint":read_only, "destructiveHint":!read_only, "openWorldHint":false
            });
        } else if self.policy.calculations_only
            // 一般 MCP 與純計算連線共用相同的唯讀宣告，權限仍由連線原有清單決定。
            || (tool.namespace == "cli" && (catalog::calculation(tool.name()).is_some()
                || catalog::process_ranking(tool.name()).is_some()))
        {
            value["annotations"] = json!({"readOnlyHint":true,"destructiveHint":false,"openWorldHint":false});
        } else if self.policy.desktop_agent {
            let preview = tool.id() == ("cli", "host_file_present");
            let read_only = !preview && !matches!(tool.id(),
                ("cli", "local_image_generate" | "terminal_open" | "terminal_focus_tab" | "terminal_place_tab"));
            value["annotations"] = json!({"readOnlyHint":read_only, "destructiveHint":false, "openWorldHint":false});
        }
        value
    }
    // 按名稱與按用途取得相同的輕量規格，保留連線內可使用的調用名稱。
    fn search_item(&self, tool: &Tool, detail: super::retrieval::Detail) -> Value {
        use super::retrieval::Detail;
        match detail {
            Detail::Full | Detail::Schema => self.describe_schema(tool, detail == Detail::Schema),
            Detail::Ids => detail.describe(tool),
            Detail::Brief | Detail::Options => {
                let mut item = detail.describe(tool);
                item["name"] = Value::String(name(tool));
                item
            }
        }
    }
    fn describe(&self, key: &str) -> Result<Option<Value>> {
        if self.policy.deferred && matches!(key, "agenticos.search" | "agenticos.call") {
            let mut listing = deferred::listing();
            return Ok(listing["tools"].as_array_mut().unwrap().iter_mut()
                .find(|t| t["name"] == key).map(Value::take));
        }
        let (ns, tool) = key.split_once('.').unwrap_or(("cli", key));
        if !matches!(ns, "cli" | "desktop" | "system") || !crate::apps::valid_id(tool) {
            return Ok(None);
        }
        let kernel = if ns == "cli" || local_definition(key) {
            vec![]
        } else {
            self.kernel()?
        };
        let catalog = self.catalog(&kernel);
        Ok(catalog.get(ns, tool)
            .filter(|t| name(t) == key && self.policy.permits(t) && catalog::available(t))
            .map(|t| self.schema(t)))
    }
    fn visible<'a>(&self, catalog: &super::ToolCatalog<'a>) -> Vec<&'a Tool> {
        let mut available = catalog::Availability::default();
        catalog.iter(None)
            .filter(|t| self.policy.permits(t) && available.includes(t))
            .collect()
    }
    fn complete(&self, params: &Value) -> Result<Value> {
        let reference = &params["ref"];
        let arg = params["argument"]["name"].as_str().context("缺少參數名稱")?;
        let prefix = params["argument"]["value"].as_str().context("缺少待補全的字串")?;
        ensure!(prefix.len() <= 4096, "補全字串過長");
        let empty = json!({});
        let context = params.get("context").unwrap_or(&empty);
        let args = context.get("arguments").unwrap_or(&empty);
        ensure!(context.is_object() && args.as_object().is_some_and(|map| map.values().all(Value::is_string)),
            "補全上下文無效");
        let mut values = match reference["type"].as_str() {
            Some("ref/resource") => {
                ensure!(reference["uri"] == format!("{TOOL_PREFIX}{{name}}") && arg == "name"
                    && args.as_object().unwrap().keys().all(|k| k == "name"), "資源參數無效");
                let normalized = super::retrieval::query_width(prefix).to_ascii_lowercase();
                let kernel = self.kernel()?;
                let catalog = self.catalog(&kernel);
                let mut available = catalog::Availability::default();
                let mut names = Vec::new();
                for (ns, marker) in [("cli", ""), ("desktop", "desktop."), ("system", "system.")] {
                    let short = if marker.starts_with(&normalized) {
                        ""
                    } else if let Some(short) = normalized.strip_prefix(marker) {
                        short
                    } else {
                        continue;
                    };
                    names.extend(catalog.prefix(ns, short)
                        .filter(|t| self.policy.permits(t) && available.includes(t))
                        .map(name));
                }
                if self.policy.deferred {
                    names.extend(["agenticos.call".to_owned(), "agenticos.search".to_owned()]);
                }
                names.retain(|n| n.starts_with(&normalized));
                names
            }
            Some("ref/prompt") => self.prompt_completions(
                reference["name"].as_str().context("缺少範本名稱")?, arg, prefix, args)?,
            _ => bail!("未知的補全對象"),
        };
        values.sort_unstable();
        values.dedup();
        let total = values.len();
        values.truncate(100);
        Ok(json!({"completion":{"values":values,"total":total,"hasMore":total>100}}))
    }

    fn list(&self, cursor: Option<&str>) -> Result<Option<Value>> {
        if self.policy.deferred {
            return Ok(cursor.is_none().then(deferred::listing));
        }
        let kernel = self.kernel()?;
        let catalog = self.catalog(&kernel);
        let tools = self.visible(&catalog);
        let size = self.policy.page_size.unwrap_or(usize::MAX);
        let offset = if let Some(token) = cursor {
            let Some(start) = token
                .split_once('.')
                .and_then(|(s, _)| super::retrieval::catalog_offset(s))
                .filter(|&i| i > 0 && i < tools.len() && i % size == 0)
            else {
                return Ok(None);
            };
            if token != self.cursor(&tools, start) {
                return Ok(None);
            }
            start
        } else {
            0
        };
        let end = offset.saturating_add(size).min(tools.len());
        let page = tools[offset..end]
            .iter()
            .map(|t| self.schema(t))
            .collect::<Vec<_>>();
        let mut result = json!({});
        result["tools"] = Value::Array(page);
        if end < tools.len() {
            result["nextCursor"] = Value::String(self.cursor(&tools, end));
        }
        Ok(Some(result))
    }
    fn page<'a>(
        &self,
        catalog: &super::ToolCatalog<'a>,
        query: &str,
        start: usize,
        limit: usize,
    ) -> (Vec<&'a Tool>, Option<usize>, super::retrieval::TaskOffsets) {
        let mut tasks = super::retrieval::TaskOffsets::default();
        let mut available = catalog::Availability::default();
        let (scope, text) = super::retrieval::scope(query);
        let mut visible = |t: &Tool| self.policy.permits(t) && available.includes(t);
        let mut page: Vec<_> = if text.is_empty() {
            catalog
                .iter(scope)
                .filter(|t| visible(t))
                .skip(start)
                .take(limit + 1)
                .collect()
        } else if !self.policy.allow.is_empty() && super::retrieval::qualified(text).is_none()
            && super::retrieval::app_query(text).is_none()
            && super::retrieval::multi_query(text).is_none()
            && !query.contains('\n')
            && !super::retrieval::filter_query(text) {
            // 只為連線允許的工具算關鍵字分數。可用性仍按排名查詢。
            let allowed = self.policy.allow.difference(&self.policy.deny).filter_map(|id| {
                let (ns, key) = id.split_once('.').unwrap_or(("cli", id));
                catalog.get(ns, key)
            });
            super::retrieval::search(allowed, query, start.saturating_add(limit + 1),
                |t| available.includes(t))
                .into_iter()
                .skip(start)
                .collect()
        } else {
            super::retrieval::search_with_tasks(
                catalog,
                query,
                start.saturating_add(limit + 1),
                visible,
                &mut tasks,
            )
            .into_iter()
            .skip(start)
            .collect()
        };
        let more = page.len() > limit;
        page.truncate(limit);
        let next = more.then(|| start + limit);
        (page, next, tasks)
    }
    fn discover(
        &self,
        catalog: &super::ToolCatalog<'_>,
        query: &str,
        offset: Option<&str>,
    ) -> Result<Value> {
        let browse = offset.is_some();
        let start = super::retrieval::catalog_offset(offset.unwrap_or("0"))
            .context("無效的工具清單位置")?;
        let limit = if browse { 16 } else { 6 };
        let normalized = super::retrieval::query_width(query);
        let (detail, text) = super::retrieval::detail_query(&normalized);
        let (page, next, tasks) = self.page(catalog, text, start, limit);
        if browse {
            let mut result = super::retrieval::browse_page(query, &page, next);
            if detail != super::retrieval::Detail::Ids {
                result["mcp_names"] = json!(page.iter().map(|t| name(t)).collect::<Vec<_>>());
            }
            return Ok(tasks.attach(result));
        }
        let matches = page
            .iter()
            .map(|t| {
                let mut item = detail.describe(t);
                if detail != super::retrieval::Detail::Ids {
                    item["mcp_name"] = Value::String(name(t));
                }
                item
            })
            .collect::<Vec<_>>();
        Ok(tasks.attach(json!({"matches":matches,"next_offset":next})))
    }
    fn invoke(&self, key: &str, args: Value) -> Result<Value> {
        self.invoke_observed(key, args, Execution::default())
    }
    fn invoke_observed(&self, key: &str, args: Value, run: Execution<'_>) -> Result<Value> {
        if self.policy.deferred {
            self.deferred(key, args, run)
        } else {
            self.dispatch_tool(key, args, run)
        }
    }
    fn dispatch_tool(&self, key: &str, args: Value, run: Execution<'_>) -> Result<Value> {
        self.resolve_tool(key, args, Some(run))
    }
    fn permitted_tool<'a>(&self, catalog: &'a super::ToolCatalog<'_>, ns: &str, tool: &str)
        -> Result<&'a Tool> {
        catalog.get(ns, tool)
            .filter(|t| self.policy.permits(t) && catalog::available(t))
            .context("未知或無法使用的工具")
    }
    fn validate_arguments(&self, definition: &Tool, args: Value)
        -> Result<std::collections::BTreeMap<String, String>> {
        #[allow(unused_mut)]
        let mut args = checked_arguments(definition, args)?;
        #[cfg(target_os = "linux")]
        if self.policy.desktop_agent && definition.id() == ("cli", "host_file_present") {
            ensure!(args["action"] == "preview", "桌面 Agent 只可預覽圖片或 PDF");
            let path = std::path::Path::new(&args["path"]);
            ensure!(path.is_absolute(), "請提供圖片或 PDF 絕對路徑");
            let path = path.canonicalize()?;
            let (_, home) = crate::desktop_account::command()?;
            let ext = path.extension().and_then(|s| s.to_str()).unwrap_or("").to_ascii_lowercase();
            ensure!(path.starts_with(home.canonicalize()?) && path.is_file()
                && matches!(ext.as_str(), "png" | "jpg" | "jpeg" | "webp" | "gif" | "bmp" | "svg" | "pdf"),
                "請選擇個人目錄內的圖片或 PDF");
            args.insert("path".into(), path.to_str().context("檔案路徑編碼錯誤")?.to_owned());
        }
        Ok(args)
    }
    // 預檢與正式呼叫共用工具篩選及參數驗證。沒有執行環境時，到此為止。
    fn resolve_tool(&self, key: &str, args: Value, execution: Option<Execution<'_>>) -> Result<Value> {
        let (ns, tool) = key.split_once('.').unwrap_or(("cli", key));
        let kernel = if ns == "cli" || matches!(key, "desktop.local_time" | "desktop.calculate_flow") {
            vec![]
        } else {
            self.kernel()?
        };
        let catalog = self.catalog(&kernel);
        let definition = self.permitted_tool(&catalog, ns, tool)?;
        let args = self.validate_arguments(definition, args)?;
        let Some(run) = execution else {
            return Ok(json!({
                "tool":name(definition), "schema_valid":true,
                "execution_state":"not_dispatched", "dispatched":false
            }));
        };
        // 流程自行處理進度、取消與每步授權，避免外層重複送出起訖通知。
        if definition.id() == FLOW.id() {
            let params: Value = serde_json::from_str(&args["request"])
                .map_err(|_| anyhow::anyhow!("request 須為有效的流程 JSON"))?;
            return self.calculate_flow(&params, run, false);
        }
        run.report(0.0, "開始執行工具")?;
        let value = match ns {
            "cli" if tool == "provider_profile" => self.bridge.provider_profile(),
            #[cfg(target_os = "linux")]
            "cli" if tool == "local_ai_tokens" => self.bridge.local_tokens(&args["request"], run.stop),
            #[cfg(target_os = "linux")]
            "cli" if matches!(tool,"local_image_generate" | "local_ai_benchmark") && unsafe { libc::geteuid() } != 0
                && (self.policy.desktop_agent || (self.bridge.manifest)().is_some()) => {
                self.bridge.provider_job(tool, json!(args), &run)
            }
            #[cfg(target_os = "linux")]
            "cli" if matches!(tool, "gpu_status" | "gpu_activity" | "gpu_adapter_status")
                && unsafe { libc::geteuid() } != 0 && (self.policy.desktop_agent || (self.bridge.manifest)().is_some()) => {
                self.bridge.public_query(tool, json!(args))
            }
            "cli" => {
                if tool == "office_read" && run.steps == 0 && let Some(flag) = run.office_images {
                    flag.set(true);
                }
                let report = |fraction| run.report(fraction, "正在校驗檔案");
                catalog::run_observed(tool, &args, None, run.stop, run.notify.map(|_| &report as _), run.preview)
            }
            "desktop" if tool == "find_tools" => self.discover(&catalog, &args["query"], None),
            "desktop" if tool == "list_tools" => {
                self.discover(&catalog, &args["query"], Some(&args["offset"]))
            }
            "desktop" if tool == "local_time" => {
                Ok(json!({"time":chrono::Local::now().to_rfc3339_opts(SecondsFormat::Secs,false)}))
            }
            _ => {
                ensure!(!kernel.is_empty(), "請先登入並解鎖 AgenticOS 桌面");
                (self.bridge.dispatch)(
                    &json!({"namespace":ns,"name":tool,"arguments":args}).to_string(),
                )
            }
        }?;
        if !failed_result(&value) {
            run.report(1.0, "工具已回傳結果")?;
        }
        Ok(value)
    }
}

// 只允許由桌面已驗證的使用者通道進入，絕不代理 CLI 的主機權限。
#[cfg(any(target_os = "linux", test))]
#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
pub(crate) struct Request {
    namespace: String,
    name: String,
    arguments: std::collections::BTreeMap<String, String>,
}
#[cfg(any(target_os = "linux", test))]
impl Request {
    pub(crate) fn open_id(&self) -> Result<Option<&str>> {
        if (self.namespace.as_str(), self.name.as_str()) != OPEN.id() {
            return Ok(None);
        }
        ensure!(OPEN.accepts(&self.arguments), "invalid_tool_arguments");
        Ok(Some(&self.arguments["id"]))
    }
}
#[cfg(any(target_os = "linux", test))]
pub(crate) fn desktop(agent: &mut super::Agent<'_>, request: Request) -> Result<Value> {
    #[cfg(target_os = "linux")]
    if request.namespace == "provider" {
        return crate::provider::ProviderManager::desktop_query(&request.name, &request.arguments);
    }
    ensure!(
        matches!(request.namespace.as_str(), "desktop" | "system") && request.name != "ask_user",
        "此工具需要對話工作階段或本機 CLI"
    );
    let call = super::Call {
        namespace: request.namespace,
        name: request.name,
        arguments: request.arguments,
        call_id: uuid::Uuid::new_v4().to_string(),
    };
    ensure!(agent.tool_available(&call), "工具不可用或參數無效");
    // 預留 JSON 跳脫、來源資訊和桌面回覆標頭的空間。
    agent.tool_result_page_bytes = 2048;
    let output = agent.execute(&call, &mut crate::hardware::Pages::default())?;
    agent.flush_observations()?;
    // 每個桌面請求都建立新的 Agent。回傳跨請求可查的同對話歷史參照，
    // 並以已存原文量長度，避免把模型收到的截短預覽誤認為完整 JSON。
    const INLINE_LIMIT: usize = 8000;
    let raw = output["output"].as_str().context("工具未提供結果")?;
    if let Some(record) = agent.prior_observation(&call.call_id)
        && record.result.len() > INLINE_LIMIT
    {
        ensure!(!call.keeps_result_in_turn(), "這項結果僅供當次查詢，請縮小範圍");
        ensure!(!record.result_is_private(), "不提供私密工具結果的續讀");
        return Ok(json!({
            "call_id":record.result_ref(), "read_with":"desktop.read_tool_result",
            "offset":"0", "total_bytes":record.result.len()
        }));
    }
    ensure!(raw.len() <= INLINE_LIMIT, "這項結果未保存，請縮小查詢範圍");
    Ok(serde_json::from_str(raw)?)
}

// 文字只列頁碼與圖片位置，避免把 PNG 當文字餵給模型。原始 JSON 仍供既有客戶端取用。
fn office_content(result: &mut Value) -> Vec<Value> {
    let mut content = vec![Value::Null];
    let mut images = Vec::new();
    let mut collect = |page: &mut Value, index: Option<usize>| {
        let Some(preview) = page.get_mut("preview").and_then(Value::as_object_mut) else { return };
        if !preview.get("png").is_some_and(Value::is_string) { return; }
        let data = preview.remove("png").unwrap();
        preview.insert("image_index".into(), json!(content.len()));
        images.push((index, content.len()));
        content.push(json!({"type":"image","mimeType":"image/png","data":data}));
    };
    collect(result, None);
    if let Some(pages) = result.get_mut("preview_pages").and_then(Value::as_array_mut) {
        for (i, page) in pages.iter_mut().enumerate() {
            collect(page, Some(i));
        }
    }
    content[0] = json!({"type":"text","text":result.to_string()});
    for (index, image) in images {
        let page = match index {
            Some(i) => &mut result["preview_pages"][i],
            None => &mut *result,
        };
        let preview = page["preview"].as_object_mut().unwrap();
        preview.remove("image_index");
        preview.insert("png".into(), content[image]["data"].clone());
    }
    content
}

fn failed_result(value: &Value) -> bool {
    value.get("error").is_some_and(|e| !e.is_null())
        || value.get("exit_code").and_then(Value::as_i64).is_some_and(|n| n != 0)
}

const LIMIT: u64 = 256 * 1024;
const VERSION: &str = "2025-11-25";
#[derive(Default, PartialEq)]
enum State {
    #[default]
    New,
    Starting,
    Ready,
}
fn error(id: &Value, code: i32, message: &str) -> Value {
    json!({"jsonrpc":"2.0","id":id,"error":{"code":code,"message":message}})
}
const TOOL_PREFIX: &str = "agenticos://mcp/tools/";
const QUEUE_URI: &str = "agenticos://mcp/queue";

fn respond(
    bridge: &Service,
    state: &mut State,
    request: Value,
    run: Execution<'_>,
    queue: Option<transport::QueueResource<'_>>,
) -> Option<Value> {
    let id = &request["id"];
    let method = request["method"].as_str();
    if request["jsonrpc"] != "2.0"
        || method.is_none()
        || (request.get("id").is_some() && !id.is_string() && !id.is_i64() && !id.is_u64())
    {
        return Some(error(&Value::Null, -32600, "無效的 JSON-RPC 請求"));
    }
    if request.get("id").is_none() {
        if method == Some("notifications/initialized") && *state == State::Starting {
            *state = State::Ready
        }
        return None;
    }
    let params = &request["params"];
    if request.get("plan_only").is_some() ||
        (method == Some("tools/call") && params.get("plan_only").is_some()) {
        return Some(error(id, -32602, "plan_only 須放在流程物件內，或改用 agenticos/planFlow"));
    }
    let result = match method? {
        "ping" => json!({}),
        "initialize" if *state == State::New => {
            let Some(version) = params["protocolVersion"].as_str() else {
                return Some(error(id, -32602, "缺少協定版本"));
            };
            let version = match version {
                "2025-06-18" | "2025-03-26" | "2024-11-05" => version,
                _ => VERSION,
            };
            *state = State::Starting;
            let mut hello = json!({"protocolVersion":version,"capabilities":{"tools":{},"resources":{"subscribe":true},"prompts":{},"completions":{}},"serverInfo":{"name":"agenticos","version":env!("CARGO_PKG_VERSION")}});
            hello["capabilities"]["experimental"]["agenticos/findPrompts"] =
                json!({"maxLimit":20,"defaultLimit":5,"maxQueryBytes":1024});
            hello["capabilities"]["experimental"]["agenticos/checkPrompt"] = json!({});
            hello["capabilities"]["experimental"]["agenticos/runPrompt"] =
                json!({"readOnly":true,"maxResultBytes":LIMIT});
            hello["capabilities"]["experimental"]["agenticos/calculateFlow"] = flow::capabilities();
            hello["capabilities"]["experimental"]["agenticos/planFlow"] =
                json!({"executes":false,"maxCalls":preflight::MAX_CHECKS});
            hello["capabilities"]["experimental"]["agenticos/checkTools"] =
                preflight::capabilities();
            hello["capabilities"]["experimental"]["agenticos/describeTools"] =
                json!({"maxNames":preflight::MAX_CHECKS,"detail":["full","schema","options"]});
            if bridge.policy.calculations_only {
                hello["instructions"] = json!(if bridge.policy.deferred {
                    "本機純計算，僅處理提供的資料。用 agenticos.search 查詢參數，再用 agenticos.call 呼叫。"
                } else {
                    "本機純計算，僅處理提供的資料。各欄位傳字串，複合 request 只序列化一次。"
                });
            }
            if bridge.policy.desktop_agent {
                hello["instructions"] = json!(concat!(
                    "此連線是目前的 AgenticOS 桌面。查詢本機現況請使用這台設備的工具，依實測結果回答。",
                    "要求開啟終端機或 CMD 請用 terminal_open，draft 可留空或填單行待確認指令，使用者自行按 Enter 與輸入密碼。不要讀取密碼。",
                    "檔案管理員只查詢時使用 file_manager_tabs，最近關閉的分頁用 file_closed_tabs。終端機可還原的分頁數用 terminal_reopen_status。查終端機分頁用 terminal_tabs，依 tab_id 用 terminal_focus_tab 切換分頁或窗格、terminal_place_tab 排序，再以 terminal_tabs 確認。",
                    "CPU 型號用 lscpu，使用率用 cpu_activity（cursor=0、mode=sample），",
                    "RAM 用 memory_status，顯示卡用 gpu_status（cursor=0，列出各張卡），短時負載用 gpu_activity（cursor=0），",
                    "使用者要本機生圖或改圖時，直接呼叫 local_image_generate，request 是包含 prompt 的 JSON 字串，",
                    "依 provider_profile 的模型和系統 GPU 調度執行。不要自寫腳本、直接執行引擎或改用 CPU。",
                    "要求開圖時用 host_file_present，action 為 preview，path 用生成結果的絕對路徑，",
                    "不要用 view_image 或 sandbox 連結代替桌面開圖。工具失敗時回報原因。",
                    "連續計算可用 desktop.calculate_flow，只取回需要的欄位。使用 desktop.find_tools 探索其他功能。參數值為字串，查詢失敗時說明缺少的資料。"
                ));
            }
            hello
        }
        _ if *state != State::Ready => return Some(error(id, -32002, "尚未完成初始化")),
        "completion/complete" => match bridge.complete(params) {
            Ok(result) => result,
            Err(_) => return Some(error(id, -32602, "無法補全此資源、範本或參數")),
        },
        "prompts/list" => {
            if !(params.is_object() || params.is_null()) || params.get("cursor").is_some() {
                return Some(error(id, -32602, "範本清單不接受游標"));
            }
            bridge.prompt_list()
        }
        "prompts/get" => {
            let Some(key) = params["name"].as_str() else {
                return Some(error(id, -32602, "缺少範本名稱"));
            };
            match bridge.prompt(key, params.get("arguments").unwrap_or(&json!({}))) {
                Ok(value) => value,
                Err(_) => return Some(error(id, -32602, "無法使用此範本或參數有誤，請查詢 prompts/list")),
            }
        }
        "resources/list" | "resources/templates/list" => {
            if !(params.is_object() || params.is_null()) || params.get("cursor").is_some() {
                return Some(error(id, -32602, "資源清單不接受游標"));
            }
            if method == Some("resources/templates/list") {
                json!({"resourceTemplates":[{
                    "uriTemplate":format!("{TOOL_PREFIX}{{name}}"),"name":"本機工具參數",
                    "description":"以 MCP 工具名稱查詢目前允許且可用的工具定義，不執行工具。",
                    "mimeType":"application/json"
                }]})
            } else {
                json!({"resources":[{"uri":QUEUE_URI,"name":"MCP 工作佇列",
                    "description":"此連線的執行數、排隊量、容量與最近調度預算。支援訂閱，收到變動通知後請重新讀取。",
                    "mimeType":"application/json"}]})
            }
        }
        "resources/subscribe" | "resources/unsubscribe" => {
            let Some(uri) = params["uri"].as_str() else {
                return Some(error(id, -32602, "缺少資源 URI"));
            };
            if uri != QUEUE_URI {
                return Some(error(id, -32002, "找不到可訂閱的資源"));
            }
            let Some(resource) = queue else {
                return Some(error(id, -32603, "無法取得連線狀態"));
            };
            if (resource.watch)(method == Some("resources/subscribe")).is_err() {
                return Some(error(id, -32603, "無法設定佇列訂閱"));
            }
            json!({})
        }
        "resources/read" => {
            let Some(uri) = params["uri"].as_str() else {
                return Some(error(id, -32602, "缺少資源 URI"));
            };
            let value = if uri == QUEUE_URI {
                let Some(resource) = queue else {
                    return Some(error(id, -32603, "無法讀取連線狀態"));
                };
                (resource.snapshot)()
            } else if let Some(key) = uri.strip_prefix(TOOL_PREFIX) {
                match bridge.describe(key) {
                    Ok(Some(schema)) => schema,
                    Ok(None) => return Some(error(id, -32002, "找不到資源")),
                    Err(_) => return Some(error(id, -32603, "無法讀取工具目錄")),
                }
            } else {
                return Some(error(id, -32002, "找不到資源"));
            };
            json!({"contents":[{"uri":uri,"mimeType":"application/json","text":value.to_string()}]})
        }
        "tools/list" => {
            let cursor = match params.get("cursor") {
                None if params.is_object() || params.is_null() => None,
                Some(Value::String(token)) => Some(token.as_str()),
                _ => return Some(error(id, -32602, "工具清單參數無效")),
            };
            match bridge.list(cursor) {
                Ok(Some(v)) => v,
                Ok(None) => {
                    return Some(error(
                        id,
                        -32602,
                        "工具清單游標無效或已過期，請從第一頁重新查詢",
                    ));
                }
                Err(e) => return Some(error(id, -32603, &e.to_string())),
            }
        }
        "agenticos/findPrompts" => match bridge.find_prompts(params) {
            Ok(value) => value,
            Err(e) => return Some(error(id, -32602, &e.to_string())),
        },
        action @ ("agenticos/checkPrompt" | "agenticos/runPrompt") => {
            if request.get("check_only").is_some() || request.get("expect").is_some() {
                return Some(error(id, -32602, "預檢請使用 agenticos/checkPrompt"));
            }
            match bridge.prompt_request(params, action == "agenticos/runPrompt", run) {
                Ok(value) => value,
                Err((code, message)) => return Some(error(id, code, message)),
            }
        }
        "agenticos/describeTools" => match bridge.describe_batch(params, run) {
            Ok(value) => value,
            Err(e) => return Some(error(id, -32602, &e.to_string())),
        },
        action @ ("agenticos/calculateFlow" | "agenticos/planFlow") => match bridge.calculate_flow(
            params, run, action == "agenticos/planFlow",
        ) {
            Ok(value) => value,
            Err(e) => return Some(error(id, -32602, &e.to_string())),
        },
        "agenticos/checkTools" => match bridge.check_batch(params, run) {
            Ok(value) => value,
            Err(e) => return Some(error(id, -32602, &e.to_string())),
        },
        "tools/call" => {
            // 預檢旗標放錯層級時，不能當作一般執行請求。
            if ["check_only", "expect"].iter().any(|key| request.get(*key).is_some() || params.get(*key).is_some()) {
                return Some(error(id, -32602, "check_only 和 expect 須放在 agenticos.call 的 arguments 內"));
            }
            let Some(tool) = params["name"].as_str() else {
                return Some(error(id, -32602, "未知的本機工具"));
            };
            let preview = std::cell::OnceCell::new();
            let office_images = std::cell::Cell::new(false);
            let run = Execution { preview: Some(&preview), office_images: Some(&office_images), ..run };
            match bridge.invoke_observed(
                tool,
                params
                    .get("arguments")
                    .cloned()
                    .unwrap_or_else(|| json!({})),
                run,
            ) {
                Ok(value) => {
                    let failed = failed_result(&value);
                    let mut structured = if value.is_object() {
                        value
                    } else {
                        json!({"result":value})
                    };
                    let mut content = if !failed && office_images.get() {
                        office_content(&mut structured)
                    } else {
                        vec![json!({"type":"text","text":structured.to_string()})]
                    };
                    if !failed && let Some(data) = preview.into_inner() {
                        content.push(json!({"type":"image","mimeType":"image/png","data":data}));
                    }
                    json!({"content":content,"structuredContent":structured,"isError":failed})
                }
                Err(e) => {
                    let mut result = json!({"content":[{"type":"text","text":e.to_string()}],"isError":true});
                    #[cfg(target_os = "linux")]
                    if let Some(failure) = crate::session::images::tool_failure(crate::status_code(&e)) {
                        result["structuredContent"] = failure.details();
                    }
                    if let Ok(ArgumentFailure(details)) = e.downcast::<ArgumentFailure>() {
                        result["structuredContent"] = details;
                    }
                    result
                }
            }
        }
        _ => return Some(error(id, -32601, "不支援此方法")),
    };
    Some(json!({"jsonrpc":"2.0","id":id,"result":result}))
}
// 管線下游取得所需資料後可以提早離開。其他輸出錯誤仍須回報。
fn cli_output(value: impl std::fmt::Display) -> Result<()> {
    let mut out = io::BufWriter::new(io::stdout().lock());
    match writeln!(out, "{value}").and_then(|_| out.flush()) {
        Err(e) if e.kind() != io::ErrorKind::BrokenPipe => Err(e.into()),
        _ => Ok(()),
    }
}

pub(crate) const WORKFLOWS_APP: &str = "development.agent-workflows";

// 桌面單次請求共用 MCP 的參數檢查。分析視窗只能查規格、預檢或呼叫指定的分析工具。
fn view_request(bridge: Bridge, policy: Policy, analysis: bool) -> Result<()> {
    let mut raw = String::new();
    io::stdin().take(LIMIT + 1).read_to_string(&mut raw)?;
    ensure!(raw.len() as u64 <= LIMIT, "視窗請求超過 256 KiB");
    let request: Value = serde_json::from_str(&raw)?;
    let method = request["method"].as_str();
    if analysis {
        if method == Some("agenticos/planFlow") {
            ensure!(policy.permits(&FLOW), "無法使用流程工作台");
            ensure!(super::argument_json::Format::Flow.issue(&raw).is_none(),
                    "請核對流程的重複欄位與數字精度");
        }
        ensure!(matches!(method, Some("agenticos/checkTools" | "agenticos/describeTools" | "agenticos/planFlow")) ||
            (method == Some("tools/call") && matches!(request["params"]["name"].as_str(),
                Some("desktop.calculate_flow" | "table_mask" | "meeting_windows" | "budget_report" | "aging_report" | "reconcile_report" | "output_check" | "output_eval" | "env_compare" | "schema_migration" | "junit_report" | "test_stability" | "table_stack" | "trace_report" | "har_report" | "coverage_report" | "table_profile" | "cashflow_report" | "expense_claim" | "sales_quote" | "team_plan" | "shift_plan" | "purchase_plan" | "subscription_calendar" | "storage_report"))), "只接受預檢、規格、純計算流程與報表方法");
    } else {
        ensure!(matches!(method, Some("prompts/list" | "prompts/get" | "agenticos/checkPrompt" |
             "agenticos/runPrompt" | "agenticos/findPrompts")), "只接受範本方法");
    }
    let flow_view = analysis && method == Some("tools/call") && request["params"]["name"] == "desktop.calculate_flow";
    let mut state = State::Ready;
    let mut reply = respond(&Service::new(bridge, policy), &mut state, request,
                        Execution::default(), None).context("需要視窗請求 ID")?;
    // 工作台的文字區只顯示指定的輸出。由 Rust 排版，避免 WebView 以浮點數重編長整數。
    // 工具與 MCP 維持完整的結構化報告，視窗仍能從報告讀取各步大小。
    if flow_view && (reply["result"]["structuredContent"]["ok"] == true
        || reply["result"]["structuredContent"]["error"] == "batch_rows_failed")
        && reply["result"]["structuredContent"]["plan_only"] != true {
        let output = &reply["result"]["structuredContent"]["result"];
        let text = if crate::tool_result::bounded_json_size(output, 8192).is_some() {
            serde_json::to_string_pretty(output)?
        } else {
            output.to_string()
        };
        reply["result"]["content"][0]["text"] = Value::String(text);
    }
    ensure!(crate::tool_result::bounded_json_size(&reply, LIMIT as usize).is_some(), "視窗回應超過 256 KiB");
    cli_output(reply)
}

pub fn cli(bridge: Bridge, mode: &str, args: &[String]) -> Result<()> {
    run_cli(bridge, mode, args, Policy::parse)
}

pub(crate) fn matter_mcp(args: &[String]) -> Result<()> {
    if args == ["--help"] {
        return cli_output(format!("agenticos --matter mcp [--allow 工具清單] [--deny 工具清單]\n預設只允許 matter_status、matter_devices。可選工具如下。\n{}", crate::matter::TOOLS.join(", ")));
    }
    let bridge = Bridge {
        manifest: || None,
        dispatch: |_| bail!("智慧家庭不提供客體桌面派送"),
    };
    run_cli(bridge, "--mcp", args, Policy::matter)
}

#[test]
fn matter_mcp_has_separate_explicit_scope() -> Result<()> {
    let default = Policy::matter(&[], true)?;
    assert_eq!(default.allow.len(), 2);
    assert!(default.allow.contains("matter_devices") && default.allow.contains("matter_status"));
    for id in crate::matter::TOOLS {
        let args = ["--allow".to_owned(), id.to_string()];
        let policy = Policy::matter(&args, true)?;
        assert_eq!(policy.allow.len(), 1);
        assert!(policy.allow.contains(*id));
        assert!(Policy::calculations(&args, true).is_err());
    }
    for id in ["calculate", "matter_devices,desktop.list_tools", "system.help", "matter_pair"] {
        assert!(Policy::matter(&["--allow".into(), id.into()], true).is_err());
    }
    assert!(Policy::matter(&["--desktop-agent".into()], true).is_err());
    Ok(())
}

/// 不需要客體桌面。所有入口（含範本、批次預檢和延遲探索）共用純計算限制。
pub fn calculation_cli(mode: &str, args: &[String]) -> Result<()> {
    ensure!(matches!(mode, "--local-tool" | "--mcp"), "請使用 --local-tool 或 --mcp");
    let bridge = Bridge {
        manifest: || None,
        dispatch: |_| bail!("本機工具不提供桌面派送"),
    };
    run_cli(bridge, mode, args, Policy::calculations)
}

fn run_cli(
    bridge: Bridge,
    mode: &str,
    args: &[String],
    parse: fn(&[String], bool) -> Result<Policy>,
) -> Result<()> {
    let help = "agenticos --local-tool --prompt-request [--allow 工具清單] [--deny 工具清單]  從標準輸入讀取一筆工作範本 JSON-RPC 請求。\nagenticos --local-tool --complete [--allow 工具清單] [--deny 工具清單]  從標準輸入讀取 MCP completion/complete 參數，查詢工具名稱或範本參數建議。\nagenticos --local-tool --plan-flow [--template 範本.json] [--allow 工具清單] [--deny 工具清單]  只檢查流程規格、引用及權限，不執行工具。\nagenticos --local-tool --calculate-flow --template 範本.json [--allow 工具清單] [--deny 工具清單]  從標準輸入讀取 inputs 物件，範本以 {\"from\":\"inputs\",\"pointer\":\"/欄名\"} 引用，可用 input_schema 檢查。範本和輸入各限 64 KiB。\nagenticos --local-tool --calculate-flow [--allow 工具清單] [--deny 工具清單]  從標準輸入讀取 1 至 16 筆純計算 calls，參數可用 {\"from\":0,\"pointer\":\"/text\"} 引用前一步。JSON 字串參數可用 json 範本與 bindings 將前步結果填入指定的 null 欄位（最多 16 個 JSON Pointer，保留型別）。可用 outputs 物件命名並擷取多步結果（最多 16 欄，各指定 from 和 pointer），省略時回傳最後一步。可用 output_schema 檢查整份結果。失敗即停止且不回傳部分結果。\nagenticos --local-tool --describe-batch [--allow 工具清單] [--deny 工具清單]  從標準輸入讀取 names 陣列，依序索引 1 至 16 個工具規格，可用 detail=schema 省略說明或 detail=options 只查必填參數與選項，不執行工具。\nagenticos --local-tool --check-batch [--strict] [--allow 工具清單] [--deny 工具清單]  從標準輸入批次預檢 calls，限 1 至 16 筆，每筆提供 name、arguments，可選填 steps 預檢轉換。check_values 可啟用純計算試算，各筆可加 expect 陣列以 JSON Pointer 核對結果的 equals、contains、type、length、exists、schema，可加 each 逐列驗證，或數值界限 lt、lte、gt、gte，--strict 在任一要求未通過時回傳非零結束碼。\nagenticos --local-tool --find-prompts 搜尋文字 [--allow 工具清單] [--deny 工具清單]\nagenticos --local-tool --prompts [--allow 工具清單] [--deny 工具清單]\nagenticos --local-tool --prompt 範本名稱 [參數JSON|-] [--allow 工具清單] [--deny 工具清單]\nagenticos --local-tool --check-prompt 唯讀範本名稱 [參數JSON|-] [--allow 工具清單] [--deny 工具清單]\nagenticos --local-tool --run-prompt 唯讀範本名稱 [參數JSON|-] [--allow 工具清單] [--deny 工具清單]\nagenticos --mcp --desktop-agent  提供官方 Agent 本機查詢、生圖、圖片及 PDF 預覽工具\nagenticos --mcp [--parallel-queries] [--defer-tools] [--allow 工具清單] [--deny 工具清單] [--page-size 1..128]\nagenticos --local-tool --describe 工具名稱 [--allow 工具清單] [--deny 工具清單]\nagenticos --local-tool --list [--names] [--defer-tools] [--allow 工具清單] [--deny 工具清單]\n--parallel-queries 依負載與積壓量同時執行最多四筆，額外名額限小型純計算，請按 id 配對回覆。\n以 resources/read 讀取 agenticos://mcp/queue 可查看此連線的排隊量與調度預算。可用 resources/subscribe 訂閱變動，resources/unsubscribe 停止訂閱。\n按需模式 --defer-tools 須明列 --allow，只列出 agenticos.search 和 agenticos.call，--page-size 控制搜尋筆數（預設 3）。\n工具名稱以逗號分隔，排除優先。省略清單時使用全部可用工具。\nagenticos --local-tool [--check] 工具名稱 [參數JSON|-]\n--check 只檢查工具可用性、欄位、字串型別與列舉選項，不執行工具。\n省略參數或指定 - 時從標準輸入讀取 JSON 物件。";
    if args == ["--help"] {
        return cli_output(help);
    }
    if mode == "--mcp" {
        return transport::serve(
            &Service::new(bridge, parse(args, true)?),
            io::stdin().lock(),
            io::BufWriter::new(io::stdout()),
        );
    }
    if args.first().is_some_and(|a| a == "--prompt-request") {
        return view_request(bridge, parse(&args[1..], false)?, false);
    }
    if args.first().is_some_and(|a| a == "--analysis-request") {
        return view_request(bridge, Policy::calculations(&args[1..], false)?, true);
    }
    if args.first().is_some_and(|a| a == "--find-prompts") {
        let query = args.get(1).context("請輸入搜尋文字")?;
        let service = Service::new(bridge, parse(&args[2..], false)?);
        return cli_output(service.find_prompts(&json!({"query":query}))?);
    }
    if args.first().is_some_and(|a| a == "--prompts") {
        let service = Service::new(bridge, parse(&args[1..], false)?);
        return cli_output(service.prompt_list());
    }
    let flow_command = matches!(args.first().map(String::as_str), Some("--calculate-flow" | "--plan-flow"));
    if flow_command || matches!(args.first().map(String::as_str), Some("--complete" | "--check-batch" | "--describe-batch")) {
        let strict = args[0] == "--check-batch" && args.get(1).is_some_and(|s| s == "--strict");
        let template = flow_command && args.get(1).is_some_and(|s| s == "--template");
        let options = if template {
            args.get(3..).context("請指定流程範本檔案")?
        } else if strict { &args[2..] } else { &args[1..] };
        let service = Service::new(bridge, parse(options, false)?);
        let mut raw = String::new();
        io::stdin().take(LIMIT + 1).read_to_string(&mut raw)?;
        ensure!(raw.len() as u64 <= LIMIT, "參數超過 256 KiB");
        let params = if template {
            flow::load_template(&args[2], &raw)?
        } else {
            if flow_command {
                ensure!(super::argument_json::Format::Flow.issue(&raw).is_none(),
                        "請核對流程的 JSON 物件、重複欄位與數字精度");
            }
            serde_json::from_str(&raw)?
        };
        if args[0] == "--complete" {
            return cli_output(service.complete(&params)?);
        }
        if flow_command {
            let report = service.calculate_flow(&params, Execution::default(), args[0] == "--plan-flow")?;
            let ok = report["ok"] == true;
            cli_output(report)?;
            ensure!(ok, "純計算流程未完成，請查閱 JSON 報告");
            return Ok(());
        }
        let report = if args[0] == "--describe-batch" {
            service.describe_batch(&params, Execution::default())?
        } else {
            service.check_batch(&params, Execution::default())?
        };
        let failed = strict && (report["schema_valid"] != true
            || (params["check_values"] == true && report["value_summary"]["all_valid"] != true));
        cli_output(report)?;
        ensure!(!failed, "批次預檢未全部通過，請查閱 JSON 報告");
        return Ok(());
    }
    if args.first().is_some_and(|a| a == "--describe") {
        let key = args.get(1).context("請提供 MCP 工具名稱")?;
        let service = Service::new(bridge, parse(&args[2..], false)?);
        return cli_output(service.describe(key)?.context("未知或無法使用的工具")?);
    }
    if args.first().is_some_and(|a| a == "--list") {
        let names = args.get(1).is_some_and(|a| a == "--names");
        let service = Service::new(bridge, parse(&args[1 + usize::from(names)..], false)?);
        if names {
            let keys: Vec<_> = if service.policy.deferred {
                deferred::listing()["tools"].as_array().unwrap().iter()
                    .map(|t| t["name"].as_str().unwrap().to_owned()).collect()
            } else {
                let kernel = service.kernel()?;
                service.visible(&service.catalog(&kernel)).into_iter().map(name).collect()
            };
            return if keys.is_empty() { Ok(()) } else { cli_output(keys.join("\n")) };
        }
        return cli_output(service.list(None)?.context("無法讀取工具清單")?);
    }
    let run_prompt = args.first().is_some_and(|arg| arg == "--run-prompt");
    let check_prompt = args.first().is_some_and(|arg| arg == "--check-prompt");
    let workflow = run_prompt || check_prompt || args.first().is_some_and(|arg| arg == "--prompt");
    let (args, policy) = if workflow {
        let end = args.iter().position(|s| matches!(s.as_str(), "--allow" | "--deny")).unwrap_or(args.len());
        let policy = parse(&args[end..], false)?;
        ensure!(!policy.deferred, "執行範本僅接受 --allow 和 --deny");
        (&args[..end], policy)
    } else {
        (args, parse(&[], false)?)
    };
    let bridge = Service::new(bridge, policy);
    let prompt = args.first().is_some_and(|arg| arg == "--prompt");
    let check = args.first().is_some_and(|arg| arg == "--check");
    let args = if check || workflow { &args[1..] } else { args };
    ensure!((1..=2).contains(&args.len()), "{help}");
    if check_prompt && args.len() == 1 { return cli_output(bridge.check_prompt(&args[0], &json!({}))?); }
    if run_prompt && args.len() == 1 { return cli_output(bridge.run_prompt(&args[0], &json!({}))?); }
    if prompt && args.len() == 1 { return cli_output(bridge.prompt(&args[0], &json!({}))?); }
    let mut raw = String::new();
    if let Some(value) = args.get(1).filter(|s| *s != "-") {
        raw.push_str(value)
    } else {
        io::stdin().take(LIMIT + 1).read_to_string(&mut raw)?;
    }
    ensure!(raw.len() as u64 <= LIMIT, "參數超過 256 KiB");
    let input = serde_json::from_str(&raw)?;
    let result = if check_prompt {
        bridge.check_prompt(&args[0], &input)?
    } else if run_prompt {
        bridge.run_prompt(&args[0], &input)?
    } else if prompt {
        bridge.prompt(&args[0], &input)?
    } else if check {
        bridge.resolve_tool(&args[0], input, None)?
    } else {
        bridge.invoke(&args[0], input)?
    };
    cli_output(result)
}

#[test]
fn calculation_profile_is_closed_under_discovery_and_invocation() -> Result<()> {
    let policy = Policy::calculations(&[], true)?;
    let service = Service::new(
        Bridge { manifest: || None, dispatch: |_| panic!("不應派送到桌面") },
        policy,
    );
    let catalog = service.catalog(&[]);
    let visible = service.visible(&catalog);
    assert!(visible.iter().all(|t| {
        t.id() == FLOW.id() || (t.namespace == "cli" && catalog::calculation(t.name()).is_some())
    }));
    assert_eq!(service.invoke("calculate", json!({"expression":"36*8"}))?["result"], "288");
    for id in ["provider_profile", "cli.curl", "desktop.local_time", "desktop.open_app"] {
        assert!(service.describe(id)?.is_none());
        assert!(service.invoke(id, json!({})).is_err());
    }
    assert!(Policy::calculations(&["--desktop-agent".into()], true).is_err());
    assert!(Policy::calculations(&["--allow".into(), "calculate,curl".into()], true).is_err());
    let narrowed = Policy::calculations(&["--allow".into(), "calculate".into()], true)?;
    assert!(narrowed.permits(catalog.get("cli", "calculate").unwrap()));
    assert!(!narrowed.permits(&FLOW));
    Ok(())
}

#[test]
fn mcp_app_tools_follow_desktop_availability() -> Result<()> {
    let mut bridge = Service::new(
        Bridge {
            manifest: || None,
            dispatch: |s| Ok(serde_json::from_str(s)?),
        },
        Policy::default(),
    );
    let names = [
        "desktop.open_app",
        "desktop.describe_app",
        "desktop.read_app_field",
        "desktop.invoke_app_action",
    ];
    for unlocked in [false, true] {
        if unlocked {
            bridge.bridge.manifest = || Some("uname\t\t核心版本".into());
        }
        let list = bridge.list(None)?.unwrap();
        for schema in list["tools"].as_array().unwrap() {
            let key = schema["name"].as_str().unwrap();
            assert_eq!(bridge.describe(key)?.as_ref(), Some(schema), "{key}");
        }
        assert_eq!(bridge.describe("system.uname")?.is_some(), unlocked);
        for name in names {
            assert_eq!(bridge.describe(name)?.is_some(), unlocked);
            assert_eq!(
                list["tools"]
                    .as_array()
                    .unwrap()
                    .iter()
                    .filter(|t| t["name"] == name)
                    .count(),
                usize::from(unlocked)
            );
        }
        let found = bridge.invoke("desktop.list_tools", json!({"query":"app:studio.notebook","offset":"0"}))?;
        let expected = if unlocked {
            json!(["desktop.describe_app","desktop.open_app","desktop.read_app_field","desktop.invoke_app_action"])
        } else { json!([]) };
        assert_eq!(found["mcp_names"], expected);
        let open = bridge.invoke(names[0], json!({"id":"studio.notebook"}));
        assert_eq!(open.is_ok(), unlocked);
        if unlocked {
            assert_eq!(open?["name"], "open_app");
        }
        assert!(
            bridge
                .invoke(names[0], json!({"id":"a","extra":"b"}))
                .is_err()
        );
    }
    Ok(())
}

#[test]
fn mcp_filtered_catalog_matches_calls_and_ignores_unneeded_desktop() -> Result<()> {
    let options = [
        "--allow",
        "desktop.find_tools,desktop.list_tools,text_stats,calculate",
        "--deny",
        "cli.calculate",
    ];
    let service = Service::new(
        Bridge {
            manifest: || panic!("純本機工具不需探測桌面"),
            dispatch: |_| panic!("不可派送到桌面"),
        },
        Policy::parse(&options.map(String::from), true)?,
    );
    let listed = service.list(None)?.unwrap();
    let names = listed["tools"]
        .as_array()
        .unwrap()
        .iter()
        .map(|t| t["name"].as_str().unwrap())
        .collect::<Vec<_>>();
    assert_eq!(
        names,
        ["text_stats", "desktop.find_tools", "desktop.list_tools"]
    );
    for id in ["calculate", "cli.calculate"] {
        assert!(service.invoke(id, json!({"expression":"1+2"})).is_err());
    }
    assert!(service.invoke("system.uname", json!({})).is_err());
    let found = service.invoke("desktop.find_tools", json!({"query":"cli.text_stats"}))?;
    assert_eq!(found["matches"][0]["mcp_name"], "text_stats");
    assert_eq!(
        found["matches"][0]["tool"]["parameters"],
        listed["tools"][0]["inputSchema"]
    );
    assert_eq!(
        service.invoke("desktop.find_tools", json!({"query":"cli.calculate"}))?["matches"],
        json!([])
    );
    let page = service.invoke("desktop.list_tools", json!({"query":"","offset":"0"}))?;
    assert_eq!(page["mcp_names"], json!(names));
    Ok(())
}

#[test]
fn mcp_cursor_tracks_connection_and_current_kernel() -> Result<()> {
    fn connected() -> Result<Service> {
        Ok(Service::new(
            Bridge {
                manifest: || Some("uname\t\t版本".into()),
                dispatch: |s| Ok(serde_json::from_str(s)?),
            },
            Policy::parse(
                &[
                    "--allow",
                    "text_stats,system.uname,desktop.open_app,desktop.find_tools",
                    "--page-size",
                    "2",
                ]
                .map(String::from),
                true,
            )?,
        ))
    }
    let mut service = connected()?;
    let first = service.list(None)?.unwrap();
    let token = first["nextCursor"].as_str().unwrap();
    let second = service.list(Some(token))?.unwrap();
    assert_eq!(second["tools"][1]["name"], "system.uname");
    assert!(second.get("nextCursor").is_none());
    assert!(connected()?.list(Some(token))?.is_none());
    assert!(service.list(Some("1.invalid"))?.is_none());
    assert_eq!(
        service.invoke("desktop.find_tools", json!({"query":"desktop.open_app"}))?["matches"][0]["mcp_name"],
        "desktop.open_app"
    );
    assert_eq!(
        service.invoke("system.uname", json!({}))?["namespace"],
        "system"
    );
    service.bridge.manifest = || Some("uname\tpath\t版本".into());
    assert!(service.list(Some(token))?.is_none());
    service.bridge.manifest = || None;
    assert!(service.list(Some(token))?.is_none());
    assert!(service.invoke("system.uname", json!({})).is_err());
    assert!(
        service
            .invoke("desktop.open_app", json!({"id":"studio.notebook"}))
            .is_err()
    );
    Ok(())
}
