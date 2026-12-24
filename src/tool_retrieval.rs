#[path = "tool_retrieval/apps.rs"]
mod apps;
#[path = "tool_retrieval/context.rs"]
mod context;
pub(super) use apps::query as app_query;
use super::{TOOL_NAMESPACES, Tool, ToolCatalog, cli, kernel_tools, tool_catalog};
use anyhow::{Context, Result, bail, ensure};
use serde_json::json;
use std::{
    borrow::Cow,
    collections::{BTreeMap, BTreeSet},
    fmt::Write as _,
    io::{self, Write},
};

pub(crate) fn core(namespace: &str, name: &str) -> bool {
    matches!(
        (namespace, name),
        ("system", "ls" | "cat" | "write")
            | ("desktop", "find_tools" | "list_tools" | "system_info" | "create_plan" | "ask_user")
    )
}

fn namespace(name: &str) -> Option<&'static str> {
    TOOL_NAMESPACES
        .into_iter()
        .find(|ns| name.eq_ignore_ascii_case(ns))
}

pub(super) fn qualified(name: &str) -> Option<(&'static str, &str)> {
    let (ns, name) = name
        .split_once('.')
        .filter(|(ns, _)| namespace(ns).is_some())
        .or_else(|| name.split_once("__"))?;
    if !name.starts_with(|c: char| c.is_ascii_alphabetic())
        || !name
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || b"_.-".contains(&c))
    {
        return None;
    }
    Some((namespace(ns)?, name))
}

pub(super) fn scope(query: &str) -> (Option<&'static str>, &str) {
    let query = query.trim();
    if let Some((prefix, text)) = query.split_once(':')
        && let Some(ns) = namespace(prefix.trim())
    {
        return (Some(ns), text.trim());
    }
    (None, query)
}

