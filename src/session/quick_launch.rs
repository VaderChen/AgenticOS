use crate::{apps, store::Desktop};
use std::fmt::Write;

const MAX_RESULTS: usize = 12;

pub(super) fn search(desktop: &Desktop, request: &str) -> Option<String> {
    let (serial, query) = request.split_once('\t')?;
    let serial = serial.parse::<u32>().ok().filter(|serial| *serial != 0)?;
    let query = apps::catalog::Search::new(query)?;
    let mut hits = Vec::with_capacity(MAX_RESULTS);
    for (id, package) in &desktop.apps {
        if !package.installed || !apps::valid_id(id) {
            continue;
        }
        let names = &package.manifest.name;
        let label = apps::localized(names, &desktop.language);
        if label.is_empty() || label.len() > 160 || label.chars().any(char::is_control) {
            continue;
        }
        let Some(rank) = query.rank(id, label, names) else {
            continue;
        };
        let hit = (rank, label, id);
        let position = hits.partition_point(|previous| previous < &hit);
        if position < MAX_RESULTS {
            if hits.len() == MAX_RESULTS {
                hits.pop();
            }
            hits.insert(position, hit);
        }
    }
    let mut frame = format!("{serial}\n");
    for (_, label, id) in hits {
        writeln!(frame, "{id}\t{label}").unwrap();
    }
    Some(frame)
}
