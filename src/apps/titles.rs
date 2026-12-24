//! 內建套件與工具搜尋共用四語名稱，順序與 LANGUAGES 一致。
//! 索引只引用識別碼及文字，不建立 WebView、載入遊戲場景或序列化套件。
use anyhow::{Context, Result};
use std::collections::BTreeMap;

pub(crate) type Names = [&'static str; crate::LANGUAGES.len()];

// 同一筆宣告產生原有順序的安裝清單及名稱索引，讓兩個入口不會各自維護翻譯。
macro_rules! titles {
    ($( $group:ident { $( $id:expr => $names:expr, )* } )* ; [ $( $single:expr => $labels:expr, )* ]) => {
        $(pub(crate) const $group: &[&str] = &[$($id,)*];)*
        pub(crate) const ALL: &[(&str, Names)] = &[
            $($(($id, $names),)*)*
            $(($single, $labels),)*
        ];
    };
}

titles! {
    LOCAL {
        "utilities.archive" => ["Archive Manager", "壓縮檔管理員", "アーカイブ管理", "압축 파일 관리자"],
        "development.uart" => ["UART Serial Monitor", "UART 串列埠工具", "UART シリアルモニター", "UART 직렬 모니터"],
        crate::development::rea::ID => ["REA Disassembler", "REA 反組譯工具", "REA 逆アセンブラ", "REA 디스어셈블러"],
        crate::data::regex_lab::ID => ["Regex Lab", "正規表示式測試", "正規表現テスト", "정규식 테스트"],
        "development.checksums" => ["Checksums", "校驗碼工具", "チェックサム", "체크섬"],
        "development.uuid" => ["UUID Tools", "UUID 工具", "UUID ツール", "UUID 도구"],
        "development.text-diff" => ["Text Diff", "文字比對", "テキスト比較", "텍스트 비교"],
        "office.text-stats" => ["Text Statistics", "文字統計", "文字数カウント", "글자 수"],
        "development.timestamp" => ["Timestamp Converter", "時間戳轉換", "タイムスタンプ変換", "타임스탬프 변환"],
        "utilities.units" => ["Unit Converter", "單位換算", "単位換算", "단위 변환"],
        crate::calc::bill_split::ID => ["Bill Splitter", "分帳計算機", "割り勘計算", "더치페이 계산기"],
        crate::calc::timesheet::ID => ["Timesheet", "工時計算機", "勤務時間計算", "근무 시간 계산기"],
        crate::calc::workdays::ID => ["Workday Calculator", "工作日計算機", "営業日計算", "영업일 계산기"],
        crate::calc::break_even::ID => ["Break-even Calculator", "損益兩平試算", "損益分岐点計算", "손익분기점 계산기"],
        crate::calc::image_size::FRAME_ID => ["Frame Memory", "畫格記憶體估算器", "フレームメモリ計算", "프레임 메모리 계산기"],
        crate::calc::image_size::ID => ["Image Size Calculator", "圖片尺寸計算器", "画像サイズ計算機", "이미지 크기 계산기"],
        crate::calc::subnet::ID => ["Subnet Calculator", "子網計算器", "サブネット計算機", "서브넷 계산기"],
        crate::calc::permission_mode::ID => ["File Permissions", "檔案權限計算器", "ファイル権限", "파일 권한"],
        crate::calc::color_contrast::ID => ["Color Contrast", "色彩對比", "色のコントラスト", "색상 대비"],
        crate::data::list_compare::ID => ["Compare Lists", "清單核對", "リスト照合", "목록 대조"],
        crate::calc::weighted_average::ID => ["Weighted Average", "加權平均", "加重平均", "가중 평균"],
        crate::workspace::meal_plan::ID => ["Meal Prep", "多餐備料", "まとめて食材準備", "여러 끼 재료 준비"],
        crate::calc::recipe::ID => ["Recipe Scaler", "食譜份量換算", "レシピの分量調整", "레시피 분량 조절"],
        crate::calc::unit_price::ID => ["Unit Price Comparison", "單價比較", "単価比較", "단가 비교"],
        crate::calc::cron_preview::ID => ["Cron Preview", "排程預覽", "Cron 実行予定", "Cron 실행 일정"],
        crate::calc::trip_cost::ID => ["Trip Cost", "行車費用", "ドライブ費用", "주행 비용"],
        crate::data::table_reports::DISK => ["Disk Allocation", "磁碟空間估算", "ディスク使用量試算", "디스크 할당량"],
        crate::data::table_reports::STOCK => ["Restock", "整箱補貨", "発注計算", "재고 보충"],
        crate::data::table_reports::PRINT => ["Print Planner", "列印用紙估算", "印刷用紙の見積もり", "인쇄 용지 계산"],
        crate::calc::gantt::ID => ["Project Schedule", "專案甘特圖", "プロジェクト工程表", "프로젝트 일정"],
        crate::data::frame_report::ID => ["Frame Timing", "畫格分析", "フレーム分析", "프레임 분석"],
        crate::data::json_tools::schema::migration::ID => ["Schema Migration Test", "規格遷移測試", "スキーマ移行テスト", "스키마 이전 테스트"],
        crate::data::json_tools::schema::ID => ["Output Validator", "結構化輸出檢查", "構造化出力の検証", "구조화 출력 검사"],
        crate::agent::local_tools::eval::ID => ["Agent Regression Tests", "Agent 回歸測試", "エージェント回帰テスト", "에이전트 회귀 테스트"],
        crate::data::reports::RECONCILE => ["Statement Reconciliation", "雙表對帳", "入出金照合", "거래 명세 대조"],
        crate::data::reports::BUDGET => ["Budget Review", "預算執行分析", "予算執行分析", "예산 집행 분석"],
        crate::data::reports::AGING => ["Aging Report", "帳齡分析", "債権・債務の年齢表", "채권·채무 연령 분석"],
        crate::data::reports::PROFILE => ["Table Quality", "表格資料品質", "表データの品質", "표 데이터 품질"],
        crate::data::reports::stack::ID => ["Append Tables", "多表彙整", "テーブルの追加", "표 이어 붙이기"],
        crate::data::reports::trace::ID => ["Execution Timeline", "執行時間軸", "実行タイムライン", "실행 타임라인"],
        crate::data::reports::har::ID => ["Network Performance", "網路效能分析", "ネットワーク性能分析", "네트워크 성능 분석"],
        crate::data::reports::coverage::ID => ["Code Coverage", "測試覆蓋率", "コードカバレッジ", "코드 커버리지"],
        crate::data::reports::junit::ID => ["JUnit Test Report", "測試報告", "JUnit テストレポート", "JUnit 테스트 보고서"],
        crate::data::reports::junit::stability::ID => ["Test Stability", "測試穩定度", "テストの安定性", "테스트 안정성"],
        crate::data::reports::env_compare::ID => ["Compare .env Files", "環境設定比對", "環境設定の比較", "환경 설정 비교"],
        crate::data::reports::claim::ID => ["Expense Claim", "費用報銷", "経費精算", "경비 정산"],
        crate::data::reports::quote::ID => ["Sales Quote", "報價單", "見積書", "견적서"],
        crate::data::reports::teams::ID => ["Team Builder", "活動分組", "グループ分け", "팀 나누기"],
        crate::data::reports::decision::ID => ["Decision Matrix", "方案評比", "選択肢の比較", "대안 평가"],
        crate::data::reports::shifts::ID => ["Shift Planner", "團隊排班表", "シフト管理", "근무표"],
        crate::data::reports::purchase::ID => ["Purchase Planner", "採購清單", "仕入計画", "구매 계획"],
        crate::data::reports::subscriptions::ID => ["Subscription Calendar", "訂閱行事曆", "サブスクカレンダー", "구독 달력"],
        crate::data::reports::CASH => ["Cash Flow", "收支報表", "収支レポート", "수지 보고서"],
        crate::data::reports::STORAGE => ["Storage Breakdown", "檔案容量分布", "ファイル容量の内訳", "파일 용량 분포"],
        crate::data::reports::STUDIO => ["Agent Flow Studio", "Agent 流程工作台", "エージェントフロー", "에이전트 흐름"],
        crate::data::reports::CHECK => ["Agent Tool Tests", "Agent 工具測試台", "エージェントツールテスト", "에이전트 도구 테스트"],
        crate::data::mail_merge::ID => ["Mail Merge", "批次套版", "差し込み作成", "일괄 문서 작성"],
        crate::data::table_compare::ID => ["Table Compare", "表格比對", "表の比較", "표 비교"],
        crate::data::inference_report::ID => ["Inference Performance", "推論效能報表", "推論パフォーマンス", "추론 성능"],
        crate::data::usage_report::ID => ["Token Usage", "模型用量報表", "トークン使用量", "토큰 사용량"],
        crate::tool_profile::ID => ["Tool Performance", "工具效能", "ツールの性能", "도구 성능"],
        crate::agent::local_tools::WORKFLOWS_APP => ["Agent Workflows", "Agent 工作範本", "エージェントの作業テンプレート", "에이전트 작업 템플릿"],
        crate::data::log_viewer::ID => ["Log Viewer", "日誌檢視器", "ログビューア", "로그 뷰어"],
        crate::data::version_compare::ID => ["Compare Versions", "版本比較", "バージョン比較", "버전 비교"],
        crate::calc::raid_capacity::ID => ["RAID Capacity", "磁碟陣列容量", "RAID 容量", "RAID 용량"],
        crate::calc::batch_plan::MEETING => ["Meeting Agenda", "會議議程分場", "会議の議題配分", "회의 안건 배분"],
        crate::calc::batch_plan::BACKUP => ["Backup Volumes", "備份分卷規劃", "バックアップ分割計画", "백업 분할 계획"],
        crate::calc::batch_plan::PACK => ["Luggage Planner", "行李分裝", "荷物の振り分け", "짐 분배"],
        crate::calc::batch_plan::CONTEXT => ["Context Planner", "模型上下文分批", "コンテキスト分割", "컨텍스트 분할"],
        crate::calc::energy_cost::ID => ["Appliance Energy", "家電用電估算", "家電の電気代", "가전 전기 요금"],
        crate::calc::percentage::ID => ["Percentage Calculator", "百分比試算", "割合計算", "백분율 계산"],
        crate::workspace::daily::ID => ["Everyday Calculators", "生活試算", "暮らしの計算", "생활 계산기"],
        crate::workspace::daily::OFFICE => ["Office Calculators", "辦公試算", "業務用計算", "업무 계산기"],
        crate::workspace::daily::SYSTEM => ["System Calculators", "系統試算", "システム計算", "시스템 계산기"],
        crate::workspace::daily::IMAGE => ["Graphics Calculators", "影像試算", "画像計算", "이미지 계산기"],
        crate::data::url_inspect::ID => ["URL Inspector", "網址檢視器", "URL インスペクター", "URL 검사기"],
        crate::data::xml_inspect::ID => ["XML Inspector", "XML 檢視器", "XML インスペクター", "XML 검사기"],
        crate::data::table_mask::ID => ["Column Masking", "欄位遮蔽", "列のマスキング", "열 마스킹"],
        crate::calc::world_time::windows::ID => ["Time Zone Planner", "跨時區排程", "時差スケジュール", "시간대별 일정"],
        crate::calc::meeting_poll::ID => ["Meeting Poll", "時段投票", "日程投票", "일정 투표"],
    }
    WORKBENCH {
        crate::workspace::workbench_apps::PAINT => ["Paint", "小畫家", "ペイント", "그림판"],
        crate::workspace::workbench_apps::MAIL => ["Mail", "郵件", "メール", "메일"],
        crate::workspace::workbench_apps::CONTACTS => ["Contacts", "聯絡人", "連絡先", "연락처"],
        crate::workspace::workbench_apps::TASKS => ["Tasks", "待辦事項", "タスク", "할 일"],
        crate::workspace::workbench_apps::DAYBOOK => ["Day Overview", "今日總覽", "今日の予定", "오늘의 일정"],
        crate::workspace::workbench_apps::SHOPPING => ["Shopping List", "採買清單", "買い物リスト", "장보기 목록"],
        crate::workspace::workbench_apps::PACKING => ["Packing List", "行李清單", "持ち物リスト", "여행 짐 목록"],
        crate::workspace::workbench_apps::OCCASIONS => ["Occasions & Countdowns", "紀念日與倒數", "記念日とカウントダウン", "기념일과 디데이"],
        crate::workspace::workbench_apps::HABITS => ["Habit Tracker", "習慣追蹤", "習慣トラッカー", "습관 추적"],
        crate::workspace::workbench_apps::LENDING => ["Item Lending", "物品借還", "物品貸借", "물품 대여"],
        crate::workspace::workbench_apps::INVENTORY => ["Inventory", "物品庫存", "在庫管理", "재고 관리"],
        crate::workspace::workbench_apps::CALENDAR => ["Calendar", "日曆", "カレンダー", "달력"],
        crate::workspace::workbench_apps::WEATHER => ["Weather", "天氣", "天気", "날씨"],
        crate::workspace::workbench_apps::MATTER => ["Matter Home", "智慧家庭", "スマートホーム", "스마트 홈"],
        crate::workspace::workbench_apps::SPATIAL_AUDIO => ["Spatial Audio Lab", "3D 空間音訊與 HRTF 測試", "空間オーディオテスト", "공간 오디오 테스트"],
        crate::workspace::workbench_apps::SPREADSHEET => ["Agentic Office Sheets", "Agentic Office 試算表", "Agentic Office 表計算", "Agentic Office 스프레드시트"],
        crate::workspace::workbench_apps::OFFICE => ["Agentic Office Documents", "Agentic Office 文件", "Agentic Office 文書", "Agentic Office 문서"],
        crate::workspace::workbench_apps::PRESENTATIONS => ["Agentic Office Slides", "Agentic Office 簡報", "Agentic Office プレゼン", "Agentic Office 프레젠테이션"],
        crate::workspace::workbench_apps::OFFICE_SUITE => ["Agentic Office", "Agentic Office", "Agentic Office", "Agentic Office"],
    }
    ; [
        crate::data::table_tools::ID => ["Table Tools", "表格工具", "表ツール", "표 도구"],
        crate::data::codec::ID => ["Data Converter", "編解碼工具", "データ変換", "데이터 변환"],
        crate::data::json_tools::ID => ["JSON Tools", "JSON 工具", "JSON ツール", "JSON 도구"],
        crate::documents::document_editor::ID => ["Document Editor", "文件編輯器", "ドキュメントエディタ", "문서 편집기"],
    ]
}

pub(crate) fn get(id: &str) -> Result<Names> {
    ALL.iter()
        .find_map(|&(key, names)| (key == id).then_some(names))
        .context("找不到內建套件名稱")
}

pub(crate) fn localized(id: &str) -> Result<BTreeMap<&'static str, &'static str>> {
    Ok(crate::LANGUAGES.into_iter().zip(get(id)?).collect())
}