// 第一段以空白分隔獨立關鍵字，其餘每段都是用 | 分隔的完整詞組。
fn aliases(name: &str) -> &'static str {
    match name {
        "list_bmc_controllers" => "列出管理控制器 已登錄控制器 bmc清單 ipmi來源 redfish來源 管理介面開關 bmc aliases controllers registered ipmi redfish bmc一覧 bmc 목록",
        "bmc_query" => "bmc ipmi redfish 遠端感測器 伺服器溫度 伺服器電源狀態 機箱電源 bmc事件日誌 sel fru sdr 韌體 伺服器開機設定 remote sensor management firmware event log chassis power state サーバー管理 서버 관리",
        "bmc_listener_status" => "本機ipmi監聽 本機redfish監聽 本機bmc服務 管理服務監聽 監聽連接埠 無法監聽 管理介面是否啟動 ipmi redfish own host inbound listener health requested bound port address in use",
        "firewall_status" => "防火牆 防火牆狀態 入站防護 是否啟用防火牆 攔截封包 封鎖封包 被擋封包 暫停規則 服務放行 手動規則 放行規則 nftables iptables inbound firewall enabled rule exceptions dropped packets blocked traffic ファイアウォール 방화벽",
        "data_pipeline" => "JSON 分組平均值|JSON 分組數值統計|average by group JSON|JSON グループ別平均|JSON 그룹별 평균|JSON 分組保留明細|group JSON with rows|JSON グループ明細|JSON 그룹별 상세|JSON 備選欄位|coalesce JSON fields|JSON の代替フィールド|JSON 대체 필드|彙整 JSON 欄位|collect JSON fields|JSON フィールド集約|JSON 필드 모으기|JSON 依欄位去重|保留每組最後一筆|dedup JSON rows|JSON 重複行の削除|JSON 중복 행 제거|JSON 單欄陣列|JSON 逐行清單|pluck JSON column|JSON 列抽出|JSON 열 추출|多步資料轉換|JSON 分組計數|group JSON rows by fields|JSON グループ集計|JSON 그룹별 집계|串接資料處理|篩選排序轉 CSV|多步轉換|data pipeline|chain transformations|多段データ変換|단계별 데이터 변환",
        "table_join" => "跨表查找 合併表格 vlookup xlookup|雙向對帳|兩表未配對列|full outer join|right join|reconcile CSV|合併 CSV|join tables|join CSV|表の結合|표 병합|JSONL 跨表查找|join JSONL|JSONL 結合|JSONL 조인",
        "table_query" => "移動相異值數 移動重複筆數 最近不重複人數 moving_distinct moving_duplicates rolling distinct duplicates 直近の異なる値 최근 중복 수 移動全距 移動價差 rolling range moving_range 移動範囲 이동 범위 移動空白數 移動非空白數 最近缺值 moving_nonblank moving_blank rolling blank count 直近の空白数 최근 빈칸 수 分區合計 分區平均 分區最小值 分區最大值 分區全距 每組最高價 每組最低價 各組價差 partition_min partition_max partition_range 分區中位數 分區四分位距 分區眾數 各組缺值 各組重複筆數 partition median partition quartiles partition_median partition_q1 partition_q3 partition_iqr partition_nonblank partition_distinct partition_blank partition_duplicates partition_mode partition_first_nonblank partition_last_nonblank partition minimum partition maximum partition range 区分最小値 区分最大値 区分範囲差 그룹 최솟값 그룹 최댓값 그룹 범위 保留明細加總 区分合計 区分平均 表格出現次數 表格欄位出現次數 欄位出現次數 同值總次數 第幾次出現 標記重複 occurrence 出現回数 移動最小值 移動最大值 滾動最低價 滾動最高價 moving_min moving_max rolling minimum rolling maximum 移動最小値 移動最大値 이동 최솟값 이동 최댓값 分組排名 並列名次 密集排名 排行榜 rank dense_rank 升冪排名 最低價排名 rank_asc dense_rank_asc ascending rank 昇順順位 오름차순 순위 前一列 後一列 上一筆 下一筆 跨列取值 lag lead previous row next row 前の行 次の行 이전 행 다음 행 順位 순위 移動加總 滾動加總 moving_sum rolling sum 移動合計 이동 합계 移動平均 滾動平均 moving_avg 移動平均線 이동평균 前筆差額 逐筆差值 分組增減 讀數變化 delta 前回差 前回比 증감 累計加總 分組累計 流水帳 餘額 running_sum 累積和 누적합계 空白筆數 缺漏值 重複筆數 資料品質 blank duplicates 四分位數 四分位距 quartile iqr 四分位範囲 사분위수 分組全距 每組首筆 每組末筆 首筆非空白 末筆非空白 期初期末 眾數 最常出現 最頻値 최빈값 中位數 median 中央値 중앙값 多指標樞紐分析表 multi-metric pivot 表格分頁 CSV分頁 不重複計數 非空白筆數 篩選表格 表格篩選 分組計數 分組加總 表格加總 分組平均 表格平均 分組統計 統計筆數 篩選csv csv篩選 csv排序 選取欄位 表格排序|partition sum|partition average|그룹 합계|그룹 평균|dense rank|moving average|rolling mean|previous row difference|running total|cumulative sum|누적 합계|CSV 全距|CSV range|CSV 範囲差|CSV 범위 차이|first nonblank by group|last nonblank by group|CSV mode|most frequent value|count distinct|count nonblank|重複なしの件数|고유값 개수|CSV 清單篩選|CSV 排除名單|CSV 多值篩選|filter CSV by list|CSV リスト抽出|CSV 목록 필터|CSV 開頭篩選|CSV 結尾篩選|CSV 排除文字|filter CSV by prefix|filter CSV by suffix|CSV 前方一致|CSV 後方一致|CSV 접두사 필터|CSV 접미사 필터|CSV 依欄去重|表格找重複|CSV 重複資料|remove duplicates by column|find duplicate rows|CSV 重複抽出|CSV 중복 제거|CSV 空白欄位|CSV 非空白|filter blank cells|CSV 空白セル|CSV 빈 셀|CSV 前幾名|top rows CSV|paginate CSV|CSV 上位|CSV 상위|CSV 樞紐分析|樞紐列總計|樞紐欄總計|樞紐分析總計|pivot column totals|pivot_column_totals|pivot grand total|ピボット列総計|피벗 열 총계|pivot row totals|pivot_totals|ピボット行総計|피벗 행 총계|欄轉列|寬表轉長表|unpivot|wide to long|ピボット解除|피벗 해제|pivot table|cross tabulation|ピボットテーブル|피벗 테이블|CSV 多條件篩選|CSV 多欄排序|multi-column sort|filter CSV by multiple conditions|CSV 複数条件|CSV 다중 정렬|CSV 數值篩選|filter CSV by number|CSV 数値フィルター|CSV 숫자 필터|CSV 平均|CSV 最小值|CSV 最大值|CSV 出現次數|column frequency|count duplicates by column|occurrence number|列の出現回数|열별 출현 순서|average by group|CSV average|CSV minimum|CSV maximum|列の平均|그룹별 평균|sum CSV columns|sum by group|CSV 加總|列の合計|그룹별 합계|group by count|count rows by column|CSV 分組計數|グループ別件数|그룹별 개수|filter CSV rows|sort table by column|select CSV columns|CSV 絞り込み|표 필터|篩選 JSONL|統計 JSONL|filter JSONL|JSONL の絞り込み|JSONL 필터",
        "spatial_elevation" => "聲場高度|空間音訊高度|喇叭高低|HRTF elevation|音源の高さ|음원 높이",
        "mail_draft_link" => "建立郵件連結|create mailto link|メールリンク作成|메일 링크 만들기",
        "mail_draft_parse" => "解析郵件連結|parse mailto link|メールリンク解析|메일 링크 분석",
        "desktop_mail_compose" => "開啟郵件草稿 撰寫郵件|compose email draft|メール下書き|메일 초안",
        "daybook_query" => "今日總覽|今日摘要|今日行程與待辦|本週到期|跨應用查詢|day overview|daily brief|upcoming deadlines|今日の予定|오늘의 일정",
        "shopping_query" => "採買清單|購物清單|採買進度|採買預算|shopping list|grocery list|買い物リスト|장보기 목록",
        "shopping_list_create" => "建立採買清單|建立購物清單|複製採買清單|new shopping list|copy shopping list|買い物リスト作成|장보기 목록 만들기",
        "shopping_list_update" => "修改採買清單|調整採買預算|edit shopping list|買い物予算変更|장보기 예산 수정",
        "shopping_list_delete" => "刪除採買清單|delete shopping list|買い物リスト削除|장보기 목록 삭제",
        "shopping_add" => "加入採買清單|加入購物清單|新增採買品項|add shopping items|買い物に追加|장보기 추가",
        "shopping_update" => "修改採買品項|變更採買單價|edit shopping item|購入品変更|구매 품목 수정",
        "shopping_mark" => "標記已買|已購買|記錄實付|mark bought|購入済み|구매 완료",
        "shopping_delete" => "移除採買品項|刪除購物品項|remove shopping item|購入品削除|구매 품목 삭제",
        "packing_query" => "行李清單|打包進度|查看行李|行李重量|packing list|luggage|持ち物リスト|여행 짐 목록",
        "packing_trip_create" => "建立旅程|複製行李清單|new trip|copy packing list|旅行作成|여행 만들기",
        "packing_trip_update" => "修改旅程|行李限重|edit trip|baggage limit|旅行編集|여행 수정",
        "packing_trip_delete" => "刪除旅程|delete trip|旅行削除|여행 삭제",
        "packing_add" => "新增行李|加入行李|add packing items|荷物追加|짐 추가",
        "packing_update" => "修改行李|變更收納|update packing item|荷物編集|짐 수정",
        "packing_mark" => "標記行李|打包完成|已裝箱|mark packed|unpack|荷造り済み|포장 완료",
        "packing_delete" => "刪除行李物品|remove packing item|荷物削除|짐 삭제",
        "occasion_query" => "紀念日與倒數|下次生日|生日倒數|紀念日查詢|距離幾天|anniversary countdown|next birthday|記念日とカウントダウン|誕生日まで|기념일과 디데이|생일 디데이",
        "occasion_create" => "新增紀念日|建立倒數|新增生日|create occasion|add birthday|記念日登録|기념일 추가",
        "occasion_update" => "修改紀念日|修改生日|edit occasion|update countdown|記念日変更|기념일 수정",
        "occasion_delete" => "刪除紀念日|刪除倒數|delete occasion|remove birthday|記念日削除|기념일 삭제",
        "habit_query" => "習慣追蹤|查詢習慣|打卡紀錄|連續完成|habit tracker|habit streak|習慣トラッカー|습관 추적",
        "habit_create" => "新增習慣|建立習慣|create habit|add habit|習慣登録|습관 추가",
        "habit_mark" => "習慣打卡|補登習慣|取消打卡|mark habit|habit check in|達成記録|습관 체크",
        "habit_update" => "修改習慣|暫停習慣|恢復習慣|edit habit|pause habit|習慣変更|습관 수정",
        "habit_delete" => "刪除習慣|delete habit|習慣削除|습관 삭제",
        "lending_query" => "物品借還|查詢借用紀錄|逾期未還|借出清單|借入清單|item lending|overdue loans|物品貸借|물품 대여",
        "lending_history" => "歸還明細|歸還紀錄|return history|返却履歴|반납 기록",
        "lending_create" => "登記借出|登記借入|借用物品|lend item|borrow item|貸出登録|대여 등록",
        "lending_update" => "物品續借|延長借期|修改借還|renew loan|貸出延長|대여 연장",
        "lending_return" => "物品歸還|登記歸還|部分歸還|return item|partial return|物品返却|물품 반납",
        "lending_undo_return" => "撤回歸還|取消歸還|undo return|返却取消|반납 취소",
        "lending_delete" => "刪除借還紀錄|delete lending record|貸出削除|대여 삭제",
        "inventory_query" => "庫存清單|查看庫存|物品效期|即將到期|inventory list|expiring supplies|在庫一覧|재고 목록",
        "inventory_create" => "庫存入庫|新增物品|新增庫存|stock in|receive supplies|入庫|입고",
        "inventory_update" => "修改庫存|盤點數量|adjust stock|在庫修正|재고 수정",
        "inventory_count_preview" => "盤點預覽|盤點差異|盤盈盤虧|預覽批次盤點|stocktake preview|inventory count variance|棚卸差異|실사 차이",
        "inventory_count" => "批次盤點|套用盤點|批量修改庫存|apply stocktake|reconcile stock counts|棚卸反映|일괄 실사",
        "inventory_pick" => "預覽領用|庫存揀貨|preview withdrawal|出庫予定|출고 미리보기",
        "inventory_withdraw" => "庫存領用|扣除庫存|物品出庫|withdraw stock|出庫|출고",
        "inventory_delete" => "刪除庫存批次|delete stock lot|在庫削除|재고 삭제",
        "task_query" => "待辦清單 重複待辦 週期待辦|列出重複待辦|recurring tasks|繰り返しタスク|반복 할 일|今天的待辦事項|列出待辦|逾期待辦|todo list|list tasks|overdue tasks|タスク一覧|할 일 목록",
        "task_create" => "新增待辦事項 新增重複待辦|建立重複待辦|create recurring task|繰り返しタスクを追加|반복 할 일 추가|建立待辦|add todo|create task|タスクを追加|할 일 추가",
        "task_update" => "勾選待辦 取消待辦重複|停止重複待辦|stop repeating task|繰り返しを停止|반복 중지|完成待辦事項|修改待辦|重開待辦|批次修改待辦|批次完成待辦|移動待辦清單|待辦改期|complete task|reopen task|bulk edit tasks|reschedule tasks|タスクを完了|タスクを一括編集|할 일 완료|할 일 일괄 수정",
        "task_delete" => "刪除待辦事項|delete task|タスクを削除|할 일 삭제",
        "contacts_query" => "查詢聯絡人|通訊錄|電話簿|尋找聯絡人|重複聯絡人|聯絡人信箱|address book|find contacts|連絡先を検索|연락처 검색",
        "contacts_create" => "新增聯絡人|建立聯絡人|create contact|連絡先を追加|연락처 추가",
        "contacts_update" => "編輯聯絡人|修改聯絡人|更新聯絡人|update contact|連絡先を編集|연락처 수정",
        "contacts_merge_preview" => "預覽合併聯絡人|比較重複聯絡人|compare contacts|preview contact merge|連絡先の統合を確認|연락처 병합 미리보기",
        "contacts_merge" => "合併聯絡人|合併重複聯絡人|通訊錄去重|merge contacts|merge duplicate contacts|連絡先を統合|연락처 병합",
        "contacts_delete" => "刪除聯絡人|移除聯絡人|delete contact|連絡先を削除|연락처 삭제",
        "calendar_availability" => "找時間改期 改期空檔 改期時段 重新安排會議 排除每週固定時段|改期找空檔|find a new time|reschedule meeting|reschedule availability|変更先の空き時間を探す|日程変更の候補|일정 변경 시간 찾기|指定星期排除午休|weekly recurring breaks|曜日別の除外時間|요일별 제외 시간|列出每個可用起點|重疊候選時段|每隔十五分鐘找空檔|all available start times|overlapping meeting slots|開始時刻の候補|가능한 시작 시간|排除休假日找空檔|指定日期排除時段|會前準備時間|會後緩衝|會議前後緩衝|buffer before meetings|buffer after meetings|会議前後の余裕|회의 전후 여유|exclude vacation dates|skip dates when scheduling|休暇を除外して空き時間を検索|휴가일 제외 빈 시간|空檔分段|等長預約時段|fixed appointment slots|予約枠を分割|예약 시간 나누기|跨時區會議|跨國會議|跨時區空檔|各地上班時間|time zone meeting|cross timezone meeting|overlapping working hours|時差会議|海外との会議|시차 회의|해외 회의|會議候選時段|邀約草稿|propose meeting times|日程調整メール|회의 일정 조율|找空檔|共同空檔|各日共同時段|固定開會時間|common free time|recurring meeting time|共通の空き時間|공통 빈 시간|指定星期找空檔|週末空檔|weekend availability|availability by weekday|曜日別の空き時間|요일별 빈 시간|避開午休|排除時段|exclude lunch break|昼休みを除く|점심시간 제외|會議緩衝|平日空檔|meeting buffer|weekday availability|查詢日曆空檔|會議空閒時段|find free time|calendar availability|free slots|空き時間を検索|빈 시간 찾기",
        "calendar_query" => "行程摘要|匯出日曆|匯出行程|跨時區匯出|匯出 UTC 行程|iCalendar|export calendar ICS|export events in UTC|予定をエクスポート|일정 내보내기|複製議程|行程郵件|agenda email|予定一覧|일정 요약|查詢日曆|查詢行程|行事曆|list calendar events|search calendar|予定を検索|일정 검색",
        "calendar_import_preview" => "預覽日曆匯入|檢查日曆檔|匯入前檢查行程|preview calendar ICS|check duplicate iCalendar events|予定の取り込みを確認|일정 가져오기 미리보기",
        "calendar_import" => "匯入日曆|匯入行程|讀入日曆檔|import calendar ICS|import iCalendar events|予定を取り込む|일정 가져오기",
        "calendar_create" => "新增行程|新增日曆活動|新增重複行程|每週新增行程|create recurring calendar events|繰り返し予定を追加|반복 일정 추가|create calendar event|予定を追加|일정 추가",
        "calendar_update" => "修改行程|行程改期|update calendar event|予定を変更|일정 변경",
        "calendar_delete" => "刪除行程|刪除日曆活動|delete calendar event|予定を削除|일정 삭제",
        "rea_disassemble" => "REA 反組譯 反彙編 disassembler disassemble 逆アセンブル 디스어셈블|機器碼轉組合語言|decode machine code",
        "regex_test" => "正規表示式 正則表達式 捕獲群組 擷取欄位 取代預覽 regex regexp|依範本擷取|日誌前後文|純文字搜尋取代|literal find replace|文字列の完全一致置換|일반 텍스트 치환|regex context lines|正規表現の前後行|정규식 앞뒤 줄|regex format matches|正規表現テンプレート抽出|정규식 템플릿 추출|正規表示式出現次數|群組次數統計|正規表示式群組去重|擷取群組清單|regex unique|regex values|regex frequency|正規表現の出現回数|정규식 빈도|指定筆次取代|取代第幾筆|replace selected regex matches|指定した一致を置換|지정한 항목 바꾸기|正規表示式篩行|保留符合行|排除符合行|regex filter lines|正規表現で行抽出|정규식 줄 필터|正規表示式切分|regex split|正規表現で分割|정규식 분할|正規表示式擷取 CSV|regex extract csv|正規表現でCSV抽出|정규식 CSV 추출|regex extract records|regex tester|regex lab|regular expression|regex match|regex replace|正規表現テスト|정규식 테스트",
        "data_verify_checksum_entry" => "按檔名核對校驗碼|核對單一清單項目|verify checksum by filename|SHA256SUMS entry|ファイル名で照合|파일 이름으로 확인",
        "data_checksums" => "校驗碼工具|比對校驗碼|資料雜湊|CRC32|CRC-32|SHA256 比對|Base58 校驗碼|Base64 校驗碼|verify checksum|data checksums|チェックサム|체크섬",
        "uuid_generate" => "產生 UUID|批次產生識別碼|建立 GUID|generate UUID|new GUID|UUID を生成|UUID 생성",
        "uuid_filter" => "UUID 去重|找出重複 UUID|找出重複 GUID|deduplicate UUIDs|find duplicate UUIDs|重複 UUID を検索|중복 UUID 찾기",
        "uuid_convert" => "UUID 十進位轉換|大括號 GUID|UUID decimal conversion|UUID 10進数|UUID 십진수|批次轉換 UUID|批次轉換 GUID|UUID 格式批次轉換|batch convert UUIDs|bulk GUID conversion|UUID 一括変換|UUID 일괄 변환",
        "uuid_inspect" => "Windows GUID 位元組|UUID Base64URL|GUID little endian|GUID バイト順|GUID 바이트 순서|檢查 UUID|解析 UUID 時間|UUID v1 轉 v6|UUID v6 轉 v1|UUID v1 時間|UUID v6 時間|convert UUID v1 to v6|convert UUID v6 to v1|UUID 格式轉換|inspect UUID|decode UUID timestamp|UUID を解析|UUID 분석",
        "text_patch_reverse" => "反向套用差異檔|反向套用文字差異|還原文字差異|reverse patch|reverse unified diff|差分を逆適用|패치 역적용",
        "text_patch" => "套用文字差異檔|套用文字差異|apply unified diff|apply text patch|テキスト差分適用|텍스트 패치 적용",
        "text_diff_whitespace" => "忽略空白比對|忽略縮排|比較縮排寬度|比對 Tab 與空格|compare tab indentation|インデント幅を比較|들여쓰기 너비 비교|略過行尾空白|ignore whitespace|diff ignore spaces|空白を無視|공백 무시",
        "text_diff_ranges" => "變更行號|差異行號|只列變更位置|changed line numbers|diff line ranges|変更行番号|변경된 줄 번호",
        "text_diff_select" => "按變更類型篩選 按行號選取變更 依行號篩選差異 搜尋變更行 選取差異區塊 排除差異區塊 差異區塊範圍|篩選替換區塊|filter diff by change type|変更種類で絞り込み|변경 유형 필터|select changes by line number|行番号で差分を選択|줄 번호로 변경 선택|篩選差異區塊|搜尋新增行|搜尋刪除行|search changed lines|filter diff hunks|変更行を検索|변경 줄 검색|exclude diff hunks|select hunk ranges|差分の範囲を選択|차이 범위 선택|只匯出部分變更|select diff hunks|partial patch|差分の一部を選択|차이 블록 선택",
        "text_diff" => "文字比對|比較兩段文字|文字差異|text diff|compare two strings|テキスト比較|텍스트 비교",
        "cron_windows" => "排程執行期間重疊|排程時長|cron duration overlap|重複実行時間|실행 시간 중복",
        "cron_overlap" => "排程衝突|比對排程|同時啟動|cron overlap|schedule collision|同時実行|예약 중복",
        "cron_preview" => "排程預覽 下次執行 排程運算式|回推排程時間|上次排程時間|previous cron runs|前回の実行予定|이전 예약 시각|cron schedule preview|next cron runs|crontab|実行予定|실행 일정",
        "compare_lists" => "清單核對|清單比對|多欄核對|複合鍵比對|compare composite keys|兩份名單|名單比對|找出缺漏|重複次數|對帳差異|核對未配對筆數|數量差額|compare list counts|unmatched entries|件数の差|수량 차이|compare lists|reconcile lists|list duplicates|リスト照合|목록 대조",
        "meal_plan" => "多餐備料|整週備餐|合併食譜|多道菜採買|合併食材|共用庫存|meal prep|meal plan|combined grocery list|まとめ買い|식재료 합산",
        "recipe_scale" => "食譜份量換算 調整食譜 食材用量|食材採買清單|食材採買預算|recipe shopping budget|食材の購入費|식재료 구매 비용|食材採買包數|recipe pack count|食材の購入袋数|식재료 구매 봉지 수|食材庫存|recipe shopping list|pantry servings|食材の買い物リスト|식재료 구매 목록|換算食譜份量|scale recipe|recipe scaler|recipe servings|レシピの分量調整|레시피 분량 조절",
        "percentage_calc" => "百分比試算|百分比計算|反推原價|折扣試算|增減幅|百分比變化|成長率|占比|percentage calculator|percent change|reverse percentage|割合計算|増減率|백분율 계산|증감률",
        "weighted_average" => "加權平均|預估總分|成績試算|projected grade|成績予測|예상 성적|學分成績|期末考要幾分|目標分數|weighted average|grade calculator|required score|加重平均|必要な点数|가중 평균|목표 점수",
        "url_inspect" => "網址檢視器|解析網址|相對網址|resolve relative URL|相対URL|상대 URL|移除追蹤參數|新增網址參數|新增查詢參數|append query parameters|add URL parameters|クエリパラメータを追加|쿼리 매개변수 추가|修改網址參數|移除網址片段|edit query parameters|remove URL fragment|クエリ値を編集|쿼리 값 편집|URL Inspector|inspect URL query parameters|remove utm|URL インスペクター|URL 검사기",
        "table_mask" => "欄位遮蔽|表格遮蔽|名單去識別|代號化|遮蔽姓名|移除個資|column masking|table mask|redact columns|列のマスキング|열 마스킹",
        "meeting_windows" => "跨時區排程|跨時區班表|跨夜共同時段|自訂上班時間|跨國工作時段|time zone planner|meeting windows|shift overlap|時差スケジュール|시간대별 일정",
        "meeting_poll" => "時段投票|會議投票|統計出席意願|聚餐時間投票|Meeting Poll|schedule poll|日程投票|일정 투표",
        "xml_inspect" => "XML 檢視器|XML檢視器|解析 XML|XML 轉 JSON|XML Inspector|inspect XML|XML to JSON|XML インスペクター|XML 검사기",
        "batch_plan" => "行李分裝|會議議程分場|備份分卷|模型上下文分批|token budget|context window|packing|meeting agenda|backup volumes",
        "energy_cost" => "家電用電估算 待機耗電 電費試算 用電量 每度電價 家電電費|分時電價|尖峰電費|時間帯別料金|시간대별 요금|time of use|off peak electricity|electricity cost|appliance energy|standby power|家電の電気代|待機電力|가전 전기 요금|대기 전력",
        "disk_allocation" => "磁碟空間估算|配置單位|磁碟配置|比較配置單位|尾端空間|disk slack|disk allocation|cluster size|ディスク使用量試算|디스크 할당량",
        "print_plan" => "列印用紙估算|指定頁碼列印|奇數頁|偶數頁|print page ranges|雙面列印張數|紙張用量|合併列印頁數|print plan|estimate paper usage|duplex printing sheets|印刷用紙の見積もり|인쇄 용지 계산",
        "expense_claim" => "費用報銷|差旅報銷|費用核銷|代墊款|預支款|憑證核對|expense claim|reimbursement|経費精算|경비 정산",
        "sales_quote" => "報價單|報價試算|商品報價|折扣報價|含稅報價|sales quote|quotation|見積書|見積もり|견적서",
        "team_plan" => "活動分組|名單分組|隨機分組|分隊|均衡分組|team builder|split teams|group generator|グループ分け|チーム分け|팀 나누기|조 편성",
        "decision_matrix" => "方案評比|決策矩陣|加權評分|必要條件|供應商評選|模型評比|decision matrix|weighted ranking|supplier comparison|model comparison|選択肢の比較|重み付き評価|대안 평가|가중 평가",
        "shift_plan" => "團隊排班表|排班衝突|跨夜值班|人力缺口|shift planner|staffing gaps|shift overlap|シフト管理|人員不足|근무표|교대 근무",
        "purchase_plan" => "採購清單|供應商彙總|採購金額|最低訂購量|庫存預留|purchase planner|supplier order list|仕入計画|仕入先別発注|구매 계획|공급업체별 주문",
        "restock" => "整箱補貨|補貨試算|採購件數|庫存缺口|restock|inventory replenishment|発注計算|재고 보충",
        "project_schedule" => "專案甘特圖|專案排程|任務相依性|關鍵路徑|總浮時|預計完工日|critical path|project schedule|gantt chart|プロジェクト工程表|ガントチャート|프로젝트 일정|간트 차트",
        "frame_report" => "畫格分析|畫格基準比較|P95 差異|frame baseline|動畫更新間隔|連續超時|frame timing|frame pacing|フレーム分析|프레임 분석",
        "reconcile_report" => "雙表對帳|帳款核對|銀行對帳單|單號差額|分批付款|重複入帳|statement reconciliation|ledger comparison|bank reconciliation|入出金照合|거래 대조",
        "budget_report" => "預算執行分析|預算餘額|超支項目|預算使用率|budget variance|budget review|overspending",
        "aging_report" => "帳齡分析|帳款帳齡|應收帳款|應付帳款|逾期帳單|未結清|invoice aging|overdue invoices|accounts receivable|accounts payable|債権年齢|채권 연령",
        "output_eval" => "Agent 回歸測試|模型評測|輸出回歸|批次驗證|基準比對|agent regression tests|model evaluation|compare outputs|eval suite|回帰テスト|회귀 테스트",
        "env_compare" => "環境設定比對|環境變數比對|環境變數差異|重複變數|缺少設定|dotenv|.env|compare .env files|environment variable diff|環境設定の比較|환경 설정 비교",
        "table_stack" => "多表彙整|合併多份 CSV|依欄名合併|追加資料列|垂直合併|Append Tables|stack CSV|union all|combine monthly reports|テーブルの追加|縦結合|표 이어 붙이기|세로 병합",
        "trace_report" => "執行時間軸|效能追蹤|自身耗時|執行緒耗時|巢狀事件|Execution Timeline|Chrome trace events|Trace Event Format|Perfetto JSON|self time|實際耗時|実行タイムライン|실행 타임라인",
        "har_report" => "網路效能分析|HAR 瀑布圖|網路請求耗時|HTTP Archive|Network Performance|HTTP waterfall|HAR report|慢請求|P95 latency|LocalAI Codex 請求延遲|ネットワーク性能分析|네트워크 성능 분석",
        "coverage_report" => "測試覆蓋率|行覆蓋率|測試涵蓋率|程式碼覆蓋率|LCOV|Code Coverage|uncovered lines|coverage regression|コードカバレッジ|コード網羅率|코드 커버리지",
        "test_stability" => "測試穩定度|間歇性失敗|反覆失敗|連續失敗|多輪測試|測試趨勢|Test Stability|flaky tests|intermittent failures|JUnit history|テストの安定性|不安定なテスト|테스트 안정성|간헐적 실패",
        "junit_report" => "測試報告|測試回歸比對|JUnit XML|測試變慢|測試新失敗|JUnit Test Report|test suite failures|JUnit テストレポート|JUnit 테스트 보고서",
        "schema_migration" => "規格遷移測試|新舊規格比對|比較 JSON Schema|結構變更測試|schema migration test|compare schemas|schema regression|スキーマ移行テスト|스키마 이전 테스트",
        "output_check" => "依樣本檢查輸出|驗證輸出與範例|check output against examples|結構化輸出檢查|JSON 規格|結構驗證|驗證模型輸出|JSON Schema|structured output|validate output|構造化出力の検証|구조화 출력 검사",
        "table_profile" => "表格資料品質|表格問題列範圍|不含欄名的表格統計|invalid row ranges|表格問題明細|查重複列號|table validation issues|檢查缺值|重複欄值|檢查表格格式|table quality|profile csv|表データの品質|표 데이터 품질",
        "subscription_calendar" => "訂閱行事曆|訂閱費用|續訂日期|固定支出|扣款日|subscription calendar|recurring expenses|renewal dates|サブスクカレンダー|구독 달력",
        "cashflow_report" => "收支報表|收支明細|支出分類|月收支|cash flow|expense report|収支レポート|수지 보고서",
        "storage_report" => "檔案容量分布|按檔案類別統計容量|模型檔案容量|依類別查看檔案排行|storage by category|disk usage by file type|比較容量變化|目錄容量增減|資料夾容量變化|compare storage snapshots|disk usage change|フォルダ容量の増減|폴더 용량 변화|檔案大小區間統計|大型檔案容量報表|file size range report|ファイルサイズ別集計|파일 크기 범위 보고서|檔案清單大小排行|資料夾樹狀容量|storage tree|file inventory ranking|フォルダ容量ツリー|폴더 용량 트리|檔案類型大小|副檔名統計|資料夾容量分布|storage breakdown|file size by extension|ファイル容量の内訳|파일 용량 분포",
        "mail_merge" => "批次套版|合併列印|郵件合併|套印通知|批次產生標籤|批次提示詞|mail merge|batch template|差し込み作成|일괄 문서 작성",
        "table_compare" => "表格比對|比對清單|欄位差異|CSV diff|compare tables|TSV|表の比較|표 비교",
        "inference_report" => "推論效能報表|推論效能門檻|推論延遲檢查|inference performance limits|推論基準比較|比較模型測速|推論速度比較|比較推論後端|inference baseline comparison|end-to-end tokens per second|首段文字延遲|模型測速報表|推論速度統計|inference performance report|P95 latency|推論パフォーマンス|추론 성능",
        "local_ai_benchmark" => "執行本地模型測速|本地推論測速|量測模型生成速度|run local AI benchmark",
        "tool_profile" => "工具效能|工具耗時排行|工具效能比較|工具耗時比較|工具失敗增減|tool latency regression|compare tool performance|工具延遲|最慢的工具|工具失敗次數|工具失敗排行|工具呼叫排行|tool failure ranking|工具呼叫分析|tool latency|tool performance|slowest tools|tool profile|Codex MCP|Codex JSONL|LocalAI SSE|工具串流分析|串流工具呼叫|tool stream profile|LocalAI tool calls|ツールの性能|도구 성능",
        "context_preview" => "比較對話容量|對話預算比較|compare context budgets|上下文試算|對話壓縮|自動摘要|上下文預覽|context preview|context compaction|auto compact|コンテキストの圧縮|컨텍스트 압축",
        "usage_report" => "模型用量報表|串流用量|codex exec --json|turn.completed|LocalAI 串流結尾|用量日誌|JSONL token 用量|SSE usage|模型費用試算|推論成本|Token 預算試算|token cost estimate|model inference cost|トークン料金見積もり|토큰 비용 추정|上下文餘量|context headroom|模型用量排名|按模型分組|usage by model|モデル別使用量|모델별 사용량|Token 用量|快取命中率|推理用量|推理占比|輸出 token|reasoning tokens|token usage|usage report|codex usage|localai usage|トークン使用量|토큰 사용량",
        "calculate_flow" => "多步純計算 條件式計算流程|依條件執行工具|條件式流程|conditional calculation flow|conditional workflow|条件付きフロー|조건부 흐름|流程工作台|可重用流程|流程範本|flow studio|reusable flow|串接工具|串接計算|多步計算|計算流程|多步工具|工具串接|串接前次結果|calculation flow|chain tools|chain calculations|multi-step calculation|複数ステップの計算|다단계 계산",
        "log_query" => "日誌檢視器|Unix 時間戳日誌|日誌時間戳|unix_unit|unix timestamp logs|epoch logs|ログのUnix時刻|유닉스 타임스탬프 로그|日誌時區換算|日誌夏令時間|log daylight saving|log time zone|ログ時差変換|로그 시간대 변환|日誌時段|每小時錯誤|日誌時間分布|跨午夜日誌|hourly logs|log histogram|log time range|日誌分組|分組日誌|分組延遲|group logs|grouped log statistics|多欄位篩選|慢請求|組合條件|field_mode|multiple log filters|最新錯誤|排除日誌|latest errors|exclude log|日誌分析|記錄篩選|錯誤日誌|前後文|log viewer|log filter|jsonl|ログビューア|로그 뷰어",
        "compare_versions" => "版本比較|語意化版本|版本排序|版本範圍|相依版本篩選|semver range|version requirement|最新穩定版|先行版|semver|compare versions|semantic version|バージョン比較|버전 비교",
        "raid_capacity" => "raid 磁碟陣列容量 陣列容量 硬碟容量 熱備援|RAID 擴充試算|磁碟擴充規劃|raid expansion|RAID 50|RAID 60|raid50|raid60|混合容量 RAID|mixed drive sizes|異容量 RAID|혼합 용량 RAID|raid capacity|disk array capacity|raid 容量|raid 용량",
        "trip_cost" => "里程表讀數 租車費用 租車比價 超里程費用 行車費用 油錢 油耗 電動車 電費 車資分攤 過路費 停車費|大眾運輸比價|車票與油錢|public transit fare|公共交通機関の運賃|대중교통 요금|分段里程|多段行程|trip segments|区間距離|구간 거리|里程表油錢|odometer readings|走行距離計|주행 거리계|trip cost|car rental cost|rental mileage|レンタカー料金|렌터카 비용|fuel cost|ev charging cost|充電損耗|電動車充電費|EV charging loss|充電ロス|충전 손실|ドライブ費用|주행 비용",
        "compare_unit_prices" => "第二件半價 買一送一 買二送一 末件折扣 多件優惠 單價比較 預算內最多能買多少 比價 剛好買足 不多買 混搭最省 混搭比價 混買最省 折後單價 哪個划算 買足需求 每公斤 每百克 每毫升|buy one get one free|second item half price|2点目半額|두 번째 상품 반값|maximum quantity within budget|予算内で最大|예산 내 최대 수량|exact pack combination|過不足なく購入|정확한수량구매|cheapest pack combination|mix and match packs|まとめ買い最安|최저가조합|unit price comparison|price per 100g|compare pack prices|単価比較|まとめ買い|단가 비교|묶음 가격",
        "split_bill" => "分帳已轉帳 分帳 分攤 代墊 聚餐均分 個人消費 共同費用 割り勘 더치페이 統收統付|分帳匯出試算表|split bill tsv|割り勘表をコピー|정산표 복사|個人分帳明細|個人對帳單|split bill personal statement|割り勘の個人明細|개인 정산 내역|分帳指定收付人|split bill via coordinator|幹事が一括精算|총무 정산|指定負擔人|個人代買|代墊個人消費|split bill paid for someone|個人の立替|개인 대납|分組代墊|group expense payer|グループ立替|그룹 결제자|逐筆代墊|多筆代墊分帳|split bill by expense|立替明細|항목별 더치페이|部分還款|split bill partial payments|送金済み|송금 완료|分組費用|分組分帳|split subgroup expenses|グループ別精算|그룹별 정산|分帳減少轉帳|最少轉帳|reduce bill transfers|送金回数を減らす|송금 횟수 줄이기|split bill|split expenses|bill splitter|費用分攤|多人分帳|割り勘計算|비용 정산",
        "board_variation" => "棋譜試下|圍棋試下|五子棋試下|go variation|gomoku variation|棋譜の変化図|기보 변화도",
        "board_replay" => "棋譜回放|圍棋覆盤|五子棋復盤|圍棋計分|圍棋提子|go replay|gomoku replay|棋譜再生|기보 재생",
        "mines_hint" => "踩地雷提示|掃雷提示|minesweeper hint|マインスイーパー ヒント|지뢰찾기 힌트",
        "starlight_play" => "星光迴路試走|模擬星光步驟|starlight circuit play|星の回路 試行|별빛 회로 시뮬레이션",
        "tide_hint" => "潮汐方晶提示|方塊怎麼放|tide crystals hint|潮の結晶 ヒント|파도 결정 힌트",
        "tide_drop" => "潮汐方晶試落|方塊消行|tide crystals drop|潮の結晶|파도 결정",
        "starlight_hint" => "星光迴路提示|starlight circuit hint|星の回路 ヒント|별빛 회로 힌트",
        "workday_calc" => "工作日計算機|每季工作日|年度工作日|季末最後工作日|quarterly workdays|annual workdays|四半期の営業日|年間営業日|분기별 영업일|연간 영업일|按星期統計工作日|星期別排班|週末上班天數|workdays by weekday|曜日別勤務日数|요일별 근무일|請假攻略|連休排除日期|避開值班日|exclude dates from leave|連休の除外日|연휴 제외 날짜|指定日期連休|連假安排|plan leave around a date|指定日の連休|지정일 연휴|連休規劃|請假日期|leave planner|long weekend|連休計画|연휴 계획|最長連班|最長連休|連續上班|longest work streak|consecutive days off|連続勤務|連休|연속 근무|輪班週期|做二休二|輪班工作日|rotating shift schedule|交替勤務|교대 근무|每週工作日|每週排班統計|weekly workdays|週別営業日|주별 영업일|每月工作日|按月統計工作天數|monthly workdays|月別営業日|월별 영업일|工作天數|推算到期日|補班日|business days|workday calculator|working days|営業日計算|영업일 계산기",
        "timesheet_total" => "連續出勤 連續上班 連勤 跨夜班拆分 班間休息 班次間隔 工時計算機 工時 班次 週報 月報|工時 CSV|CSV 班次|timesheet CSV|CSV shifts|勤務 CSV|근무 CSV|consecutive working days|work streaks|連続勤務|연속 근무|夜班工時|split overnight shifts|夜勤の集計|야간 근무|rest between shifts|shift gaps|勤務間インターバル|근무 간 휴식|雙週工時|工時結算週期|週報起始日|biweekly timesheet|pay period hours|隔週の勤務時間|격주 근무 시간|目標工時|工時差額|超時工時|工時不足|overtime hours|timesheet shortfall|目標超過|목표 미달|timesheet target|目標勤務時間|목표 근무 시간|匯入班次|貼上工時表|timesheet TSV|勤務表の取り込み|근무표 가져오기|統計工時|工時週報|工時月報|工時日報|weekly timesheet|monthly timesheet|勤務時間の集計|근무 시간 집계|工時表|合計工時|跨日班次|timesheet|shift hours|勤務時間計算|근무 시간 계산기|工時季報|工時年報|季度工時|年度工時|quarterly timesheet|annual timesheet|yearly timesheet|勤務時間の年次集計|勤務時間の四半期集計|근무 시간 연간 보고서|근무 시간 분기 보고서",
        "provider_profile" => "切換模型|替代模型|switch model|目前模型|目前供應商|目前使用的 Agent|Provider Manager|active model|AI provider|使用中のモデル|현재 모델",
        "online_agent_status" => "線上 Agent|線上代理程式|Claude Code|OpenAI Codex|Google Antigravity|online agents|オンラインエージェント|온라인 에이전트",
        "image_print_size" => "圖片列印尺寸|列印解析度|相片沖印|紙張尺寸|print size|print resolution|ppi|印刷サイズ|印刷解像度|인쇄 크기|인쇄 해상도",
        "break_even" => "損益兩平試算 損益兩平 損益平衡 回本銷量 目標利潤 單位貢獻 毛利試算 損益分岐点計算 損益分岐点 손익분기점|break even|break-even calculator|target profit|contribution margin|손익분기점 계산기",
        "frame_memory" => "畫格記憶體估算器|畫格記憶體|顯存估算|影像緩衝區大小|列對齊|frame memory|framebuffer size|pixel stride|NV12|P010|フレームメモリ計算|프레임 메모리 계산기",
        "image_size_calc" => "圖片尺寸計算器|圖片裁切|等比例縮放|長寬比|圖片留白|image size calculator|aspect ratio|image crop|画像サイズ計算機|画像の切り抜き|이미지 크기 계산기|화면 비율",
        "subnet_calc" => "子網計算器|網段計算|網段重疊|排除網段|網段差集|CIDR subtraction|exclude subnet|サブネット除外|서브넷 제외|網段合併|subnet overlap|CIDR aggregation|子網路遮罩|CIDR|subnet calculator|netmask|サブネット計算機|서브넷 계산기",
        "permission_compare" => "比較權限|權限差異|chmod 預覽|chmod preview|chmod プレビュー|chmod 미리보기|compare permissions|permission diff|権限の比較|권한 비교",
        "permission_mode" => "ls -l 權限|ls permissions|檔案權限換算|八進位權限|chmod|file permissions|symbolic permissions|ファイル権限|파일 권한",
        "permission_apply_umask" => "自訂建立權限|套用遮罩|apply umask|custom creation mode|マスク適用|마스크 적용",
        "permission_umask" => "預設權限|檔案遮罩|umask|creation mask|作成マスク|생성 마스크",
        "color_contrast" => "色彩對比|文字對比度|檢查配色|改善文字對比|建議前景色|improve text contrast|文字色の提案|글자색 추천|WCAG contrast|color contrast|色のコントラスト|색상 대비",
        "text_lines" => "文字清單|自然排序|移除重複行|逐行去重|去空白行|sort lines|remove duplicate lines|行の並べ替え|줄 정렬",
        "text_frequency" => "詞頻 字頻|出現次數|重複行統計|word frequency|character frequency|line frequency|出現頻度|단어 빈도",
        "text_stats" => "字數統計 換行統計|line ending counts|改行コードの集計|줄바꿈 통계|文字統計|字元數|行數統計|word count|character count|文字数|글자 수",
        "find_meeting_time" => "共同上班時間|跨時區會議|會議時段|meeting time|overlapping business hours|会議時間|회의 시간",
        "convert_world_time" => "跨時區換算|城市時間換算|夏令時間|convert local time|time zone conversion|daylight saving|時差変換|시간대 변환",
        "timestamp_zoned" => "時間戳轉當地時間|時間戳時區換算|Unix timestamp to local time|timestamp time zone|タイムスタンプ時差変換|타임스탬프 시간대 변환",
        "timestamp_convert" => "Unix 時間戳 年序日 奈秒時間戳 微秒時間戳 納秒時間戳|nanosecond timestamp|microsecond timestamp|ISO 週日期|ISO week date|ordinal date|週日付|주차 날짜|時間戳轉換|epoch converter|Unix timestamp|タイムスタンプ|타임스탬프",
        "table_tools" => "CSV 轉大寫 轉小寫 合併多餘空白 uppercase lowercase 大文字 小文字 대문자 소문자 全形轉半形 半形轉全形 英數轉全形 英數轉半形 全半形轉換 英数字を半角に 英数字を全角に 全角から半角 半角から全角 영숫자반각 영숫자전각 fullwidth halfwidth csv轉json json轉csv tsv轉csv csv轉tsv tsv轉json json轉tsv 表格轉置 移除重複列 補空白格 csv向上填滿 csv向下填滿 csv向左填滿 csv向右填滿 tsv向上填滿 tsv向下填滿 tsv向左填滿 tsv向右填滿 表格向上填滿 表格向下填滿 表格向左填滿 表格向右填滿|collapse spaces|向上填滿|向下填滿|向右填滿|向左填滿|fill down|fill up|fill right|fill left|右方向にコピー|左方向にコピー|오른쪽 채우기|왼쪽 채우기|CSV 右方向にコピー|CSV 左方向にコピー|CSV 오른쪽 채우기|CSV 왼쪽 채우기|清理 CSV|移除空白列|移除空白欄|修剪儲存格空白|clean CSV|trim cells|remove blank rows|remove blank columns|空白行を削除|빈 행 제거|JSON 物件陣列轉 CSV|JSON records to CSV|JSON オブジェクト配列を CSV に変換|JSON 객체 배열을 CSV로 변환|CSV 轉 JSON|JSON 轉 CSV|表格轉置|移除重複列|TSV 轉 CSV|transpose table|convert CSV to JSON|deduplicate rows|CSV 変換|表の転置|표 변환|중복 행 제거|JSONL 轉 CSV|CSV 轉 JSONL|NDJSON to CSV|JSONL to CSV|CSV to JSONL|JSONL を CSV に変換|JSONL을 CSV로 변환",
        "data_codec" => "解碼郵件主旨 UTF-16 UTF16LE UTF16BE utf16le-hex utf16be-hex 大端序 小端序 base58 base58btc ascii85 base85 z85 ZeroMQ quoted-printable 郵件本文解碼 郵件編碼 hexdump 十六進位傾印 十六進位檢視 バイナリダンプ 換行格式轉換 統一換行 crlf 二進位位元組 八進位位元組 位元組陣列 十六進位陣列 十六進位跳脫 文字轉碼位 碼位轉文字 unicode碼位轉換|郵件主旨編碼|mime-subject|decode email subject|RFC 2047|メール件名デコード|メール本文デコード|메일 제목 디코딩|quoted printable|decode email body|hex dump|16진수 덤프|convert line endings|normalize newlines|改行コード変換|줄바꿈 변환|JSON 位元組陣列|binary bytes|hex array|hex escape|byte array|バイト配列|바이트 배열|Unicode 碼位|Unicode 跳脫|Unicode code points|Unicode escape|コードポイント|유니코드 코드 포인트|Base32 解碼|Base32hex|base32 encode|decode base32|Base32 デコード|Base32 디코딩|表單欄位編碼|表單解碼|XML 跳脫|XML 實體解碼|XML 字元參照|XML escape|XML unescape|XML エスケープ|XML 이스케이프|JSON 字串跳脫|JSON 字串反跳脫|JSON string escape|form urlencoded|JSON 文字列エスケープ|폼 디코딩|Base64 編碼|解碼 Base64|網址編碼|URL 解碼|十六進位轉文字|Base64URL|base64 encode|decode base64|URL percent encoding|hex to UTF-8|Base64 デコード|URL エンコード|Base64 디코딩|URL 인코딩|Base32 編碼|메일 본문 디코딩|Adobe ASCII85|Git Base85",
        "json_compare_records" => "依鍵比對 JSON 陣列|複合鍵比對 JSON|compare JSON by composite key|依 ID 比對 JSON|compare JSON records by key|JSON 配列をキーで比較|JSON 배열 키 비교",
        "json_set" => "集合運算|JSON 陣列交集|JSON 陣列聯集|JSON 陣列差集|JSON 對稱差集|JSON array intersection|JSON array union|JSON array difference|JSON 配列の積集合|JSON 配列の差集合|JSON 배열 교집합|JSON 배열 차집합",
        "json_zip" => "JSON 陣列逐項配對|依索引配對陣列|zip JSON arrays|JSON 配列をペアにする|JSON 배열 짝짓기",
        "json_concat" => "串接 JSON 陣列|接續兩份陣列|concatenate JSON arrays|append JSON arrays|JSON 配列の連結|JSON 배열 이어 붙이기",
        "json_merge" => "合併設定|合併 JSON|合併 JSON 設定檔|JSON Merge Patch|merge JSON settings|JSON 設定をマージ|JSON 설정 병합",
        "json_apply" => "套用差異|套用 JSON Patch|搬移 JSON 欄位|複製 JSON 欄位|move JSON field|copy JSON field|JSON フィールド移動|JSON 필드 복사|預覽 JSON 差異|apply JSON Patch|JSON パッチ適用|JSON 패치 적용",
        "json_patch" => "產生差異|產生 JSON Patch|比對 JSON 設定檔|generate JSON Patch|JSON パッチ生成|JSON 패치 생성",
        "json_find_key" => "搜尋 JSON 鍵名|遞迴尋找 JSON 欄位|尋找所有同名欄位|find JSON key|recursive JSON search|JSON キー検索|JSON 키 검색",
        "json_pointer_page" => "分頁取出 JSON 欄位|JSON 分頁讀取|page JSON value|JSON 項目をページ表示|JSON 값 페이지",
        "json_rank_grouped" => "JSON分組排名|各組JSON前幾名|rank JSON by group|JSON グループ別順位|JSON 그룹별 순위",
        "json_rank" => "json排名 json陣列排名 jsonl排名 依欄位排名|rank JSON records|top JSON rows|JSON 配列のランキング|JSON 순위",
        "json_keys" => "列出 JSON 鍵名|JSON 欄位清單|JSON 陣列索引|list JSON keys|JSON array indices|JSON キー一覧|JSON 키 목록",
        "json_pointer" => "JSON Pointer|JSON 取值|擷取 JSON 欄位|extract JSON field|JSON 値の抽出|JSON 값 추출",
        "json_tools" => "推導 JSON Schema|從範例產生 JSON Schema|infer JSON schema|JSON Schema を推論|JSON 스키마 추론|JSON 百分位數|JSON 延遲分布|JSON percentiles|JSON p95|JSON パーセンタイル|JSON 백분위수|展平 JSON 陣列|JSON 數值範圍|JSON 陣列最大值最小值|JSON array min max|JSON 配列の最大値と最小値|JSON 배열 최댓값 최솟값|JSON 排序索引|JSON argsort|JSON sort indices|JSON ソートのインデックス|JSON 정렬 인덱스|JSON 陣列排序|JSON 數值排序|sort JSON array|JSON 配列の並べ替え|JSON 배열 정렬|攤平巢狀陣列|flatten JSON arrays|JSON 配列を平坦化|JSON 배열 평탄화|移除 JSON null 欄位|JSON 鍵名轉駝峰|JSON 鍵名轉蛇形|JSON 鍵名轉大駝峰|JSON 鍵名轉連字號|JSON 鍵名轉常數|JSON PascalCase|JSON kebab-case|JSON SCREAMING_SNAKE_CASE|JSON キーをパスカルケースに変換|JSON 키 케밥 케이스|JSON camelCase keys|JSON snake_case keys|JSON キーをキャメルケースに変換|JSON 키 스네이크 케이스|strip JSON null fields|JSON null 項目削除|JSON null 필드 제거|JSON 物件陣列轉欄陣列|JSON 列轉欄|JSON 欄轉列|列轉欄|欄轉列|JSON records to columns|JSON columns to records|JSON 列指向|JSON 열 변환|JSON 鍵值對|JSON 鍵值對轉物件|JSON object entries|JSON from entries|JSON キーと値のペア|JSON 키 값 쌍|JSON 陣列反轉|JSON 出現次數|JSONL 次數統計|JSON frequency|JSONL frequency|JSON 出現回数|JSON 빈도|JSONL 反轉順序|reverse JSON array|reverse JSONL records|JSON 逆順|JSON 역순|JSON 陣列去重|JSONL 去重|JSON 移除重複資料|deduplicate JSON records|JSONL unique|JSON 重複削除|JSON 중복 제거|jsonc jsonc轉json 格式化|JSONC 轉 JSON|移除 JSON 註解|JSON 尾端逗號|strip JSON comments|convert JSONC to JSON|JSON コメント削除|JSON 주석 제거|JSON 格式化|JSON 欄位分析|JSONL 欄位分析|JSONL 缺漏欄位|JSON field profile|JSONL field types|JSON フィールド分析|JSON 필드 분석|JSONL 重複鍵|JSONL duplicate keys|JSONL 重複キー|JSONL 중복 키|展開 JSONL 路徑|flatten JSONL|JSONL パス展開|JSONL 경로 펼치기|JSONL 摘要|JSONL summary|JSONL 概要|JSONL 요약|JSON 結構摘要|JSON summary|JSON 構造の概要|JSON 구조 요약|展開 JSON 路徑|JSON 展開路徑|flatten JSON|JSON パス展開|JSON 경로 펼치기|JSON 重複鍵|找重複鍵|duplicate JSON keys|JSON 重複キー|JSON 중복 키|JSON 鍵名排序|依鍵名排序 JSON|sort JSON keys|JSON キーを並べ替え|JSON 키 정렬|驗證 JSONL|JSONL 轉陣列|陣列轉 JSONL|validate JSONL|JSONL to array|array to JSONL|JSONL 検証|JSONL 검증|驗證 JSON|壓縮 JSON|JSON 縮排|pretty print JSON|validate JSON|minify JSON|JSON 整形|JSON 검증",
        "estimate_transfer" => "傳輸估算|下載時間|上傳時間|所需頻寬|檔案傳輸時間|estimate transfer|download time|required bandwidth|転送時間|必要な帯域幅|전송 시간|다운로드 시간",
        "convert_all_units" => "全部單位 同時換算 多單位換算 一次換算 unit conversion all units multiple units",
        "calculate_integer" => "程式設計計算機 整數運算 位元運算 二補數 位移 十六進位 二進位 進位轉換 programmer calculator bitwise shift hexadecimal binary ビット演算 비트 연산",
        "calculate" => "油耗換算 電耗換算 每百公里 每公升里程 每度電里程 燃費換算 電費換算 연비 변환 전비 변환 fuel economy mpg EV efficiency 單位換算 角度換算 排版換算 點數換算 弧度換算 角分 角秒 CSS 像素 angle conversion typography points csspx 角度変換 각도 변환 食譜換算 量米杯 量杯換算 湯匙換算 茶匙換算 頻率換算 頻寬換算 傳輸速率換算 能量換算 功率換算 壓力換算 長度換算 溫度換算 公里英里 攝氏華氏 容量換算 unit conversion convert units 単位変換 단위 변환 計算機 計算算式 四則運算 數值計算 算出結果 小數運算 百分比算式 開根號算式 calculator evaluate expression arithmetic 電卓 계산기 科學計算機 三角函數 正弦 餘弦 正切 反三角函數 弧度 對數 指數函數 trigonometry logarithm 関数電卓 三角関数 対数 삼각함수|data rate conversion|frequency conversion|power conversion|energy conversion|pressure conversion|scientific calculator|공학용 계산기",
        "unicode_character" => "字元檢視器 unicode codepoint 碼位 字符 特殊符號 文字 尋找 數學符號 根號 分數 character map",
        "plan_compare" => "比較計畫驗收 計畫差異|比較計畫|compare plans|compare verification|計画を比較|계획 비교",
        "plan_handoff" => "計畫交接摘要 任務交接|接手任務|plan handoff|task handover|計画の引き継ぎ|계획 인계",
        "plan_status" => "計畫步驟清單 計畫檢查點 計画のステップ 計畫進度 計畫狀態 背景任務進度 長任務進度 計畫等待原因 計画の進捗 계획 진행 상황 plan status background task progress|plan checklist|plan step status|계획 단계",
        "search_plans" => "成功後失敗|先前成功現在失敗|regressed tool calls|成功後に失敗|성공 후 실패|尚未排除的工具失敗|哪些計畫重試已成功|recovered tool failures|再試行に成功した計画|재시도 성공한 계획|未解決的計畫錯誤|unresolved tool failures|未解決のエラー|미해결 오류|依工具名稱搜尋計畫|哪些計畫用過|search plans by tool|哪些計畫有工具失敗|找失敗步驟|plans with failed tools|失敗したツールのある計画|도구 실패 기록|搜尋計畫|搜尋計畫步驟|依步驟找計畫|search plans by step|找背景任務|哪些計畫等待回覆|找待處理的計畫|哪些計畫可以繼續|查詢已達回合上限的計畫|resumable plans|search plans|find background tasks|plans waiting for an answer|計画を探す|계획 검색",
        "transform_plan_evidence" => "整理計畫證據|轉換計畫證據|篩選背景讀值|transform plan evidence|filter plan evidence|計画の証拠を変換|계획 근거 변환",
        "plan_evidence" => "計畫證據|背景任務讀值|背景計畫原始輸出|查計畫證據參照|plan evidence|background task evidence|background plan output|計画の証拠|계획 근거",
        "current_identity" => {
            "執行身分 執行身份 使用者身分 使用者身份 目前使用者 目前帳號 有效使用者 所屬群組 主要群組 補充群組 群組成員 身分識別 id uid gid euid egid groups whoami identity"
        }
        "host_memory" => {
            "主機記憶體 主機RAM Linux記憶體 主機可用記憶體 主機交換空間 實體記憶體 可用RAM buff/cache available RAM host memory free -k"
        }
        "kernel_memory" => {
            "核心記憶體 核心堆疊 核心快取 可回收快取 不可回收快取 分頁表 頁表 髒頁 寫回中 回寫中 記憶體承諾量 已承諾記憶體 kernel breakdown meminfo slab sreclaimable sunreclaim pagetables kernelstack dirty writeback commitlimit committed_as"
        }
        "swap_devices" => {
            "交換裝置 交換檔 交換分割區 交換優先順序 啟用的交換區 active swap devices swapfiles priority"
        }
        "swap_status" => {
            "交換狀態 交換頻率 交換速率 交換壓力 交換讀入速率 交換寫出速率 分頁交換速率 壓縮交換 壓縮交換記憶體 zram zram占用ram 壓縮率 壓縮率與實際用量 交換區用量 swap-status swap in out rate swap usage pswpin pswpout zram compression ratio zram allocated ram"
        }
        "memory_cgroup" => {
            "控制群組記憶體 群組記憶體上限 容器記憶體限額 容器記憶體限制 容器記憶體上限 容器記憶體不足事件 容器記憶體用量 cgroup cgroups memcg container memory limit quota oom oom_kill memory.current memory.max memory.events memory.failcnt memory-cgroup"
        }
        "process_memory_cgroup" => {
            "所在群組的記憶體 所屬群組的記憶體 程序群組記憶體 行程群組記憶體 程序記憶體控制群組 記憶體群組上限 pid記憶體限額 指定程序oom事件 記憶體節流 上層群組記憶體上限 process pid memory cgroup limit specific specified target memory.high throttling memory.peak source_parent_levels"
        }
        "cpu_cgroup" => {
            "控制群組cpu上限 容器cpu額度 容器cpu限額 容器cpu上限 容器cpu節流 cpu配額 cpu額度 cpu限額 cpu節流 cpu限速 cpu頻寬 節流次數 受限週期 cgroup container cpu quota throttled throttling bandwidth nr_throttled throttled_usec cpu.max cpu.stat cpu.cfs_quota_us cpu-cgroup"
        }
        "io_cgroup" => {
            "控制群組磁碟I/O 群組磁碟限速 容器磁碟頻寬 容器磁碟限額 容器磁碟限速 容器磁碟壓力 程序群組磁碟限速 容器IO限速 cgroup block io pressure container disk throttle quota blkio io.max io.stat io.pressure rbps wbps riops wiops io-cgroup"
        }
        "cgroup_pressure" => {
            "控制群組壓力 群組資源等待 程序群組等待壓力 程序的群組壓力 容器資源壓力 容器psi 群組psi 群組壓力取樣 群組壓力容器 cgroup container psi stalls stall cpu.pressure memory.pressure cgroup-pressure コンテナのリソース圧力 컨테이너리소스압력"
        }
        "vmstat" => "虛擬記憶體 交換空間 排程佇列 swap paging performance",
        "memory_reclaim" => {
            "記憶體回收 記憶體頁面回收 頁面回收 背景回收 直接回收 掃描頁面 配置停滯 記憶體配置停頓 回收速率 kswapd reclaim reclamation pgscan_direct pgscan_kswapd pgsteal_direct pgsteal_kswapd allocstall memory-reclaim"
        }
        "iostat" => "磁碟吞吐量 磁碟讀寫 磁碟效能 throughput iops|disk throughput",
        "disk_latency" => {
            "磁碟延遲 磁碟等待時間 讀寫延遲 平均等待 平均佇列 磁碟佇列 佇列深度 磁碟忙碌率 裝置使用率 磁碟忙碌時間 區塊裝置 I/O延遲 iostat-x await r_await w_await latency aqu-sz avgqu-sz queue depth in-flight|磁碟平均請求大小|每次讀寫大小|average disk request size|areq-sz|rareq-sz|wareq-sz|ディスク平均リクエストサイズ|디스크 평균 요청 크기"
        }
        "block_device_topology" => {
            "磁碟分割區 未掛載分割區 上層磁碟 邏輯磁區 實體磁區 底層裝置 區塊裝置拓樸 磁碟拓樸 disk partition topology block device parent backing devices unmounted partition sector size パーティション 파티션"
        }
        "storage_health" => {
            "磁碟健康 磁碟壽命 儲存健康 儲存壽命 SSD磨耗 NVMe健康 NVMe磨耗 eMMC磨耗 eMMC壽命 SATA 硬碟健康 SAS 磁碟健康 USB 外接硬碟 SMART 待重配置磁區 重配置磁區 媒體錯誤 剩餘備援區 磁碟老化 nvme smart-log smartctl sata disk health ssd wear endurance pre_eol_info life_time ストレージ寿命 저장장치수명"
        }
        "mpstat" => "每核使用率 各核心負載 每核負載 utilization",
        "get_weather" => "天氣 天候 氣溫 下雨 降雨 預報 天気 날씨 forecast rain temperature",
        "hardware_sensors" => {
            "裝置溫度 硬體溫度 晶片溫度 平板溫度 處理器溫度 cpu時脈 gpu時脈 時脈 thermal thermals clocks"
        }
        "thermal_status" => {
            "熱區門檻 溫度門檻 過熱門檻 散熱門檻 熱管理 冷卻狀態 散熱裝置 冷卻裝置 過熱降頻 溫控策略 熱區綁定 熱節流 溫度通道原始值 溫度感測器故障 風扇實際轉速 風扇目標轉速 風扇警報 thermal-status thermal trip point overheating trip_point thermal governor cooling device cur_state max_state thermal throttling headroom thermal_zone hwmon raw temp input temp fault fan target rpm fan alarm 温度しきい値 冷却状態 ファン回転数 발열 임계값 냉각 상태 팬 속도"
        }
        "sensors" => {
            "主機板感測器 風扇轉速 主機板電壓 硬體警報 hwmon lm-sensors fan rpm voltage voltages"
        }
        "network_toolkit" => "網路工具|網路工具包|常用網路工具|network tools|network toolkit|ネットワークツール|네트워크 도구",
        "web_search" => "網路搜尋|Google|Google 搜尋|上網搜尋|請上網搜尋|搜尋網路|上網查詢|網路查詢|網路搜索|搜尋網站|查找資料|搜尋引擎|web search|search the web|internet search|ウェブ検索|웹 검색",
        "download_file" => "下載|下載檔案|下載文件|下載到電腦|儲存檔案|wget|download file|download|ファイルをダウンロード|파일 다운로드",
        "curl" => "http https api 網頁 網址 網站 取得網頁 fetch read page",
        "resolve_host" => {
            "主機名稱解析 名稱解析 網域解析 網域名稱查詢 解析主機名稱 查詢網域IP DNS解析 DNS查詢 dns hostname resolver getent ahosts dscacheutil"
        }
        "network_ping" => "ping ICMP echo 網路連通性 連線測試 主機回覆 封包延遲 封包遺失 往返時間 reachable round trip latency packet loss 疎通確認 연결 테스트",
        "network_trace" => "路由追蹤 路徑追蹤 封包經過哪些節點 逐跳 網路跳數 traceroute tracert trace route intermediate hops 経路追跡 경로 추적",
        "network_tcp" => "TCP 連接埠測試 連接埠是否可達 檢查TCP服務 測試TCP握手 TCP連線遭拒 TCP連線逾時 port reachable test net connection connect handshake refused timeout Test-NetConnection ポート疎通 포트 연결 테스트",
        "network_tls" => "tls https ssl 憑證診斷 tls握手 ssl憑證 https憑證 憑證到期 憑證何時到期 憑證過期 憑證驗證 主機名稱不符 憑證指紋 不受信任憑證 x509 証明書 인증서|tls certificate|certificate expiry|certificate fingerprint|tls handshake",
        "dns_config" => {
            "dns設定 dns伺服器設定 系統dns設定 dns伺服器清單 解析器設定 搜尋網域 搜尋後綴 resolv.conf nameserver nameservers configuration configured ndots resolv search suffix stub"
        }
        "dns_query" => {
            "指定dns伺服器 指定解析器 dns回覆 dns查詢逾時 dns查詢失敗 dns紀錄 dns記錄 查dns伺服器回應 nxdomain servfail noerror rcode dig aaaa"
        }
        "grep" => "搜尋文字 搜尋 比對 過濾 關鍵字 match filter",
        "file_search" => {
            "工作區檔案搜尋 搜尋工作區檔案內容 搜尋檔案內容 在檔案中搜尋 目錄關鍵字搜尋 查找檔案內容 檔案命中行號 find text in files search files grep files file content agenticfs"
        }
        "host_text_search" => "本機檔案 主機檔案 檔案內容搜尋 文字內容 搜尋文件 行號 host text search local file content grep",
        "host_pattern_search" => "區分大小寫 擴充文字搜尋 檔案內容 case sensitive content grep|正規表示式搜尋|用正規表示式找檔案|regex file search|grep regex|regular expression file search|全字比對搜尋檔案內容|whole word file search|単語単位でファイル検索|파일 전체 단어 검색|本機檔案正規表示式搜尋|區分大小寫找檔案內容|regex search files|正規表現でファイル検索|정규 표현식 파일 검색",
        "host_filtered_text_search" => "依擁有者搜尋檔案內容 搜尋唯讀檔案內容 搜尋可執行檔文字 perm:readonly perm:executable 硬連結 稀疏檔案 實佔較小 storage:linked storage:compact 檔案內容副檔名 篩選檔案後搜尋內容 指定子資料夾搜尋文字 限定檔案類型搜尋文字 限定深度文字搜尋 文字內容加檔案條件 依類別搜尋內容|依群組搜尋檔案文字|search file contents by owner|所有者でファイルの本文検索|소유자로 파일 내용 검색|hard links|sparse files|search text by file extension|filtered text search|text with file filters|grep with criteria|按建立日期搜尋內文|search text by creation date|作成日で本文検索|생성일로 본문 검색|依標籤搜尋內文|search text by tag|タグで本文検索|태그로 본문 검색|search text by file category|種類で内容検索|분류별 내용 검색|搜尋內容排除資料夾|search text excluding directories|限定副檔名搜尋檔案內容|篩選檔案後搜尋內容|find text only in log files|search text with file filters|拡張子で絞り込みテキスト検索|확장자로 필터링하여 내용 검색",
        "host_name_search" => "搜尋檔名 尋找檔名 按檔名找檔案 本機檔案名稱 本機資料夾名稱 本機目錄 快速搜尋 個人資料夾 find local filename search file names find directories quick launch home folder",
        "host_filtered_search" => "依擁有者搜尋檔案 尋找唯讀檔案 搜尋可執行檔 perm:readonly perm:executable 硬連結 稀疏檔案 實佔較小 storage:linked storage:compact 依存取日期找檔案 副檔名 檔案類型 條件搜尋 檔名篩選 搜尋深度 檔案大小 修改日期 建立日期 xdev maxdepth 按類別找檔案|找出其他帳號的檔案|依群組搜尋檔案|find files by owner|所有者でファイルを検索|소유자로 파일 검색|owner:me owner:other group:primary group:other|hard links|sparse files|find read-only files|executable files|実行可能ファイル|실행 파일 검색|filename extension|file type|modified date|依建立日期搜尋檔案|找今天建立的檔案|find files by creation date|作成日でファイルを検索|생성일로 파일 검색|created:today|尋找未標記檔案|依標籤篩選檔案|find untagged files|タグなしファイルを検索|태그 없는 파일 찾기|依存取時間搜尋|找出久未使用的檔案|search files by access date|last accessed files|アクセス日時で検索|접근 시간으로 검색|search by file category|種類でファイル検索|파일 분류 검색|指定子資料夾搜尋|search inside named folders|指定フォルダー内検索|지정 폴더 안에서 검색|萬用字元搜尋|檔名萬用字元|filename wildcard|glob search|ワイルドカード検索|와일드카드 검색|排除資料夾|搜尋略過目錄|exclude directories|フォルダを除外|폴더 제외|空檔案|大型檔案|檔案大於|empty files|files larger than|files smaller than|空のファイル|大きなファイル|빈 파일|대용량 파일|本週修改的檔案|上週修改的檔案|本月修改的檔案|上月修改的檔案|本季修改的檔案|上季修改的檔案|今年修改的檔案|去年修改的檔案|files modified this quarter|files modified last quarter|files modified this year|files modified last year|今四半期に変更したファイル|昨年変更したファイル|이번 분기 수정한 파일|작년에 수정한 파일|files modified this week|files modified last week|files modified this month|files modified last month|今月変更したファイル|先週変更したファイル|이번 달 수정한 파일|지난주 수정한 파일|今天修改的檔案|昨天修改的檔案|最近七天修改的檔案|files modified today|files modified yesterday|files modified in the last week|今日変更したファイル|오늘 수정한 파일|多副檔名搜尋|排除副檔名|search multiple extensions|exclude file extension|複数の拡張子を検索|여러 확장자 검색|按副檔名搜尋|依副檔名找檔案|只在同一掛載搜尋|按檔案大小搜尋|依修改日期找檔案|search files by size|search by modification date|limit file search depth|filter files by extension|拡張子で検索|확장자로 파일 검색",
        "cut" => "擷取欄位 取出欄位 欄位擷取 分隔文字 分隔欄位 分割欄位 tabular delimiter columns",
        "lsmod" => "核心模組 已載入模組 核心模組清單 核心模組列表 模組使用次數 loaded modules",
        "lsusb" => "USB裝置 USB周邊 USB裝置清單 USB主機周邊 usb peripherals",
        "print_queue" => "印表機 列印中心 列印佇列 列印工作 印表機狀態 送印狀態 CUPS lpstat printer print queue print jobs|查列印佇列|還有幾份文件在排隊列印|show print jobs|プリントキュー|印刷ジョブ|인쇄 대기열|프린터 상태",
        "print_history_filter" => "篩選列印結果 列印失敗 列印異常 取消紀錄 列印警告 列印筆數|查列印失敗|filter print history|failed print jobs|印刷エラーの履歴|인쇄 오류 기록",
        "print_history" => "列印紀錄 印表機歷史 送印結果 已完成列印 已取消列印 列印完成時間 print history previous print jobs completed cancelled|查列印紀錄|剛才送印結果|show print history|印刷履歴|인쇄 기록",
        "lspci" => "PCI裝置 PCI裝置清單 PCI驅動 PCIe裝置 PCI控制器 pcie pci",
        "nproc" => "可用處理器數 程序可用核心數 平行工作數 available parallelism",
        "cpu_activity" => {
            "CPU使用率 整體CPU使用率 整機CPU負載 overall CPU usage total CPU utilization CPU使用状況 CPU사용률 邏輯CPU 邏輯核心負載 邏輯核心使用率 各核心即時負載 每核心忙碌率 CPU活動監視 每核心時脈 各核心時脈 各核心頻率 cpu上線 cpu離線 cpu調頻 調頻策略 p-state cpufreq scaling governor cpu frequency per-core clocks offline logical cpus logical processor utilization cpu周波数 cpuガバナー cpu클럭 주파수 조정"
        }
        "getconf" => {
            "記憶體分頁大小 每秒時脈刻度 檔案描述元上限 參數長度上限 POSIX系統參數 pagesize clk_tck open_max arg_max long_bit"
        }
        "sysctl" => {
            "核心參數 核心設定 Linux核心參數 核心可調參數 記憶體交換傾向 最大pid 程序編號上限 監聽佇列上限 inotify監看上限 sysctl proc/sys swappiness vm.swappiness kernel.pid_max net.core.somaxconn fs.inotify.max_user_watches"
        }
        "service_status" => {
            "服務運作狀態 系統服務清單 系統服務狀態 服務是否啟動 開機服務狀態 rc-status systemctl systemd openrc runlevel service status units"
        }
        "service_dependencies" => {
            "服務相依關係 服務依賴關係 系統服務相依性 依賴哪些服務 服務啟動順序 缺少相依服務 service dependencies reverse dependencies service ordering systemctl show rc-depend|查服務相依關係|啟動這個服務需要哪些服務|which services does this service depend on|サービスの依存関係|서비스 종속 관계"
        }
        "service_logs" => {
            "查服務日誌 系統服務日誌 服務日誌 服務記錄 sshd日誌 服務錯誤日誌 journalctl syslog logread service logs"
        }
        "scheduled_tasks" => {
            "排程工作 系統排程 定時工作 定期維護 週期性工作 cron crontab systemd timers タスクスケジューラ 예약 작업|列出排程工作|查下次定時備份|list scheduled tasks|list cron jobs"
        }
        "system_logs" => {
            "跨服務查閱系統日誌 系統事件紀錄 系統日誌 搜尋系統記錄 system logs across services system event viewer system-wide log messages システムログ 시스템 로그"
        }
        "kernel_log" => {
            "核心日誌 核心訊息 核心警告 核心錯誤 開機核心日誌 驅動日誌 驅動錯誤 韌體載入錯誤 顯示卡驅動日誌 dmesg kernel log firmware loading errors driver logs カーネルログ 커널 로그"
        }
        "wc" => "統計 行數 字數 位元組 計數 count",
        "head" => "開頭 前幾行 首行 first",
        "tail" => "結尾 最後幾行 末行 last",
        "sort" => "排序",
        "uniq" => "去重 重複",
        "sha256sum" => {
            "雜湊 校驗 校驗碼 雜湊值 文字雜湊 文字校驗碼 checksum sha256 sha 256 hash text string"
        }
        "host_file_sha256" => {
            "檔案雜湊 檔案的雜湊 檔案校驗 檔案校驗碼 檔案摘要 檔案指紋 檔案的sha256 檔案的sha-256 檔案sha256 檔案sha-256 二進位檔案 file binary checksum sha256 sha 256 hash digest"
        }
        "host_verify_sha256_manifest" => "校驗清單 驗證校驗清單 批次校驗 雜湊清單 sha256sums チェックサム一覧 체크섬목록|verify checksum manifest|sha256sum -c|verify sha256sums|check download checksums",
        "host_generate_sha256_manifest" => "建立校驗清單 產生校驗清單 建立雜湊清單 建立sha256清單 建立sha-256清單 sha-256一覧を作成 sha-256목록생성|create sha256sums|generate checksum manifest|create checksum manifest|generate sha256sums",
        "host_file_xattrs" => "延伸屬性 擴充屬性 擴展屬性 檔案附加屬性 擴充檔案屬性 getfattr listxattr xattr extended attributes file metadata|檢查檔案延伸屬性|顯示檔案延伸屬性|list file extended attributes|拡張属性|확장 속성",
        "host_file_compare" => {
            "比較兩個檔案 檔案比較 比對檔案內容 檔案是否相同 第一個不同位元組 compare files identical binary cmp ファイル比較 파일 비교"
        }
        "host_svn" => "SVN 狀態|Subversion 工作副本|svn status|svn diff|svn info|SVN の状態|SVN 상태",
        "host_file_merge" => "三方合併|文件合併|merge files|three way merge|diff3|ファイルのマージ|파일 병합",
        "host_git_status_filter" => "Git 只列出已暫存 未暫存 未追蹤 衝突檔案 staged unstaged untracked conflicts|篩選 Git 工作樹變更|只列出 Git 衝突檔案|filter git status|list only staged git files|Git 変更の絞り込み|Git 변경 필터",
        "host_git_status_page" => "Git 工作樹狀態續頁 變更路徑 下一頁 next_start anchor|續讀 Git 工作樹變更|Git 工作樹狀態下一頁|next page of git status|Git 作業ツリーの次のページ|Git 작업 트리 다음 페이지",
        "host_git_status" => {
            "git status git worktree repository status staged unstaged untracked ahead behind merge conflicts 工作樹狀態 儲存庫狀態 目前分支 追蹤分支 已暫存 未暫存 未追蹤 合併衝突 是否有未提交的修改 作業ツリーステータス 작업 트리 상태"
        }
        "host_git_blame" => "Git 逐行追溯|查 Git 行號作者|這行程式碼是誰改的|git blame|who changed this line|Git 行の変更者|Git 줄별 작성자",
        "host_git_file_history" => "Git 單一檔案版本紀錄 更名歷程|查 Git 檔案歷史|git file history|git log --follow|Git ファイル履歴|Git 파일 기록",
        "host_git_history_filter" => "搜尋 Git 提交訊息 主線歷史 第一父提交 僅合併提交 領先上游 目前分支 上游分支|依作者搜尋 Git 提交|git log --grep|git log --author|search git commits by author|Git コミットメッセージ検索|Git 커밋 메시지 검색|落後上游|尚未推送的提交|git ahead|git behind|上流との差分|업스트림 비교|遠端追蹤分支|git branch -r|git remote branches|リモート追跡ブランチ|원격 추적 브랜치|Git 擱置紀錄|Git 暫存堆疊|git stash list|list git stashes|スタッシュ一覧|스태시 목록|篩選 Git 合併提交|查看 Git 主線歷史|git log --first-parent|git log --merges|git log --no-merges|git log --max-parents=0|列出 Git 本機分支|git branch -vv|list local git branches|ローカルブランチ一覧|로컬 브랜치 목록|列出 Git 版本標籤|git tag --list|list git tags|Git タグ一覧|Git 태그 목록|Git 遠端分支|Git 主線歷史|merge commits|first-parent history",
        "host_git_history_page" => "Git 續讀提交紀錄 下一頁 較早提交 anchor next_start|續讀 Git 提交紀錄|Git 提交紀錄下一頁|next page of git commits|Git コミット履歴の次のページ|Git 커밋 기록 다음 페이지",
        "host_git_history" => "Git 提交紀錄 Git 提交歷史 最近提交 作者 雜湊 提交時間 repository commit history git log|查 Git 提交紀錄|最近有哪些提交|Git commit history|git log|Git コミット履歴|Git 커밋 기록",
        "host_git_diff" => "Git 檔案差異 逐行比較 檢視暫存差異 查看未暫存差異 變更行 git diff patch diff hunks|查看 Git 檔案差異|查看暫存差異|show staged diff|git diff|Git のファイル差分|Git 파일 변경 내용|查差異行來源|git diff line origin|差分行の出所|차이 줄 출처",
        "host_git_commit_changes" => "Git 提交變更 變更檔案 更名路徑 提交詳情 git commit changed files git diff-tree|這筆 Git 提交改了哪些檔案|Git commit changed files|コミットの変更ファイル|커밋 변경 파일",
        "host_text_diff" => {
            "文字檔差異 逐行比對 逐行差異 行數增刪 新增刪除幾行 差異區段 文字差異摘要 diff -u text diff changed lines line comparison テキスト差分 텍스트 차이"
        }
        "host_archive_volume_plan" => "分卷預檢|預估 ZIP 分卷|plan zip volumes|分割見積もり|분할 계획",
        "host_archive_volumes" => "建立 ZIP 分卷備份|建立分卷|create backup volumes|分割バックアップ|분할 백업",
        "host_archive_preview" => "預覽壓縮檔內文字 讀取 ZIP TAR UTF-8 preview archive member text アーカイブ内プレビュー 압축파일 미리보기",
        "host_archive_search" => "搜尋壓縮檔內容 封存檔內找檔名 ZIP TAR search archive entries by name アーカイブ内検索 압축 파일 검색",
        "host_archive_list" => {
            "列出壓縮檔內容 封存檔清單 預覽壓縮檔裡面有哪些檔案 不解壓縮 tar -tf unzip -l list archive contents inspect ZIP TAR TGZ アーカイブの一覧 압축 파일 목록"
        }
        "android_status" => "Android 執行器狀態|安卓環境檢查|Android runtime status|Android 実行環境|안드로이드 실행 환경",
        "android_apk_info" => "檢查 APK|安卓套件架構|APK 原生函式庫|inspect Android package ABI|APK の確認|APK 정보",
        "android_open" => "開啟 APK|執行 Android 應用程式|啟動安卓程式|launch Android app|open APK|APK を開く|APK 실행",
        "host_table_preview" => "CSV 表格預覽 TSV 表格預覽 讀取 CSV 表頭 表格欄位|preview csv table|preview tsv rows|read csv cells|CSV テーブルのプレビュー|CSV 표 미리 보기",
        "spreadsheet_read" => "預覽試算表不重複清單 Excel XLSX 試算表 活頁簿 公式 讀取 儲存格 全部取代|preview distinct Excel rows|重複しない行のプレビュー|고유 행 미리 보기|預覽試算表文字分欄|預覽資料剖析|preview Excel text to columns|区切り位置のプレビュー|텍스트 나누기 미리 보기|試算表選擇性貼上預覽|preview Excel paste special|形式を選択して貼り付けのプレビュー|선택하여 붙여넣기 미리 보기|試算表全部取代|試算表資料邊界|Excel data edge|データの端|데이터 경계|試算表範圍統計|計算空白格|試算表空白格|COUNTBLANK|試算表正負數統計|試算表收支小計|Excel SUMIF|Excel COUNTIF|Excel positive and negative totals|Excel count blank cells|Excel 空白セルの数|Excel 빈 셀 개수|試算表中位數|試算表四分位數|Excel median|Excel quartiles|Excel 中央値|Excel 四分位数|Excel 중앙값|Excel 사분위수|試算表百分位數|Excel percentile|Excel パーセンタイル|Excel 백분위수|試算表變異數|Excel variance|Excel 分散|Excel 분산|試算表標準差|Excel standard deviation|Excel 標準偏差|Excel 표준편차|Excel range statistics|範囲の合計|범위 합계|命名範圍|Excel named ranges|名前付き範囲|이름이 지정된 범위|移至儲存格|go to Excel cell|セルに移動|셀로 이동|取代儲存格文字|replace all in Excel|replace Excel cells|セルを置換|셀 바꾸기|spreadsheet Excel workbook formulas read cells|複製試算表範圍|copy Excel range|セル範囲をコピー|셀 범위 복사|搜尋活頁簿|尋找儲存格|搜尋工作表公式|find cells in workbook|search Excel formulas|ワークブック内を検索|통합 문서 검색",
        "spreadsheet_save" => "試算表不重複清單另存新檔 Excel XLSX 試算表 活頁簿 公式 編輯 儲存 另存|save distinct Excel rows as|試算表分欄另存新檔|save split Excel columns as|spreadsheet Excel workbook edit save create XLSX",
        "spreadsheet_update" => "試算表不重複清單 循環填滿 重複週期 班表填滿 試算表線性內插 Excel XLSX 試算表 儲存原檔 原活頁簿 向上填滿 向下填滿 向右填滿 向左填滿|試算表去重|Excel 去除重複列|extract distinct Excel rows|Excel unique rows|Excel 重複しない行の抽出|Excel 고유 행 추출|試算表文字分欄|試算表資料剖析|Excel 文字分欄|Excel text to columns|split text into Excel columns|Excel 区切り位置|Excel 텍스트 나누기|試算表選擇性貼上|試算表重複貼上|試算表貼上乘法|Excel paste special|multiply Excel cells|形式を選択して貼り付け|선택하여 붙여넣기|就近填滿空白|fill blanks from nearest|最も近い値で空白を埋める|가장 가까운 값으로 빈 셀 채우기|線性內插|線性趨勢|線性預測|linear trend fill|線形トレンド|선형 추세|interpolate spreadsheet gaps|線形補間|선형 보간|等比數列|等比填滿|geometric series|growth fill|等比数列|등비수열|試算表日期填滿|月初填滿|月初平日|季初填滿|季末填滿|first weekday|quarter end fill|quarter start fill|月初の平日|분기 말|月底填滿|每季填滿|年度日期|月末平日|quarterly dates|month end fill|last weekday|月末日|월말 날짜|工作日填滿|按月填滿|fill weekdays|fill monthly dates|日付の連続入力|날짜 채우기|試算表編號遞增|流水號填滿|fill serial numbers|連番入力|일련번호 채우기|repeat pattern fill|試算表略過空白貼上|Excel paste skip blanks|Excel 空白セルを無視|Excel 빈 셀 건너뛰기|update spreadsheet workbook in place|複製公式並調整相對參照|paste formulas with relative references|建立命名範圍|修改命名範圍|刪除命名範圍|create Excel named range|update Excel named range|delete Excel named range|名前付き範囲を作成|이름이 지정된 범위 만들기|向下填滿公式|Excel fill up|Excel fill left|上方向へコピー|左方向へコピー|위쪽 채우기|왼쪽 채우기|Excel fill down|Excel fill right|下方向へコピー|오른쪽 채우기|貼上試算表範圍|paste TSV into Excel|表を貼り付け|셀 범위 붙여넣기|新增工作表|重新命名工作表|rename Excel worksheet|add worksheet to workbook|シート名を変更|워크시트 이름 바꾸기",
        "office_update" => "簡報整組對齊投影片 Word PowerPoint DOCX PPTX 字級 字體大小 フォントサイズ 글자크기 文件 簡報 儲存原檔|投影片物件靠右下角|align objects to slide|スライドの隅に配置|슬라이드 모서리에 맞춤|簡報整頁等距|投影片水平等距|投影片垂直等距|distribute objects across slide|スライド全体に均等配置|슬라이드 전체에 균등 배치|更新Word段落排序|反轉投影片順序|更新簡報標題排序|Word 段前分頁|與下段同頁|段落不分頁|孤行控制|Word keep with next|page break before|widow control|sort slides by title in place|sort Word paragraphs in place|倒排簡報|reverse slide order|スライドを逆順にする|슬라이드 순서 뒤집기|螢光筆標示文字|highlight Word text|highlight PowerPoint text|文字に蛍光ペン|텍스트 강조 색|設定文件文字顏色|變更簡報字體顏色|change Word font color|change PowerPoint text color|文字色を変更|글자 색 변경|設定文件字級|調整簡報字體大小|change Word font size|change PowerPoint font size|文書のフォントサイズを変更|슬라이드 글꼴 크기 변경|段落對齊|段落置中|align paragraph|段落を中央揃え|단락 가운데 맞춤|update Word PowerPoint document slides in place|取代文件文字|取代簡報文字|replace text in Word|replace PowerPoint text|文書の文字を置換|문서 텍스트 바꾸기|在文件末端新增段落|新增投影片|設定文件粗體|設定投影片斜體|設定文件底線|設定文件刪除線|設定文件上標|設定文件下標|superscript Word text|subscript PowerPoint text|上付き文字|下付き文字|위 첨자|아래 첨자|strikethrough Word text|取り消し線|취소선|underline Word text|文書に下線を引く|문서에 밑줄 긋기|format Word text bold|italicize slide text|文書の文字を太字にする|슬라이드 텍스트를 기울임꼴로 설정|append slides to presentation|append paragraphs to document|文書の末尾に段落を追加|프레젠테이션에 슬라이드 추가|font size",
        "office_pdf" => "Word PowerPoint DOCX PPTX PDF|文件匯出 PDF|簡報匯出 PDF|export Word to PDF|export PowerPoint to PDF|文書をPDFに変換|문서 PDF로 내보내기",
        "spreadsheet_pdf" => "Excel XLSX PDF|試算表匯出 PDF|export Excel to PDF|表をPDFに変換|엑셀 PDF로 내보내기",
        "document_read" => "文件編輯器 讀取純文字 Markdown 程式碼|read UTF-8 text document|テキストを読む|텍스트 읽기",
        "document_create" => "文件編輯器 建立純文字檔|create UTF-8 text file|テキスト作成|텍스트 만들기",
        "document_update" => "文件編輯器 修改文字檔 插入段落|edit UTF-8 text file|テキスト編集|텍스트 편집",
        "office_read" => "預覽簡報整組對齊 Word段落排序 預覽段落排序 反轉投影片順序 投影片標題排序 Word PowerPoint DOCX PPTX 開啟 段落 投影片 讀取文件 全部取代 すべて置換 모두바꾸기|preview slide alignment|文件預覽圖|投影片縮圖|簡報純預覽|Word page preview|PowerPoint thumbnails|スライドのサムネイル|슬라이드 썸네일|預覽簡報標題排序|sort slides by title|スライドをタイトル順に並べ替え|슬라이드 제목순 정렬|正文升冪|段落降冪|sort Word paragraphs|段落の並べ替え|단락 정렬|倒排簡報|reverse slide order|スライドを逆順にする|슬라이드 순서 뒤집기|read Word PowerPoint document paragraphs slides|全部取代文件文字|全部取代簡報文字|replace all in Word|replace all in PowerPoint|文書をすべて置換|문서 모두 바꾸기|搜尋文件文字|搜尋簡報文字|尋找投影片|find text in Word|search PowerPoint slides|文書内を検索|スライドを検索|문서 본문 검색|슬라이드 검색",
        "office_save" => "段落排序另存新檔 反轉投影片順序 簡報標題排序另存新檔 Word PowerPoint DOCX PPTX 字級 字體大小 フォントサイズ 글자크기 編輯段落 投影片 儲存 另存|save slides sorted by title|save a sorted Word copy|倒排簡報|reverse slide order|スライドを逆順にする|슬라이드 순서 뒤집기|edit create save Word PowerPoint document slides|另存含新增投影片的簡報|append slides and save as copy|font size",
        "host_archive_verify" => {
            "驗證封存檔 驗證壓縮檔完整性 檢查壓縮檔損毀 測試壓縮檔 CRC 校驗 ZIP TAR TGZ unzip -t gzip -t verify archive integrity test damaged archive archive checksum アーカイブの検証 압축 파일 무결성 검사"
        }
        "host_font_info" => {
            "查字型檔資訊 字型名稱 字型樣式 TTF OTF TTC 字型集合 字形數量 字體資料 font file information font metadata inspect typeface fc-scan フォント情報 글꼴 정보"
        }
        "local_image_generate" => "切換生圖模型|縮小生圖尺寸|smaller image model|文生圖 chroma uncanny ernie|UnCanny Chroma|ERNIE-Image-Turbo|圖生圖|橫式生圖|直式生圖|本機生圖|generate image|image to image|画像生成|이미지 생성",
        "host_image_export" => "調整圖片亮度 小畫家 圖片轉檔 旋轉照片 裁切圖片 縮小圖片 鏡射 灰階圖片 復古棕 負片效果 crop resize rotate flip export image png jpeg webp|照片對比|照片飽和度|adjust image brightness|photo contrast|image saturation|画像の明るさ|이미지 밝기|等比例裁切|依比例裁切|裁成正方形|crop to aspect ratio|縦横比で切り抜き|비율 자르기|grayscale image|sepia photo|invert colors|画像をグレースケールに変換|사진 흑백 변환|画像を回転|이미지 자르기",
        "host_image_neighbors" => "上一張圖片|下一張圖片|相鄰圖片|上一張照片|下一張照片|這張照片是第幾張|資料夾有幾張圖片|previous image|next image|adjacent photos|image position|前の画像|次の画像|이전 사진|다음 사진",
        "host_image_info" => {
            "圖片尺寸 照片解析度 圖片資訊 相片像素 圖片透明度 EXIF 方向 檢查影像格式 image dimensions photo resolution pixel size image info identify alpha channel 画像サイズ 이미지 크기"
        }
        "host_file_tags" => {
            "讀取單一檔案標籤 檔案有哪些色標 資料夾的彩色標籤 read file color tags ファイルのタグを読む 파일 태그 조회"
        }
        "host_default_app" => {
            "預設開啟程式|副檔名要用哪個程式開啟|檔案關聯|查詢可用開啟程式|default app for file extension|file association|compatible apps for file extension|拡張子の既定のアプリ|확장자 기본 앱"
        }
        "host_log_tail" => "日誌末尾|讀取日誌檔|最新日誌|tail log file|ログ末尾|로그 끝",
        "host_file_open_info" => "檔案的開啟方式 檔案可用程式|這個檔案可以用什麼開啟|compatible apps for this file|which app opens this file|このファイルを開けるアプリ|이 파일을 열 수 있는 앱",
        "host_file_present" => "開啟本機檔案 在檔案管理員顯示 定位檔案 定位檔案位置|在檔案管理員選取這個檔案|reveal in file manager|open local file in desktop|ファイルマネージャーで表示|파일 관리자에서 표시",
        "host_file_open_at" => "開啟檔案指定行 跳到指定行 跳到行號 檔案行欄定位 搜尋結果行號 指定行を開く 지정 줄 열기|選取檔案指定行範圍|select line range in file|行範囲を選択|파일 줄 범위 선택|go to line in file|open file at line|show this line in editor",
        "selected_files" => "列出已選檔案|目前選取的檔案|選了哪些檔案|list selected files|選択中のファイル|선택한 파일 목록",
        "desktop_file_refine_selection" => "加選符合條件的檔案|加入目前選取|從勾選移除|取消勾選符合項目|只保留符合條件的檔案|縮小檔案選取|add files to selection|remove files from selection|keep matching selected files|refine file selection|選択に追加|選択から除外|選択を絞り込む|선택에 추가|선택에서 제외|선택 항목 좁히기",
        "desktop_file_select_filter" => "依擁有者勾選檔案|select files by owner|所有者でファイルを選択|소유자로 파일 선택|依建立日期勾選檔案|選取今天建立的檔案|select files by creation date|作成日でファイルを選択|생성일로 파일 선택|選取未標記檔案|依標籤選取檔案|select untagged files|タグでファイルを選択|태그로 파일 선택|依條件勾選檔案|選取符合條件的檔案|select files by filter|条件でファイルを選択|조건으로 파일 선택",
        "desktop_file_selection" => "選取空檔案 選取無副檔名檔案 選取符號連結 選取今天修改的檔案|選取昨天修改的檔案|選取本週修改的檔案|select files modified this week|今週更新したファイルを選択|이번 주 수정한 파일 선택|選取上週修改的檔案|select files modified last week|先週更新したファイルを選択|지난주 수정한 파일 선택|選取本月修改的檔案|select files modified this month|今月更新したファイルを選択|이번 달 수정한 파일 선택|選取上月修改的檔案|select files modified last month|先月更新したファイルを選択|지난달 수정한 파일 선택|select files modified today|select files modified yesterday|今日更新したファイルを選択|昨日更新したファイルを選択|오늘 수정한 파일 선택|어제 수정한 파일 선택|選取隱藏項目|選取隱藏檔案|select hidden items|select dotfiles|隠し項目を選択|숨김 항목 선택|選取較新的檔案|選取較舊的檔案|select newer files|select older files|更新日時が新しいファイルを選択|更新日時が古いファイルを選択|더 최근에 수정한 파일 선택|더 오래전에 수정한 파일 선택|選取較大的檔案|選取較小的檔案|select larger files|select smaller files|より大きいファイルを選択|より小さいファイルを選択|더 큰 파일 선택|더 작은 파일 선택|選取同日修改的檔案|選取相同修改日期|select files modified on the same day|同じ更新日のファイルを選択|같은 날짜에 수정한 파일 선택|選取相同大小|選取同樣大小的檔案|select same size files|同じサイズのファイルを選択|같은 크기 파일 선택|選取同類檔案|選取相同類別|select same file category|同種のファイルを選択|같은 종류 파일 선택|選取相同副檔名|選取相同主檔名|只選檔案|只選資料夾|select empty files|select files without extensions|select symbolic links|空ファイルを選択|拡張子のないファイルを選択|シンボリックリンクを選択|빈 파일 선택|확장자 없는 파일 선택|심볼릭 링크 선택|select same stem|select files only|select folders only|同じファイル名を選択|같은 기본 이름 선택|檔案全選|反向選取|檔案勾選模式|select same extension|invert file selection|同じ拡張子を選択|같은 확장자 선택",
        "desktop_yourdesk_site_search" => "YourDesk 搜尋站台|查找遠端桌面|search saved sites|接続先を検索|사이트 검색",
        "desktop_yourdesk_sites" => "YourDesk 常用站台|list saved sites|接続先一覧|저장된 사이트",
        "desktop_yourdesk_site_save" => "YourDesk 儲存站台|站台改名|save site|接続先を保存|사이트 저장",
        "desktop_yourdesk_site_group" => "YourDesk 站台分組|group site|接続先をグループ化|사이트 그룹 지정",
        "desktop_yourdesk_site_ungroup" => "YourDesk 移出群組|ungroup site|グループから外す|그룹에서 제외",
        "desktop_yourdesk_site_first" => "YourDesk 站台移到最上方|站台排序|move site to top|接続先を先頭へ|사이트를 맨 위로",
        "desktop_yourdesk_site_remove" => "YourDesk 移除站台|remove site|接続先を削除|사이트 삭제",
        "desktop_yourdesk_device_id" => "YourDesk 本機裝置 ID|遠端桌面識別碼|YourDesk UUID|local device UID|端末 ID|장치 ID",
        "desktop_yourdesk_benchmark" => "YourDesk 串流效能測試|編解碼測速|H.264 benchmark|framebuffer benchmark|ストリーミング性能測定|스트리밍 성능 측정",
        "desktop_yourdesk_status" => "YourDesk 連線狀態|本機共享狀態|遠端桌面幀率|YourDesk 硬體解碼|YourDesk decoder|デコーダー|디코더|remote desktop fps|sharing status|接続状態|共有状態|연결 상태|공유 상태",
        "desktop_yourdesk_view" => "YourDesk 符合視窗|原始大小|全螢幕|fullscreen|windowed|遠端桌面重新取圖|fit window|actual size|原寸|원본 크기",
        "desktop_yourdesk_display" => "YourDesk 切換螢幕|遠端螢幕編號|switch remote monitor|画面切替|화면 전환",
        "desktop_slide_range" => "範圍放映|指定頁面放映|簡報區間播放|play slide range|範囲再生|구간 재생",
        "desktop_slide_jump" => "簡報跳頁 投影片跳頁|放映指定頁碼|跳到第幾張投影片|go to slide|jump to slide|スライドに移動|슬라이드 이동",
        "desktop_slide_show" => "簡報放映|倒序放映|投影片倒著播|reverse slide playback|逆順再生|역순 재생|投影片書籤|跳到下一個書籤|bookmark slide|スライドのしおり|슬라이드 책갈피|隨機放映|投影片隨機播放|恢復頁序|shuffle slides|シャッフル再生|슬라이드 무작위 재생|返回剛才看的投影片|投影片瀏覽紀錄|slide history|last viewed slide|スライドの表示履歴|슬라이드 방문 기록|簡報畫筆|投影片手寫標註|清除投影片筆跡|slide pen|clear slide ink|スライドに書き込む|슬라이드 펜|簡報雷射筆|簡報白屏|slide laser pointer|presentation white screen|レーザーポインター|레이저 포인터|投影片自動換頁|簡報循環播放|slide show|presentation autoplay|slideshow controls|スライドショー|슬라이드 쇼",
        "desktop_text_lines" => "文字編輯器合併行 上方插入行 下方插入行 增加縮排 減少縮排 刪除整行 移動選取行 複製整行 復原草稿 重做編輯 文字編輯器排序選取行|編輯器自然排序|選取行自然排序|natural sort selected lines|選択行の自然順ソート|선택한 줄 자연 정렬|反轉選取行|編輯器移除重複行|選取行去重|sort selected lines|reverse selected lines|remove duplicate selected lines|選択行の並べ替え|重複行を削除|선택한 줄 정렬|중복 줄 제거|切換行註解|移除行尾空白|toggle line comment|trim trailing whitespace|行コメント切り替え|行末の空白を削除|줄 주석 전환|줄 끝 공백 제거|insert line above|insert line below|indent lines|outdent lines|行挿入 インデント|줄 삽입 들여쓰기|join lines|delete selected lines|move editor lines|duplicate lines|undo editor change",
        "desktop_text_position" => "文字編輯器游標位置 目前行號與欄號 編集カーソル位置 편집기 커서 위치|editor cursor position|current line and column|verify editor location|編輯器選取字數|editor selection character count|選択文字数|선택한 문자 수",
        "host_tag_search" => {
            "依標籤搜尋 依顏色找檔案 找紅色標籤的檔案 搜尋彩色標籤 find files by color tag タグでファイルを検索 색상 태그 파일 검색"
        }
        "host_rename_preview" => {
            "批次更名預覽 批次修改副檔名 移除副檔名 change file extensions 拡張子を変更 확장자 변경 預覽重新命名 檔名衝突 加前綴 加後綴 連續編號 保留原檔名編號 自訂分隔符號 依修改日期更名 依建立日期更名 檔名加日期 rename files by date date modified creation date 更新日でリネーム 作成日でリネーム 수정일로파일이름변경 생성일로파일이름변경 batch rename preview filename conflicts prefix suffix sequential numbering"
        }
        "host_rename_apply" => "套用批次更名|確認重新命名|apply batch rename|execute rename plan",
        "host_rename_undo" => "執行更名復原|復原上次更名|還原檔名|restore last rename|undo last batch rename",
        "host_rename_redo" => "執行更名重做|重做更名|重做上次更名|重做批次更名|redo last rename|redo last batch rename|名前の変更をやり直す|이름 변경 다시 실행",
        "host_rename_redo_status" => {
            "查更名重做狀態 能否重做更名 查看更名重做紀錄 redo rename status check if I can redo the last rename 名前の変更をやり直せるか 이름 변경 다시 실행 상태"
        }
        "host_rename_undo_status" => {
            "查更名復原狀態 批次更名復原 撤銷重新命名 查詢原檔名是否被占用 undo rename status restore original filenames 名前の変更を取り消せるか 이름 변경 취소 상태"
        }
        "host_directory_compare_page" => "比對資料夾下一頁|資料夾差異分類|只看左邊缺檔|目錄差異摘要|folder comparison by kind|page directory differences|フォルダー比較の続き|폴더 비교 다음 페이지",
        "host_directory_compare" => {
            "資料夾差異 比較資料夾 比較目錄 比對兩個資料夾 目錄比較 遞迴比較 compare directories folders recursive diff diff -qr フォルダー比較 폴더 비교"
        }
        "desktop_frame_report" => "桌面畫格分析|最近畫格|桌面連續超時|desktop frame history|frame timing samples",
        "desktop_display" => {
            "桌面卡頓 合成耗時 重繪延遲 超過更新週期 P95 螢幕輸出 顯示資訊 桌面解析度 目前解析度 合成器 繪圖後端 Vulkan 硬體加速 軟體合成 旋轉 輸出色深 畫格傳輸量 重繪像素 更新區域 Vulkan 請求 framebuffer compositor display resolution GPU rendering backend desktop display rotation|compositor transfer bytes|updated pixels|Vulkan frame work|画面解像度|ディスプレイの描画範囲|디스플레이 해상도|다시 그린 픽셀"
        }
        "desktop_device_levels" => {
            "音量與亮度 目前音量 目前的音量 螢幕亮度 目前亮度 背光亮度 喇叭音量 是否靜音 靜音狀態 音量百分比 亮度百分比 音量と画面の明るさ 볼륨과 화면 밝기|volume and brightness|current volume|screen brightness|muted"
        }
        "desktop_mouse_settings" => {
            "滑鼠設定 滑鼠靈敏度 指標速度 游標速度 自然捲動 滾輪方向 マウス設定 ポインタ速度 마우스 설정 포인터 속도|mouse settings|pointer speed|mouse sensitivity|natural scrolling|scroll wheel direction"
        }
        "desktop_mouse_keys" => "滑鼠鍵 鍵盤指標 鍵盤控制游標 輔助使用指標 數字鍵盤移動滑鼠 マウスキー 마우스 키|mouse keys|move the mouse with the keyboard|keyboard pointer control|is Mouse Keys enabled|查詢滑鼠鍵是否開啟",
        "desktop_media_subtitles" => {
            "影片字幕清單|字幕語言|目前字幕|有哪些字幕|available subtitles|subtitle languages|字幕一覧|자막 목록"
        }
        "desktop_media_tracks" => {
            "影片音軌清單|有哪些配音|可選音軌|音軌語言|available audio tracks|audio languages|音声トラック一覧|오디오 트랙 목록"
        }
        "media_seek_percent" => {
            "跳到一半 跳到影片中間 百分比跳轉 跳到播放進度|seek by percentage|seek to halfway|jump to the middle of the video|再生位置を割合で指定|재생 위치 백분율"
        }
        "media_seek" => {
            "按時間碼跳轉|seek by timecode|タイムコード指定|타임코드로 이동|跳轉播放位置|跳到指定時間|影片跳轉|seek playback|seek to timestamp|再生位置を変更|재생 위치 이동"
        }
        "media_set_playback" => {
            "暫停播放|繼續播放|暫停音樂|繼續影片|pause playback|resume playback|再生を一時停止|再生を再開|재생 일시 정지|재생 재개"
        }
        "media_set_volume" => "調整播放器音量|播放器靜音|取消播放器靜音|set player volume|mute playback|unmute playback|プレーヤーの音量を変更|플레이어 음량 조절",
        "desktop_media_volume" => "查詢播放器音量|player volume|プレーヤーの音量|플레이어 음량",
        "media_set_fullscreen" => {
            "進入全螢幕播放|退出全螢幕播放|切換成全螢幕播放|enter fullscreen playback|exit fullscreen playback|全画面再生を開始|全画面再生を終了|전체 화면 재생 시작|전체 화면 재생 종료"
        }
        "media_set_speed" => {
            "設定播放倍速|調整影片速度|恢復原速|set playback speed|change playback rate|再生速度を変更|재생 속도 변경"
        }
        "media_set_modes" => {
            "開啟隨機播放|關閉隨機播放|啟用單曲重複|設定全部重複|關閉重複播放|enable shuffle|disable shuffle|repeat this song|turn off repeat|enable repeat mode|シャッフル再生を有効にする|リピート再生を変更|무작위 재생 켜기|반복 재생 설정"
        }
        "media_set_visual" => {
            "切換音樂視覺模式|切換到頻譜|改成波形|顯示專輯封面|開啟色彩循環|set music visualizer|switch to waveform|音楽表示を変更|음악 시각화 변경"
        }
        "desktop_media_visual" => {
            "音訊視覺設定|音樂視覺化|播放器頻譜|播放波形|色彩循環|audio visualization|music visualizer|音楽ビジュアライザー|음악 시각화"
        }
        "desktop_media_shuffle" => {
            "隨機播放|歌曲播放順序|shuffle mode|shuffle order|シャッフル再生|무작위 재생"
        }
        "desktop_media_repeat" => {
            "重複播放|播放循環|單曲重複|全部重複|repeat mode|loop playlist|リピート再生|반복 재생"
        }
        "desktop_media_fullscreen" => {
            "播放器全螢幕|影片全螢幕|media fullscreen|fullscreen playback|全画面再生|전체 화면 재생"
        }
        "desktop_media_speed" => {
            "播放倍速|影片播放速度|playback speed|再生速度|재생 속도"
        }
        "desktop_media_status" => {
            "播放進度|播放器狀態|播放到哪裡|是否暫停|media playback status|playback position|再生位置|재생 진행률"
        }
        "desktop_media_audio" => {
            "播放音訊資訊|音訊來源|音軌聲道|目前播放的取樣率|多聲道播放|HRTF 播放路徑|audio channels|media sample rate|audio source|再生音声のチャンネル|오디오 채널"
        }
        "desktop_media_queue" => {
            "播放列表|播放佇列|正在播放哪一首|下一首歌|播放器清單|media queue|music playlist|now playing|再生キュー|再生リスト|재생 목록"
        }
        "desktop_browser_wait" => "等待瀏覽器啟動|等候 Chrome 首張畫面|wait for browser frame|ブラウザの起動を待つ|브라우저 시작 대기",
        "desktop_gpu_clients" => "桌面 GPU 節點|Chrome 顯存|瀏覽器顯存|WebView 顯存|本機對話顯存|GPU 常駐緩衝區|Chrome VRAM|WebView VRAM|DRM buffer memory|Chrome GPU 引擎時間|每秒引擎時間|WebView GPU 負載|Chrome GPU 負載|GPU engine rate|WebView GPU 引擎時間|瀏覽器繪圖累計時間|GPU engine time|Chrome 記憶體使用量|WebView 常駐記憶體|本機對話記憶體|browser RSS|Chrome 使用哪張顯示卡|WebView 使用哪張顯示卡|本機對話顯卡|瀏覽器繪圖裝置|DRM render node|browser gpu clients|WebView GPU device",
        "desktop_render_performance" => "同步量測 Chrome 和 WebView|繪圖傳輸比較|畫格傳輸診斷|Chrome WebView render performance|ブラウザ描画比較|브라우저 렌더링 비교|背景畫布回收|隱藏視窗記憶體|hidden canvas memory",
        "desktop_webview_performance" => "WebView 效能|WebView 畫面卡頓|WebView 繪圖加速|DMA-BUF 匯入|WebView performance|WebView buffer memory|WebView 描画速度|WebView 성능|WebView 背景回收|WebView 隱藏畫布|WebView reclaimed memory",
        "desktop_browser_performance" => "Chrome 效能|Chrome 畫面記憶體|browser buffer memory|瀏覽器捲動卡頓|瀏覽器畫面更新率|browser frame rate|Chrome performance|ブラウザの描画速度|브라우저 성능|Chrome 背景回收|瀏覽器隱藏畫布|Chrome reclaimed memory",
        "desktop_browser_status" => "Chrome 啟動了嗎|瀏覽器狀態|Chrome 畫面尺寸|browser status|is Chrome running|ブラウザの状態|브라우저 상태",
        "desktop_browser_open_tabs" => "用 Chrome 開啟多個分頁|批次開啟網址|open multiple URLs in Chrome|open browser tabs|複数のタブを開く|여러 탭 열기",
        "desktop_browser_open" => "用 Chrome 開啟網址|瀏覽器開網頁|開啟網頁分頁|open URL in browser|open link in Chrome|ブラウザで開く|브라우저에서 열기",
        "desktop_prepare_clipboard_merge" => "合併剪貼簿記錄|設定剪貼簿分隔方式|剪貼簿合併格式|prepare clipboard merge|join clipboard history|クリップボード履歴を結合|클립보드 기록 합치기",
        "desktop_open_clipboard_history" => "開啟剪貼簿記錄|顯示已釘選剪貼簿|未釘選剪貼簿|未釘選的剪貼簿|show unpinned clipboard items|ピン留めしていないクリップボード|고정하지 않은 클립보드|開啟剪貼簿歷史|open clipboard history|show pinned clipboard items|クリップボード履歴を開く|클립보드 기록 열기",
        "desktop_airdrop_status" => "AirDrop 診斷|隔空投送狀態|附近分享狀態|AirDrop status|AirDrop diagnostics|AWDL|Owly|AirDropの状態|AirDrop 상태",
        "desktop_pause_clipboard_history" => "暫停剪貼簿記錄|暫停剪貼簿歷史|暫停記錄複製文字|pause clipboard history|クリップボード履歴を一時停止|클립보드 기록 일시 중지",
        "desktop_resume_clipboard_history" => "繼續剪貼簿記錄|恢復剪貼簿記錄|resume clipboard history|クリップボード履歴を再開|클립보드 기록 재개",
        "desktop_clipboard_history_status" => {
            "剪貼簿記錄狀態|剪貼簿暫停剩餘時間|剪貼簿歷史筆數|已釘選的剪貼簿筆數|clipboard history status|pinned clipboard count|クリップボード履歴の件数|클립보드 기록 상태"
        }
        "desktop_focus_timer" => "查詢番茄鐘|番茄鐘目前輪次|查看休息時間|pomodoro phase|專注計時剩餘時間|番茄鐘狀態|pomodoro status|focus timer remaining|ポモドーロの残り時間|집중 타이머 상태",
        "desktop_control_focus_timer" => "設定番茄鐘時長|番茄鐘循環|單次番茄鐘|跳過休息|pomodoro cycle|skip pomodoro break|調整專注時間|set pomodoro duration|ポモドーロの時間を設定|집중 시간 설정|開始番茄鐘|啟動番茄鐘|暫停番茄鐘|繼續番茄鐘|重設番茄鐘|開始專注計時|start pomodoro|pause focus timer|resume pomodoro|reset pomodoro|ポモドーロを開始|집중 타이머 시작",
        "desktop_widgets" => "桌面小工具|Widget 排列|查看桌面小工具|list desktop widgets|widget layout|ウィジェット一覧|위젯 목록",
        "desktop_place_widget" => "移動桌面小工具|移動 Widget|調整 Widget 大小|調整小工具尺寸|move widget|resize widget|ウィジェットを移動|위젯 크기 조절",
        "desktop_set_widget" => "新增桌面小工具|隱藏 Widget|新增 Widget|show widget|hide widget|ウィジェットを追加|위젯 추가",
        "desktop_onscreen_keyboard" => "螢幕鍵盤狀態|虛擬鍵盤位置|on-screen keyboard status|スクリーンキーボードの状態|화상 키보드 상태",
        "desktop_set_onscreen_keyboard" => "顯示螢幕鍵盤|隱藏螢幕鍵盤|打開虛擬鍵盤|show on-screen keyboard|hide virtual keyboard|スクリーンキーボードを表示|화상 키보드 표시",
        "desktop_dock" => {
            "Dock 釘選|Dock 捷徑順序|Dock 固定的程式|Dock 程式排列|pinned dock apps|dock app order|list dock shortcuts|Dock の固定アプリ|Dock に追加したアプリ|Dock 고정 앱|Dock 앱 순서"
        }
        "desktop_startup_apps" => {
            "啟動應用程式|登入項目|查開機自動開啟哪些程式|startup apps|login items|show apps enabled at startup|ログイン項目|起動時のアプリ|시작 앱|로그인 시 실행"
        }
        "system_update_history" => {
            "更新紀錄|軟體更新記錄|系統更新紀錄|OTA 歷史|查上次系統更新結果|system update history|OTA history|previous updates|ソフトウェア更新履歴|업데이트 기록"
        }
        "desktop_key_repeat" => "鍵盤重複 按鍵重複 長按重複打字 按鍵重複延遲 重複速率 キーリピート 키 반복|keyboard repeat|key repeat delay|repeat rate|hold key repeat",
        "desktop_slow_keys" => "慢速鍵 慢速按鍵 按鍵接受延遲 過濾按鍵誤觸 スローキー 느린 키|slow keys|filter keys|key acceptance delay|ignore short key presses",
        "desktop_bounce_keys" => "防連按 按鍵去彈跳 重按間隔 忽略快速重按 バウンスキー 바운스 키|bounce keys|keyboard debounce|ignore quick re-presses of the same key",
        "desktop_sticky_keys" => "暫留按鍵 黏滯鍵 逐鍵輸入快捷鍵 逐一按修飾鍵 固定キー 고정 키|sticky keys|sequential keyboard shortcuts|press one key at a time",
        "desktop_set_input_method" => "切換輸入法|切換智慧注音|切換倉頡|切換英文輸入|switch input method|change IME|入力方法を切り替え|입력기 변경",
        "desktop_language_settings" => {
            "語言與輸入設定 目前使用的輸入法 目前輸入法 系統語言 語音辨識語言 朗讀語言 朗讀語速 播報語速 語音是否跟隨系統 現在的語音設定 言語と入力設定 언어 및 입력 설정|language and input settings|active input method|speech recognition language|speaking rate"
        }
        "display_color_filter" => {
            "色彩濾鏡 灰階反相 色彩反相 螢幕變成黑白 黑白畫面 灰階模式 display color filter inverted color invert grayscale black and white screen カラーフィルタ グレイスケール 화면 색상 필터 회색조 색 반전"
        }
        "display_night_light" => {
            "夜間暖色 色溫 排程暖色 夜覽 ナイトライト 色温度 야간 모드 색온도|夜間暖色排程|night light schedule|night shift schedule|ナイトライトのスケジュール|야간 모드 일정"
        }
        "display_motion" => {
            "減少動態效果 減少動畫 動態效果設定 靜態光球 暫停等待動畫 reduce motion motion effects desktop animation 動きを減らす 동작 줄이기"
        }
        "display_magnifier" => {
            "桌面放大鏡 螢幕放大 放大倍率 放大鏡狀態 局部放大 screen magnifier zoom lens magnification 拡大鏡の状態 화면 돋보기 상태"
        }
        "terminal_directory" => {
            "終端機工作資料夾 終端機目前的工作資料夾 目前終端機的工作資料夾 終端機目前工作目錄 終端機目前目錄 終端機工作目錄 終端機目前所在資料夾 終端機分頁位置 Shell目前目錄 terminal directory active tab shell cwd current working folder 端末作業ディレクトリ 터미널작업폴더"
        }
        "notification_mode" => {
            "勿擾狀態 勿擾模式 勿擾到期 通知免打擾 桌面通知 do not disturb notification focus state silence notifications 通知停止 방해 금지"
        }
        "desktop_timer_presets" => "查看常用時間|列出計時器預設|list timer presets|タイマーのプリセット一覧|타이머 프리셋 목록",
        "desktop_save_timer_preset" => "儲存常用時間|儲存計時器預設|save timer preset|タイマーのプリセットを保存|타이머 프리셋 저장",
        "desktop_reset_timer_preset" => "還原常用時間|還原計時器預設|reset timer preset|タイマーのプリセットをリセット|타이머 프리셋 복원",
        "desktop_start_timer_preset" => "啟動常用時間|開始預設倒數|start timer preset|プリセットタイマーを開始|타이머 프리셋 시작",
        "desktop_start_timer" => "新增倒數計時器|建立計時器|開始倒數|設定計時器|start a timer|set a timer|create countdown|タイマーを開始|타이머 시작",
        "desktop_control_stopwatch" => "開始碼表|暫停碼表|繼續碼表|碼表分圈|撤銷上次分圈|碼表撤銷分圈|undo last lap|直前のラップを取り消す|마지막 랩 취소|碼表歸零|start stopwatch|pause stopwatch|resume stopwatch|record lap|reset stopwatch|ストップウォッチを開始|ラップを記録|스톱워치 시작|구간 기록",
        "desktop_stopwatch" => "查看碼表|碼表狀態|分圈紀錄|圈差|比較分圈|與前圈差距|lap delta|compare laps|前周との差|이전 랩 대비|stopwatch status|show laps|ストップウォッチの状態|스톱워치 상태",
        "desktop_rename_timer" => "計時器改名 重新命名倒數計時器|更改計時器名稱|rename timer|rename countdown|タイマーの名前を変更|타이머 이름 변경",
        "desktop_timer_group" => "重設已暫停的計時器|重設暫停中的倒數|reset paused timers|一時停止中のタイマーをリセット|일시 정지된 타이머 초기화|全部暫停計時器|暫停所有倒數|繼續所有倒數|清除已到期計時器|pause all timers|resume all timers|clear finished timers|重啟所有已到期計時器|重新開始已到期倒數|restart finished timers|終了したタイマーをすべて再開|완료된 타이머 모두 다시 시작|タイマーをすべて一時停止|모든 타이머 일시 정지",
        "desktop_control_timer" => "重設計時器 重設倒數 暫停計時器 延長計時器 倒數加一分鐘 複製計時器 複製倒數 縮短計時器 倒數減一分鐘|reset timer|タイマーをリセット|타이머 초기화|shorten timer|subtract a minute from the timer|タイマーを短縮|타이머 단축|duplicate timer|タイマーを複製|타이머 복제|add a minute to the timer|extend timer|タイマーを延長|타이머 연장|繼續計時器|重新開始計時器|取消計時器|移除倒數|pause timer|resume timer|restart timer|cancel timer|タイマーを一時停止|タイマーをキャンセル|타이머 일시 정지|타이머 취소",
        "desktop_timers" => {
            "計時器 倒數計時 倒數還有多久 剩餘計時 幾個倒數 倒數時間 timer timers countdown countdowns remaining countdown time タイマー カウントダウン 타이머 카운트다운"
        }
        "desktop_add_alarm" => "新增鬧鐘|設定鬧鐘|建立鬧鐘|設鬧鐘|set an alarm|create alarm|add alarm|アラームを設定|알람 설정",
        "desktop_edit_alarm" => "編輯鬧鐘|修改鬧鐘時間|更改鬧鐘|edit alarm|change alarm time|アラームを編集|알람 수정",
        "desktop_control_alarm" => "控制鬧鐘|略過下次鬧鐘|復原略過鬧鐘|skip next alarm|restore skipped alarm|次のアラームをスキップ|다음 알람 건너뛰기|啟用鬧鐘|關閉鬧鐘|停用鬧鐘|刪除鬧鐘|停止鬧鐘|鬧鐘稍後提醒|取消稍後提醒|取消鬧鐘延後|cancel snooze|スヌーズを解除|다시 알림 취소|dismiss alarm|snooze alarm|remove alarm|disable alarm|enable alarm|アラームを停止|알람 끄기",
        "desktop_alarms" => {
            "鬧鐘 清單 已設定鬧鐘 下次響鈴 何時響鈴 喚醒提醒 稍後提醒 每週鬧鐘 定時提醒 アラームの一覧 다음 알람|clock alarms|list alarms|next alarm|snoozed alarms"
        }
        "compare_world_clocks" => "世界時鐘換算 跨時區會議 指定時刻 時差比較 世界時計の時差 비교 세계 시계|compare world clocks|time zone meeting planner|convert meeting time",
        "desktop_world_clocks" => "世界時鐘清單 已儲存的世界時鐘 常用時區 世界時計の一覧 세계 시계 목록|list world clocks|saved time zones|my world clocks",
        "matter_status" => "Matter 控制器|智慧家庭服務|matter controller status|コントローラー|컨트롤러",
        "matter_devices" => "智慧家庭|配對裝置清單|開關狀態|燈光亮度|溫度感測器|相對濕度|溫濕度|temperature|humidity|matter devices|温湿度|온습도|スマートホーム|스마트홈",
        "matter_discover" => "搜尋 Matter 裝置|探索智慧家電|discover matter devices|デバイス検出|기기 검색",
        "matter_set_brightness" => "Matter 燈光亮度|調光|調暗燈光|調亮燈光|dim light|brightness|調光操作|밝기 조절",
        "matter_set_power" => "控制智慧插座|開燈|關燈|turn on|turn off|matter power|照明操作|조명 제어",
        "world_time" => "當地時間 城市現在時間 當地日期 另一個城市幾點 世界時間 都市の現在時刻 현지 시간|current time in a city|local time in another city|time by time zone",
        "find_world_time_zones" => "搜尋時區 查找城市時區 IANA 時區名 タイムゾーン検索 시간대 검색|search time zones|find a city time zone|IANA zone identifier",
        "desktop_create_workspace" => "新增背景桌面 建立虛擬桌面|create background desktop|new workspace",
        "desktop_switch_workspace" => "切換桌面 切換虛擬桌面|switch desktop|switch workspace",
        "desktop_rename_workspace" => "重新命名虛擬桌面 更改桌面名稱 桌面改名|rename desktop|rename workspace|rename virtual desktop|仮想デスクトップの名前を変更|가상 데스크톱 이름 변경",
        "desktop_reorder_workspace" => "調整虛擬桌面順序 重新排列桌面 桌面排序 移動整個桌面|reorder desktops|reorder workspace|move virtual desktop|デスクトップの順番を変更|데스크톱 순서 변경",
        "desktop_close_workspace" => "關閉桌面 關閉虛擬桌面|close desktop|close workspace",
        "desktop_workspaces" => "虛擬桌面 列出桌面|virtual desktops|list workspaces",
        "desktop_open_group" => "背景桌面同時開啟多個程式 一組工作環境 終端機 檔案 開發工具|open multiple apps together in background workspace|launch app group",
        "desktop_open_background" => "背景桌面開啟程式 在新桌面啟動 終端機 檔案 活動監視器 硬體 計算機 時鐘 文字編輯器 開發工具|open app in background workspace|open text editor in background|open developer tools in background|launch on new desktop",
        "desktop_move_group" => "將多個已開啟視窗一起移到背景桌面 整組搬移視窗|move multiple windows together to another workspace",
        "desktop_move_window" => "移至新桌面 移到背景桌面 移動視窗到虛擬桌面|move window to desktop",
        "desktop_layout_history" => "視窗排列紀錄|視窗排列歷史|可復原的視窗|可重做的視窗|window layout history|ウィンドウ配置の履歴|창 배치 기록",
        "desktop_window_geometry" => "視窗位置 視窗尺寸 視窗座標|window geometry|window size|window position",
        "desktop_window_action" => "復原視窗排列 還原視窗排列 最小化其他視窗 還原其他視窗 切換視窗 聚焦視窗 還原最小化視窗 最小化視窗 帶到最前方|重做視窗排列|重做排列|redo window layout|redo tiling|ウィンドウ配置をやり直す|창 배치 다시 실행|undo window layout|undo tiling|ウィンドウ配置を元に戻す|창 배치 실행 취소|minimize other windows|restore other windows|他のウィンドウを最小化|다른 창 최소화|視窗置頂|置頂視窗|取消置頂|pin window|unpin window|always on top|ウィンドウを最前面に固定|창 항상 위에 표시|focus window|bring window to front|minimize window|ウィンドウを最小化|창 최소화",
        "desktop_place_window" => "貼齊上方三分之一 貼齊中間列 上方三分之二 下方三分之二 視窗三欄 三欄貼齊 視窗三等分 三分之一 三分之二 視窗置中 視窗貼齊 最大化視窗 還原視窗 視窗靠左 視窗靠右 背景視窗置中 背景視窗貼齊 背景視窗最大化|top third of screen|bottom two thirds|left two thirds|right two thirds|左側三分之二|右側三分之二|左3分の2|오른쪽 3분의 2|left third|middle third|right third|snap to thirds|ウィンドウを3分割|창 3분할|tile background window|バックグラウンドのウィンドウ配置|백그라운드 창 정렬|center window|snap window|tile window|中央に配置|창 가운데 정렬",
        "desktop_arrange_group" => "雙窗一大一小 雙窗二比一 雙窗三分之二 三窗上下排列 三列排列 背景三列排列 三窗排列 四窗排列 三窗並排 四格排列 視窗群組排列 左主右雙窗 右主左雙窗 上主下雙窗 下主上雙窗 右側主窗 上方主窗 下方主窗 背景三欄排列|two windows 2:1|tile two windows in thirds|ウィンドウを2対1に分割|두 창을 2대1로 배치|tile three rows|stack three windows|3 行に並べる|세 행으로 배치|right-stack|top-stack|bottom-stack|main window on the right|右にメインウィンドウ|오른쪽 주 창|tile three windows|tile four windows|window grid|3つのウィンドウを並べる|창 4개 배치",
        "desktop_swap_windows" => "交換視窗位置 對調視窗|swap windows|exchange window positions|ウィンドウを入れ替える|창 위치 바꾸기",
        "desktop_pair_windows" => "視窗並排 並排視窗 左右分割 上下分割 背景桌面並排|tile background windows|side by side windows|pair windows|tile two windows",
        "desktop_pair_ratio" => "指定比例並排 背景並排比例 左右六四分 上下七三分|pair windows with ratio|background tiling ratio",
        "desktop_split_windows" => "調整分隔線 視窗比例 分割比例|resize split|split ratio|move window divider",
        "desktop_windows" => {
            "視窗清單 操作視窗 開啟的對話框 已開啟的設定視窗 列出所有視窗 永遠置頂 視窗最小化 作用中視窗 桌面視窗 open dialog settings windows pinned windows always on top active window minimized window ウィンドウ最前面 常に手前 열린 창 항상 위|哪些視窗置頂|哪些視窗已置頂|哪些置頂視窗|置頂視窗清單|which window is always on top|list pinned windows"
        }
        "desktop_settings" => {
            "系統設定頁面 系統設定入口 系統設定分類 設定頁面清單 設定頁面識別碼 系統設定路徑 システム設定のページ 시스템 설정 페이지|system settings pages|settings page IDs"
        }
        "find_settings" => "搜尋系統設定 查找設定頁面 尋找設定 設定在哪裡 システム設定を検索 시스템설정검색|find a setting|search system settings|where is the setting|settings search",
        "find_keyboard_shortcuts" => "鍵盤快捷鍵 鍵盤快速鍵 按鍵組合 ショートカット 단축키|keyboard shortcuts|key combinations|hotkeys|what key opens",
        "recent_files" => "最近開啟的檔案 最近使用的文件 最近打開的文件 剛開過的檔案 最近開いたファイル 최근에 연 파일|recent files|recently opened documents|recently opened files|what file did I open",
        "terminal_focus_tab" => "下一個終端機分頁|上一個終端機分頁|最後一個終端機分頁|next terminal tab|previous terminal tab|last terminal tab|切換終端機分頁|切換終端機窗格|switch terminal tab|focus terminal pane|ターミナルのタブを切り替え|터미널 탭 전환",
        "terminal_place_tab" => "移動終端機分頁 reorder|排列終端機分頁|調整終端機分頁順序|move terminal tab|reorder terminal tabs|ターミナルのタブを移動|터미널 탭 순서 변경",
        "terminal_open" => "開啟終端機|打開終端機|開啟 CMD 視窗|預填指令|open terminal window|prepare shell command|ターミナルを開く|터미널 열기",
        "terminal_tabs" => "終端機分頁 分頁名稱 終端機標籤 終端機窗格 終端機頁籤 터미널탭 ターミナルのタブ|terminal tabs|terminal panes",
        "terminal_reopen_status" => "能否重新開啟終端機分頁 最近關閉的終端機分頁 終端機分頁復原 終端機分頁還原 최근 닫은 터미널 탭 閉じたターミナルのタブ|recently closed terminal tabs|can reopen terminal tabs",
        "terminal_layout" => "已儲存的終端機配置 終端機版面配置 保存的終端機分頁窗格 終端機窗格排列 ターミナルの保存済みレイアウト 터미널 저장 레이아웃|saved terminal layout|terminal pane arrangement|terminal window group",
        "file_focus_tab" => "上一個檔案總管分頁|下一個檔案總管分頁|回到上次使用的檔案總管分頁|previous file manager tab|next file manager tab|last used file manager tab|切換檔案管理員分頁|切換檔案總管分頁|switch file manager tab|ファイルマネージャーのタブを切り替え|파일 관리자 탭 전환",
        "file_place_tab" => "移動檔案管理員分頁|排列檔案總管分頁|reorder file manager tabs|ファイルのタブを移動|파일 관리자 탭 순서 변경",
        "file_pin_tab" => "釘選檔案管理員分頁|取消釘選檔案總管分頁|固定檔案分頁|pin file manager tab|unpin file explorer tab|ファイルマネージャーのタブを固定|파일 관리자 탭 고정",
        "file_close_tab" => "關閉檔案管理員分頁|關閉檔案總管分頁|close file manager tab|ファイルのタブを閉じる|파일 관리자 탭 닫기",
        "file_reopen_tab" => "還原檔案管理員分頁|重開檔案總管分頁|reopen file manager tab|ファイルのタブを復元|파일 관리자 탭 다시 열기",
        "file_duplicate_tab" => "複製檔案管理員分頁|複製檔案總管分頁|duplicate file manager tab|ファイルのタブを複製|파일 관리자 탭 복제",
        "file_closed_tabs" => "最近關閉的檔案管理員分頁|檔案總管已關閉分頁|recently closed file manager tabs|ファイルマネージャーで閉じたタブの一覧|파일 관리자에서 닫은 탭 목록",
        "file_manager_tabs" => "檔案管理員分頁 檔案總管分頁 檔案分頁 開著的資料夾 開著哪些資料夾 已開啟的資料夾 瀏覽中的資料夾 파일관리자탭 ファイルマネージャーのタブ|file manager tabs|file explorer tabs|currently open folders|folders are open|folders am i browsing",
        "saved_file_layout" => "已儲存的檔案分頁配置 檔案總管保存的分頁組合 ファイルの保存済みタブ配置 저장된 파일 탭 레이아웃|saved file manager tab arrangement|saved file tab layout",
        "desktop_control_screen_saver" => "設定螢幕保護|關閉螢幕保護|切換動畫桌布|預覽水族箱|set screen saver|preview aquarium|set live wallpaper|スクリーンセーバーを設定|화면 보호기 설정",
        "screen_saver" => "螢幕保護程式 螢幕保護動畫 水族箱 動畫桌布 screensaver|screen saver|aquarium wallpaper|スクリーンセーバー|화면 보호기",
        "screen_idle" => {
            "閒置熄屏 螢幕閒置 螢幕逾時 自動鎖定 關閉螢幕等待時間 idle screen timeout lock screen display power タイムアウト 유휴 화면"
        }
        "app_package_info" => {
            "aosapp app-info 套件檢視 套件資訊 套件版次 套件版本 套件分類 驗證套件 檢查應用程式套件 application package manifest metadata アプリパッケージ 앱패키지"
        }
        "crc32" => "檔案完整性 檔案校驗 循環冗餘檢查 crc32 file integrity",
        "ip" | "netinfo" => "網路 網卡 介面 位址 ip address",
        "ip_link" => {
            "鏈路詳情 網卡鏈路 介面旗標 網卡旗標 網卡mtu 介面mtu 網卡佇列 網卡硬體位址 mtu qdisc txqueuelen"
        }
        "wifi_diagnostics" => "無線網卡消失 無線網卡驅動 找不到無線網卡 Wi-Fi認不到 Wi-Fi不見了 無線介面消失 無線網路開關 無線網卡未綁定 無線模組 硬體封鎖 軟體封鎖 missing wifi adapter wi-fi driver not bound wireless adapter not detected rfkill 無線LANアダプターが見つからない 무선 어댑터 인식",
        "network_link_status" => {
            "網卡速率 網卡協商速率 乙太網路協商速率 網卡雙工 乙太網路雙工 網路雙工 載波切換 網卡載波 網線反覆斷線 實體連線速率 無線頻道 無線頻段 無線雜訊 wi-fi頻道 wi-fi頻段 wi-fi協商速率 wi-fi雜訊 wi-fi噪音 無線鏈路速率 wi-fi射頻 平均訊號 平均訊號強度 平均RSSI 訊雜比 中心頻率 carrier carrier_changes ethtool duplex ethernet link speed link flaps wi-fi channel band wifi radio noise transmit link rate signal-to-noise SNR average RSSI center frequency 무선 채널 チャネル"
        }
        "network_rates" => {
            "即時網路流量 即時網卡流量 收發速率 網路吞吐量 每秒收發封包 每秒封包數 網路流量取樣 network throughput bytes per second packets per second pps 毎秒パケット数 초당 패킷"
        }
        "network_counters" => {
            "網卡計數 網路計數 網卡錯誤 收發封包 封包丟棄 丟包 累計流量 rx tx drops packets"
        }
        "network_receive" => {
            "網路接收壓力 網路接收佇列 網路接收積壓 核心網路接收 網路軟中斷 接收預算 核心網路丟包 每核網路接收 softnet softnet_stat softirq net_rx netdev_budget netdev_max_backlog time_squeeze softnet drops receive backlog budget"
        }
        "interrupt_load" => {
            "硬體中斷 次數 中斷風暴 中斷來源 中斷分布 IRQ分布 IRQ親和性 IRQ綁定 軟中斷排行 軟中斷次數 硬中斷 MSI-X irq affinity interrupt counts interrupt storm hardware irq busiest CPU interrupts softirqs IPI apic gic"
        }
        "wireless_blocks" => "無線電封鎖 飛航模式 硬體封鎖 軟體封鎖 無線關閉 藍牙封鎖 rfkill airplane mode wireless soft blocked hard blocked",
        "ip_route" => "預設閘道 預設路由 路由表 路由列表 網路閘道 gateway routes",
        "ip_route_get" => "目的位址路由 目的地路由 出口介面 走哪張網卡 指定IP路由 來源位址 route get route lookup outgoing interface|本機路由|選路結果|経路選択|라우팅 경로 선택",
        "ip_rule" => "策略路由 規則優先序 路由規則 政策路由 routing policy rules",
        "ip_neigh" => {
            "鄰居快取 鄰居表 鄰居狀態 芳鄰快取 ARP快取 IPv6鄰居 arp ndp neighbors neighbours"
        }
        "ss" => "socket 連線 通訊端",
        "nstat" => "網路協定計數 tcp重傳 tcp重送 tcp重傳次數 tcp重送次數 udp收包錯誤 udp緩衝區錯誤 ip丟棄 icmp錯誤 protocol counters tcp retransmissions retransmitted segments udp receive buffer errors tcpretranssegs udpinerrors udprcvbuferrors ipindiscards",
        "tcp_activity" => {
            "TCP活動 TCP重送速率 TCP重傳速率 TCP重傳取樣 TCP逾時 TCP連線失敗率 監聽佇列溢位 監聽佇列丟棄 TCP再送率 TCPタイムアウト TCP재전송률 TCP시간초과 TCP activity retransmission rate tcp timeouts listen queue overflows listen queue drops ListenOverflows ListenDrops TCPTimeouts"
        }
        "udp_activity" => {
            "udp活動 udp取樣 udp丟包率 udp收包速率 udp接收緩衝區丟包 接收緩衝區丟包率 udp緩衝區溢位 udp目的埠未監聽 dns封包丟棄 quic收包丟棄 udpパケット損失 udp受信バッファ udp패킷손실 udp수신버퍼 udp activity packet loss receive buffer drops socket no port rcvbuferrors sndbuferrors noports udp6"
        }
        "listening_ports" => {
            "監聽埠 監聽連接埠 監聽位址 監聽 本機開放埠 通訊埠 連接埠 哪個程序占用 哪個程序佔用 連接埠被占用 連接埠被佔用 本機服務埠 listening listeners bound ports port owner tcp udp unconn"
        }
        "free" => "ram memory 記憶體 可用記憶體",
        "list_block_devices" => "lsblk block devices 分割區 區塊裝置 實體磁碟",
        "filesystem_usage" => "掛載容量 剩餘磁碟空間 檔案系統用量 disk usage capacity",
        "du" => {
            "資料夾 目錄占用空間 目錄佔用空間 目錄用量 資料夾大小 目錄大小 檔案實際用量 磁碟佔用量 佔了多少 占了多少 用了多少空間 allocated disk space directory size usage"
        }
        "directory_footprint_filtered" => {
            "依日期分析磁碟空間|很久沒修改的大檔案|舊檔案占用空間|大檔案占用|依修改日期統計資料夾|很久沒有修改|過期檔案|磁碟用量篩選|按大小篩選磁碟占用|old large files|disk usage by size and modification date|modified before|古いファイルの容量|오래된 파일 용량"
        }
        "directory_footprint" => {
            "磁碟共享區塊|獨占空間|shared extents|private bytes|逐層空間分析|磁碟空間分析|邏輯大小和磁碟占用差距|稀疏檔差距排行|資料夾配置差距|directory footprint|disk allocation difference|size on disk difference|ディスク使用量の差|디스크 할당 차이"
        }
        "directory_disk_usage" => {
            "一般檔案邏輯大小 稀疏檔案 磁碟占用排行 磁碟佔用排行 目錄用量排行 子目錄占用 子目錄佔用 最大的資料夾 哪些資料夾最占空間 哪些資料夾最佔空間 磁碟用量來源 directories subdirectories|logical vs allocated size|sparse file usage|largest directories|largest subdirectories|disk usage by directory|top disk usage|space hogs|rank disk usage"
        }
        "directory_empty_files" => "空檔案 零位元組檔案|尋找空檔案|find empty files|zero byte files|空のファイルを検索|빈 파일 찾기",
        "directory_empty_folders" => {
            "空資料夾 空目錄 空白資料夾|尋找空資料夾|找出空目錄|find empty folders|list empty directories|空のフォルダを検索|빈 폴더 찾기"
        }
        "directory_largest_files" => {
            "大型檔案 大檔案 最大的檔案 哪些檔案最佔空間 檔案占用空間排行 大きいファイル 대용량 파일|largest files|large files|biggest files|rank individual files by allocated disk bytes"
        }
        "directory_file_rankings" => "資料夾空間分析|directory space overview|依佔用大小分組|檔案大小分布|files by size range|ファイルサイズ別|파일 크기별|各類型大型檔案|依類型列出最大檔案|依修改時間列出大型檔案|largest files by type|largest files by age|種類別の大きいファイル|유형별 대용량 파일",
        "directory_file_types" => {
            "檔案類型占用空間 檔案類型用量 依副檔名分類 磁碟空間分類 依檔案類型統計 ファイルの種類別使用量 파일 유형별 사용량|disk usage by file type|storage breakdown by file type|allocated bytes by category"
        }
        "directory_file_ages" => {
            "檔案修改時間用量 舊檔案佔用空間 超過一年未修改的檔案 修改日期分組 更新日時別の使用量 수정 날짜별 저장 공간|disk usage by modification date|storage by file age|disk space occupied by old files"
        }
        "directory_duplicate_space" => {
            "重複檔案獨占空間 副本獨占容量 共同區塊 額外獨占空間|duplicate files private space|disk space used by duplicate copies|重複ファイルの専有容量|중복 파일 전용 공간"
        }
        "directory_duplicate_files_page" => {
            "重複檔案分頁 重複檔案摘要 不含檔名的副本統計|duplicate files summary|duplicate files next page|重複ファイルの概要|중복 파일 요약"
        }
        "directory_duplicate_files_by_size" => {
            "大型重複檔案 依大小找出副本 重複檔案大小範圍|find large duplicate files|duplicate files by size|サイズ別の重複ファイル|크기별 중복 파일"
        }
        "directory_duplicate_files" => {
            "重複檔案 相同內容的副本 搜尋重複文件 重複副本 同內容檔案 重複ファイル 중복 파일|find duplicate files|find identical files|duplicate content in a folder"
        }
        "mounted_volumes" => {
            "掛載位置 磁碟區 外接磁碟 外接硬碟 網路磁碟 網路磁碟機 已掛載磁碟 mounted volume external disk network drive SMB NFS マウント場所 네트워크드라이브"
        }
        "filesystem_inodes" => {
            "inode inodes 索引節點 可用索引節點 索引節點用量 檔案節點 磁碟有空間卻無法建立檔案"
        }
        "filesystem_capacity_for_path" => {
            "路徑剩餘空間 路徑可用空間 指定路徑容量 路徑索引節點 一般使用者可用空間 保留區塊 保留空間 一般帳號不可用空間 可用檔案節點 restricted space statvfs unprivileged reserved blocks available inodes for path"
        }
        "system_load" => "平均負載 系統負載 load averages uptime",
        "boot_status" => "開機耗時 開機多久 開機進桌面 開機至桌面 冷啟動速度 桌面啟動時間 桌面首幀 開機動畫時序 運作時間 核心清醒時間 休眠多久 boot time timing first frame bootstatus uptime suspend Vulkan 起動時間 가동 시간|比較重啟桌面耗時|首次桌面啟動|desktop startup|system startup|startup time|compare desktop restart times|first desktop startup",
        "clock_status" => {
            "時鐘同步 校時狀態 網路校時 時鐘偏移 時間誤差 時鐘飄移 時鐘漂移 時鐘來源 系統時間不準 clock synchronization clock drift clock offset NTP time sync clocksource adjtimex sta_unsync time_error 時刻同期 시간동기화"
        }
        "system_file_handles" => {
            "核心檔案表 全系統開檔數 系統開檔總數 系統開檔上限 系統檔案控制代碼 檔案句柄 系統檔案表耗盡 已配置檔案物件 systemwide allocated handles table exhaustion enfile fs.file-nr file-nr fs.file-max file-max"
        }
        "system_pressure" => {
            "psi stall stalls pressure runnable blocked scheduler runqueue procs_running procs_blocked 資源壓力 核心資源壓力 記憶體壓力 處理器壓力 磁碟壓力 資源等待 可執行工作 等待io的工作 阻塞工作 排程負載 Agent並行 Agent調度|agent dispatch|agent concurrency|Agent 並行上限|エージェント並列数|에이전트 동시 작업"
        }
        "memory_status" => {
            "暫存快取 記憶體磁碟 RAM Disk ramdisk ラムディスク 램디스크 記憶體狀態 記憶體用量 大頁面 巨大頁面 huge pages hugepages hugetlb 巨大ページ ヒュージページ 대용량 페이지 휴지 페이지 活動頁面 非活動頁面 匿名頁 檔案頁 active pages inactive pages anonymous pages file-backed pages アクティブページ 非アクティブページ 활성 페이지 비활성 페이지 可用記憶體 記憶體壓力 交換空間 RAM 用量 檔案快取 共享記憶體 核心快取 核心堆疊 頁表 鎖定記憶體 待寫回 寫回中 交換快取 kernel stacks page tables locked memory dirty pages writeback swap cache ページテーブル 書き戻し待ち 페이지 테이블 쓰기 대기 system memory usage memory pressure memory PSI memory swap usage file cache available RAM メモリ使用量 메모리 사용량"
        }
        "power_status" => "電池電量 充電狀態 外部供電 電源 充電器 battery charger AC power supply",
        "power_profile" => "電源模式 電源方案 省電模式 效能模式 平衡模式 韌體電源策略 CPU 調頻策略 power profile power mode energy mode CPU frequency governor platform profile|查詢當前電源模式|目前 CPU 調頻策略是什麼|which power profile is active|電源モード|省電力モード|전원 모드|절전 모드",
        "audio_devices" => "音訊裝置 音效裝置 輸入裝置 輸出裝置 收音裝置 聲卡 麥克風 喇叭 ALSA sound card audio input output playback capture endpoint HRTF 7.1 PCM 空間音訊 聲道 取樣率 音訊串流|查詢 HRTF 空間音訊與硬體聲道數|show HRTF audio channels and sample rate|列出目前可用的音訊裝置|list audio inputs and outputs|オーディオ入出力機器|오디오 입출력 장치",
        "battery_health" => "電池健康 電池壽命 最大容量 充滿時容量 設計容量 循環次數 剩餘續航 還能用多久 充滿時間 バッテリー 残り使用時間 満充電 배터리 남은 사용 시간 완전 충전 battery health wear maximum capacity cycle count runtime left time to empty time to full charging time",
        "df" | "lsblk" => "disk storage 磁碟 容量 空間 儲存",
        "ps" => "程序 行程 進程 process",
        "pgrep" => {
            "程序名稱 行程名稱 程序名稱查詢 查找程序 尋找程序 搜尋程序 查找行程 尋找行程 名稱找pid process lookup pgrep"
        }
        "process_status" => {
            "程序詳情 程序狀態 指定程序 指定行程 指定PID 父程序 執行緒數 執行緒數量 累積讀寫 累計讀寫 累積io 累計io 讀寫呼叫數 磁碟讀寫總量 儲存讀寫累計 累積缺頁 累計缺頁 缺頁次數 缺頁總數 已回收子程序的缺頁 累積分頁錯誤 ストレージの読み書き累計 ページフォールトの累計 pid ppid threads rchar wchar syscr syscw read_bytes write_bytes cancelled_write_bytes minflt majflt cminflt cmajflt cumulative lifetime faults|read and written|bytes read|bytes written|i/o 與缺頁|저장장치 읽기 쓰기 누계|페이지 폴트 누계"
        }
        "process_open_files" => {
            "程序開啟的檔案 程序開啟的文件 行程開啟的檔案 開啟哪些檔案 開啟的檔案描述元 程序描述元 lsof lsfd descriptors handles"
        }
        "process_file_descriptor" => {
            "檔案描述元詳情 描述元旗標 檔案位移 讀寫模式 FD資訊 ファイル記述子の詳細 파일 디스크립터 정보|file descriptor details|file descriptor flags|fdinfo|open file offset"
        }
        "file_users" => "誰開了這個檔案 哪個程序正在使用這個檔案 哪個程式佔用檔案 誰占用檔案 檔案使用中的程序 使用資料夾的程序 鎖住檔案的程序 使用中のファイル 파일을 사용 중인 프로세스|what process is using this file|who has this file open|file locksmith|fuser by path|find file users|file in use",
        "volume_users" => "誰在使用磁碟區 磁碟忙碌 無法卸載 哪個程序占用掛載點 退出磁碟時的使用者|processes using volume|busy mount|cannot unmount|fuser -m",
        "resolve_network_location" => "開啟網路資料夾|網路共用路徑|UNC 路徑|SMB 掛載位置|NFS 掛載位置|resolve mounted share|open smb folder|open nfs folder|Windows UNC path|共有フォルダのマウント場所|공유 폴더 마운트 위치",
        "process_locations" => {
            "程序執行檔路徑 行程執行檔路徑 程序工作目錄 行程工作目錄 執行檔位置 工作目錄 目前目錄 調查程序從哪裡啟動 process executable path binary location current working directory proc exe cwd"
        }
        "network_connections" => {
            "整台裝置的網路連線|目前 tcp udp 連線|全系統通訊端|目前有哪些連線|網路連線清單|active network connections|system-wide tcp udp endpoints|system wide tcp udp endpoints|現在のネットワーク接続一覧|현재 네트워크 연결 목록"
        }
        "process_sockets" => {
            "程序通訊端 程序網路連線 行程網路連線 pid通訊端 pid的tcp連線 pid的udp連線 pid的連線 pid目前連到 程序連到哪裡 程序socket 程序連線目的地 通訊端端點 本機端點 遠端端點 通訊端佇列 tcp通訊端 udp通訊端 unix通訊端 通訊端路徑 process sockets per-process tcp udp connections endpoints"
        }
        "process_deleted_files" => {
            "已刪除仍占空間 已刪除仍佔空間 已刪除但仍開啟 刪除後空間沒回來 刪除後未釋放空間 未連結檔案 已刪除檔案 解除連結 deleted unlinked lsof+L1"
        }
        "process_threads" => {
            "執行緒即時CPU使用率 執行緒負載 live thread cpu usage 執行緒累計CPU時間 執行緒排名 top threads by cpu time 執行緒列表 執行緒清單 列出執行緒 各執行緒 每個執行緒 等待位置 等待通道 執行緒狀態 執行緒名稱 threads pid tid lwp wchan"
        }
        "process_namespaces" => {
            "程序命名空間 程序名稱空間 容器命名空間 網路命名空間 掛載命名空間 命名空間編號 lsns namespaces pidns netns mountns"
        }
        "process_identity" => {
            "程序執行身分 程序有效UID 程序有效使用者 程序權限 行程權限 程序沙箱 沙箱狀態 程序補充群組 程序能力遮罩 有效能力 process credentials effective UID GID supplementary groups capability getpcaps capeff nonewprivs seccomp seccomp_filters"
        }
        "local_accounts" => "本機使用者與群組 本機帳號清單 附加群組 主要群組 群組成員 ローカルユーザーとグループ 로컬 사용자 및 그룹|local users and groups|local group membership|local user inventory",
        "process_cgroups" => {
            "程序所屬控制群組 行程所屬控制群組 程序控制群組 程序cgroup 程序資源群組 程序cgroup階層 cgroup membership control group hierarchy proc pid cgroup"
        }
        "process_cgroup_limits" => {
            "程序控制群組限制 群組資源限額 程序群組cpu額度 程序群組cpu限額 所在群組的cpu額度 cgroup資源限制 cpu與記憶體上限 cpu額度與記憶體上限 プロセスのcgroup制限 cpu割り当てとメモリ上限 프로세스제어그룹한도 cpu할당량과메모리한도 process pid cgroup quota|process cgroup limits|cpu quota for a specific pid|cgroup cpu quota for this process|cgroup cpu and memory limits"
        }
        "pidstat" => {
            "程序切換率 上下文切換率 執行緒切換 自願切換 非自願切換 上下文切換 排程切換 每秒切換 每秒缺頁 缺頁率 程序取樣 thread context switches voluntary involuntary per-process io i/o fault faults rate rates"
        }
        "kvm_status" => {
            "KVM 虛擬化能力 硬體虛擬化 硬體輔助虛擬化 虛擬機加速 虛擬化加速 虛擬機權限 KVM權限 軟體模擬 kvm virtualization acceleration hypervisor acceleration tcg virtual machine accelerator /dev/kvm"
        }
        "task_scheduling" => {
            "CPU親和性 親和性 核心限制 綁核 核心綁定 允許的核心 允許在哪些核心 允許的cpu cpu綁定 排程策略 排程政策 即時優先序 排程優先序 磁碟i/o優先序 i/o優先序 磁碟優先序 磁碟優先權 儲存排程類別 cpu affinity allowed cores cpu pinning scheduler scheduling policy realtime priority io i/o ioprio taskset chrt ionice renice schedstat 自願切換 非自願切換 上下文切換 上下文切換次數 自願切換次數 非自願切換次數 等待CPU時間 時間片數|context switches|runqueue wait|執行緒等待 CPU|コンテキストスイッチ|문맥 전환"
        }
        "rank_io_processes" => "邏輯讀寫排行|程序邏輯讀取量|程序邏輯寫入量|logical IO by process|top logical readers|プロセス別論理入出力|프로세스 논리 입출력|讀寫系統呼叫排行|誰讀寫最頻繁|top IO syscalls|磁碟讀取排行|磁碟寫入排行|哪個程序寫入最多|哪個程序讀取最多|top disk readers|top disk writers|ディスク書き込みランキング|ディスク読み込みランキング|디스크 쓰기 순위|디스크 읽기 순위",
        "top_io_processes" => {
            "程序磁碟讀寫 行程磁碟讀寫 程序io排行 行程io排行 磁碟讀寫排行 磁碟讀寫最多 磁碟讀寫速率排行 哪個程序正在讀寫磁碟 哪個程序在讀寫磁碟 哪個行程在讀寫磁碟 哪個行程正在讀寫磁碟 哪個程序正在用磁碟 哪個程序最吃磁碟 磁碟吞吐量排行 目前誰在寫磁碟 プロセス別ディスクi/o iotop top-io busiest writers readers disk io i/o|프로세스 디스크 i/o 순위"
        }
        "top_cpu_processes" => {
            "程序cpu 行程cpu 處理器用量排行 程序占用cpu 程序佔用cpu 程式吃cpu busiest processes top cpu usage"
        }
        "top_cpu_time_processes" => "累計CPU時間排行 累計處理器時間 累積CPU時間ランキング|累計 CPU 時間排行|哪個程序使用 CPU 時間最長|top processes by CPU time|total CPU time ranking|累積 CPU 時間ランキング|누적 CPU 시간 순위",
        "oldest_processes" => "最早啟動的程序|運行最久的程序|執行最久的行程|oldest processes|longest running processes|起動が最も古いプロセス|가장 오래된 프로세스",
        "newest_processes" => "最近啟動的程序|最新啟動的行程|剛啟動的程序|newest processes|recently started processes|最近起動したプロセス|최근 시작한 프로세스",
        "top_major_fault_processes" => "主要缺頁排行|重大缺頁排行|哪個程序主要缺頁最多|top processes by major page faults|most major faults|majflt ranking|メジャーページフォルトランキング|주요 페이지 폴트 순위",
        "top_minor_fault_processes" => "次要缺頁排行|輕微缺頁排行|哪個程序次要缺頁最多|top processes by minor page faults|most minor faults|minflt ranking|マイナーページフォルトランキング|경미한 페이지 폴트 순위",
        "top_virtual_processes" => "虛擬記憶體排行 虛擬位址空間排行|哪個程序的虛擬記憶體最大|top processes by virtual memory|largest virtual address space|virtual memory ranking|仮想メモリランキング|가상 메모리 순위",
        "top_thread_processes" => "執行緒數排行|哪個程序的執行緒最多|行程執行緒數量排行|top processes by thread count|most threads|スレッド数ランキング|스레드 수 순위",
        "top_memory_changes" => "記憶體增減|常駐記憶體變化|記憶體成長最快|哪個程序記憶體增加最多|RSS 變動|process RSS growth|memory changes by process|メモリ増減|메모리 증감",
        "top_memory_processes" => {
            "程序記憶體 記憶體最多 記憶體排行 行程記憶體 memory rss processes"
        }
        "process_tree_memory" => "程序樹記憶體|子程序記憶體合計|整棵程序樹分攤記憶體|Chrome 分攤記憶體|WebView PSS|process tree memory|PSS by process tree|プロセスツリーのメモリ|프로세스 트리 메모리",
        "process_memory" => {
            "程序記憶體分類 行程記憶體分類 記憶體分類 記憶體分攤 私有常駐記憶體 頁表用量 鎖定記憶體 虛擬記憶體 vmpte vmlck vmsize 私有髒頁 共享髒頁 私有頁 共享頁 匿名記憶體 分攤記憶體 pss smaps rollup dirty breakdown"
        }
        "process_memory_maps" => {
            "記憶體映射 記憶體對映 虛擬位址區段 程序映射 行程映射 映射檔案 記憶體映射來源 pmap vmmap virtual memory map mapping mappings process memory ranges メモリマッピング 메모리 매핑"
        }
        "process_gpu" => {
            "程序GPU 行程GPU 程序顯示卡 程序顯卡 GPU用量 顯示卡使用率 顯卡使用率 顯示記憶體 顯存 每程序GPU 程序顯存 硬體加速 繪圖引擎 Vulkan CUDA NVIDIA 運算記憶體 GPU engine process gpu per-process vram drm fdinfo kgsl hardware acceleration graphics engine"
        }
        "gpu_activity" => "顯卡負載取樣|哪張顯卡正在工作|GPU 使用率峰值|GPU activity|busiest GPU|peak GPU usage|GPU 負荷のピーク|GPU 최대 사용률",
        "gpu_adapter_status" => "指定顯卡 單卡顯存 指定GPU 顯卡驗收|GPU by PCI address|single GPU VRAM|GPU ID 指定|특정 GPU",
        "gpu_status" => {
            "剩餘顯存 可用顯存 顯存剩餘 顯存可用 空きVRAM 남은VRAM 整機 GPU 主機 GPU 顯示卡清單 GPU 裝置 顯示卡型號 顯卡使用率 VRAM 顯存用量 GPU 溫度 顯示卡時脈 host GPU adapters system graphics cards device utilization dedicated memory VRAM GTT GPU temperature graphics driver GPU全体 그래픽 카드 목록|free VRAM|available VRAM|VRAM remaining|空き VRAM|남은 VRAM"
        }
        "process_search" => {
            "依程序群組搜尋程序 依名稱搜尋程序 搜尋行程名稱 查詢直接子程序 父程序編號 依缺頁次數搜尋程序 主要缺頁次數 次要缺頁次數|依工作階段搜尋程序|processes by process group|processes by session ID|PGID SID|プロセスグループで検索|세션별 프로세스 검색|processes by page faults|major page faults|minor page faults|ページフォルトでプロセス検索|페이지 폴트로 프로세스 검색|依優先權搜尋程序|低優先權程序|高優先權程序|依 Nice 值篩選|processes by nice value|low priority processes|優先度でプロセス検索|우선순위로 프로세스 검색|依啟動時間搜尋程序|執行超過一小時的程序|記憶體超過 1 GiB 的程序|processes older than|依執行時間篩選程序|長時間執行的程序|process age|filter processes by age|プロセス経過時間|프로세스 경과 시간|依資源篩選程序|依記憶體範圍搜尋程序|CPU 使用率上限|processes by memory range|process CPU threshold|常駐記憶體門檻|累計 CPU 時間|process resource thresholds|processes by RSS|CPU time filter|プロセスの負荷で検索|프로세스 자원 필터|find process by name|search processes by PID|ppid|プロセス名で検索|프로세스 이름 검색"
        }
        "process_by_uid" => {
            "依使用者篩選程序 有效UID 程序擁有者|processes by user|processes by effective uid|ユーザー別プロセス|사용자별 프로세스"
        }
        "process_states" => {
            "依狀態篩選程序 程序狀態統計 殭屍程序 僵屍行程 不可中斷等待 已停止的程序 睡眠中的程序|process state counts|list zombie processes|uninterruptible sleep|ゾンビプロセス一覧|좀비 프로세스 목록"
        }
        "process_tree" => {
            "程序樹 行程樹 祖先程序 祖先行程 子孫程序 子孫行程 子程序樹 子行程樹 所有子程序 所有子行程 子程序 子行程 父程序鏈 父行程鏈 子孫 祖先 descendants descendant ancestors ancestor children grandchildren ancestry lineage pstree tree"
        }
        "process_limits" => {
            "程序資源限制 程序資源上限 軟限制 硬限制 檔案描述元上限 開檔上限 堆疊上限 soft hard resource limits prlimit ulimit nofile"
        }
        "cpuinfo" | "lscpu" => "cpu 處理器 核心數",
        "findmnt" => "掛載 掛載點 根檔案系統 mount mounts filesystem",
        "mount_policy" => {
            "唯讀掛載 唯讀檔案系統 檔案系統唯讀 掛載唯讀 掛載傳播 掛載傳遞 共享掛載 私有掛載 綁定掛載 超級區塊 底層唯讀 erofs read-only readonly superblock propagation unbindable rshared rslave rprivate mount-policy"
        }
        "ext4_copy_help" => {
            "離線映像 稀疏副本 映像精簡 複製映像 ext4 稀疏映像 建立稀疏副本 精簡設定碟 sparse image copy compact clone offline ext4 agenticos-ext4-copy"
        }
        "mount_for_path" => {
            "路徑的掛載點 路徑所在掛載點 路徑所在分割區 所在檔案系統 路徑屬於哪個磁碟 檔案所在磁碟 所在掛載點 containing mountpoint path"
        }
        "host_file_stat" => {
            "檔案屬性 檔案權限 檔案大小 檔案擁有者 檔案所有者 檔案修改時間 最後修改時間 檔案中繼資料 符號連結屬性 metadata permissions ownership mtime lstat stat"
        }
        "host_file_selection_info" => {
            "選取摘要 多選摘要 批次檔案資訊 檔案大小合計 多個檔案的大小合計 多個檔案磁碟占用 選択ファイルの合計サイズ 선택한 파일 크기 합계|file selection summary|combined size of these files|total size of selected files"
        }
        "uart_open" => "UART 開啟串列埠工具|開啟 UART|授權連線|open UART|open serial monitor|シリアルモニターを開く|직렬 모니터 열기",
        "uart_selftest" => "UART 虛擬迴路測試|串列埠自測|UART 自測|serial loopback test|loopback|ループバックテスト|루프백 테스트",
        "uart_ports" => "UART 串列埠 串口 序列埠 USB 轉串列|串列埠權限|USB 串列埠識別|serial port permissions|serial ports|シリアルポート|직렬 포트",
        "host_trash_search" => "搜尋垃圾桶 回收桶搜尋 在垃圾桶找 已刪除檔案 原始路徑 檔名 刪除日期 移入日期 垃圾桶篩選|deleted date|search trash|find in recycle bin|ゴミ箱を検索|휴지통 검색",
        "host_trash_items" => "垃圾桶 清單 回收桶 資源回收筒 已刪除檔案 回收站 原始位置 ゴミ箱 ごみ箱 휴지통 trash recycle bin deleted files restore original path",
        "readlink" => "讀取符號連結 符號連結目標 讀取連結目標 symlink target",
        "realpath" => "解析實際路徑 標準絕對路徑 真實路徑 canonical path",
        "namei" => {
            "路徑逐層權限 路徑每層權限 路徑哪一層不存在 路徑元件 路徑解構 父目錄權限 斷掉的符號連結 path components parent directory permissions broken symlink"
        }
        "getfacl" => {
            "檔案存取控制清單 存取控制清單 檔案acl 預設acl acl遮罩 acl權限 acl facl access control list effective permissions default"
        }
        "lslocks" => {
            "檔案鎖定 檔案鎖 檔案鎖持有者 檔案鎖等待者 鎖住檔案 鎖住檔案的程序 flock locks blockers"
        }
        "jq" => "json 格式化 排版 結構化資料",
        "list_hardware" => {
            "硬體 設備 裝置 驅動 韌體 型號 版本 匯流排 hardware devices drivers firmware peripherals chipset pci usb ハードウェア デバイス ドライバ 하드웨어 장치 드라이버"
        }
        "uptime" => "開機時間 運作時間",
        "vault_entries" => "憑證金庫 金庫項目 金庫清單 授權項目 credential vault list aliases",
        "vault_check" => "憑證金庫 金庫連線 驗證金庫連線 代用憑證 授權連線 credential vault check connection",
        "vault_request" => "憑證金庫 請求憑證 輸入帳密 輸入密碼 輸入金鑰 請使用者輸入 需要登入 open credential vault request password key credentials",
        "local_time" => "date time 日期 時間 時鐘",
        "chat_web_status" => "網頁對話狀態|對話網頁網址|本站 HTTP HTTPS 開關|開機啟用|web chat service status|web chat URL|ウェブチャットの状態|웹 대화 상태",
        "local_ai_pool_status" => "顯存不足|顯存調度|可用顯存|GPU 記憶體不足|low VRAM|GPU out of memory|常駐模型|已載入模型|模型池狀態|推論忙碌|loaded models|model pool status|常駐モデル|로드된 모델",
        "local_ai_pool_release" => "顯存不足|釋放 GPU 記憶體|low VRAM|GPU out of memory|卸載閒置模型|釋放顯存|卸載模型|unload idle model|free VRAM|モデルをアンロード|모델 언로드",
        "local_ai_tokens" => "本地模型分詞 切詞 還原文字 上下文預算 對話模板 工具規格 chat template prompt budget token數量 tokenizer tokenize detokenize count tokens context window",
        "local_ai_api_load" => "對外API忙碌 本地模型負載 推論請求耗時 推論失敗次數 API忙碌拒絕 gateway busy inference metrics provider load 429 API負載",
        "local_ai_status" => "本地AI 本地模型 推論服務 推論後端 顯示卡加速 cuda vulkan rocm cpu 로컬 추론 ローカル推論|inference backend|本地 AI 使用|local AI backend",
        "local_ai_performance" => "本地AI 推論效能 推論速度 首段文字延遲 生成速度 每秒token tokens per second ローカル推論速度 로컬 추론 속도",
        "list_tool_results" => "待處理工具 工具紀錄 工具耗時 工具失敗次數 工具紀錄摘要 歷史工具結果 前次工具結果 先前查詢紀錄 工具執行紀錄|重試已成功的工具|已恢復的操作|recovered operations|再試行で成功した操作|재시도로 복구된 작업|未解決操作|unresolved operations|未解決の操作|미해결 작업|tool history summary|previous tool results|tool history",
        "search_tool_result" => "工具輸出搜尋 搜尋工具輸出 搜尋工具結果 工具結果內找字 工具結果關鍵字|從尾端搜尋工具結果|工具輸出最後一次出現|search tool output backwards|last occurrence in tool output|search within tool output|find text in tool result",
        "read_tool_result_field_page" => "分頁讀取工具結果欄位|工具輸出長欄位|page large tool result field|ツール結果フィールドのページ|도구 결과 필드 페이지",
        "read_tool_result_field" => "讀取工具結果JSON欄位 工具結果欄位 工具輸出欄位 讀取JSON欄位 JSON指標 已存工具欄位 extract JSON field from tool result inspect result JSON pointer",
        "transform_tool_result" => "工具結果備選欄位|fallback tool result fields|ツール結果の代替フィールド|도구 결과 대체 필드|彙整多筆工具結果|合併多次量測|collect tool results|ツール結果の集約|도구 결과 모으기|串接工具結果分頁|append tool result pages|ツール結果のページ連結|도구 결과 페이지 연결|工具結果依欄位去重|dedup tool results|ツール結果の重複削除|도구 결과 중복 제거|工具結果逐行清單|工具結果單欄取值|pluck tool results|ツール結果の列抽出|도구 결과 열 추출|工具結果批次取欄|工具結果分組計數|group tool results|ツール結果のグループ集計|도구 결과 그룹별 집계|工具結果分組排名|各組前幾名|top rows per group|グループ別順位|그룹별 순위|工具結果排名|工具結果前幾名|rank tool results|top JSON rows|ツール結果の順位|도구 결과 순위|篩選工具結果|篩選 JSON 陣列|filter tool results|filter JSON rows|ツール結果を絞り込む|도구 결과 필터링|比對工具輸出文字|套用工具結果差異|合併兩份工具結果|join tool results|diff tool outputs|工具結果最後幾筆|截取 JSON 陣列|slice JSON array|tail tool output|JSON 配列の末尾|JSON 배열 마지막 항목|擷取巢狀 JSON 陣列|extract nested JSON arrays|JSONL 展開陣列|擷取 JSON 陣列欄位|JSONL 取欄|project JSON array fields|extract JSONL fields|JSON 配列の列抽出|JSON 배열 필드 추출|轉換工具結果|擷取工具輸出指定行|工具結果關鍵字前後文|extract lines from tool output|tool result matching lines with context|ツール出力から行を抽出|도구 출력 줄 추출|串接工具結果|處理上一步輸出|工具結果雜湊|transform tool result|pipe previous tool output|ツール結果を変換|도구 결과 변환",
        "compare_tool_records" => "依識別欄位比對工具結果|複合鍵比對工具結果|compare tool results by composite key|依 ID 比對工具結果|比對重新排序的清單|compare tool results by key|ツール結果をキーで比較|도구 결과 키 비교",
        "compare_tool_results" => "比對工具結果|比較兩次工具執行的差異|比對診斷讀值|compare tool results|diff previous tool outputs|ツール結果を比較|도구 결과 비교",
        "find_tool_results" => "跨工具結果搜尋 從所有工具輸出找字 找哪個工具回傳 歷史工具輸出內容 對話的工具輸出搜尋|search across tool outputs|find which tool returned|search saved tool outputs",
        "find_tool_results_by_field" => "依 JSON 欄位搜尋工具歷史|以欄位值篩選工具紀錄|工具紀錄數值門檻|搜尋工具結果欄位包含|tool history numeric threshold|ツール履歴の数値条件|도구 기록 숫자 조건|查工具結果欄位是否存在|search tool history by json field|filter saved tool results by field value|JSON フィールドでツール履歴を検索|JSON 필드로 도구 기록 검색",
        "read_conversation" => "先前對話 舊訊息 歷史對話 較早訊息 找回之前說過的內容 earlier messages previous conversation history",
        "design_app" | "build_native_app" => "設計 開發 編譯 應用程式 build app",
        "describe_app" => "應用程式動作 檢視應用程式欄位 app actions app fields アプリ操作 앱 동작",
        "read_app_field" => "讀取應用程式欄位 讀取記事本 read notebook entries アプリ項目 읽기",
        "invoke_app_action" => "執行應用程式動作 新增記事 計數器加一 save note increment counter アプリ操作 실행",
        "install_app" => "安裝",
        "uninstall_app" => "卸載 解除安裝 uninstall アンインストール",
        "list_apps" => "應用程式 程式庫",
        "search_apps" => "應用程式庫 搜尋應用程式 尋找程式 已安裝 可安裝 套件名稱 套件識別碼 app catalog installed applications find app package アプリ検索 앱 검색",
        "set_language" => "語言 語系 language locale",
        "ls" | "cat" => "檔案 目錄 檔案系統",
        _ => "",
    }
}

