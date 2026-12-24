//! 套件只索引現有的工具名稱。實際介面、權限及可用性由呼叫端的目錄決定。
use super::{Tool, ToolCatalog};
use crate::workspace::workbench_apps as workbench;

pub(crate) fn query(text: &str) -> Option<&str> {
    let (prefix, id) = text.trim().split_once(':')?;
    prefix.trim().eq_ignore_ascii_case("app").then(|| id.trim())
}

const OFFICE: &[&str] = &["office_read", "office_save", "office_update", "office_pdf"];
const SHEET: &[&str] = &[
    "spreadsheet_read",
    "spreadsheet_save",
    "spreadsheet_update",
    "spreadsheet_pdf",
];

const COMMON: &[&str] = &["desktop.describe_app", "desktop.open_app"];

fn bindings(id: &str) -> Option<&'static [&'static str]> {
    Some(match id {
        "utilities.archive" => &["host_archive_list","host_archive_search","host_archive_preview","host_archive_verify","host_archive_volume_plan","host_archive_volumes"],
        "development.uart" => &["uart_ports", "uart_open", "uart_selftest"],
        crate::development::rea::ID => &["rea_disassemble"],
        crate::data::regex_lab::ID => &["regex_test"],
        "development.checksums" => &[
            "data_checksums",
            "data_verify_checksum_entry",
            "sha256sum",
            "host_file_sha256",
            "host_verify_sha256_manifest",
            "host_generate_sha256_manifest",
        ],
        crate::data::codec::ID => &["data_codec"],
        crate::data::json_tools::ID => &[
            "json_tools",
            "json_pointer",
            "json_keys",
            "json_patch",
            "json_apply",
            "json_compare_records",
            "json_merge",
            "json_find_key",
            "json_zip",
            "json_concat",
            "json_set",
            "json_rank",
            "json_rank_grouped",
            "json_pointer_page",
        ],
        crate::data::table_tools::ID => &[
            "table_query",
            "table_join",
            "table_tools",
            "host_table_preview",
        ],
        "development.text-diff" => &[
            "text_diff",
            "text_diff_select",
            "text_diff_ranges",
            "text_diff_whitespace",
            "text_patch",
            "text_patch_reverse",
            "host_text_diff",
        ],
        "development.timestamp" => &["timestamp_convert", "timestamp_zoned"],
        crate::apps::FRESHWATER_ID | crate::apps::MARINE_ID => {
            &["screen_saver", "desktop_control_screen_saver"]
        }
        crate::calc::cron_preview::ID => &["cron_preview","cron_overlap","cron_windows"],
        crate::data::list_compare::ID => &["compare_lists"],
        _ if crate::workspace::daily::group(id).is_some() => &[],
        crate::workspace::meal_plan::ID => &["meal_plan"],
        crate::calc::recipe::ID => &["recipe_scale"],
        crate::calc::percentage::ID => &["percentage_calc"],
        crate::calc::weighted_average::ID => &["weighted_average"],
        crate::calc::trip_cost::ID => &["trip_cost"],
        crate::data::table_reports::DISK => &["disk_allocation"],
        crate::data::table_reports::PRINT => &["print_plan"],
        crate::data::table_reports::STOCK => &["restock"],
        crate::calc::gantt::ID => &["project_schedule"],
        crate::data::frame_report::ID => &["frame_report","desktop_frame_report"],
        crate::agent::local_tools::eval::ID => &["output_eval"],
        crate::data::json_tools::schema::migration::ID => &["schema_migration"],
        crate::data::json_tools::schema::ID => &["output_check"],
        crate::data::reports::PROFILE => &["table_profile"],
        crate::data::reports::RECONCILE => &["reconcile_report"],
        crate::data::reports::BUDGET => &["budget_report"],
        crate::data::reports::AGING => &["aging_report"],
        crate::data::reports::stack::ID => &["table_stack"],
        crate::data::reports::trace::ID => &["trace_report"],
        crate::data::reports::har::ID => &["har_report"],
        crate::data::reports::coverage::ID => &["coverage_report"],
        crate::data::reports::junit::stability::ID => &["test_stability"],
        crate::data::reports::junit::ID => &["junit_report"],
        crate::data::reports::env_compare::ID => &["env_compare"],
        crate::data::reports::claim::ID => &["expense_claim"],
        crate::data::reports::quote::ID => &["sales_quote"],
        crate::data::reports::teams::ID => &["team_plan"],
        crate::data::reports::decision::ID => &["decision_matrix"],
        crate::data::reports::shifts::ID => &["shift_plan"],
        crate::data::reports::purchase::ID => &["purchase_plan"],
        crate::data::reports::subscriptions::ID => &["subscription_calendar"],
        crate::data::reports::CASH => &["cashflow_report"],
        crate::data::reports::STORAGE => &[
            "storage_report", "directory_footprint", "directory_footprint_filtered", "directory_disk_usage", "directory_largest_files",
            "directory_file_types", "directory_file_ages", "directory_file_rankings",
            "directory_empty_files", "directory_empty_folders", "directory_duplicate_files",
            "directory_duplicate_files_by_size", "directory_duplicate_files_page", "directory_duplicate_space",
        ],
        crate::data::reports::STUDIO => &["desktop.calculate_flow","desktop.find_tools","desktop.list_tools"],
        crate::data::reports::CHECK => &["desktop.list_tools","desktop.find_tools","desktop.calculate_flow"],
        crate::data::mail_merge::ID => &["mail_merge"],
        crate::data::table_compare::ID => &["table_compare"],
        crate::data::inference_report::ID => &["inference_report"],
        crate::agent::local_tools::WORKFLOWS_APP => crate::agent::local_tools::workflow_tools(),
        crate::tool_profile::ID => &["tool_profile"],
        crate::data::usage_report::ID => &["usage_report"],
        crate::data::log_viewer::ID => &["log_query", "host_log_tail", "system_logs", "service_logs"],
        crate::data::version_compare::ID => &["compare_versions"],
        crate::calc::raid_capacity::ID => &["raid_capacity"],
        crate::calc::batch_plan::BACKUP => &["batch_plan","host_archive_volume_plan","host_archive_volumes","host_verify_sha256_manifest"],
        crate::calc::batch_plan::MEETING | crate::calc::batch_plan::PACK => &["batch_plan"],
        crate::calc::batch_plan::CONTEXT => &["batch_plan", "usage_report"],
        crate::calc::energy_cost::ID => &["energy_cost"],
        crate::data::url_inspect::ID => &["url_inspect"],
        crate::data::xml_inspect::ID => &["xml_inspect"],
        crate::data::table_mask::ID => &["table_mask"],
        crate::calc::world_time::windows::ID => &["meeting_windows"],
        crate::calc::meeting_poll::ID => &["meeting_poll"],
        crate::calc::unit_price::ID => &["compare_unit_prices"],
        crate::calc::bill_split::ID => &["split_bill"],
        crate::calc::workdays::ID => &["workday_calc"],
        crate::calc::timesheet::ID => &["timesheet_total"],
        crate::calc::break_even::ID => &["break_even"],
        crate::calc::image_size::FRAME_ID => &["frame_memory"],
        crate::calc::image_size::ID => &["image_size_calc", "image_print_size"],
        crate::calc::subnet::ID => &["subnet_calc"],
        crate::calc::permission_mode::ID => &["permission_mode", "permission_compare", "permission_umask", "permission_apply_umask"],
        crate::calc::color_contrast::ID => &["color_contrast"],
        "development.uuid" => &["uuid_generate", "uuid_inspect", "uuid_convert", "uuid_filter"],
        "office.text-stats" => &["text_stats", "text_frequency", "text_lines"],
        workbench::OFFICE | workbench::PRESENTATIONS | workbench::OFFICE_SUITE => OFFICE,
        workbench::SPREADSHEET => SHEET,
        "studio.notebook" | "studio.counter" => &[],
        "system.calculator" => &["calculate", "calculate_integer"],
        "utilities.units" => &["calculate", "convert_all_units", "estimate_transfer"],
        workbench::SPATIAL_AUDIO => &["spatial_elevation"],
        workbench::MAIL => &[
            "mail_draft_link",
            "mail_draft_parse",
            "desktop_mail_compose",
        ],
        workbench::DAYBOOK => &["daybook_query"],
        workbench::MATTER => crate::device::matter::TOOLS,
        workbench::SHOPPING => &["shopping_query", "shopping_list_create", "shopping_list_update", "shopping_list_delete", "shopping_add", "shopping_update", "shopping_mark", "shopping_delete"],
        workbench::PACKING => &["packing_query", "packing_trip_create", "packing_trip_update", "packing_trip_delete", "packing_add", "packing_update", "packing_mark", "packing_delete"],
        workbench::OCCASIONS => &["occasion_query", "occasion_create", "occasion_update", "occasion_delete"],
        workbench::HABITS => &["habit_query", "habit_create", "habit_mark", "habit_update", "habit_delete"],
        workbench::LENDING => &["lending_query", "lending_history", "lending_create", "lending_update", "lending_return", "lending_undo_return", "lending_delete"],
        workbench::INVENTORY => &["inventory_query", "inventory_create", "inventory_update", "inventory_count_preview", "inventory_count", "inventory_pick", "inventory_withdraw", "inventory_delete"],
        workbench::TASKS => &["task_query","task_create","task_update","task_delete"],
        workbench::CONTACTS => &[
            "contacts_query", "contacts_create", "contacts_update", "contacts_delete",
            "contacts_merge_preview", "contacts_merge",
            "mail_draft_link", "desktop_mail_compose",
        ],
        workbench::CALENDAR => &[
            "calendar_query",
            "calendar_availability",
            "calendar_import_preview",
            "calendar_import",
            "calendar_create",
            "calendar_update",
            "calendar_delete",
        ],
        crate::documents::document_editor::ID => &["document_read", "document_create", "document_update"],
        workbench::PAINT => &["host_image_info", "host_image_export", "host_image_neighbors"],
        workbench::WEATHER => &["desktop.get_weather"],
        "media.player" => &[
            "desktop_media_status",
            "desktop_media_queue",
            "desktop_media_tracks",
            "desktop_media_audio",
            "desktop_media_subtitles",
            "desktop_media_speed",
            "desktop_media_repeat",
            "desktop_media_shuffle",
            "desktop_media_visual",
            "desktop_media_volume",
            "desktop_media_fullscreen",
            "media_set_playback",
            "media_seek",
            "media_seek_percent",
            "media_set_speed",
            "media_set_modes",
            "media_set_visual",
            "media_set_volume",
            "media_set_fullscreen",
        ],
        "games.go" | "games.gomoku" => &["board_replay", "board_variation"],
        "games.minesweeper" => &["mines_hint"],
        "games.tide" => &["tide_drop", "tide_hint"],
        "games.starlight" => &["starlight_hint", "starlight_play"],
        // 沒有專用工具的套件仍有套件描述與開啟入口。
        "games.mahjong"
        | "media.h3-video"
        | "media.netflix"
        | "media.spotify"
        | "system.solid"
        | "utilities.vnc-share"
        | "utilities.vnc-viewer" => &[],
        crate::apps::YOURDESK_ID => &["desktop_yourdesk_device_id", "desktop_yourdesk_status", "desktop_yourdesk_benchmark", "desktop_yourdesk_view", "desktop_yourdesk_display",
            "desktop_yourdesk_sites", "desktop_yourdesk_site_search", "desktop_yourdesk_site_save", "desktop_yourdesk_site_group", "desktop_yourdesk_site_ungroup", "desktop_yourdesk_site_first", "desktop_yourdesk_site_remove"],
        _ => return None,
    })
}

