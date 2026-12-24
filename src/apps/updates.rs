//! 僅接受明列的 App、原畫面與目標畫面組合，避免覆蓋自訂內容。
use super::AppView;
use anyhow::Result;
use sha2::{Digest, Sha256};

include!(concat!(env!("OUT_DIR"), "/view_updates.rs"));

fn digest(view: &AppView) -> Result<[u8; 32]> {
    let mut hash = Sha256::new();
    serde_json::to_writer(&mut hash, view)?;
    Ok(hash.finalize().into())
}

pub(super) fn allows(id: &str, previous: &AppView, next: &AppView) -> Result<bool> {
    let Ok(app) = NAMES.binary_search(&id) else {
        return Ok(false);
    };
    let Ok(from) = HASHES.binary_search(&digest(previous)?) else {
        return Ok(false);
    };
    let Ok(to) = HASHES.binary_search(&digest(next)?) else {
        return Ok(false);
    };
    Ok(ROUTES
        .binary_search(&(app as u16, from as u16, to as u16))
        .is_ok())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeSet;

    #[test]
    fn bundled_view_index_is_exact() {
        let source: BTreeSet<_> = include_str!("../../apps/bundled-view-updates.tsv")
            .lines()
            .filter(|s| !s.is_empty() && !s.starts_with('#'))
            .map(str::to_owned)
            .collect();
        let hex = |i: u16| {
            HASHES[i as usize]
                .iter()
                .map(|b| format!("{b:02x}"))
                .collect::<String>()
        };
        let rows: BTreeSet<_> = ROUTES
            .iter()
            .map(|&(id, from, to)| format!("{}\t{}\t{}", NAMES[id as usize], hex(from), hex(to)))
            .collect();
        assert_eq!(source, rows);
        assert!(NAMES.is_sorted() && HASHES.is_sorted() && ROUTES.is_sorted());
    }

    #[test]
    fn bundled_view_hash_matches_legacy_and_rejects_custom_edits() -> Result<()> {
        let mut app = crate::agent::local_tools::manifest(crate::data::usage_report::ID)?;
        let original = app.clone();
        let view = original.view.as_ref().unwrap();
        let old: [u8; 32] = Sha256::digest(serde_json::to_vec(view)?).into();
        assert_eq!(digest(view)?, old);
        assert!(HASHES.binary_search(&old).is_ok());
        app.name.insert("fr".into(), "Test".into());
        assert!(app.extends_translations(&original));
        app.name.insert("en".into(), "Custom".into());
        assert!(!app.extends_translations(&original));
        assert!(!app.updates_bundled_view(&original)?);
        assert!(!allows("custom.test", view, view)?);
        Ok(())
    }
}