// 每個工具只記錄別名前綴，不保存查詢、分數或權限。碰撞時仍走完整比對。
// 以 UTF-8 前三個位元組涵蓋常見中日韓字，短別名則使用全部位元組。
#[derive(Clone, Default)]
pub(super) struct AliasFilter([u64; 4]);

impl AliasFilter {
    fn add(&mut self, text: &[u8]) {
        let code = match text {
            [a, b, c, ..] => (*a as u32) << 16 | (*b as u32) << 8 | *c as u32,
            [a, b] => (*a as u32) << 8 | *b as u32,
            [a] => *a as u32,
            [] => return,
        };
        let bit = (code.wrapping_mul(0x9e37_79b1) >> 24) as usize;
        self.0[bit / 64] |= 1 << (bit % 64);
    }

    fn query(text: &str, compact: Option<&str>) -> Self {
        let mut filter = Self::default();
        // 詞組按原有空白比對，混合語言的獨立關鍵字則可能跨過空白。
        let joined = compact.filter(|&value| value != text);
        for input in std::iter::once(text).chain(joined) {
            for (at, _) in input.char_indices() {
                let bytes = &input.as_bytes()[at..];
                filter.add(bytes);
                // 短於三個位元組的別名必須結束在字元邊界。
                for n in 1..bytes.len().min(3) {
                    if input.is_char_boundary(at + n) {
                        filter.add(&bytes[..n]);
                    }
                }
            }
        }
        filter
    }