fn names(id: &str) -> impl Iterator<Item = &'static str> {
    bindings(id).into_iter().flat_map(move |tools| {
        let extra: &[&str] = if id == workbench::OFFICE_SUITE {
            SHEET
        } else if id == workbench::PRESENTATIONS {
            &["desktop_slide_range", "desktop_slide_show", "desktop_slide_jump"]
        } else {
            &[]
        };
        let form: &[&str] = match id {
            "studio.notebook" | "studio.counter" => {
                &["desktop.read_app_field", "desktop.invoke_app_action"]
            }
            _ => &[],
        };
        let pages = crate::workspace::daily::group(id).into_iter()
            .flat_map(|g| g.pages).filter_map(|child| bindings(child)).flatten();
        tools.iter().chain(pages).chain(extra).chain(COMMON).chain(form).copied()
    })
}

// 只在以介面名稱或前綴搜尋時建立索引。工具服務不需載入內建畫面。
type Labels = std::collections::BTreeMap<String, Option<String>>;
fn label_index() -> anyhow::Result<Labels> {
    let mut labels = Labels::new();
    // 圖集等大型資源只留在套件，工具查詢只需識別碼與各語系名稱。
    #[derive(serde::Deserialize)]
    struct AppLabel {
        id: String,
        name: std::collections::BTreeMap<String, String>,
    }
    let files = [
        include_str!("../../../apps/games/mahjong/manifest.json"),
        include_str!("../../../apps/aquarium-freshwater.aosapp"),
        include_str!("../../../apps/aquarium-marine.aosapp"),
        include_str!("../../../apps/calculator.aosapp"),
        include_str!("../../../apps/counter.aosapp"),
        include_str!("../../../apps/h3-video.aosapp"),
        include_str!("../../../apps/media-player.aosapp"),
        include_str!("../../../apps/netflix.aosapp"),
        include_str!("../../../apps/spotify.aosapp"),
        include_str!("../../../apps/notebook.aosapp"),
        include_str!("../../../apps/solid.aosapp"),
        include_str!("../../../apps/vnc-share.aosapp"),
        include_str!("../../../apps/vnc-viewer.aosapp"),
        include_str!("../../../apps/yourdesk.aosapp"),
    ];
    let mut insert = |id: &str, label: &str| {
        // 不同套件同名時必須指定 ID，避免選錯工具。
        labels
            .entry(label.trim().to_ascii_lowercase())
            .and_modify(|found| {
                if found.as_deref() != Some(id) {
                    *found = None;
                }
            })
            .or_insert_with(|| Some(id.to_owned()));
    };
    for (id, names) in crate::apps::titles::ALL.iter().copied().chain(crate::games::titles()) {
        for label in names.into_iter().chain([id]) {
            insert(id, label);
        }
    }
    for file in files {
        let app: AppLabel = serde_json::from_str(file)?;
        for label in app.name.values().chain([&app.id]) {
            insert(&app.id, label);
        }
    }
    Ok(labels)
}

