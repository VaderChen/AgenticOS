//! 補查本機 CUPS 在 lpstat 詳細輸出中省略的工作狀態。
use super::{Client, HISTORY_OUTPUT_LIMIT, HistoryJob, Outcome, job_number};
use std::{
    collections::HashMap,
    fs,
    io::Read,
    os::unix::fs::FileTypeExt,
    path::Path,
    time::{Duration, Instant},
};

const JOB_GROUP: u8 = 0x02;
const END: u8 = 0x03;
const INTEGER: u8 = 0x21;
const ENUM: u8 = 0x23;
const NAME: u8 = 0x42;

pub(super) fn fill_missing_outcomes(client: &Client, jobs: &mut [HistoryJob]) {
    let Some(owner) = jobs
        .iter()
        .find(|row| matches!(row.outcome, Outcome::Unknown))
        .map(|row| row.owner.as_str())
    else {
        return;
    };
    if owner.is_empty() || owner.len() > 255 || !jobs.iter().all(|row| row.owner == owner) {
        return;
    }
    let Ok((true, raw, _)) = client.invoke("lpstat", &["-H"]) else {
        return;
    };
    let socket = Path::new(raw.trim());
    if !socket.is_absolute() || !fs::metadata(socket).is_ok_and(|m| m.file_type().is_socket()) {
        return;
    }
    let timeout = client
        .deadline
        .saturating_duration_since(Instant::now())
        .min(Duration::from_secs(2));
    let Some(states) = query(socket, owner, timeout) else {
        return;
    };
    for row in jobs {
        if matches!(row.outcome, Outcome::Unknown)
            && let Some(&state) = job_number(&row.job.id).and_then(|id| states.get(&id))
        {
            row.outcome = state;
        }
    }
}

fn push_attr(body: &mut Vec<u8>, tag: u8, name: &[u8], value: &[u8]) {
    body.push(tag);
    for part in [name, value] {
        body.extend_from_slice(&(part.len() as u16).to_be_bytes());
        body.extend_from_slice(part);
    }
}

fn query(socket: &Path, owner: &str, timeout: Duration) -> Option<HashMap<u32, Outcome>> {
    if timeout.is_zero() {
        return None;
    }
    // IPP 1.1 Get-Jobs，request-id 為 1，僅要求判讀未知結果所需的欄位。
    let mut request = vec![1, 1, 0, 0x0a, 0, 0, 0, 1, 0x01];
    push_attr(&mut request, 0x47, b"attributes-charset", b"utf-8");
    push_attr(&mut request, 0x48, b"attributes-natural-language", b"en");
    push_attr(&mut request, 0x45, b"printer-uri", b"ipp://localhost/");
    push_attr(
        &mut request,
        NAME,
        b"requesting-user-name",
        owner.as_bytes(),
    );
    push_attr(&mut request, 0x22, b"my-jobs", &[1]);
    push_attr(&mut request, 0x44, b"which-jobs", b"completed");
    push_attr(&mut request, 0x44, b"requested-attributes", b"job-id");
    push_attr(&mut request, 0x44, b"", b"job-state");
    push_attr(&mut request, 0x44, b"", b"job-originating-user-name");
    request.push(END);
    let client = reqwest::blocking::Client::builder()
        .unix_socket(socket.to_owned())
        .redirect(reqwest::redirect::Policy::none())
        .timeout(timeout)
        .build()
        .ok()?;
    let response = client
        .post("http://localhost/")
        .header("Content-Type", "application/ipp")
        .body(request)
        .send()
        .ok()?
        .error_for_status()
        .ok()?;
    let mut bytes = Vec::new();
    response
        .take(HISTORY_OUTPUT_LIMIT + 1)
        .read_to_end(&mut bytes)
        .ok()?;
    if bytes.len() as u64 > HISTORY_OUTPUT_LIMIT {
        return None;
    }
    parse_states(&bytes, owner.as_bytes())
}

fn field<'a>(input: &mut &'a [u8]) -> Option<&'a [u8]> {
    let (len, tail) = input.split_first_chunk::<2>()?;
    let (value, tail) = tail.split_at_checked(usize::from(u16::from_be_bytes(*len)))?;
    *input = tail;
    Some(value)
}

fn parse_states(bytes: &[u8], owner: &[u8]) -> Option<HashMap<u32, Outcome>> {
    let (header, mut input) = bytes.split_first_chunk::<8>()?;
    if header[2] != 0 || header[4..] != [0, 0, 0, 1] {
        return None;
    }
    let mut states = HashMap::new();
    let mut group = 0;
    let mut id = 0;
    let mut state = Outcome::Unknown;
    let mut own_job = false;
    while let Some((&tag, tail)) = input.split_first() {
        input = tail;
        if tag < 0x10 {
            if group == JOB_GROUP && own_job && id != 0 && !matches!(state, Outcome::Unknown) {
                states.insert(id, state);
            }
            if tag == END {
                return Some(states);
            }
            group = tag;
            id = 0;
            state = Outcome::Unknown;
            own_job = false;
            continue;
        }
        let name = field(&mut input)?;
        let value = field(&mut input)?;
        if group != JOB_GROUP {
            continue;
        }
        match (tag, name) {
            (INTEGER, b"job-id") => id = u32::from_be_bytes(value.try_into().ok()?),
            (ENUM, b"job-state") => {
                state = match u32::from_be_bytes(value.try_into().ok()?) {
                    7 => Outcome::Cancelled,
                    8 => Outcome::Aborted,
                    9 => Outcome::Completed,
                    _ => Outcome::Unknown,
                }
            }
            (NAME, b"job-originating-user-name") => own_job = value == owner,
            _ => {}
        }
    }
    None
}