    fn intersects(&self, other: &Self) -> bool {
        self.0.iter().zip(&other.0).any(|(a, b)| a & b != 0)
    }
}

// 首次評分同時建立索引，後續查詢只讀取已完整建立的位元表。
fn normalized_alias<'a>(text: &'a str, buffer: &'a mut String, building: &mut Option<AliasFilter>) -> &'a str {
    let normalized = if text.bytes().any(|b| b.is_ascii_uppercase()) {
        buffer.clear();
        buffer.push_str(text);
        buffer.make_ascii_lowercase();
        buffer.as_str()
    } else {
        text
    };
    if let Some(filter) = building {
        filter.add(normalized.as_bytes());
    }
    normalized
}

fn is_keyword(word: &str) -> bool {
    word.len() > 2
        && !matches!(
            word,
            "the" | "and" | "for" | "with" | "use" | "this" | "what" | "please" | "from"
        )
}

fn description_terms(description: &str) -> Box<str> {
    let normalized = description.to_ascii_lowercase();
    // 查詢描述時只用英文及數字詞。保留各詞一次，使用一段緊密的字串保存。
    let mut terms = normalized
        .split(|c: char| !c.is_alphanumeric())
        .filter(|word| word.is_ascii() && is_keyword(word))
        .collect::<Vec<_>>();
    terms.sort_unstable();
    terms.dedup();
    terms.join(" ").into_boxed_str()
}