fn labels() -> Option<&'static Labels> {
    static LABELS: std::sync::OnceLock<Option<Labels>> = std::sync::OnceLock::new();
    LABELS.get_or_init(|| label_index().ok()).as_ref()
}

fn resolve(name: &str) -> Option<&str> {
    if bindings(name).is_some() {
        return Some(name);
    }
    if name.is_empty() || name.len() > 160 {
        return None;
    }
    labels()?.get(&name.to_ascii_lowercase())?.as_deref()
}

/// 先辨識套件 ID。顯示名稱可含空格，從最長的完整名稱開始比對。
pub(super) fn split(input: &str) -> Option<(&str, &str)> {
    let end = input.find(char::is_whitespace).unwrap_or(input.len());
    // 僅第一個詞接受結尾星號，避免把後面的 param:*=值 視為套件條件。
    if let Some(prefix) = input[..end].strip_suffix('*') {
        if prefix.is_empty() || prefix.len() > 160 || prefix.contains('*') {
            return None;
        }
        return Some((&input[..end], input[end..].trim_start()));
    }
    if bindings(&input[..end]).is_some() {
        return Some((&input[..end], input[end..].trim_start()));
    }
    let mut limit = input.len().min(160);
    while !input.is_char_boundary(limit) {
        limit -= 1;
    }
    let prefix = &input[..limit];
    if limit == input.len() && let Some(id) = resolve(prefix) {
        return Some((id, ""));
    }
    if input[limit..].starts_with(char::is_whitespace) && let Some(id) = resolve(prefix) {
        return Some((id, input[limit..].trim_start()));
    }
    for (end, _) in prefix.rmatch_indices(char::is_whitespace) {
        if let Some(id) = resolve(&input[..end]) {
            return Some((id, input[end..].trim_start()));
        }
    }
    None
}

