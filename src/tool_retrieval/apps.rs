//! 套件只索引現有的工具名稱。實際介面、權限及可用性由呼叫端的目錄決定。
use super::{Tool, ToolCatalog};
use crate::workbench_apps as workbench;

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
        "utilities.archive" => &["host_archive_list","host_archive_search","host_archive_preview","host_archive_verify"],
        "development.uart" => &["uart_ports", "uart_open", "uart_selftest"],
        crate::rea::ID => &["rea_disassemble"],
        crate::regex_lab::ID => &["regex_test"],
        "development.checksums" => &[
            "data_checksums",
            "data_verify_checksum_entry",
            "sha256sum",
            "host_file_sha256",
            "host_verify_sha256_manifest",
            "host_generate_sha256_manifest",
        ],
        crate::codec::ID => &["data_codec"],
        crate::json_tools::ID => &[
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
        crate::table_tools::ID => &[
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
        crate::cron_preview::ID => &["cron_preview"],
        crate::list_compare::ID => &["compare_lists"],
        crate::daily::ID => &["split_bill", "compare_unit_prices", "percentage_calc", "trip_cost", "energy_cost", "recipe_scale"],
        crate::recipe::ID => &["recipe_scale"],
        crate::percentage::ID => &["percentage_calc"],
        crate::weighted_average::ID => &["weighted_average"],
        crate::trip_cost::ID => &["trip_cost"],
        crate::version_compare::ID => &["compare_versions"],
        crate::raid_capacity::ID => &["raid_capacity"],
        crate::energy_cost::ID => &["energy_cost"],
        crate::url_inspect::ID => &["url_inspect"],
        crate::unit_price::ID => &["compare_unit_prices"],
        crate::bill_split::ID => &["split_bill"],
        crate::workdays::ID => &["workday_calc"],
        crate::timesheet::ID => &["timesheet_total"],
        crate::image_size::ID => &["image_size_calc", "image_print_size"],
        crate::subnet::ID => &["subnet_calc"],
        crate::permission_mode::ID => &["permission_mode", "permission_compare", "permission_umask", "permission_apply_umask"],
        crate::color_contrast::ID => &["color_contrast"],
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
        workbench::CALENDAR => &[
            "calendar_query",
            "calendar_availability",
            "calendar_create",
            "calendar_update",
            "calendar_delete",
        ],
        crate::document_editor::ID => &["document_read", "document_create", "document_update"],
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
        "media.h3-video"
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
        tools.iter().chain(extra).chain(COMMON).chain(form).copied()
    })
}

// 只在以介面名稱或前綴搜尋時建立索引。保留名稱和套件 ID，釋放視圖及腳本。
type Labels = std::collections::BTreeMap<String, Option<String>>;
fn label_index() -> anyhow::Result<Labels> {
    let mut labels = Labels::new();
    let files = [
        include_str!("../../apps/aquarium-freshwater.aosapp"),
        include_str!("../../apps/aquarium-marine.aosapp"),
        include_str!("../../apps/calculator.aosapp"),
        include_str!("../../apps/counter.aosapp"),
        include_str!("../../apps/h3-video.aosapp"),
        include_str!("../../apps/media-player.aosapp"),
        include_str!("../../apps/netflix.aosapp"),
        include_str!("../../apps/spotify.aosapp"),
        include_str!("../../apps/notebook.aosapp"),
        include_str!("../../apps/solid.aosapp"),
        include_str!("../../apps/vnc-share.aosapp"),
        include_str!("../../apps/vnc-viewer.aosapp"),
        include_str!("../../apps/yourdesk.aosapp"),
    ];
    for manifest in crate::apps::builtin_manifests()?
        .into_iter()
        .map(Ok)
        .chain(files.into_iter().map(crate::apps::parse))
    {
        let app = manifest?;
        for label in app.name.values().chain(std::iter::once(&app.id)) {
            // 不同套件同名時必須指定 ID，避免選錯工具。
            labels
                .entry(label.trim().to_ascii_lowercase())
                .and_modify(|id| {
                    if id.as_ref() != Some(&app.id) {
                        *id = None;
                    }
                })
                .or_insert_with(|| Some(app.id.clone()));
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