fn description_matches(terms: &str, keywords: &BTreeSet<&str>) -> usize {
    let mut terms = terms.split_ascii_whitespace().peekable();
    keywords
        .iter()
        .filter(|&&word| {
            while terms.next_if(|&term| term < word).is_some() {}
            terms.next_if_eq(&word).is_some()
        })
        .count()
}

fn contains_phrase(query: &str, phrase: &str) -> bool {
    query.match_indices(phrase).any(|(start, _)| {
        let bytes = query.as_bytes();
        (start == 0 || !bytes[start - 1].is_ascii_alphanumeric())
            && bytes
                .get(start + phrase.len())
                .is_none_or(|byte| !byte.is_ascii_alphanumeric())
    })
}

// 以連續三字查找無空白分詞的描述。限制查詢片段數，每個片段只計一次。
fn description_phrases(query: &str) -> BTreeSet<&str> {
    fn cjk(c: char) -> bool {
        matches!(c, '㐀'..='䶿' | '一'..='鿿' | 'ぁ'..='ヿ' | '가'..='힣')
    }
    let mut phrases = BTreeSet::new();
    for run in query.split(|c| !cjk(c)) {
        if run.len() == 6 && run == query.trim() {
            phrases.insert(run);
        }
        // 上述字元在 UTF-8 都佔三個位元組。
        for start in (0..run.len()).step_by(3) {
            let Some(part) = run.get(start..start + 9) else { break };
            phrases.insert(part);
            if phrases.len() == 32 {
                return phrases;
            }
        }
    }
    phrases
}