// 僅在套件已確定時使用短操作詞，避免把其他應用程式的「測試」導向封存檔。
fn operation_labels(name: &str) -> &'static str {
    match name {
        "daybook_query" => "總覽|查詢|今天|逾期|一覧|検索|overview|today|일정|오늘",
        "shopping_query" => "查詢|預算|待買|list|budget|pending|一覧|조회",
        "shopping_list_create" => "建立清單|複製|new list|copy|作成|만들기",
        "shopping_list_update" => "修改清單|改預算|edit list|change budget|編集|수정",
        "shopping_list_delete" => "刪除清單|delete list|リスト削除|목록 삭제",
        "shopping_add" => "新增品項|加入|add item|追加|추가",
        "shopping_update" => "修改品項|修改單價|edit item|price|単価|단가",
        "shopping_mark" => "勾選|已買|實付|bought|paid|購入済み|구매 완료",
        "shopping_delete" => "移除品項|remove item|品目削除|품목 삭제",
        "packing_query" => "查詢|重量|未裝|list|weight|pending|一覧|조회",
        "packing_trip_create" => "新增旅程|複製|new trip|copy|旅行作成|여행 만들기",
        "packing_trip_update" => "修改旅程|限重|edit trip|limit|旅行編集|여행 수정",
        "packing_trip_delete" => "刪除旅程|delete trip|旅行削除|여행 삭제",
        "packing_add" => "新增物品|加入|add item|荷物追加|짐 추가",
        "packing_update" => "修改物品|收納|edit item|荷物編集|짐 수정",
        "packing_mark" => "勾選|裝好|打包|packed|unpack|荷造り|포장",
        "packing_delete" => "移除物品|刪除物品|remove item|荷物削除|짐 삭제",
        "occasion_query" => "查詢|倒數|生日|週年|list|upcoming|countdown|birthday|誕生日|생일",
        "occasion_create" => "新增|建立|create|add|登録|추가",
        "occasion_update" => "修改|分享|edit|change|変更|수정",
        "occasion_delete" => "刪除|delete|削除|삭제",
        "habit_query" => "查詢|完成紀錄|連續完成|week|list|streak|履歴|기록",
        "habit_create" => "新增|建立|create|add|登録|추가",
        "habit_mark" => "打卡|補登|取消打卡|check in|mark|記録|체크",
        "habit_update" => "修改|暫停|恢復|edit|pause|resume|変更|수정",
        "habit_delete" => "刪除|delete|削除|삭제",
        "lending_query" => "查詢|借還|未還|逾期|list|overdue|一覧|목록",
        "lending_history" => "明細|歸還歷史|history|履歴|기록",
        "lending_create" => "新增|借入|借出|lend|borrow|登録|등록",
        "lending_update" => "修改|續借|改期|renew|edit|延長|연장",
        "lending_return" => "歸還|還清|return|返却|반납",
        "lending_undo_return" => "撤回歸還|undo return|返却取消|반납 취소",
        "lending_delete" => "刪除|delete|削除|삭제",
        "inventory_query" => "查詢|效期|list|一覧|목록",
        "inventory_create" => "入庫|新增|create|add|入庫|입고",
        "inventory_update" => "修改|盤點|edit|修正|수정",
        "inventory_count_preview" => "盤點預覽|盤盈盤虧|stocktake preview|棚卸差異|실사 차이",
        "inventory_count" => "批次盤點|套用盤點|stocktake|棚卸反映|일괄 실사",
        "inventory_pick" => "預覽|揀貨|preview|出庫予定|미리보기",
        "inventory_withdraw" => "領用|出庫|withdraw|出庫|출고",
        "inventory_delete" => "刪除|delete|削除|삭제",
        "task_query" => "查詢|列出|今天|逾期|list|today|overdue|一覧|목록",
        "task_create" => "新增|建立|add|create|追加|추가",
        "task_update" => "修改|完成|重開|批次修改|改期|移動清單|edit|complete|reopen|bulk edit|reschedule|完了|一括編集|완료|일괄 수정",
        "task_delete" => "刪除|delete|削除|삭제",
        "host_archive_volume_plan" => "分卷預檢|預估分卷|plan volumes|分割見積もり|분할 계획",
        "host_archive_volumes" => "分卷備份|建立分卷|backup volumes|分割バックアップ|분할 백업",
        "host_archive_list" => "清單|列出|列出檔案|瀏覽|內容|list|list files|contents|browse|一覧|ファイル一覧|목록|파일 목록",
        "host_archive_preview" => "預覽文字|預覽|讀取文字|preview|read text|プレビュー|미리보기",
        "host_archive_search" => "搜尋|搜尋檔名|尋找|找檔案|search|search files|find|find file|find files|検索|ファイル検索|검색|파일 검색",
        "host_archive_verify" => "測試|驗證|檢查|完整性檢查|verify|test|check integrity|テスト|検証|무결성 검사|테스트",
        "uart_open" => "開啟串列埠工具|開啟 UART|授權連線|open UART|open serial monitor|シリアルモニターを開く|직렬 모니터 열기",
        "uart_selftest" => "虛擬迴路測試|串列埠自測|UART 自測|serial loopback test|loopback|ループバックテスト|루프백 테스트",
        "uart_ports" => "列出|掃描|重新掃描|列出連接埠|掃描串列埠|list|scan|rescan|list ports|scan ports|再スキャン|ポート一覧|다시 검색|포트 목록",
        _ => "",
    }
}

