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
        crate::regex_lab::ID => &["regex_test"],
        "development.checksums" => &[
            "data_checksums",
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
        ],
        crate::table_tools::ID => &[
            "table_query",
            "table_join",
            "table_tools",
            "host_table_preview",
        ],
        "development.text-diff" => &["text_diff", "text_diff_select", "text_diff_whitespace", "text_patch", "text_patch_reverse", "host_text_diff"],
        "development.timestamp" => &["timestamp_convert"],
        crate::color_contrast::ID => &["color_contrast"],
        "development.uuid" => &["uuid_generate", "uuid_inspect"],
        "office.text-stats" => &["text_stats", "text_frequency"],
        workbench::OFFICE | workbench::PRESENTATIONS | workbench::OFFICE_SUITE => OFFICE,
        workbench::SPREADSHEET => SHEET,
        "studio.notebook" | "studio.counter" => &[],
        "system.calculator" => &["calculate", "calculate_integer"],
        "utilities.units" => &["calculate"],
        workbench::SPATIAL_AUDIO => &["spatial_elevation"],
        workbench::MAIL => &["mail_draft_link", "mail_draft_parse", "desktop_mail_compose"],
        workbench::CALENDAR => &[
            "calendar_query",
            "calendar_availability",
            "calendar_create",
            "calendar_update",
            "calendar_delete",
        ],
        crate::document_editor::ID => &["document_read", "document_create", "document_update"],
        workbench::PAINT => &["host_image_info", "host_image_export"],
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
            "desktop_media_fullscreen",
            "media_set_playback",
            "media_seek",
            "media_seek_percent",
            "media_set_speed",
            "media_set_modes",
            "media_set_visual",
            "media_set_fullscreen",
        ],
        // 沒有專用工具的套件仍有套件描述與開啟入口。
        "games.go"
        | "games.gomoku"
        | "games.minesweeper"
        | "media.h3-video"
        | "media.netflix"
        | "system.solid"
        | "utilities.vnc-share"
        | "utilities.vnc-viewer"
        | "utilities.yourdesk" => &[],
        _ => return None,
    })
}

fn names(id: &str) -> impl Iterator<Item = &'static str> {
    bindings(id).into_iter().flat_map(move |tools| {
        let extra = if id == workbench::OFFICE_SUITE {
            SHEET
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

pub(super) fn lookup<'a>(
    catalog: &ToolCatalog<'a>,
    id: &str,
    limit: usize,
    mut available: impl FnMut(&Tool) -> bool,
) -> Vec<&'a Tool> {
    names(id)
        .filter_map(|key| {
            let (ns, name) = key.split_once('.').unwrap_or(("cli", key));
            catalog.get(ns, name)
        })
        .filter(|tool| available(tool))
        .take(limit)
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeSet;

    #[test]
    fn desktop_catalog_uses_app_ids_and_rejects_unknown_packages() {
        let frame = |id: &str| {
            super::super::tool_catalog_frame(&format!("c\t4\tapp:{id}"), &[], false).unwrap()
        };
        assert_eq!(
            frame("development.uuid"),
            "c\t4\t3\t0\ncli.uuid_generate\ncli.uuid_inspect\ndesktop.describe_app\n"
        );
        for id in [
            "",
            "development.unknown",
            "development.uuid extra",
            "cli.uuid_generate",
        ] {
            assert_eq!(frame(id), "c\t4\t0\t0\n");
        }
    }

    #[test]
    fn bundled_ids_and_declared_actions_match_index() -> anyhow::Result<()> {
        let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
        let catalog = super::super::tool_catalog(&[], true, false);
        for (manifest, _) in crate::apps::bundled_apps(root)? {
            let id = &manifest.id;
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