pub(super) fn search<'a>(
    tools: impl IntoIterator<Item = &'a Tool>,
    query: &str,
    limit: usize,
    mut available: impl FnMut(&Tool) -> bool,
) -> Vec<&'a Tool> {
    let (scope, query) = scope(query);
    // 貼上或語音輸入可能夾帶換行、定位字元與全形空白，詞組仍須依序完整出現。
    let bounded = query.chars().take(4096).collect::<String>().to_lowercase();
    let q = bounded.split_whitespace().collect::<Vec<_>>().join(" ");
    // 工具識別碼必須以英文字母起首，所有搜尋詞也都含有字母或數字。
    if limit == 0 || !q.chars().any(char::is_alphanumeric) {
        return Vec::new();
    }
    if let Some((ns, name)) = qualified(q.trim()) {
        // 完整識別碼只查該工具。不存在或不可用時由呼叫端提供目錄提示。
        return tools
            .into_iter()
            .filter(|t| scope.is_none_or(|s| s == ns) && t.namespace == ns && t.name == name)
            .filter(|t| available(t))
            .take(1)
            .collect();
    }
    let compact =
        (!q.is_ascii()).then(|| q.chars().filter(|c| !c.is_whitespace()).collect::<String>());
    let words: BTreeSet<_> = q
        .split(|c: char| !c.is_alphanumeric() || !c.is_ascii())
        .filter(|s| !s.is_empty())
        .collect();
    let names: BTreeSet<_> = q
        .split(|c: char| !(c.is_ascii_alphanumeric() || c == '_'))
        .filter(|s| !s.is_empty())
        // 保留 sysctl 名稱與檔名中的標點，讓別名能精確比對完整的識別碼。
        .chain(
            q.split(|c: char| !(c.is_ascii_alphanumeric() || matches!(c, '_' | '-' | '.')))
                .map(|s| s.trim_matches('.'))
                .filter(|s| s.contains(['-', '.'])),
        )
        // 保留條件的完整鍵值，避免 perm:readonly 只命中一般的 readonly。
        .chain(
            q.split(|c: char| !(c.is_ascii_alphanumeric() || matches!(c, '_' | '-' | ':')))
                .filter(|s| s.contains(':')),
        )
        // 同時保留 I/O 等含斜線的術語，以及路徑內本來就可查找的檔名。
        .chain(
            q.split(|c: char| !(c.is_ascii_alphanumeric() || c == '/'))
                .filter(|s| s.contains('/')),
        )
        .collect();
    let qualified: BTreeSet<_> = q
        .split(|c: char| !(c.is_ascii_alphanumeric() || matches!(c, '_' | '.' | '-')))
        .filter_map(|part| self::qualified(part.trim_matches('.')))
        .collect();
    let words_as_id = q.split_whitespace().collect::<Vec<_>>().join("_");
    let exact = q.trim();
    let keywords: BTreeSet<_> = words
        .iter()
        .copied()
        .filter(|w| is_keyword(w))
        .collect();
    let phrases = description_phrases(&q);
    let compact_query = compact.as_deref().unwrap_or(&q);
    let (file_tool, has_filter) = context::file_query(&q, compact_query);
    // 複合條件已指明檔案查詢語法，優先於 grep 或 sort 等單一指令名。
    let intent = context::preferred_tool(&q, compact_query).or(if has_filter { file_tool } else { None });
    let mut scores = Vec::new();
    let mut spans = Vec::new();
    let mut matched_ascii = Vec::new();
    let mut alias_buffer = String::new();
    let prefixes = AliasFilter::query(&q, compact.as_deref());
    for t in tools {
        if scope.is_some_and(|ns| t.namespace != ns) {
            continue;
        }
        let mut score = 0;
        let mut longest_alias = 0;
        let named = qualified.contains(&(t.namespace, t.name.as_str()));
        // 查詢有明確對應的唯讀工具時，不能因為工具被停用而退回相似的寫入操作。
        // 保留明確指定的工具名稱，搜尋結果仍須通過目錄權限檢查。
        let explicit_id = intent.is_some() && t.name.contains('_') && names.contains(t.name.as_str());
        if !named && !explicit_id {
            match intent {
                Some("file_manager_tabs" | "file_closed_tabs" | "terminal_tabs" | "terminal_reopen_status"
                    | "office_read" | "spreadsheet_read" | "host_rename_preview" | "host_rename_undo_status" | "host_rename_redo_status")
                    if t.namespace != "cli" || intent != Some(t.name.as_str()) => continue,
                Some("file_reopen_tab") if t.namespace == "cli" && t.name == "file_close_tab" => continue,
                _ => {}
            }
        }
        if exact == t.name || named {
            score += 100;
        }
        if names.contains(t.name.as_str()) {
            score += 50;
        } else if t.name.contains('_') && contains_phrase(&words_as_id, &t.name) {
            // 連續輸入完整工具名稱的各詞時，優先於分散命中的一般用途詞。
            score += 10 * t.name.split('_').count();
        }
        spans.clear();
        matched_ascii.clear();
        // 詞組用「|」區隔，保留完整語意。只計一次最具體的詞組命中。
        let index = t.alias_filter.get();
        let mut building = index.is_none().then(AliasFilter::default);
        let mut entries = if index.is_some_and(|known| !known.intersects(&prefixes)) {
            ""
        } else {
            aliases(&t.name)
        }
        .split('|');
        for alias in entries.next().unwrap_or_default().split_whitespace() {
            // 英文關鍵字和中英混合別名均與查詢使用相同的大小寫規則。
            let alias = normalized_alias(alias, &mut alias_buffer, &mut building);
            if alias.is_ascii() {
                // 借用查詢中的詞，避免儲存重複使用的別名緩衝區。
                if let Some(&matched) = words.get(alias).or_else(|| names.get(alias))
                    && !matched_ascii.contains(&matched)
                {
                    matched_ascii.push(matched);
                    score += 10;
                    longest_alias = longest_alias.max(alias.len());
                }
            } else if let Some(compact) = &compact {
                let Some(start) = compact.find(alias) else { continue };
                // 完整用途（例如「IP丟棄」）優先於其中單獨出現的工具名稱（ip）。
                if compact == alias {
                    score += 50;
                }
                // 同一次提及的「掛載點」與「掛載」只算一次，保留涵蓋範圍較大的詞。
                let end = start + alias.len();
                if !spans.iter().any(|&(a, b)| a <= start && b >= end) {
                    spans.retain(|&(a, b)| !(start <= a && end >= b));
                    spans.push((start, end));
                    longest_alias = longest_alias.max(alias.chars().count());
                }
            }
        }
        if let Some(phrase) = entries
            .filter(|phrase| {
                let phrase = normalized_alias(phrase, &mut alias_buffer, &mut building);
                !phrase.is_empty() && contains_phrase(&q, phrase)
            })
            .max_by_key(|phrase| phrase.len())
        {
            // 完整多詞用途比其中單一指令名稱更明確，仍保留完整工具識別碼的優先權。
            let terms = phrase.split_ascii_whitespace().count();
            if terms > 1 && exact.eq_ignore_ascii_case(phrase) {
                score += 50;
            }
            score += 10 * terms;
            longest_alias = longest_alias.max(phrase.len());
        }
        if let Some(filter) = building {
            let _ = t.alias_filter.set(filter);
        }
        score += 10 * spans.len();
        // 低於直接點名工具的 50 分，不影響完整識別碼或權限篩選。
        if file_tool == Some(t.name.as_str()) || context::matches(&t.name, &q, compact_query) {
            score += 40;
        }
        let description_matches = if keywords.is_empty() {
            0
        } else {
            let terms = t.description_terms.get_or_init(|| description_terms(&t.description));
            description_matches(terms, &keywords)
        };
        let description_matches = description_matches + phrases.iter()
            .filter(|&&part| t.description.contains(part)).count();
        // 一般動詞（如 sort）也可能是指令名。只有完整命名空間或複合識別碼優先於用途判定。
        let preferred = t.namespace == "cli" && intent == Some(t.name.as_str());
        if preferred || score > 0 || description_matches > 0 {
            scores.push((
                // 名稱及別名命中相同時，較具體的別名優先，描述中的通用字詞最後比較。
                std::cmp::Reverse((named, explicit_id, preferred, score, longest_alias, description_matches)),
                t.name.as_str(),
                t,
            ));
        }
    }
    scores.sort_by_key(|(score, name, tool)| (*score, *name, tool.namespace));
    // 先對用途排序，再查主機是否提供該工具。缺少的工具不占搜尋名額。
    scores
        .into_iter()
        .map(|(_, _, t)| t)
        .filter(|t| available(t))
        .take(limit)
        .collect()
}

// 依工具宣告的參數篩選。只有明列的選項才能證明支援指定值。
pub(super) fn filter_query(text: &str) -> bool {
    text.get(..3).is_some_and(|prefix| prefix.eq_ignore_ascii_case("is:"))
        || text.get(..6).is_some_and(|prefix| prefix.eq_ignore_ascii_case("param:"))
        || text.get(..7).is_some_and(|prefix| prefix.eq_ignore_ascii_case("inputs:"))
        || text.get(..8).is_some_and(|prefix| prefix.eq_ignore_ascii_case("exclude:"))
        || text.get(..5).is_some_and(|prefix| prefix.eq_ignore_ascii_case("args:") || prefix.eq_ignore_ascii_case("name:"))
}

pub(super) fn transformable(tool: &Tool) -> bool {
    tool.namespace == "cli" && cli::plan_diagnostic(tool.name())
}

#[derive(Clone, Copy)]
enum ToolKind {
    Checkable,
    Transformable,
    Core,
}

#[derive(Default)]
struct CatalogFilters<'a> {
    kind: Option<ToolKind>,
    app: Option<&'a str>,
    names: Vec<&'a str>,
    excluded: Vec<&'a str>,
    fields: Vec<(&'a str, Option<&'a str>)>,
    exact_count: Option<usize>,
    inputs: BTreeMap<&'a str, Option<&'a str>>,
}

fn name_matches(name: &str, patterns: &[&str]) -> bool {
    patterns.iter().any(|pattern| match pattern.split_once('*') {
        None => name.eq_ignore_ascii_case(pattern),
        Some((left, right)) => name.len() >= left.len() + right.len()
            && name.get(..left.len()).is_some_and(|s| s.eq_ignore_ascii_case(left))
            && name.get(name.len()-right.len()..).is_some_and(|s| s.eq_ignore_ascii_case(right)),
    })
}

impl CatalogFilters<'_> {
    fn matches(&self, tool: &Tool) -> bool {
        match self.kind {
            Some(ToolKind::Checkable) if tool.namespace != "cli" || cli::calculation(tool.name()).is_none() => return false,
            Some(ToolKind::Transformable) if !transformable(tool) => return false,
            Some(ToolKind::Core) if !core(tool.namespace, tool.name()) => return false,
            _ => {}
        }
        // 在同一次目錄走訪中取聯集，重疊的名稱不會重複佔用分頁。
        if (!self.names.is_empty() && !name_matches(tool.name(), &self.names))
            || name_matches(tool.name(), &self.excluded)
        {
            return false;
        }
        // 只檢查工具實際需要的欄位，不讓無參數工具佔滿結果。
        if !self.inputs.is_empty() && (tool.params.is_empty()
            || tool.params.len() > self.inputs.len()
            || !tool.params.iter().all(|(key, choices)| {
                self.inputs.get(key.as_str()).is_some_and(|value| {
                    value.is_none_or(|v| choices.iter().any(|choice| choice == v))
                })
            }))
        {
            return false;
        }
        // args: 中的名稱不重複且皆須存在，因此筆數相等即可排除其他必要參數。
        self.exact_count.is_none_or(|count| tool.params.len() == count)
            && self.fields.iter().all(|&(key, value)| {
                if let ("*", Some(option)) = (key, value) {
                    tool.params.values().flatten().any(|choice| choice == option)
                } else {
                    tool.params.get(key).is_some_and(|choices| {
                        value.is_none_or(|v| choices.iter().any(|choice| choice == v))
                    })
                }
            })
    }
}

fn catalog_filters(mut text: &str) -> Option<(CatalogFilters<'_>, &str)> {
    let mut filters = CatalogFilters::default();
    loop {
        if let Some(input) = app_query(text) {
            if filters.app.is_some() {
                return None;
            }
            let (id, rest) = apps::split(input)?;
            filters.app = Some(id);
            text = rest;
            continue;
        }
        if !filter_query(text) {
            break;
        }
        let (prefix, rest) = text.split_once(':')?;
        let end = rest.find(char::is_whitespace).unwrap_or(rest.len());
        let field = &rest[..end];
        if prefix.eq_ignore_ascii_case("is") {
            if filters.kind.is_some() {
                return None;
            }
            filters.kind = Some(if field.eq_ignore_ascii_case("transformable") {
                ToolKind::Transformable
            } else if field.eq_ignore_ascii_case("checkable") {
                ToolKind::Checkable
            } else if field.eq_ignore_ascii_case("core") {
                ToolKind::Core
            } else {
                return None;
            });
            text = rest[end..].trim_start();
            continue;
        }
        let exclude = prefix.eq_ignore_ascii_case("exclude");
        if exclude || prefix.eq_ignore_ascii_case("name") {
            let patterns = if exclude { &mut filters.excluded } else { &mut filters.names };
            if !patterns.is_empty() {
                return None;
            }
            for pattern in field.split(',') {
                if patterns.len() == 16 || pattern.is_empty() || pattern == "*"
                    || pattern.len() > 160 || pattern.matches('*').count() > 1
                    || !pattern.bytes().all(|b| b.is_ascii_alphanumeric() || b"_.-*".contains(&b)) {
                    return None;
                }
                patterns.push(pattern);
            }
            text = rest[end..].trim_start();
            continue;
        }
        let exact = prefix.eq_ignore_ascii_case("args");
        let inputs = prefix.eq_ignore_ascii_case("inputs");
        if (exact && filters.exact_count.is_some()) || (inputs && !filters.inputs.is_empty()) {
            return None;
        }
        let mut names = BTreeSet::new();
        if exact && field == "()" {
            filters.exact_count = Some(0);
        } else {
            // param: 的值可含逗號，args: 和 inputs: 使用逗號分隔欄位。
            for part in field.splitn(if exact || inputs { usize::MAX } else { 1 }, ',') {
                let (key, value) = part.split_once('=').map_or((part, None), |(k, v)| (k, Some(v)));
                if key.is_empty() || value == Some("") || (key == "*" && value.is_none())
                    || (exact && (key == "*" || !names.insert(key))) {
                    return None;
                }
                if inputs {
                    if filters.inputs.len() >= 64 || !key.bytes().all(|b| b.is_ascii_alphanumeric() || b"_.-".contains(&b))
                        || filters.inputs.insert(key, value).is_some()
                    {
                        return None;
                    }
                } else {
                    filters.fields.push((key, value));
                }
            }
            if exact {
                filters.exact_count = Some(names.len());
            }
        }
        text = rest[end..].trim_start();
    }
    Some((filters, text))
}

// 清單標記只在行首解析，保留項目內的原始識別碼、路徑與數字。
fn list_item(line: &str) -> Option<&str> {
    let spaced = |s: &str| s.starts_with(char::is_whitespace);
    if let Some(rest) = line.strip_prefix(['-', '*', '+', '•', '・']) {
        return spaced(rest).then_some(rest.trim_start());
    }
    let (body, closing) = match line.chars().next()? {
        '(' => (&line[1..], Some(')')),
        '（' => (&line['（'.len_utf8()..], Some('）')),
        _ => (line, None),
    };
    let digits = body.trim_start_matches(|c: char| c.is_ascii_digit() || ('０'..='９').contains(&c));
    let chinese = digits.len() == body.len();
    let rest = if chinese {
        body.strip_prefix(['一','二','三','四','五','六','七','八','九','十'])?
    } else {
        if body[..body.len() - digits.len()].chars().count() > 2 {
            return None;
        }
        digits
    };
    if let Some(close) = closing {
        return rest.strip_prefix(close);
    }
    if let Some(item) = rest.strip_prefix('、') {
        return Some(item);
    }
    if chinese {
        return None;
    }
    if let Some(item) = rest.strip_prefix('．') {
        return (!item.starts_with(char::is_numeric)).then_some(item);
    }
    if let Some(item) = rest.strip_prefix('）') {
        return Some(item);
    }
    let item = rest.strip_prefix(['.', ')'])?;
    spaced(item).then_some(item)
}

// 只接受整則訊息都是短清單的查詢。已完成項目保留位置，不參與工具搜尋。
fn task_list(message: &str) -> Option<Vec<Option<&str>>> {
    if !message.contains('\n') || message.contains('|') || message.chars().count() > 4096 {
        return None;
    }
    let mut tasks = Vec::new();
    for line in message.lines().map(str::trim).filter(|line| !line.is_empty()) {
        if tasks.len() == 6 {
            return None;
        }
        let raw = list_item(line)?.trim();
        let (done, item) = match raw.get(..3) {
            Some(mark @ ("[ ]" | "[x]" | "[X]")) if raw[3..].starts_with(char::is_whitespace) =>
                (mark != "[ ]", raw[3..].trim_start()),
            Some("[ ]" | "[x]" | "[X]") if raw.len() == 3 => return None,
            _ => (false, raw),
        };
        if item.is_empty() || item.starts_with("```") || multi_query(scope(item).1).is_some() {
            return None;
        }
        tasks.push((!done).then_some(item));
    }
    (tasks.len() >= 2).then_some(tasks)
}

// first: 與 multi: 共用分項語法和權限檢查，前者只讀取每個分項的首選。
pub(super) fn multi_query(text: &str) -> Option<(&str, bool)> {
    let (prefix, rest) = text.split_at_checked(6)?;
    let first = prefix.eq_ignore_ascii_case("first:");
    (first || prefix.eq_ignore_ascii_case("multi:")).then_some((rest, first))
}

// 對應原始分項順序。僅記錄通過目前可用性和權限檢查的第一個候選。
#[derive(Default)]
pub(super) struct TaskOffsets(Vec<Option<usize>>);

impl TaskOffsets {
    pub(super) fn attach(&self, mut response: serde_json::Value) -> serde_json::Value {
        if !self.0.is_empty() {
            response["task_offsets"] = json!(self.0);
        }
        response
    }
}

pub(super) fn search_catalog<'a>(
    catalog: &ToolCatalog<'a>,
    query: &str,
    limit: usize,
    available: impl FnMut(&Tool) -> bool,
) -> Vec<&'a Tool> {
    search_with_tasks(catalog, query, limit, available, &mut TaskOffsets::default())
}

pub(super) fn search_with_tasks<'a>(
    catalog: &ToolCatalog<'a>,
    query: &str,
    limit: usize,
    mut available: impl FnMut(&Tool) -> bool,
    offsets: &mut TaskOffsets,
) -> Vec<&'a Tool> {
    offsets.0.clear();
    let (filter, text) = scope(query);
    let Some((params, text)) = catalog_filters(text) else {
        return Vec::new();
    };
    // 先取共用範圍，再辨識清單。已完成項目只保留位置，不加入搜尋或排名。
    let mode = multi_query(text);
    let (body, first_only) = mode.unwrap_or((text, false));
    let items = if let Some(items) = task_list(body) {
        items
    } else if mode.is_none() {
        return search_filtered(catalog, filter, params, text, limit, available);
    } else {
        // 禁止格式錯誤的清單退回一般搜尋，避免已完成項目被當成關鍵字。
        if body.contains(['\n', '\r']) && (first_only || !body.contains('|')) {
            return Vec::new();
        }
        body.split('|').take(7).map(|s| Some(s.trim())).collect()
    };
    if limit == 0 || items.len() > 6 || query.chars().count() > 4096 {
        return Vec::new();
    }

    // 先解析整批，防止空白或巢狀條件退回一般關鍵字搜尋。
    let mut branches = Vec::new();
    let mut unique = Vec::new();
    let mut order = Vec::new();
    for item in items {
        let Some(task) = item else {
            order.push(None);
            continue;
        };
        if task.is_empty() {
            return Vec::new();
        }
        if let Some(first) = unique.iter().position(|&other| other == task) {
            order.push(Some(first));
            continue;
        }
        order.push(Some(branches.len()));
        unique.push(task);
        let (ns, input) = scope(task);
        let Some((options, words)) = catalog_filters(input) else {
            return Vec::new();
        };
        if input.is_empty() || multi_query(words).is_some() {
            return Vec::new();
        }
        let compatible = ns.is_none() || filter.is_none() || ns == filter;
        branches.push((compatible, ns.or(filter), options, words));
    }
    let app_ids = params.app.map(|id| {
        apps::tools(catalog, id).map(Tool::id).collect::<BTreeSet<_>>()
    });
    // 即使一頁只有一筆，也要算完首輪才能判斷每項的首選在第幾筆。
    let depth = limit.max(branches.len());
    let per_task = if first_only { 1 } else { depth };
    let mut lists = Vec::new();
    let mut first_hits = Vec::new();
    for (compatible, ns, mut options, words) in branches {
        if !compatible {
            first_hits.push(None);
            continue;
        }
        // 外層套件範圍也適用於每一分項的操作簡稱。
        options.app = options.app.or(params.app);
        let hits = search_filtered(catalog, ns, options, words, per_task, |tool| {
            params.matches(tool)
                && app_ids.as_ref().is_none_or(|ids| ids.contains(&tool.id()))
                && available(tool)
        });
        first_hits.push(hits.first().map(|tool| tool.id()));
        lists.push(hits.into_iter());
    }
    // 每輪各取一個尚未出現的工具。先合併再分頁，避免不同頁大小改變次序。
    let mut seen = BTreeSet::new();
    let mut result = Vec::new();
    while result.len() < depth {
        let before = result.len();
        for list in &mut lists {
            if let Some(tool) = list.find(|t| seen.insert(t.id())) {
                result.push(tool);
                if result.len() == depth {
                    break;
                }
            }
        }
        if result.len() == before {
            break;
        }
    }
    offsets.0.extend(order.into_iter().map(|branch| {
        first_hits[branch?].and_then(|id| result.iter().position(|tool| tool.id() == id))
    }));
    result.truncate(limit);
    result
}

// 單獨輸入複合識別碼時不拆詞。自然語言與一般命令（例如 sort）仍按用途搜尋。
fn compound_id(text: &str) -> bool {
    text.as_bytes().first().is_some_and(u8::is_ascii_alphabetic)
        && text.contains('_')
        && text.split('_').all(|word| !word.is_empty() && word.bytes().all(|b| b.is_ascii_alphanumeric()))
}

fn search_filtered<'a>(
    catalog: &ToolCatalog<'a>,
    filter: Option<&'static str>,
    params: CatalogFilters<'_>,
    text: &str,
    limit: usize,
    mut available: impl FnMut(&Tool) -> bool,
) -> Vec<&'a Tool> {
    let supports = |tool: &Tool| params.matches(tool);
    if let Some(id) = params.app {
        let candidates = apps::tools(catalog, id)
            .filter(|t| filter.is_none_or(|ns| ns == t.namespace) && supports(t));
        if text.is_empty() {
            return candidates.filter(|t| available(t)).take(limit).collect();
        }
        let actions = apps::actions(id, text);
        if !actions.is_empty() {
            return candidates
                .filter(|t| actions.iter().any(|key| {
                    let (ns, name) = key.split_once('.').unwrap_or(("cli", key));
                    t.namespace == ns && t.name == name
                }) && available(t))
                .take(limit)
                .collect();
        }
        if compound_id(text) {
            return candidates.filter(|t| t.name.eq_ignore_ascii_case(text) && available(t)).take(limit).collect();
        }
        return search(candidates, text, limit, available);
    }
    if text.is_empty() && (params.kind.is_some() || !params.names.is_empty() || !params.excluded.is_empty() || params.exact_count.is_some() || !params.inputs.is_empty() || !params.fields.is_empty()) {
        return catalog.iter(filter)
            .filter(|tool| supports(tool) && available(tool))
            .take(limit)
            .collect();
    }
    if compound_id(text) {
        let name = text.to_ascii_lowercase();
        return TOOL_NAMESPACES.into_iter()
            .filter(|&ns| filter.is_none_or(|scope| scope == ns))
            .filter_map(|ns| catalog.get(ns, &name))
            .filter(|tool| supports(tool) && available(tool))
            .take(limit)
            .collect();
    }
    if let Some((ns, name)) = qualified(text)
        && text.len() <= 4096
    {
        if limit == 0 || filter.is_some_and(|scope| scope != ns) {
            return Vec::new();
        }
        let name = if name.bytes().any(|byte| byte.is_ascii_uppercase()) {
            Cow::Owned(name.to_ascii_lowercase())
        } else {
            Cow::Borrowed(name)
        };
        return catalog.get(ns, &name).filter(|tool| supports(tool) && available(tool)).into_iter().collect();
    }
    search(catalog.iter(filter).filter(|tool| supports(tool)), text, limit, available)
}

/// 查無結果時只提示篩選範圍中的名稱，不因此開放工具呼叫。
pub(super) fn hints(
    catalog: &ToolCatalog<'_>,
    query: &str,
    limit: usize,
) -> (Option<&'static str>, Vec<String>, usize) {
    let (scope, input) = scope(query);
    let Some((filters, text)) = catalog_filters(input) else {
        return (scope, Vec::new(), 0);
    };
    if multi_query(text).is_some() || task_list(text).is_some() {
        return (scope, Vec::new(), 0);
    }
    let exact = qualified(text).map(|(ns, _)| ns);
    if scope.is_some() && exact.is_some() && scope != exact {
        return (scope, Vec::new(), 0);
    }
    let scope = scope.or(exact);
    let mut names = Vec::new();
    let mut count = 0;
    let mut available = cli::Availability::default();
    let mut collect = |tool: &Tool| {
        if scope.is_none_or(|ns| ns == tool.namespace) && filters.matches(tool) && available.includes(tool) {
            count += 1;
            if names.len() < limit {
                names.push(format!("{}.{}", tool.namespace, tool.name()));
            }
        }
    };
    if let Some(id) = filters.app {
        apps::tools(catalog, id).for_each(&mut collect);
    } else {
        catalog.iter(scope).for_each(&mut collect);
    }
    (scope, names, count)
}

pub(super) fn catalog_offset(value: &str) -> Option<usize> {
    (!value.is_empty() && value.bytes().all(|byte| byte.is_ascii_digit()))
        .then(|| value.parse().ok())
        .flatten()
}

pub(super) fn catalog_matches<'a>(
    catalog: &ToolCatalog<'a>,
    query: &str,
    offset: usize,
    limit: usize,
    available: &mut cli::Availability,
) -> Vec<&'a Tool> {
    matches_with_tasks(catalog, query, offset, limit, available, &mut TaskOffsets::default())
}

pub(super) fn matches_with_tasks<'a>(
    catalog: &ToolCatalog<'a>,
    query: &str,
    offset: usize,
    limit: usize,
    available: &mut cli::Availability,
    offsets: &mut TaskOffsets,
) -> Vec<&'a Tool> {
    offsets.0.clear();
    let (filter, text) = scope(query);
    if text.is_empty() {
        catalog.iter(filter)
            .filter(|tool| available.includes(tool))
            .skip(offset)
            .take(limit)
            .collect()
    } else {
        search_with_tasks(catalog, query, offset.saturating_add(limit), |tool| available.includes(tool), offsets)
            .into_iter()
            .skip(offset)
            .collect()
    }
}

// 在目錄篩選之前剝除輸出模式，讓分頁、權限和多項查詢沿用同一路徑。
// 只處理探索文字。實際呼叫的工具 ID、參數與授權名單仍用原值。
// 多行的全形編號可緊接項目文字，須保留原本的分隔規則。
pub(super) fn query_width(query: &str) -> Cow<'_, str> {
    if query.is_ascii() || !query.contains(|c| matches!(c, '　' | '！'..='～')) {
        return Cow::Borrowed(query);
    }
    let multiline = query.contains('\n');
    let mut out = String::with_capacity(query.len());
    for (at, ch) in query.char_indices() {
        let c = match ch {
            '　' => ' ',
            '．' if multiline && out.ends_with(|c: char| c.is_ascii_digit()) => ch,
            '（' if multiline && !query[at..].starts_with("（）") => ch,
            '）' if multiline && !out.ends_with('(') => ch,
            '！'..='～' => (b'!' + (ch as u32 - '！' as u32) as u8) as char,
            _ => ch,
        };
        out.push(c);
    }
    Cow::Owned(out)
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum Detail {
    Full,
    Ids,
    Brief,
    Options,
    Schema,
}

impl Detail {
    pub(super) fn describe(self, tool: &Tool) -> serde_json::Value {
        match self {
            Self::Full => tool.lookup_schema(),
            Self::Ids => serde_json::Value::String(format!("{}.{}", tool.namespace, tool.name())),
            Self::Brief => signature(tool),
            // Tool 的參數皆為必填字串，直接沿用原始列舉，不建立完整 JSON Schema。
            Self::Options => json!({"id": format!("{}.{}", tool.namespace, tool.name()), "options":tool.params}),
            Self::Schema => {
                let mut item = json!({"id": format!("{}.{}", tool.namespace, tool.name())});
                item["inputSchema"] = tool.input_schema();
                item
            }
        }
    }
}

pub(super) fn detail_query(query: &str) -> (Detail, &str) {
    let trimmed = query.trim_start();
    if let Some(text) = trimmed.strip_prefix("ids:") {
        (Detail::Ids, text.trim_start())
    } else if let Some(text) = trimmed.strip_prefix("brief:") {
        (Detail::Brief, text.trim_start())
    } else if let Some(text) = trimmed.strip_prefix("options:") {
        (Detail::Options, text.trim_start())
    } else if let Some(text) = trimmed.strip_prefix("schema:") {
        (Detail::Schema, text.trim_start())
    } else {
        (Detail::Full, query)
    }
}

/// 續頁沿用既有工具名稱陣列，摘要按相同索引附上參數，不揭露完整規格。
pub(super) fn browse_page(
    query: &str,
    page: &[&Tool],
    next: Option<usize>,
) -> serde_json::Value {
    let mut result = json!({
        "query": query,
        "tools": page.iter().map(|t| format!("{}.{}", t.namespace, t.name())).collect::<Vec<_>>(),
        "next_offset": next,
    });
    match detail_query(&query_width(query)).0 {
        Detail::Brief => {
            result["params"] = json!(page.iter().map(|t| t.params.keys().collect::<Vec<_>>()).collect::<Vec<_>>());
        }
        Detail::Options => {
            result["options"] = serde_json::Value::Array(page.iter().map(|t| json!(t.params)).collect());
        }
        Detail::Schema => {
            result["inputSchemas"] = serde_json::Value::Array(page.iter().map(|t| t.input_schema()).collect());
        }
        Detail::Full | Detail::Ids => {}
    }
    result
}

pub(super) fn signature(tool: &Tool) -> serde_json::Value {
    json!({
        "id": format!("{}.{}", tool.namespace, tool.name()),
        "params": tool.params.keys().collect::<Vec<_>>()
    })
}

fn parameter_lines(tool: &Tool) -> impl Iterator<Item = String> + '_ {
    tool.params.iter().map(|(name, choices)| {
        if choices.is_empty() {
            name.clone()
        } else {
            format!("{name} [{}]", choices.join(" | "))
        }
    })
}

// 僅在桌面編輯識別碼時優先列出前綴。CLI 的精確查詢與工具執行仍要求完整名稱。
fn desktop_matches<'a>(
    catalog: &ToolCatalog<'a>,
    query: &str,
    offset: usize,
    limit: usize,
    available: &mut cli::Availability,
) -> Vec<&'a Tool> {
    let (scope, short) = match query.split_once('.') {
        Some((ns, tail)) if namespace(ns).is_some() => (namespace(ns), tail),
        _ => (None, query),
    };
    if (short.is_empty() && scope.is_none()) || short.len() >= 96
        || !short.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
    {
        return catalog_matches(catalog, query, offset, limit, available);
    }
    let prefix = short.to_ascii_lowercase();
    let groups = || TOOL_NAMESPACES.into_iter().filter(|&ns| scope.is_none_or(|s| ns == s));
    if groups().any(|ns| catalog.get(ns, &prefix).is_some()) {
        return catalog_matches(catalog, query, offset, limit, available);
    }
    let end = offset + limit;
    let mut hits: Vec<_> = groups()
        .flat_map(|ns| catalog.prefix(ns, &prefix))
        .filter(|tool| available.includes(tool))
        .take(end)
        .collect();
    // 單字也可能是用途。保留原搜尋的其餘結果，先去重再分頁。
    if scope.is_none() && hits.len() < end && !compound_id(query) {
        hits.extend(catalog_matches(catalog, query, 0, end, available).into_iter()
            .filter(|tool| !tool.name().starts_with(&prefix)));
    }
    hits.into_iter().skip(offset).take(limit).collect()
}

pub(crate) fn tool_catalog_frame(request: &str, kernel: &[Tool], linux: bool) -> Option<String> {
    const PAGE_SIZE: usize = 256;
    const MAX_DESKTOP_ROWS: usize = 8192;
    // 訊框上限為 16 KiB，保留標頭及最後換行的空間。
    const BODY_LIMIT: usize = 15 * 1024;
    let (action, rest) = request.split_once('\t')?;
    let (nonce, query) = rest.split_once('\t')?;
    let nonce = nonce.parse::<u32>().ok().filter(|nonce| *nonce != 0)?;
    let (offset, anchor, query) = if action == "p" {
        let (offset, query) = query.split_once('\t')?;
        let offset = catalog_offset(offset).filter(|value| (1..MAX_DESKTOP_ROWS).contains(value))?;
        let (last, query) = query.split_once('\t')?;
        (offset, Some(qualified(last)?), query)
    } else {
        (0, None, query)
    };
    if query.len() > 2048 || query.contains(['\r', '\n', '\0', '\t']) {
        return None;
    }
    let normalized = query_width(query);
    let (_, query) = detail_query(&normalized);
    let catalog = tool_catalog(kernel, linux, false);
    let mut available = cli::Availability::default();
    match action {
        "c" | "m" | "p" => {
            let limit = PAGE_SIZE.min(MAX_DESKTOP_ROWS - offset);
            let extra = usize::from(anchor.is_some());
            let mut tasks = TaskOffsets::default();
            let tools = if action == "m" {
                matches_with_tasks(&catalog, query, 0, limit + 1, &mut available, &mut tasks)
            } else {
                desktop_matches(&catalog, query, offset - extra, limit + 1 + extra, &mut available)
            };
            if let Some(anchor) = anchor
                && tools.first().map(|tool| tool.id()) != Some(anchor)
            {
                return Some(format!("p\t{nonce}\t!\n"));
            }
            let tools = &tools[extra..];
            let mut body = String::new();
            let mut count = 0;
            for tool in tools.iter().take(limit) {
                if body.len() + tool.namespace.len() + tool.name().len() + 2 > BODY_LIMIT {
                    break;
                }
                writeln!(body, "{}.{}", tool.namespace, tool.name()).ok()?;
                count += 1;
            }
            let more = count < tools.len() && offset + count < MAX_DESKTOP_ROWS;
            // 首頁每個分項用一碼表示首選列（1 至 6），0 代表沒有符合的工具。
            let mut ranks = String::new();
            if !tasks.0.is_empty() {
                ranks.push('\t');
                for hit in tasks.0 {
                    let rank = hit.map_or(0, |i| i + 1);
                    debug_assert!(rank <= count && rank <= 6);
                    ranks.push(char::from(b'0' + rank as u8));
                }
            }
            let reply = if anchor.is_some() { "p" } else { "c" };
            Some(format!("{reply}\t{nonce}\t{count}\t{}{ranks}\n{body}", u8::from(more)))
        }
        "k" => {
            let (ns, name) = qualified(query)?;
            let tool = catalog.get(ns, name);
            if let Some(tool) = tool.filter(|tool| available.includes(tool)) {
                let mut body = tool.description.replace(['\n', '\r', '\t', '\0'], " ");
                body.push('\n');
                for line in parameter_lines(tool) {
                    writeln!(body, "{line}").ok()?;
                }
                if body.len() <= BODY_LIMIT {
                    return Some(format!("k\t{nonce}\t{}.{}\n{body}", tool.namespace, tool.name()));
                }
            }
            Some(format!("k\t{nonce}\t!\n"))
        }
        _ => None,
    }
}