/// 套件已限定用途，操作名可省略工具族名。例如 json_compare_records 可寫成
/// compare records，list JSON keys 可寫成 list keys。從完整綁定解析後才篩權限，
/// 避免停用的操作被同套件內其他碰巧含有相同描述的工具取代。
pub(super) fn actions(id: &str, text: &str) -> Vec<&'static str> {
    if text.is_empty() || text.len() > 256 || id.ends_with('*') {
        return Vec::new();
    }
    let action = text.split_whitespace().collect::<Vec<_>>().join("_");
    let mut direct = Vec::new();
    let mut phrases = Vec::new();
    for key in names(id) {
        let name = key.split_once('.').map_or(key, |(_, name)| name);
        if name.eq_ignore_ascii_case(&action) {
            return vec![key];
        }
        if operation_labels(name).split('|').any(|label| {
            !label.is_empty() && label.split_whitespace().map(str::to_ascii_lowercase)
                .eq(text.split_whitespace().map(str::to_ascii_lowercase))
        }) {
            direct.push(key);
            continue;
        }
        let Some((family, operation)) = name.split_once('_') else { continue };
        if operation.eq_ignore_ascii_case(&action) {
            direct.push(key);
            continue;
        }
        // 僅消去完整的族名詞，避免誤刪詞中間的片段。
        for phrase in super::aliases(name).split('|') {
            let mut words = phrase.split_whitespace();
            if !words.any(|term| term.eq_ignore_ascii_case(family)) {
                continue;
            }
            let rest = phrase.split_whitespace().filter(|term| !term.eq_ignore_ascii_case(family));
            let matches = if text.is_ascii() {
                let mut input = text.split_whitespace();
                let mut terms = rest;
                terms.all(|term| input.next().is_some_and(|w| w.eq_ignore_ascii_case(term)))
                    && input.next().is_none()
            } else {
                rest.flat_map(str::chars).eq(text.chars().filter(|c| !c.is_whitespace()))
            };
            if matches {
                phrases.push(key);
                break;
            }
        }
    }
    if direct.is_empty() { phrases } else { direct }
}

