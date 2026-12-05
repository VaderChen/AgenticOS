use crate::{apps, store::Desktop};
use std::fmt::Write;

const MAX_RESULTS: usize = 12;
const QUERY_BYTES: usize = 2048;

pub(super) fn search(desktop: &Desktop, request: &str) -> Option<String> {
    let (serial, query) = request.split_once('\t')?;
    let serial = serial.parse::<u32>().ok().filter(|serial| *serial != 0)?;
    if query.len() > QUERY_BYTES {
        return None;
    }
    let query = query.to_lowercase();
    let words: Vec<_> = query.split_whitespace().collect();
    let phrase = words.join(" ");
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
        let display = label.to_lowercase();
        let other: Vec<_> = names
            .values()
            .filter(|name| name.as_str() != label)
            .map(|name| name.to_lowercase())
            .collect();
        if !words.iter().all(|word| {
            display.contains(word)
                || id.contains(word)
                || other.iter().any(|name| name.contains(word))
        }) {
            continue;
        }
        let rank = if words.is_empty() || display == phrase {
            0
        } else if display.starts_with(&phrase) {
            1
        } else if display.contains(&phrase) {
            2
        } else if other.iter().any(|name| name.starts_with(&phrase)) {
            3
        } else {
            4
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