pub fn find_tools_cli(
    args: impl Iterator<Item = String>,
    read_system_manifest: impl FnOnce() -> Option<String>,
) -> Result<()> {
    const USAGE: &str = "用法  agenticos --find-tools [查詢] [--limit 1-32] [--offset 筆數] [--json]\n  用 ids: 只列完整工具 ID。用 options: 列必填字串參數與選項，空陣列表示沒有列舉。用 schema: 查必填欄位、格式和選項，省略工具說明。用 brief: 前綴只列工具 ID 與參數名稱，例如 brief:cli:，再以完整 ID 查規格。\n  用 first: 每項只列首選，共用工具合併顯示，例如 first:文字統計 | 計算機。\n  用 multi: 查詢最多六個用途，以 | 分隔並交錯列出不重複的結果，例如 'multi:文字統計 | 計算機'\n  可用 app:套件ID、app:完整顯示名稱或 app:前綴*，如 app:development.*，查詢內建應用程式相關工具，可在名稱後接參數條件、用途或工具 ID，例如 app:development.json param:mode=sort。單一套件可省略工具族名，例如 app:development.json compare records。查詢可用完整識別碼或 cli:、desktop:、system: 前綴。可在用途前加 param:參數 或 param:參數=選項，不知道參數名稱時可用 param:*=選項，例如 cli:param:filter param:*=regex。用 inputs:text,mode=sort 找出只需其中部分或全部欄位的工具（至少一欄）。用 args:text,mode=sort 精確指定全部參數，args:() 查無參數工具。is:checkable 篩選支援數值預檢的工具，is:transformable 篩選支援結果轉換的工具，is:core 篩選 Agent 核心工具。name:json_*,table_query 可用逗號列出最多 16 個短名稱條件，符合任一即列出，每項最多一個星號。exclude:json_tools,table_* 用相同規則排除已嘗試的工具。省略關鍵字可瀏覽目錄。";
    let mut args = args;
    let mut query = None;
    let mut limit = None;
    let mut offset = None;
    let mut json_output = false;
    let mut options = true;
    while let Some(arg) = args.next() {
        match (options, arg.as_str()) {
            (true, "--help" | "-h") => {
                println!("{USAGE}");
                return Ok(());
            }
            (true, "--") => options = false,
            (true, "--json") => json_output = true,
            (true, "--limit") if limit.is_none() => {
                let value = args.next().context("缺少結果筆數上限")?;
                let value: usize = value.parse().context("結果筆數上限須為 1 至 32")?;
                ensure!((1..=32).contains(&value), "結果筆數上限須為 1 至 32");
                limit = Some(value);
            }
            (true, "--offset") if offset.is_none() => {
                let value = args.next().context("缺少查詢起始位置")?;
                offset = Some(catalog_offset(&value).context("起始位置須為非負整數")?);
            }
            (true, flag) if flag.starts_with('-') && task_list(flag).is_none() => bail!("未知或重複的參數 {flag}\n{USAGE}"),
            _ => {
                ensure!(query.is_none(), "請將含空格的查詢放在引號內\n{USAGE}");
                query = Some(arg);
            }
        }
    }
    let normalized = query_width(query.as_deref().unwrap_or_default());
    let (detail, query) = detail_query(&normalized);
    let limit = limit.unwrap_or(6);
    let offset = offset.unwrap_or(0);
    let (filter, text) = scope(query);
    let namespace = filter.or_else(|| qualified(text).map(|(ns, _)| ns));
    let query_system = namespace != Some("cli");
    let system_manifest = query_system.then(read_system_manifest).flatten();
    let system_catalog_available = query_system.then_some(system_manifest.is_some());
    let kernel = system_manifest.as_deref().map(kernel_tools).transpose()?.unwrap_or_default();
    let catalog = tool_catalog(&kernel, system_manifest.is_some(), false);
    let mut tasks = TaskOffsets::default();
    let mut matches = matches_with_tasks(&catalog, query, offset, limit + 1,
        &mut cli::Availability::default(), &mut tasks);
    let more = matches.len() > limit;
    matches.truncate(limit);
    let next_offset = more.then(|| offset + matches.len());
    let mut out = io::stdout().lock();
    if json_output {
        serde_json::to_writer(&mut out, &tasks.attach(json!({
            "matches": matches.iter().map(|tool| detail.describe(tool)).collect::<Vec<_>>(),
            "more": more,
            "next_offset": next_offset,
            "system_catalog_available": system_catalog_available,
        })))?;
        writeln!(out)?;
        return Ok(());
    }
    for (i, first) in tasks.0.iter().enumerate() {
        match first {
            Some(n) if *n >= offset && *n - offset < matches.len() => {
                let tool = matches[*n - offset];
                writeln!(out, "第 {} 項　{}.{}", i + 1, tool.namespace, tool.name())?;
            }
            Some(n) => writeln!(out, "第 {} 項　請用 --offset {n} 查看", i + 1)?,
            None => writeln!(out, "第 {} 項　沒有符合的工具", i + 1)?,
        }
    }
    if matches.is_empty() {
        if namespace == Some("system") && system_manifest.is_none() {
            writeln!(out, "目前無法讀取執行中的桌面核心工具目錄。")?;
        } else {
            writeln!(out, "找不到符合查詢的工具。")?;
        }
    } else {
        for tool in matches {
            if detail == Detail::Brief {
                let params = tool.params.keys().map(String::as_str).collect::<Vec<_>>();
                writeln!(out, "{}.{}({})", tool.namespace, tool.name(), params.join(", "))?;
                continue;
            }
            writeln!(out, "{}.{}", tool.namespace, tool.name())?;
            if detail == Detail::Ids {
                continue;
            }
            if detail == Detail::Options {
                writeln!(out, "  {}", serde_json::to_string(&tool.params)?)?;
                continue;
            }
            if detail == Detail::Schema {
                writeln!(out, "  {}", tool.input_schema())?;
                continue;
            }
            writeln!(out, "  {}", tool.description)?;
            for line in parameter_lines(tool) {
                writeln!(out, "  {line}")?;
            }
        }
        if let Some(next) = next_offset {
            writeln!(out, "使用 --offset {next} 繼續查看同一查詢的結果。")?;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn intent_search_preserves_explicit_names_and_excludes_opposite_actions() {
        let tools = [
            "file_manager_tabs", "file_close_tab", "file_reopen_tab", "file_place_tab", "file_pin_tab",
            "file_focus_tab", "file_duplicate_tab", "terminal_focus_tab", "terminal_place_tab",
            "terminal_tabs", "terminal_reopen_status", "host_verify_sha256_manifest",
            "host_generate_sha256_manifest", "host_file_sha256", "compare_lists",
            "json_compare_records", "uniq", "host_file_compare",
        ].map(|name| Tool::new("cli", name, "", &[]));
        for (query, expected) in [
            ("重開剛才關閉的檔案管理員分頁", "file_reopen_tab"),
            ("restore the last closed tab in file explorer", "file_reopen_tab"),
            ("ファイルマネージャーで閉じたタブを復元", "file_reopen_tab"),
            ("파일 관리자에서 닫은 탭 다시 열기", "file_reopen_tab"),
            ("請幫我列出檔案總管目前開啟的分頁", "file_manager_tabs"),
            ("關掉檔案總管的第三個分頁", "file_close_tab"),
            ("請釘選檔案總管的第二個分頁", "file_pin_tab"),
            ("unpin the second tab in Finder", "file_pin_tab"),
            ("只列出已釘選的檔案管理員分頁", "file_manager_tabs"),
            ("switch to the second pane in terminal", "terminal_focus_tab"),
            ("把終端機第三個分頁移到第一個", "terminal_place_tab"),
            ("duplicate the current tab in Finder", "file_duplicate_tab"),
            ("列出終端機現有的分頁", "terminal_tabs"),
            ("幫我核對下載的 ISO 跟 SHA256SUMS", "host_verify_sha256_manifest"),
            ("generate a new SHA256SUMS file", "host_generate_sha256_manifest"),
            ("找出兩份訂單裡重複的品號", "compare_lists"),
            ("compare two spreadsheets by order number and SKU", "compare_lists"),
            ("2つの注文リストを照合", "compare_lists"),
            ("두 주문 목록 비교", "compare_lists"),
            ("compare two lists by id using json_compare_records", "json_compare_records"),
        ] {
            assert_eq!(search(&tools, query, 1, |_| true).first().map(|t| t.name()), Some(expected), "{query}");
        }
        for query in ["重開剛才關閉的檔案管理員分頁", "不要關閉檔案管理員分頁，列出名稱"] {
            assert!(search(&tools, query, 10, |t| t.name() != "file_reopen_tab")
                .iter().all(|t| t.name() != "file_close_tab"));
        }
        for query in ["compare two JSON lists", "join two sheets", "還原瀏覽器分頁"] {
            assert!(context::preferred_tool(&query.to_lowercase(), query).is_none(), "{query}");
        }
    }

    #[test]
    fn desktop_catalog_prefixes_keep_exact_lookup_and_page_order() {
        let kernel: Vec<_> = (0..300)
            .map(|i| Tool::new("system", &format!("fixture_{i:03}"), "Fixture", &[]))
            .collect();
        for query in ["text_st", "ｃｌｉ．ＴＥＸＴ＿ＳＴ", "cli.text_st"] {
            let frame = tool_catalog_frame(&format!("c\t7\t{query}"), &[], false).unwrap();
            assert_eq!(frame.lines().nth(1), Some("cli.text_stats"), "{query}");
        }
        let page = tool_catalog_frame("c\t1\tsystem.fix", &kernel, false).unwrap();
        assert!(page.starts_with("c\t1\t256\t1\nsystem.fixture_000\n"));
        let next = tool_catalog_frame("p\t2\t256\tsystem.fixture_255\tsystem.fix", &kernel, false).unwrap();
        assert!(next.starts_with("p\t2\t44\t0\nsystem.fixture_256\n"));
        assert_eq!(tool_catalog_frame("c\t3\tsystem.fixture_299", &kernel, false).unwrap(),
                   "c\t3\t1\t0\nsystem.fixture_299\n");
        assert_eq!(tool_catalog_frame("k\t4\tsystem.fix", &kernel, false).unwrap(), "k\t4\t!\n");
        let catalog = tool_catalog(&kernel, false, false);
        assert!(catalog_matches(&catalog, "system.fix", 0, 5, &mut cli::Availability::default()).is_empty());
    }

    #[test]
    fn desktop_catalog_continues_past_first_page_and_rejects_a_shifted_cursor() -> Result<()> {
        let kernel: Vec<_> = (0..300)
            .map(|index| Tool::new("system", &format!("fixture_{index:03}"), "Fixture", &[]))
            .collect();
        let first = tool_catalog_frame("c\t1\tsystem:", &kernel, false).unwrap();
        assert!(first.starts_with("c\t1\t256\t1\nsystem.fixture_000\n"));
        assert!(first.ends_with("system.fixture_255\n"));
        let next = tool_catalog_frame("p\t2\t256\tsystem.fixture_255\tsystem:", &kernel, false).unwrap();
        assert!(next.starts_with("p\t2\t44\t0\nsystem.fixture_256\n"));
        assert!(next.ends_with("system.fixture_299\n"));
        let shifted = tool_catalog_frame("p\t3\t256\tsystem.fixture_255\tsystem:", &kernel[1..], false);
        assert_eq!(shifted.as_deref(), Some("p\t3\t!\n"));
        assert!(tool_catalog_frame("p\t4\t0\tsystem.fixture_000\tsystem:", &kernel, false).is_none());
        assert!(tool_catalog_frame("p\t4\t8192\tsystem.fixture_255\tsystem:", &kernel, false).is_none());
        Ok(())
    }

    #[test]
    fn shared_catalog_preserves_lookup_order_and_live_guest_tools() -> anyhow::Result<()> {
        let kernel = kernel_tools(concat!(
            "z_device\t\tOriginal guest device\n",
            "a_device\t\tOriginal guest device\n",
        ))?;
        let updated = kernel_tools("a_device\t\tNew guest device\n")?;
        let original = tool_catalog(&kernel, false, false);
        let refreshed = tool_catalog(&updated, false, true);

        assert!(std::ptr::eq(original.cli, refreshed.cli));
        assert!(original.get("desktop", "ask_user").is_none());
        assert!(refreshed.get("desktop", "ask_user").is_some());
        assert!(refreshed.get("system", "z_device").is_none());
        assert_eq!(refreshed.get("system", "a_device").unwrap().description, "New guest device");
        let ids: Vec<_> = original.iter(None).map(Tool::id).collect();
        assert!(ids.windows(2).all(|pair| pair[0] < pair[1]));
        assert_eq!(
            catalog_matches(&original, "system:", 0, 4, &mut cli::Availability::default())
                .iter().map(|tool| tool.name()).collect::<Vec<_>>(),
            ["a_device", "z_device"],
        );

        for query in [
            "SYSTEM.A_DEVICE",
            "system:system__a_device",
            "desktop:system.a_device",
            "system.missing",
            "system:guest device",
            "cli.ip_linK",
            "查氣壓或 network link",
            "desktop.system_info",
        ] {
            let expected = search(original.iter(None), query, 4, |tool| tool.name() != "system_info");
            let found = search_catalog(&original, query, 4, |tool| tool.name() != "system_info");
            assert_eq!(
                found.iter().map(|tool| tool.id()).collect::<Vec<_>>(),
                expected.iter().map(|tool| tool.id()).collect::<Vec<_>>(),
                "{query}",
            );
        }
        Ok(())
    }

    #[cfg(target_os = "linux")]
    #[test]
    #[ignore = "需在已安裝 agenticos-monitor 的 Linux 環境執行"]
    fn mounted_volumes_tool_dispatches_the_monitor_query() -> anyhow::Result<()> {
        use super::super::cli;
        use std::collections::BTreeMap;

        let found = search(cli::tools(), "網路磁碟機", 1, |_| true);
        assert_eq!(found.first().map(|tool| tool.name()), Some("mounted_volumes"));
        assert!(cli::plan_diagnostic("mounted_volumes"));
        let reply = cli::run("mounted_volumes", &BTreeMap::new(), None)?;
        assert_eq!(reply["exit_code"], 0);
        let rows: Vec<serde_json::Value> = serde_json::from_str(reply["stdout"].as_str().unwrap())?;
        assert!(rows.iter().all(|row| row["id"].is_number() && row["path"].is_string()));
        if let Ok(path) = std::env::var("AGENTICOS_TEST_VOLUME_PATH") {
            assert!(rows.iter().any(|row| row["path"] == path));
        }
        Ok(())
    }

    #[test]
    fn combined_terms_preserve_scope_availability_and_edit_intent() {
        let catalog = [
            Tool::new("desktop", "uninstall_app", "", &["id"]),
            Tool::new("cli", "host_rename_preview", "", &["path", "request"]),
            Tool::new("cli", "find_meeting_time", "", &["cities", "at", "minutes"]),
            Tool::new("cli", "office_read", "", &["path", "request"]),
            Tool::new("cli", "office_save", "", &["path", "request"]),
            Tool::new("cli", "office_update", "", &["path", "request"]),
        ];
        for (query, expected) in [
            ("移除所有檔名共同的前綴", "host_rename_preview"),
            ("remove suffix from those files", "host_rename_preview"),
            ("幫檔名加上修改日期", "host_rename_preview"),
            ("prepend creation date to filenames", "host_rename_preview"),
            ("ファイル名に作成日を追加", "host_rename_preview"),
            ("파일 이름에 수정일 추가", "host_rename_preview"),
            ("移除這個應用程式", "uninstall_app"),
            ("東京與首爾一起開會", "find_meeting_time"),
            ("meeting for London and Tokyo", "find_meeting_time"),
            ("請將簡報中的圖案等距並另存", "office_save"),
            ("預覽簡報物件互換位置", "office_read"),
            ("swap PowerPoint objects in place", "office_update"),
            ("用 cli.office_save 預覽簡報物件互換", "office_save"),
        ] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|t| t.name()), Some(expected), "{query}");
        }
        for input in ["移除", "desktop:移除檔名前綴", "removeprefix filenames", "meeting in London"] {
            assert!(search(&catalog, input, 4, |_| true).iter().all(|tool|
                !matches!(tool.name(), "uninstall_app" | "find_meeting_time")), "{input}");
        }
        let results = search(&catalog, "移除檔名前綴", 4, |t| t.name() != "host_rename_preview");
        assert!(results.is_empty());
    }

    #[test]
    fn exact_and_scoped_queries_do_not_return_a_different_tool() {
        let catalog = [
            Tool::new("cli", "ip", "Linux addresses", &[]),
            Tool::new("cli", "ip_link", "Linux link information", &["interface"]),
            Tool::new("system", "ip_link", "Guest link information", &[]),
        ];
        for (query, expected) in [
            ("CLI.ip_link", ("cli", "ip_link")),
            ("cli__ip_link", ("cli", "ip_link")),
            ("請用 cli.ip_link 查連線", ("cli", "ip_link")),
            ("system:link", ("system", "ip_link")),
        ] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found[0].id(), expected, "{query}");
        }
        assert!(search(&catalog, "cli.ip_link_missing", 6, |_| true).is_empty());
        assert!(search(&catalog, "cli.ip_link", 6, |tool| tool.name != "ip_link").is_empty());
        assert!(search(&catalog, "system:cli.ip_link", 6, |_| true).is_empty());
    }

    #[test]
    fn compound_lookup_keeps_scope_and_denied_positions() {
        let tools = [
            Tool::new("system", "sample_read", "", &["file"]),
            Tool::new("system", "sample_update", "sample_read", &["file"]),
            Tool::new("system", "read", "sample read", &[]),
        ];
        let catalog = tool_catalog(&tools, false, false);
        for q in ["sample_read", "system:SAMPLE_READ", "param:file sample_read"] {
            let hits = search_catalog(&catalog, q, 8, |_| true);
            assert_eq!(hits.len(), 1, "{q}");
            assert_eq!(hits[0].name, "sample_read");
            assert!(search_catalog(&catalog, q, 8, |t| t.name!="sample_read").is_empty());
        }
        for q in ["sample_read_missing","cli:sample_read","exclude:sample_read sample_read","param:other sample_read"] {
            assert!(search_catalog(&catalog,q,8, |_| true).is_empty(), "{q}");
        }
    }

    #[test]
    fn office_inspection_is_not_generic_text_counting() {
        // 英文 word count 也可指一般文字，不能單憑 word 一字判定為 Office。
        assert_eq!(context::preferred_tool("word count", "wordcount"), None);
        let tools = ["office_read", "spreadsheet_read", "office_update", "spreadsheet_update", "wc"]
            .map(|name| Tool::new("cli", name, "統計 summary statistics", &[]));
        for (query, expected) in [
            ("試算表統計", "spreadsheet_read"), ("Excel summary", "spreadsheet_read"),
            ("read workbook formulas", "spreadsheet_read"), ("試算表連續翻頁", "spreadsheet_read"),
            ("Word 字數統計", "office_read"), ("PowerPoint slide count", "office_read"),
            ("Word の文字数", "office_read"), ("워드 글자 수", "office_read"),
            ("スプレッドシートの集計", "spreadsheet_read"), ("엑셀 통계", "spreadsheet_read"),
            ("PPTX 預讀相鄰頁面", "office_read"),
            ("取得 Word 縮圖", "office_read"), ("PowerPoint thumbnails", "office_read"),
            ("スライドのサムネイル", "office_read"), ("슬라이드 썸네일", "office_read"),
        ] {
            let found = search(&tools, query, 6, |_| true);
            assert_eq!(found.iter().map(|t| t.name()).collect::<Vec<_>>(), [expected], "{query}");
            assert!(search(&tools, query, 6, |t| t.name!=expected).is_empty(), "{query}");
        }
    }

    #[test]
    fn distinguishes_socket_summary_from_process_endpoints() {
        let catalog = [
            Tool::new("cli", "ss", "Show socket statistics", &[]),
            Tool::new("cli", "process_sockets", "List TCP or UDP socket endpoints for a PID", &[]),
            Tool::new("cli", "network_connections", "List TCP and UDP endpoints in the current network namespace", &[]),
            Tool::new("cli", "listening_ports", "List TCP listeners and unconnected UDP sockets", &[]),
        ];
        for (query, expected) in [
            ("socket", "ss"),
            ("查這個 PID 的通訊端與遠端端點", "process_sockets"),
            ("show TCP socket endpoints for this process", "process_sockets"),
            ("system-wide TCP UDP endpoints", "network_connections"),
            ("哪個程序佔用連接埠", "listening_ports"),
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, expected, "{query}");
        }
    }

    #[test]
    fn punctuation_and_mixed_language_queries_preserve_name_and_alias_matches() {
        let catalog = [
            Tool::new("system", "device.info-v2", "", &[]),
            Tool::new("cli", "host_file_sha256", "", &["path"]),
        ];
        for query in ["", "  ~~ . --", "！？…"] {
            assert!(search(&catalog, query, 6, |_| panic!("無搜尋詞不應探測工具")).is_empty());
        }
        for (query, expected) in [
            ("device.info-v2", "device.info-v2"),
            ("請執行 system.device.info-v2。", "device.info-v2"),
            ("BINARY file", "host_file_sha256"),
            ("檔案的 SHA-256", "host_file_sha256"),
        ] {
            assert_eq!(
                search(&catalog, query, 1, |_| true)[0].name,
                expected,
                "{query}"
            );
        }
    }

    #[test]
    fn inspection_queries_exclude_write_actions_even_when_read_access_is_missing() {
        let catalog = [
            "host_rename_preview", "host_rename_apply", "host_rename_undo_status",
            "host_rename_undo", "host_rename_redo_status", "host_rename_redo", "office_read", "office_save", "office_update", "swap", "sort",
        ].map(|name| Tool::new("cli", name, "rename sort swap", &[]));
        for (query, expected) in [
            ("只預覽批次更名，不要套用批次更名", "host_rename_preview"),
            ("查看上次批次更名能否復原，不要執行更名復原", "host_rename_undo_status"),
            ("preview file rename", "host_rename_preview"),
            ("只查能否重做更名，不要執行更名重做", "host_rename_redo_status"),
            ("can I redo the last rename after undo", "host_rename_redo_status"),
            ("swap slides 1 and 3", "office_read"),
            ("preview sort slides by title", "office_read"),
        ] {
            let hits = search(&catalog, query, 10, |_| true);
            assert_eq!(hits.iter().map(|t| t.name()).collect::<Vec<_>>(), [expected], "{query}");
            assert!(search(&catalog, query, 10, |t| t.name() != expected).is_empty(), "{query}");
        }
        for query in ["套用批次更名", "undo last batch rename", "preview sheet rename", "preview branch rename"] {
            assert_eq!(context::preferred_tool(query, query), None, "{query}");
        }
        let exact = search(&catalog, "preview file rename host_rename_apply", 1, |_| true);
        assert_eq!(exact[0].name(), "host_rename_apply");
    }

    #[test]
    fn slide_title_queries_select_the_requested_action() {
        let catalog = ["office_read", "office_save", "office_update", "sort"]
            .map(|name| Tool::new("cli", name, "", &[]));
        for (query, expected) in [
            ("預覽簡報標題排序", "office_read"),
            ("sort slides by title", "office_read"),
            ("スライドをタイトル順に並べ替え", "office_read"),
            ("슬라이드 제목순 정렬", "office_read"),
            ("簡報標題排序另存新檔", "office_save"),
            ("更新簡報標題排序", "office_update"),
            ("只預覽更新簡報標題排序的結果", "office_read"),
            ("簡報標題排序，不要更新原檔", "office_read"),
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, expected, "{query}");
        }
    }

    #[test]
    fn word_paragraph_queries_distinguish_sort_from_document_edits() {
        let catalog = ["office_read", "office_save", "office_update", "sort"]
            .map(|name| Tool::new("cli", name, "", &[]));
        for (query, expected) in [
            ("Word 段落排序", "office_read"),
            ("預覽段落排序", "office_read"),
            ("更新WORD段落排序", "office_update"),
            ("段落排序另存新檔", "office_save"),
            ("排序", "sort"),
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, expected, "{query}");
        }
    }

    #[test]
    fn file_comparison_queries_select_the_comparator() {
        let catalog = [
            Tool::new("cli", "host_file_sha256", "", &["path"]),
            Tool::new("cli", "host_text_search", "", &["path", "query"]),
            Tool::new("cli", "host_file_compare", "", &["left", "right"]),
            Tool::new("cli", "host_text_diff", "", &["left", "right"]),
        ];
        for query in ["比較兩個檔案", "compare two binary files", "cmp"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_file_compare");
        }
        for query in ["文字差異摘要", "逐行差異", "diff -u"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_text_diff");
        }
    }
    #[test]
    fn archive_integrity_queries_select_the_verifier() {
        let catalog = [
            Tool::new("cli", "host_archive_list", "", &["path", "start", "revision"]),
            Tool::new("cli", "host_archive_verify", "", &["path"]),
            Tool::new("cli", "host_file_sha256", "", &["path"]),
        ];
        for query in ["驗證壓縮檔完整性", "verify archive integrity", "unzip -t"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_archive_verify");
        }
    }
    #[test]
    fn manifest_queries_distinguish_checksums_from_archive_validation() {
        let catalog = [
            Tool::new("cli", "host_archive_verify", "Verify a local ZIP archive", &["path"]),
            Tool::new("cli", "host_file_sha256", "Return the SHA-256 digest of a file", &["path"]),
            Tool::new("cli", "host_verify_sha256_manifest", "Check files listed in SHA256SUMS", &["path"]),
            Tool::new("cli", "host_generate_sha256_manifest", "Generate portable SHA-256 manifest text", &["directory", "paths"]),
        ];
        for query in ["校驗清單", "verify SHA256SUMS", "sha256sum -c", "チェックサム一覧", "체크섬 목록"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_verify_sha256_manifest", "{query}");
        }
        for query in ["建立 SHA-256 清單", "create SHA256SUMS", "generate checksum manifest", "SHA-256 一覧を作成", "SHA-256 목록 생성"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_generate_sha256_manifest", "{query}");
        }
    }

    #[test]
    fn git_worktree_queries_find_the_repository_status() {
        let catalog = [
            Tool::new("cli", "host_git_status", "", &["path"]),
            Tool::new("cli", "host_git_diff", "", &["path", "request"]),
            Tool::new("cli", "host_text_diff", "", &["left", "right"]),
            Tool::new("cli", "host_directory_compare", "", &["left", "right"]),
        ];
        for query in ["Git 工作樹狀態", "查目前分支和未暫存的檔案", "git status", "합병 작업 트리 상태"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_git_status");
        }
        for query in ["查看 Git 檔案差異", "show staged diff", "git diff", "Git のファイル差分", "Git 파일 변경 내용"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_git_diff", "{query}");
        }
    }

    #[test]
    fn filename_queries_discover_the_name_search() {
        let catalog = [
            Tool::new("cli", "host_text_search", "", &["path", "query"]),
            Tool::new("system", "file_search", "", &["path", "query"]),
            Tool::new("cli", "host_name_search", "", &["path", "query"]),
        ];
        for query in ["搜尋檔名", "find local filename", "cli.host_name_search"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_name_search");
        }
    }

    #[test]
    fn file_criteria_precede_unqualified_verbs() {
        let catalog = [
            Tool::new("cli", "grep", "", &[]),
            Tool::new("cli", "sort", "", &[]),
            Tool::new("cli", "desktop_file_select_filter", "", &["query"]),
            Tool::new("cli", "desktop_file_refine_selection", "", &["mode", "query"]),
            Tool::new("cli", "host_filtered_search", "", &["path", "query"]),
            Tool::new("cli", "host_filtered_text_search", "", &["path", "filter", "query"]),
        ];
        for (query, name) in [
            ("grep created:last7d", "host_filtered_text_search"),
            ("sort:size:desc", "host_filtered_search"),
            ("select created:today", "desktop_file_select_filter"),
            ("加選 ext:csv", "desktop_file_refine_selection"),
            ("keep only selected files size:>0B", "desktop_file_refine_selection"),
            ("選択に追加 ext:txt", "desktop_file_refine_selection"),
            ("선택에서 제외 kind:folder", "desktop_file_refine_selection"),
            ("cli.grep created:today", "grep"),
            ("grep", "grep"),
            ("sort", "sort"),
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, name, "{query}");
        }
    }

    #[test]
    fn distinguish_current_folder_selection_from_search() {
        let catalog = [
            Tool::new("cli", "desktop_file_selection", "", &["action"]),
            Tool::new("cli", "host_filtered_search", "", &["path", "query"]),
            Tool::new("cli", "directory_empty_files", "", &["path"]),
        ];
        for query in ["選取空檔案", "選取無副檔名檔案", "選取符號連結", "select files without extensions",
                      "拡張子のないファイルを選択", "확장자 없는 파일 선택"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "desktop_file_selection", "{query}");
        }
        for query in ["找無副檔名檔案", "find files without extensions"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_filtered_search", "{query}");
        }
    }

    #[test]
    fn size_and_modification_queries_find_the_filtered_search() {
        let catalog = [
            Tool::new("cli", "host_name_search", "", &["path", "query"]),
            Tool::new("cli", "host_file_stat", "", &["path"]),
            Tool::new("cli", "host_filtered_search", "", &["path", "query"]),
        ];
        for query in ["按檔案大小搜尋", "依修改日期找檔案", "search files by size", "search by modification date"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_filtered_search", "{query}");
        }
    }

    #[test]
    fn advanced_content_queries_find_pattern_search() {
        let catalog = [
            Tool::new("cli","host_text_search","",&["path","query"]),
            Tool::new("cli","host_name_search","",&["path","query"]),
            Tool::new("cli","host_pattern_search","",&["path","query","mode"]),
            Tool::new("cli","regex_test","",&["request"]),
        ];
        for prompt in ["正規表示式","regex","regex tester","regular expression","取代預覽"] {
            assert_eq!(search(&catalog,prompt,1,|_| true)[0].name,"regex_test", "{prompt}");
        }
        for prompt in ["全字比對搜尋檔案內容","whole word file search","本機檔案正規表示式搜尋","區分大小寫找檔案內容","regex search files","정규 표현식 파일 검색"] {
            assert_eq!(search(&catalog,prompt,1,|_| true)[0].name,"host_pattern_search", "{prompt}");
        }
    }

    #[test]
    fn host_gpu_queries_prefer_adapters_over_process_counters() {
        let catalog = [
            Tool::new("cli", "process_gpu", "Inspect GPU counters for a PID", &["pid"]),
            Tool::new("cli", "gpu_status", "Read graphics adapter utilization for the host", &["cursor"]),
        ];
        for (query, expected) in [
            ("整機 GPU 裝置與顯存用量", "gpu_status"),
            ("list host GPU adapters", "gpu_status"),
            ("可用顯存", "gpu_status"),
            ("free VRAM", "gpu_status"),
            ("空き VRAM", "gpu_status"),
            ("남은 VRAM", "gpu_status"),
            ("PID 123 的程序 GPU", "process_gpu"),
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, expected, "{query}");
        }
    }

    #[test]
    fn logical_cpu_activity_queries_find_the_shared_sampler() {
        let catalog = [
            Tool::new("cli", "mpstat", "Sample per-core CPU utilization", &[]),
            Tool::new("cli", "cpu_activity", "Read per-core utilization and CPUFreq policies", &["cursor","mode"]),
        ];
        for query in ["各個邏輯核心使用率與調頻策略", "logical processor utilization and scaling governor", "整體CPU使用率", "overall CPU usage"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "cpu_activity", "{query}");
        }
    }

    #[test]
    fn connectivity_queries_discover_the_ping_tool() {
        let catalog: Vec<_> = super::super::cli::tools().iter().cloned()
            .chain((!cfg!(target_os = "linux")).then(|| Tool::new("cli","network_ping","",&["hostname"])))
            .collect();
        for query in ["Ping 封包延遲", "ICMP echo round trip latency", "cli.network_ping"] {
            assert_eq!(
                search(&catalog, query, 1, |_| true).first().map(|tool| tool.name.as_str()),
                Some("network_ping"),
                "{query}"
            );
        }
    }

    #[test]
    fn bmc_queries_find_the_controller_list_and_read_tool() {
        let catalog: Vec<_> = cli::tools().iter().cloned()
            .chain((!cfg!(target_os = "linux")).then(|| [
                Tool::new("cli", "list_bmc_controllers", "", &["offset"]),
                Tool::new("cli", "bmc_query", "", &["controller", "view", "offset"]),
            ]).into_iter().flatten())
            .collect();
        for (query, expected) in [
            ("列出已登錄控制器", "list_bmc_controllers"),
            ("查 Redfish 伺服器電源狀態", "bmc_query"),
            ("IPMI SEL BMC事件日誌", "bmc_query"),
            ("cli.bmc_query", "bmc_query"),
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, expected, "{query}");
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    #[ignore = "需在 Linux 的 agenticos 桌面帳號裝入模擬控制器"]
    fn bmc_tool_uses_the_desktop_controller_registry() -> anyhow::Result<()> {
        use std::collections::BTreeMap;
        use serde_json::json;
        let name = std::env::var("AGENTICOS_TEST_BMC_NAME")?;
        let mut args = BTreeMap::from([("offset".to_owned(), "0".to_owned())]);
        let reply = cli::run("list_bmc_controllers", &args, None)?;
        assert_eq!(reply["controllers"], json!([{"controller": name, "protocol": "redfish", "enabled": false}]));
        args.insert("controller".into(), name);
        args.insert("view".into(), "events".into());
        let disabled = cli::run("bmc_query", &args, None)?;
        assert_eq!(disabled["status"], "disabled");
        assert_eq!(disabled["execution_state"], "not_dispatched");
        let tool = cli::tools().iter().find(|tool| tool.name() == "bmc_query").unwrap();
        assert!(tool.accepts(&args) && cli::plan_diagnostic("bmc_query"));
        args.insert("view".into(), "reset".into());
        assert!(!tool.accepts(&args));
        assert!(cli::run("bmc_query", &args, None).is_err());
        Ok(())
    }

    #[test]
    fn wifi_radio_queries_find_link_status() {
        let catalog: Vec<_> = super::super::cli::tools().iter().cloned()
            .chain((!cfg!(target_os = "linux")).then(|| {
                Tool::new("cli", "network_link_status", "", &["interface", "cursor"])
            }))
            .collect();
        for query in [
            "查 Wi-Fi 頻段和無線頻道",
            "Wi-Fi 協商速率和雜訊",
            "wifi channel bandwidth and radio noise",
            "Wi-Fi 訊雜比與平均訊號",
            "wifi SNR and center frequency",
        ] {
            assert_eq!(
                search(&catalog, query, 1, |_| true).first().map(|tool| tool.name.as_str()),
                Some("network_link_status"),
                "{query}"
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn file_tag_queries_discover_the_read_only_tools() {
        let catalog = super::super::cli::tools();
        for (query, expected) in [
            ("讀取單一檔案標籤", "host_file_tags"),
            ("找紅色標籤的檔案", "host_tag_search"),
            ("find files by color tag", "host_tag_search"),
            ("タグでファイルを検索", "host_tag_search"),
            ("파일 태그 조회", "host_file_tags"),
        ] {
            assert_eq!(search(catalog, query, 1, |_| true)[0].name, expected, "{query}");
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn office_queries_find_the_requested_operation() {
        let catalog = cli::tools();
        for (query, expected) in [
            ("在文件末端新增段落", "office_update"),
            ("append slides to presentation", "office_update"),
            ("螢光筆標示文字", "office_update"),
            ("highlight PowerPoint text", "office_update"),
            ("文字に蛍光ペン", "office_update"),
            ("텍스트 강조 색", "office_update"),
            ("設定文件文字顏色", "office_update"),
            ("change Word font color", "office_update"),
            ("文字色を変更", "office_update"),
            ("글자 색 변경", "office_update"),
            ("設定文件字級", "office_update"),
            ("change PowerPoint font size", "office_update"),
            ("文書のフォントサイズを変更", "office_update"),
            ("슬라이드 글꼴 크기 변경", "office_update"),
            ("設定文件粗體", "office_update"),
            ("italicize slide text", "office_update"),
            ("underline Word text", "office_update"),
            ("strikethrough Word text", "office_update"),
            ("取代文件文字", "office_update"),
            ("replace PowerPoint text", "office_update"),
            ("設定文件上標", "office_update"),
            ("subscript PowerPoint text", "office_update"),
            ("簡報匯出 PDF", "office_pdf"),
            ("export Excel to PDF", "spreadsheet_pdf"),
            ("全部取代文件文字", "office_read"),
            ("replace all in PowerPoint", "office_read"),
            ("搜尋簡報文字", "office_read"),
            ("search PowerPoint slides", "office_read"),
            ("試算表中位數", "spreadsheet_read"),
            ("Excel quartiles", "spreadsheet_read"),
            ("Excel 中央値", "spreadsheet_read"),
            ("Excel 사분위수", "spreadsheet_read"),
            ("試算表標準差", "spreadsheet_read"),
            ("Excel standard deviation", "spreadsheet_read"),
            ("試算表全部取代", "spreadsheet_read"),
            ("replace all in Excel", "spreadsheet_read"),
            ("SEARCH EXCEL FORMULAS", "spreadsheet_read"),
            ("搜尋工作表公式", "spreadsheet_read"),
            ("命名範圍", "spreadsheet_read"),
            ("Excel named ranges", "spreadsheet_read"),
            ("移至儲存格", "spreadsheet_read"),
            ("go to Excel cell", "spreadsheet_read"),
            ("copy Excel range", "spreadsheet_read"),
            ("重新命名工作表", "spreadsheet_update"),
            ("add worksheet to workbook", "spreadsheet_update"),
            ("paste TSV into Excel", "spreadsheet_update"),
            ("建立命名範圍", "spreadsheet_update"),
            ("delete Excel named range", "spreadsheet_update"),
            ("向下填滿公式", "spreadsheet_update"),
            ("Excel fill right", "spreadsheet_update"),
            ("向上填滿", "spreadsheet_update"),
            ("Excel fill left", "spreadsheet_update"),
            ("上方向へコピー", "spreadsheet_update"),
            ("왼쪽 채우기", "spreadsheet_update"),
            ("paste formulas with relative references", "spreadsheet_update"),
        ] {
            let found = search(catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some(expected), "{query}");
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn undo_rename_queries_discover_the_read_only_status_tool() {
        let mut available = super::super::cli::Availability::default();
        for query in ["查更名復原狀態", "undo rename status", "名前の変更を取り消せるか", "이름 변경 취소 상태"] {
            let found = search(super::super::cli::tools(), query, 1, |tool| available.includes(tool));
            assert_eq!(found.first().map(|tool| tool.name()), Some("host_rename_undo_status"), "{query}");
        }
    }

    #[test]
    fn skips_unavailable_matches_before_applying_the_limit() {
        let catalog = ["pgrep", "process_status", "unused"]
            .map(|name| Tool::new("cli", name, "pgrep", &[]));
        let mut checked = Vec::new();
        let found = search(&catalog, "pgrep", 1, |tool| {
            checked.push(tool.name.clone());
            tool.name != "pgrep"
        });
        assert_eq!(found[0].name, "process_status");
        assert_eq!(checked, ["pgrep", "process_status"]);
    }

    #[test]
    fn process_queries_resolve_to_the_requested_metric() {
        let catalog = [
            "lscpu",
            "ps",
            "process_search",
            "top_cpu_processes",
            "top_memory_processes",
            "top_memory_changes",
            "top_thread_processes",
            "top_cpu_time_processes",
            "oldest_processes",
            "newest_processes",
        ]
        .map(|name| Tool::new("cli", name, "", &[]));
        for (query, expected) in [
            ("處理器用量排行", "top_cpu_processes"),
            ("哪個程序占用 CPU？", "top_cpu_processes"),
            ("程序記憶體", "top_memory_processes"),
            ("哪個程序記憶體增加最多", "top_memory_changes"),
            ("process RSS growth", "top_memory_changes"),
            ("執行緒數排行", "top_thread_processes"),
            ("最近啟動的程序", "newest_processes"),
            ("recently started processes", "newest_processes"),
            ("filter processes by age", "process_search"),
            ("執行超過一小時的程序", "process_search"),
            ("運行最久的程序", "oldest_processes"),
            ("累計 CPU 時間排行", "top_cpu_time_processes"),
            ("累計CPU時間排行", "top_cpu_time_processes"),
            ("top processes by CPU time", "top_cpu_time_processes"),
            ("累積 CPU 時間ランキング", "top_cpu_time_processes"),
            ("누적 CPU 시간 순위", "top_cpu_time_processes"),
            ("處理器核心數", "lscpu"),
        ] {
            assert_eq!(
                search(&catalog, query, 1, |_| true)[0].name,
                expected,
                "{query}"
            );
        }
    }

    #[test]
    fn repeated_aliases_do_not_outweigh_specific_receive_diagnostics() {
        let catalog = ["task_scheduling", "network_receive", "interrupt_load"]
            .map(|name| Tool::new("cli", name, "", &[]));
        let query = "查各 CPU 的網路接收壓力和軟中斷";
        assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "network_receive");
        assert_eq!(
            search(&catalog, "CPU affinity policy", 1, |_| true)[0].name,
            "task_scheduling"
        );
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn distinguishes_tcp_activity_from_cumulative_protocol_counters() {
        for (query, expected) in [
            ("查詢 TCP 重傳次數", "nstat"),
            ("UDP receive buffer errors", "nstat"),
            ("取樣 TCP 重送速率與監聽佇列溢位", "tcp_activity"),
            ("sample TCP activity and listen queue overflows", "tcp_activity"),
            ("取樣 UDP 接收緩衝區丟包率", "udp_activity"),
            ("sample UDP activity and receive buffer drops", "udp_activity"),
        ] {
            let results = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(results.first().map(|tool| tool.name()), Some(expected), "{query}");
        }
    }

    #[test]
    fn table_tools_discovery() {
        for query in ["篩選 JSONL","分區合計","分區平均","partition average","区分合計","그룹 평균","表格 出現次數", "表格欄位出現次數", "第幾次出現", "column frequency", "列の出現回数", "열별 출현 순서"] {
            let found = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("table_query"), "{query}");
        }
        // 沒有試算表寫入工具時，仍可找到處理文字表格的操作。
        let available = |tool: &super::Tool| tool.name() != "spreadsheet_update";
        for query in ["向上填滿", "向左填滿", "왼쪽 채우기"] {
            let found = search(super::super::cli::tools(), query, 1, available);
            assert_eq!(found.first().map(|tool| tool.name()), Some("table_tools"), "{query}");
        }
        for query in ["CSV 轉 JSONL", "JSONL 轉 CSV", "全形轉半形", "英數轉全形", "CSV 向上填滿", "TSV 向下填滿", "表格向左填滿", "CSV 왼쪽 채우기", "CSV 轉 JSON", "TSV轉CSV", "convert CSV to JSON", "表の転置", "중복 행 제거"] {
            let found = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("table_tools"), "{query}");
        }
    }

    #[test]
    fn alias_prefixes_cover_unicode_short_words_and_joined_queries() {
        for (text, alias) in [
            ("use a tool", "A"),
            ("IP 位址", "IP"),
            ("找出 é", "é"),
            ("拿取 📂資料", "📂資料"),
            ("顯示 IP 丟棄", "IP丟棄"),
            ("a 字 查 詢", "A字查詢"),
            ("查看 I/O", "I/O"),
            ("GPU 使用率", "GPU 使用率"),
            ("今日 天氣", "日天"),
        ] {
            let query = text.to_lowercase();
            let joined = query.replace(' ', "");
            let mut buffer = String::new();
            let mut building = Some(AliasFilter::default());
            normalized_alias(alias, &mut buffer, &mut building);
            assert!(AliasFilter::query(&query, Some(&joined)).intersects(&building.unwrap()), "{alias}");
        }
    }

    #[test]
    fn warm_alias_search_keeps_order_and_rechecks_availability() {
        let tools = ["network_ping", "timesheet_total", "trip_cost", "text_diff_select",
                     "table_query", "table_tools", "usage_report", "json_tools"]
            .map(|name| Tool::new("cli", name, "共用描述 shared fallback", &[]));
        let find = |query: &str, denied: &str| {
            search(&tools, query, 8, |tool| tool.name() != denied)
                .into_iter().map(Tool::name).collect::<Vec<_>>()
        };
        for q in ["iCmP", "REST BETWEEN SHIFTS", "這趟的油錢", "依行號篩選差異",
                  "근무 시간 연간 보고서", "ピボットテーブル", "pivot row totals",
                  "共用描述", "shared fallback", "table_query 使用量"] {
            // 以新的目錄比對未建立索引時的排名。
            let fresh = tools.each_ref().map(|t| Tool::new(t.namespace, t.name(), &t.description, &[]));
            let expected = search(&fresh, q, 8, |_| true).into_iter().map(Tool::name).collect::<Vec<_>>();
            assert!(!expected.is_empty(), "{q}");
            assert_eq!(find(q, ""), expected, "{q}");
            let allowed = expected.iter().copied().skip(1).collect::<Vec<_>>();
            assert_eq!(find(q, expected[0]), allowed, "{q}");
            assert_eq!(find(q, ""), expected, "{q}");
        }
    }

    #[test]
    fn keyword_case_and_phrase_spacing_preserve_boundaries() {
        let tools = ["network_ping", "timesheet_total", "trip_cost", "text_diff_select"]
            .map(|name| Tool::new("cli", name, "", &[]));
        for (query, name) in [
            ("iCmP", "network_ping"),
            ("REST\tBETWEEN\nSHIFTS", "timesheet_total"),
            ("근무　시간  연간 보고서", "timesheet_total"),
            ("這趟的油錢", "trip_cost"),
            ("依行號篩選差異", "text_diff_select"),
        ] {
            let found = search(&tools, query, 1, |_| true);
            assert_eq!(found.first().map(|t| t.name()), Some(name), "{query}");
            assert!(search(&tools, query, 1, |t| t.name() != name).is_empty());
        }
        for query in ["xicmp", "icmpv6", "shift gapsuffix", "rest during shifts"] {
            assert!(search(&tools, query, 1, |_| true).is_empty(), "{query}");
        }
    }

    #[test]
    fn independent_words_and_phrases_keep_their_boundaries_on_all_platforms() {
        // 純計算版沒有 Linux 編輯工具。以相同的別名定義驗證排序與不可用時的後備項目。
        let tools = [
            "spreadsheet_update", "table_tools", "host_filtered_search", "host_filtered_text_search",
            "compare_unit_prices", "host_git_history_filter",
        ].map(|name| Tool::new("cli", name, "", &[]));
        for (term, name) in [
            ("向上填滿", "spreadsheet_update"),
            ("CSV 向上填滿", "table_tools"),
            ("循環填滿", "spreadsheet_update"),
            ("檔名篩選", "host_filtered_search"),
            ("限定深度文字搜尋", "host_filtered_text_search"),
            ("每百克", "compare_unit_prices"),
            ("第一父提交", "host_git_history_filter"),
        ] {
            let hits = search(&tools, term, 1, |_| true);
            assert_eq!(hits.first().map(|t| t.name()), Some(name), "{term}");
        }
        let limited = search(&tools, "向上填滿", 1, |t| t.name() != "spreadsheet_update");
        assert_eq!(limited[0].name(), "table_tools");
    }

    #[test]
    fn independent_aliases_remain_searchable() {
        let catalog = super::tool_catalog(&[], true, false);
        for (query, name) in [
            ("聚餐均分", "split_bill"),
            ("分攤", "split_bill"),
            ("循環填滿", "spreadsheet_update"),
            ("段落不分頁", "office_update"),
            ("JSON 欄轉列", "json_tools"),
            ("欄轉列", "table_query"),
            ("hexdump", "data_codec"),
            ("檔名篩選", "host_filtered_search"),
            ("搜尋 Git 提交訊息", "host_git_history_filter"),
            ("git log --author", "host_git_history_filter"),
            ("第一父提交", "host_git_history_filter"),
            ("向上填滿", "spreadsheet_update"),
            ("灰階圖片", "host_image_export"),
            ("移動選取行", "desktop_text_lines"),
            ("編輯器移除重複行", "desktop_text_lines"),
            ("sort selected lines", "desktop_text_lines"),
            ("工具紀錄摘要", "list_tool_results"),
        ] {
            if catalog.iter(None).any(|t| t.name() == name) {
                let found = search(catalog.iter(None), query, 1, |_| true);
                assert_eq!(found.first().map(|t| t.name()), Some(name), "{query}");
            }
        }
    }

    #[test]
    fn data_codec_discovery() {
        for query in ["Base58","Base58btc","十六進位傾印","hex dump","バイナリダンプ","16진수 덤프","換行格式轉換","統一換行","十六進位陣列","位元組陣列","文字轉碼位","碼位轉文字","Unicode 碼位轉換","Unicode 碼位","Unicode 跳脫","Unicode code points","Unicode escape","コードポイント","유니코드 코드 포인트","Base32 解碼","Base32hex","decode base32","Base32 デコード","Base32 디코딩","表單解碼", "JSON 字串跳脫", "form urlencoded", "解碼 Base64", "URL percent encoding", "Base64 デコード", "Base64 디코딩"] {
            let found = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("data_codec"), "{query}");
        }
    }

    #[test]
    fn json_tools_discovery_by_task() {
        for query in ["JSON 鍵名轉駝峰", "JSON 鍵名轉蛇形", "JSON camelCase keys", "JSON snake_case keys", "JSON キーをキャメルケースに変換", "JSON 키 스네이크 케이스", "驗證 JSON", "pretty print JSON", "JSON 整形", "JSON 검증", "JSON 鍵名排序", "sort JSON keys", "JSON キーを並べ替え", "JSON 키 정렬"] {
            let found = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("json_tools"), "{query}");
        }
    }

    #[test]
    fn calculator_discovery_by_task() {
        for (query, expected) in [
            ("計算機單位換算", "calculate"),
            ("三角函數 正弦", "calculate"),
            ("scientific calculator logarithm", "calculate"),
            ("関数電卓 三角関数", "calculate"),
            ("공학용 계산기 삼각함수", "calculate"),
            ("bitwise shift hexadecimal", "calculate_integer"),
            ("二補數 位元運算", "calculate_integer"),
        ] {
            let found = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some(expected), "{query}");
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn distinguishes_dns_configuration_dns_replies_and_system_resolution() {
        for (query, expected) in [
            ("查系統 DNS 伺服器設定與搜尋網域", "dns_config"),
            ("查指定 DNS 伺服器回應 NXDOMAIN", "dns_query"),
            (
                "DNS status NXDOMAIN or SERVFAIL from a specific nameserver",
                "dns_query",
            ),
            (
                "resolve a hostname with the system DNS resolver",
                "resolve_host",
            ),
        ] {
            let found = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(
                found.first().map(|tool| tool.name()),
                Some(expected),
                "{query}"
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn distinguishes_process_memory_cgroup_from_container_and_pid_limits() {
        for (query, expected) in [
            ("這個容器記憶體限額是多少", "memory_cgroup"),
            ("查 PID 42 所屬群組的記憶體峰值", "process_memory_cgroup"),
            ("cgroup memory limit for a specific PID", "process_memory_cgroup"),
            ("cgroup membership for this PID", "process_cgroups"),
            ("查 PID 42 的程序控制群組限制與節流次數", "process_cgroup_limits"),
            ("看 PID 42 的 CPU 額度與記憶體上限", "process_cgroup_limits"),
            ("show cgroup CPU and memory limits for PID 42", "process_cgroup_limits"),
            ("CPU quota for a specific PID", "process_cgroup_limits"),
            ("この PID の CPU 割り当てとメモリ上限", "process_cgroup_limits"),
            ("이 PID의 CPU 할당량과 메모리 한도", "process_cgroup_limits"),
            ("查指定 PID 的開檔上限", "process_limits"),
            ("open files limit for process 42", "process_limits"),
            ("行程的檔案描述元限制", "process_limits"),
        ] {
            let found = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(
                found.first().map(|tool| tool.name()),
                Some(expected),
                "{query}"
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn distinguishes_kernel_service_and_system_logs_in_the_full_catalog() {
        // 測試容器可能沒有啟動日誌服務，以工具定義核對各種查詢的排序。
        static SERVICE: std::sync::LazyLock<Tool> = std::sync::LazyLock::new(|| {
            Tool::new("cli", "service_logs", "Read recent log lines from a service.", &[])
        });
        static SYSTEM: std::sync::LazyLock<Tool> = std::sync::LazyLock::new(|| {
            Tool::new("cli", "system_logs", "Read recent system logs across services.", &[])
        });
        for (query, expected) in [
            ("dmesg", "kernel_log"),
            ("查顯示卡驅動的核心日誌", "kernel_log"),
            ("查韌體載入錯誤和核心警告", "kernel_log"),
            ("kernel logs for firmware loading errors", "kernel_log"),
            ("查 sshd 的服務日誌", "service_logs"),
            ("跨服務查閱系統日誌", "system_logs"),
            ("system logs across services", "system_logs"),
        ] {
            let catalog = super::super::cli::tools()
                .iter()
                .filter(|tool| tool.name() != SERVICE.name() && tool.name() != SYSTEM.name())
                .chain([&*SERVICE, &*SYSTEM]);
            let results = search(catalog, query, 1, |_| true);
            assert_eq!(
                results.first().map(|tool| tool.name()),
                Some(expected),
                "{query}"
            );
        }
    }

    #[test]
    fn distinguishes_service_dependencies_from_status_and_recent_logs() {
        let dependencies = Tool::new("cli", "service_dependencies", "Read direct dependencies of a service.", &["service"]);
        let status = Tool::new("cli", "service_status", "List system service status.", &[]);
        let logs = Tool::new("cli", "service_logs", "Read recent log lines from a service.", &[]);
        for query in [
            "查 sshd 的服務相依關係",
            "Linux 服務啟動順序",
            "which services does this service depend on",
            "サービスの依存関係",
            "서비스 종속 관계",
        ] {
            let results = search([&dependencies, &status, &logs], query, 1, |_| true);
            assert_eq!(results.first().map(|tool| tool.name()), Some("service_dependencies"), "{query}");
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn distinguishes_threads_from_the_process_and_its_thread_count() {
        for (query, expected) in [
            ("list threads and last CPU for a PID", "process_threads"),
            ("列出這個程序的執行緒清單與等待位置", "process_threads"),
            ("查指定 PID 的執行緒數量", "process_status"),
            ("read_bytes and write_bytes", "process_status"),
            ("累積缺頁次數以及已回收子程序的缺頁", "process_status"),
            (
                "total minor and major page faults since startup",
                "process_status",
            ),
            ("how long did desktop startup take", "boot_status"),
            ("cumulative major page faults", "process_status"),
            ("processes by page faults", "process_search"),
            ("這個 PID 的每秒缺頁率", "pidstat"),
            ("sample the page fault rate for this PID", "pidstat"),
            ("disk latency by major:minor device number", "disk_latency"),
            (
                "which process is using the most disk I/O right now",
                "top_io_processes",
            ),
            ("哪個程序正在用磁碟", "top_io_processes"),
            ("/proc/sys/fs/file-max", "system_file_handles"),
            ("per device disk throughput", "iostat"),
            ("sample per-process I/O rates for this PID", "pidstat"),
            ("查指定程序與執行緒的自願切換率", "pidstat"),
            ("執行緒上下文切換次數", "task_scheduling"),
            ("執行緒上下文切換率", "pidstat"),
            ("thread runqueue wait", "task_scheduling"),
            ("查這個執行緒的磁碟 I/O 優先序", "task_scheduling"),
            (
                "show this thread's configured I/O scheduling priority",
                "task_scheduling",
            ),
        ] {
            assert_eq!(
                search(super::super::cli::tools(), query, 1, |_| true)[0].name,
                expected,
                "{query}"
            );
        }
    }

    #[test]
    fn memory_status_queries_find_the_summary_without_displacing_general_pressure() {
        let catalog = ["memory_status", "system_pressure", "swap_status", "kernel_memory"]
            .map(|name| Tool::new("cli", name, "", &[]));
        for (query, expected) in [
            ("查看本機記憶體用量、檔案快取與交換空間", "memory_status"),
            ("核心堆疊與頁表、待寫回記憶體", "memory_status"),
            ("活動頁面和非活動頁面", "memory_status"),
            ("inactive pages anonymous pages", "memory_status"),
            ("dirty pages writeback swap cache", "memory_status"),
            ("memory pressure and available RAM", "memory_status"),
            ("查 CPU、記憶體和磁碟的資源壓力", "system_pressure"),
        ] {
            let matches = search(&catalog, query, 1, |_| true);
            assert_eq!(matches.first().map(|item| item.name()), Some(expected), "{query}");
        }
    }

    #[test]
    fn desktop_focus_queries_find_the_notification_tool() {
        let catalog = [
            Tool::new("cli", "notification_mode", "Read the desktop Do Not Disturb status", &[]),
            Tool::new("cli", "desktop_display", "Read the desktop display status", &[]),
            Tool::new("cli", "screen_idle", "Read the idle display timeout and auto-lock status", &[]),
        ];
        for query in ["查目前的勿擾狀態", "when does do not disturb end", "cli.notification_mode"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("notification_mode"), "{query}");
        }
        for query in ["查閒置熄屏與自動鎖定設定", "what is the screen idle timeout", "cli.screen_idle"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("screen_idle"), "{query}");
        }
        for query in ["桌面卡頓 重繪延遲 P95", "查畫格傳輸量和重繪像素", "compositor transfer bytes", "ディスプレイの描画範囲"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("desktop_display"), "{query}");
        }
    }

    #[test]
    fn desktop_mouse_queries_find_pointer_settings() {
        let catalog = ["desktop_display", "desktop_language_settings", "desktop_mouse_settings"]
            .map(|name| Tool::new("cli", name, "", &[]));
        for query in ["目前的指標速度跟滾輪方向", "is natural scrolling enabled?", "cli.desktop_mouse_settings"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("desktop_mouse_settings"), "{query}");
        }
    }

    #[test]
    fn key_repeat_queries_find_the_keyboard_tool() {
        let catalog = ["desktop_language_settings", "desktop_mouse_settings", "desktop_key_repeat", "desktop_slow_keys", "desktop_bounce_keys", "desktop_sticky_keys"]
            .map(|name| Tool::new("cli", name, "", &[]));
        for query in ["按鍵重複延遲", "keyboard repeat", "キーリピート", "키 반복"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("desktop_key_repeat"), "{query}");
        }
        for query in ["按鍵接受延遲", "slow keys", "スローキー", "느린 키"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("desktop_slow_keys"), "{query}");
        }
        for query in ["防連按", "bounce keys", "バウンスキー", "바운스 키"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("desktop_bounce_keys"), "{query}");
        }
        for query in ["暫留按鍵", "sticky keys", "固定キー", "고정 키"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("desktop_sticky_keys"), "{query}");
        }
    }

    #[test]
    fn storage_type_queries_find_the_breakdown() {
        let catalog = ["directory_disk_usage", "directory_largest_files", "directory_file_types", "directory_file_ages"]
            .map(|name| Tool::new("cli", name, "", &[]));
        for query in ["檔案類型用量", "disk usage by file type", "ファイルの種類別使用量", "파일 유형별 사용량"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("directory_file_types"), "{query}");
        }
        for query in ["舊檔案佔用空間", "disk usage by modification date", "更新日時別の使用量", "수정 날짜별 저장 공간"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("directory_file_ages"), "{query}");
        }
    }

    #[test]
    fn battery_time_queries_find_the_battery_health_tool() {
        let catalog = [
            Tool::new("cli", "power_status", "Read battery percentage and charging state", &[]),
            Tool::new("cli", "battery_health", "Read battery health and estimated charging time", &[]),
            Tool::new("cli", "desktop_timers", "Read countdown timers", &[]),
        ];
        for query in ["電池剩餘續航", "電池充滿時間", "battery time to full", "バッテリー残り使用時間", "배터리 완전 충전 시간"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("battery_health"), "{query}");
        }
    }

    #[test]
    fn timer_queries_find_countdowns_among_similar_clock_tools() {
        let catalog = [
            Tool::new("cli", "desktop_timers", "Read running, paused or finished countdown timers", &[]),
            Tool::new("cli", "desktop_start_timer", "Create a countdown timer", &["seconds","title"]),
            Tool::new("cli", "desktop_control_timer", "Control a timer", &["action","id"]),
            Tool::new("cli", "desktop_alarms", "List desktop alarms with their next ringing and snooze times", &[]),
            Tool::new("cli", "system_clock", "Read Linux clock synchronization status", &[]),
            Tool::new("cli", "screen_idle", "Read the idle display timer", &[]),
            Tool::new("cli", "notification_mode", "Read desktop notification mode", &[]),
        ];
        for query in [
            "幫我查倒數還有多久",
            "show remaining countdown time",
            "タイマーの残り時間",
            "카운트다운 남은 시간",
            "cli.desktop_timers",
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name(), "desktop_timers", "{query}");
        }
        for query in ["開始倒數", "set a timer", "タイマーを開始", "타이머 시작"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name(), "desktop_start_timer", "{query}");
        }
        for query in ["重設計時器", "reset timer", "タイマーをリセット", "타이머 초기화", "縮短計時器", "shorten timer", "タイマーを短縮", "타이머 단축", "複製計時器", "duplicate timer", "タイマーを複製", "타이머 복제", "延長計時器", "extend timer", "タイマーを延長", "타이머 연장", "暫停計時器", "cancel timer", "タイマーを一時停止", "타이머 취소"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name(), "desktop_control_timer", "{query}");
        }
        for query in ["查下次鬧鐘何時響鈴", "list alarms", "アラームの一覧", "다음 알람"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name(), "desktop_alarms", "{query}");
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn window_inventory_queries_find_desktop_windows() {
        for query in [
            "列出所有視窗，包括開啟的對話框",
            "list open dialog and settings windows",
            "現在有哪些視窗置頂",
            "which window is always on top",
            "ウィンドウ最前面",
            "항상 위 창",
            "cli.desktop_windows",
        ] {
            assert_eq!(
                search(super::super::cli::tools(), query, 1, |_| true).first().map(|tool| tool.name()),
                Some("desktop_windows"),
                "{query}"
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn desktop_tab_and_directory_queries_find_their_respective_tools() {
        for (query, expected) in [
            ("切換終端機分頁", "terminal_focus_tab"),
            ("focus terminal pane", "terminal_focus_tab"),
            ("ターミナルのタブを切り替え", "terminal_focus_tab"),
            ("터미널 탭 전환", "terminal_focus_tab"),
            ("調整終端機分頁順序", "terminal_place_tab"),
            ("reorder terminal tabs", "terminal_place_tab"),
            ("ターミナルのタブを移動", "terminal_place_tab"),
            ("터미널 탭 순서 변경", "terminal_place_tab"),
            ("列出終端機分頁的名稱", "terminal_tabs"),
            ("which terminal panes are open", "terminal_tabs"),
            ("最近關閉的終端機分頁可以重新開啟嗎", "terminal_reopen_status"),
            ("recently closed terminal tabs", "terminal_reopen_status"),
            ("閉じたターミナルのタブ", "terminal_reopen_status"),
            ("최근 닫은 터미널 탭", "terminal_reopen_status"),
            ("查終端機目前的工作資料夾", "terminal_directory"),
            ("列出檔案管理員分頁", "file_manager_tabs"),
            ("檔案總管目前開著哪些資料夾", "file_manager_tabs"),
            ("which folders are open in the file manager", "file_manager_tabs"),
            ("查看已儲存的檔案分頁配置", "saved_file_layout"),
            ("saved file tab layout", "saved_file_layout"),
            ("ファイルの保存済みタブ配置", "saved_file_layout"),
            ("저장된 파일 탭 레이아웃", "saved_file_layout"),
        ] {
            assert_eq!(
                search(super::super::cli::tools(), query, 1, |_| true)
                    .first().map(|tool| tool.name()),
                Some(expected),
                "{query}"
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn color_queries_find_the_display_filter_in_the_complete_catalog() {
        for query in [
            "螢幕變成黑白，查目前的色彩濾鏡",
            "which color filter is active, inverted or grayscale",
            "カラーフィルタ グレイスケール",
            "화면 색상 필터 회색조",
            "cli.display_color_filter",
        ] {
            let found = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("display_color_filter"), "{query}");
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn night_light_queries_find_the_schedule_in_the_complete_catalog() {
        for query in [
            "查一下夜間暖色排程",
            "night light schedule",
            "ナイトライトのスケジュール",
            "야간 모드 일정",
            "cli.display_night_light",
        ] {
            let found = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("display_night_light"), "{query}");
        }
    }

    #[test]
    fn a_specific_alias_precedes_incidental_description_words() {
        let catalog = [
            Tool::new("cli", "pgrep", "Find matching processes", &["pattern"]),
            Tool::new(
                "cli",
                "process_status",
                "Read a PID and its parent PID",
                &["pid"],
            ),
        ];
        assert_eq!(
            search(&catalog, "依程序名稱查找 PID", 1, |_| true)[0].name,
            "pgrep"
        );
        assert_eq!(
            search(&catalog, "查 PID 的父程序", 1, |_| true)[0].name,
            "process_status"
        );
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn magnifier_queries_find_the_desktop_status_tool() {
        let mut availability = super::super::cli::Availability::default();
        for query in [
            "查螢幕放大鏡狀態",
            "screen magnifier zoom lens",
            "拡大鏡の状態",
            "화면 돋보기 상태",
        ] {
            let found = search(super::super::cli::tools(), query, 1, |tool| availability.includes(tool));
            assert_eq!(found.first().map(|tool| tool.name()), Some("display_magnifier"), "{query}");
        }
    }

    #[test]
    fn nested_aliases_do_not_outweigh_a_specific_mount_query() {
        let catalog = ["findmnt", "mount_for_path", "mount_policy"]
            .map(|name| Tool::new("cli", name, "", &[]));
        for (query, expected) in [
            ("列出所有掛載點", "findmnt"),
            ("這個掛載點的掛載傳播設定", "mount_policy"),
            ("mount superblock read-only", "mount_policy"),
            ("查 /var/lib/agenticos-dev 所在掛載點", "mount_for_path"),
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, expected);
        }
    }

    #[test]
    fn refreshed_guest_descriptions_have_their_own_index() -> anyhow::Result<()> {
        let old = super::super::kernel_tools(
            "guest_info\t\tReport bandwidth and bandwidth history\n",
        )?;
        let current = super::super::kernel_tools(
            "guest_info\t\tReport temperature and sensor voltage\n",
        )?;
        assert_eq!(search(&old, "bandwidth", 1, |_| true)[0].name, "guest_info");
        assert!(search(&current, "bandwidth", 1, |_| true).is_empty());
        assert_eq!(
            search(&current, "sensor voltage", 1, |_| true)[0].name,
            "guest_info"
        );
        assert_eq!(
            old[0].description_terms.get().unwrap().as_ref(),
            "bandwidth history report"
        );
        Ok(())
    }
}

#[cfg(test)]
mod discovery_filters {
    use super::*;

    #[test]
    fn multi_task_input() {
        for input in ["1. 文字統計\n2. 計算機", "- 文字統計\r\n- 計算機", "1、文字統計\n\n2、計算機", "• 文字統計\n• 計算機",
                      "一、文字統計\n二、計算機", "（一）文字統計\n（二）計算機", "１．文字統計\n２．計算機",
                      "1.\t文字統計\n2.\t計算機", "- [ ] 文字統計\n* [ ] 計算機"] {
            assert_eq!(task_list(input), Some(vec![Some("文字統計"), Some("計算機")]));
        }
        for input in ["- 單一", "段落\n- 計算機", "- a | b\n- c", "1.23\n2.34", "１．２３\n２．３４",
                      "- [ ]\n- b", "（一)文字\n（２）計算", "- a\n- multi:x",
                      "- a\n- b\n- c\n- d\n- e\n- f\n- g", "```\n- a\n- b\n```"] {
            assert!(task_list(input).is_none(), "{input}");
        }
    }

    #[test]
    fn catalog_query_width() {
        assert!(matches!(query_width("文字統計"), Cow::Borrowed(_)));
        assert_eq!(tool_catalog_frame("m\t3\tｆｉｒｓｔ：ｃｌｉ．ｊｓｏｎ＿ｋｅｙｓ｜計算機", &[], false),
                   tool_catalog_frame("m\t3\tfirst:cli.json_keys|計算機", &[], false));
        assert_eq!(tool_catalog_frame("c\t4\tｎａｍｅ：ｊｓｏｎ＿ｋｅｙｓ", &[], false).as_deref(),
                   Some("c\t4\t1\t0\ncli.json_keys\n"));
    }

    #[test]
    fn catalog_kind_frame() {
        let page = tool_catalog_frame("c\t7\tis:transformable ", &[], false).unwrap();
        assert!(page.lines().skip(1).any(|id| id == "cli.json_tools"));
        assert!(page.lines().skip(1).all(|id| {
            id.strip_prefix("cli.").is_some_and(cli::plan_diagnostic)
        }));
        let query = "c\t8\tis:transformable param:mode=sort name:json_tools";
        assert_eq!(tool_catalog_frame(query, &[], false).as_deref(), Some("c\t8\t1\t0\ncli.json_tools\n"));
    }

    #[test]
    fn catalog_kind_filters() {
        let tools = [
            Tool::new("system", "json_tools", "同名工具", &[]),
            Tool::new("system", "ls", "列出檔案", &[]),
        ];
        let catalog = tool_catalog(&tools, false, false);
        for (query, count) in [
            ("system:IS:CORE", 1), ("is:core system.ls", 1),
            ("is:core name:json_*", 0), ("is:transformable system.json_tools", 0),
            ("system:is:transformable", 0), ("is:", 0), ("is:unknown", 0),
            ("is:core is:core", 0), ("is:core is:transformable", 0),
        ] {
            assert_eq!(search_catalog(&catalog, query, 10, |_| true).len(), count, "{query}");
        }
        assert!(search_catalog(&catalog, "is:core", 1, |_| false).is_empty());
    }

    #[test]
    fn localized_descriptions_and_name_patterns() {
        let tools = [
            Tool::new("system", "sample_read", "查詢設備溫度", &[]),
            Tool::new("system", "sample_load", "負荷を確認する", &[]),
            Tool::new("system", "sensor_load", "온도센서 조회", &[]),
        ];
        for (text, expected) in [("設備溫度",0), ("負荷を確認",1), ("온도센서",2)] {
            assert_eq!(search(&tools, text, 1, |_| true)[0].name(), tools[expected].name());
        }
        let catalog = tool_catalog(&tools, false, false);
        for (query, expected) in [
            ("system:name:sample_read,sensor_load", 2),
            ("system:exclude:sample_*", 1),
            ("system:name:sample_* EXCLUDE:*read", 1),
            ("system:exclude:sample_read,sensor_* name:*load", 1),
            ("system:exclude:sample_read system.sample_read", 0),
            ("system:exclude:sample_read 設備溫度", 0),
            ("system:exclude:", 0), ("system:exclude:*", 0),
            ("system:exclude:sample_read exclude:sample_load", 0),
            ("system:name:sample_*,sample_read", 2),
            ("system:name:sample_read,*", 0),
            ("system:name:sample_*", 2), ("system:name:*load", 2),
            ("system:args:() name:SAMPLE_*ad", 2), ("system:name:sample_read", 1),
            ("system:name:sample_* 設備溫度", 1), ("system:name:sample_* system.sensor_load", 0),
            ("system:name:*", 0), ("system:name:sample**", 0), ("system:name:", 0),
            ("system:name:sample_* name:sample_read", 0), ("system:name:sample_*sample_read", 0),
        ] {
            assert_eq!(search_catalog(&catalog, query, 10, |_| true).len(), expected, "{query}");
        }
    }
}