pub(super) fn tools<'a, 'q>(
    catalog: &'q ToolCatalog<'a>,
    id: &'q str,
) -> impl Iterator<Item = &'a Tool> + 'q {
    // 依套件 ID 排序讓跨頁查詢順序固定。多個語系與共用工具都只列一次。
    let mut ids = std::collections::BTreeSet::new();
    if let Some(prefix) = id.strip_suffix('*') && let Some(index) = labels() {
        let prefix = prefix.to_ascii_lowercase();
        for (label, app) in index.range(prefix.clone()..) {
            if !label.starts_with(&prefix) {
                break;
            }
            if let Some(app) = app {
                ids.insert(app.as_str());
            }
        }
    }
    let mut seen = std::collections::BTreeSet::new();
    let group = ids.into_iter().flat_map(names).filter(move |key| seen.insert(*key));
    names(id).chain(group).filter_map(move |key| {
        let (ns, name) = key.split_once('.').unwrap_or(("cli", key));
        catalog.get(ns, name)
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeSet;

    #[test]
    fn desktop_catalog_uses_app_ids_and_rejects_unknown_packages() {
        let frame = |id: &str| {
            super::super::tool_catalog_frame(&format!("c\t5\tapp:{id}"), &[], false).unwrap()
        };
        assert_eq!(
            frame("development.uuid"),
            "c\t5\t5\t0\ncli.uuid_generate\ncli.uuid_inspect\ncli.uuid_convert\ncli.uuid_filter\ndesktop.describe_app\n"
        );
        for id in [
            "",
            "development.unknown",
            "development.uuid extra",
            "cli.uuid_generate",
        ] {
            assert_eq!(frame(id), "c\t5\t0\t0\n");
        }
    }

    #[test]
    fn scope_with_keywords_params_and_full_names() {
        let catalog = super::super::tool_catalog(&[], true, false);
        let find = |q| super::super::search_catalog(&catalog, q, 6, |_| true)
            .into_iter().map(|t| t.name()).collect::<Vec<_>>();
        assert_eq!(find("app:games.* cli.board_replay"), ["board_replay"]);
        assert_eq!(find("app:games.* desktop.describe_app"), ["describe_app"]);
        assert_eq!(find("app:JSON* param:mode=sort"), ["json_tools"]);
        assert_eq!(find("app:development.json param:mode=sort"), ["json_tools"]);
        assert_eq!(find("param:text app:development.json args:mode=sort,text"), ["json_tools"]);
        assert_eq!(find("app:development.json JSON Pointer")[0], "json_pointer");
        assert_eq!(find("cli:app:development.json cli.json_keys"), ["json_keys"]);
        assert_eq!(find("app:Agentic Office Slides desktop.describe_app"), ["describe_app"]);
        assert_eq!(find("app:Agentic Office 簡報 desktop.describe_app"), ["describe_app"]);
        for q in [
            "app:development.json cli.table_query",
            "system:app:development.json cli.json_keys",
            "app:development.json app:development.table",
            "args:text app:development.json args:text",
            "app:development.json param:mode=missing",
            "app:unknown.package cli.json_keys",
            "app:* cli.json_keys",
            "app:dev** cli.json_keys",
            "app:games.* cli.json_keys",
            "app:missing.* desktop.describe_app",
        ] {
            assert!(find(q).is_empty(), "{q}");
        }
    }

    #[test]
    fn bundled_ids_and_declared_actions_match_index() -> anyhow::Result<()> {
        let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
        let catalog = super::super::tool_catalog(&[], true, false);
        for (manifest, _) in crate::apps::bundled_apps(root)? {
            let id = &manifest.id;
            for label in manifest.name.values() {
                assert_eq!(resolve(label), Some(id.as_str()), "{label}");
            }
            let tools = names(id).collect::<Vec<_>>();
            assert!(tools.contains(&"desktop.open_app"), "{id}");
            assert_eq!(
                tools.contains(&"desktop.read_app_field"),
                !manifest.fields.is_empty(),
                "{id}"
            );
            assert_eq!(
                tools.contains(&"desktop.invoke_app_action"),
                !manifest.actions.is_empty(),
                "{id}"
            );
            assert_eq!(
                tools.len(),
                tools.iter().collect::<BTreeSet<_>>().len(),
                "{id}"
            );
            for key in tools {
                let (ns, name) = key.split_once('.').unwrap_or(("cli", key));
                if key != "desktop.open_app" && (cfg!(target_os = "linux") || ns == "desktop") {
                    assert!(catalog.get(ns, name).is_some(), "{id}: {key}");
                }
            }
        }
        Ok(())
    }
}
