//! 只記錄套件經 Bionic 配置的資料區。直接回傳的配置可讀寫，經原生指標讀到的子區塊僅供讀取。
//! 助手本身的配置、堆疊及程式碼不在表內。
use super::c_void;
use std::{collections::BTreeMap, sync::Mutex};
// 大型應用程式在反序列化一頁資料時，會同時保留數十萬個小配置。
// 登記項目與 DEX 物件數的上限相同，未登記的配置仍不授予外部存取。
const MAX_BLOCKS: usize = crate::wire::OBJECT_LIMIT;
static BLOCKS: Mutex<BTreeMap<usize, (usize, u64)>> = Mutex::new(BTreeMap::new());
static SERIAL: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(1);
fn record(table: &mut BTreeMap<usize, (usize, u64)>, p: *mut c_void, len: usize) {
    if !p.is_null() && len != 0 && len <= 64 * 1024 * 1024 && table.len() < MAX_BLOCKS {
        let number = SERIAL.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        table.insert(p as usize, (len, number));
    }
}
pub(super) extern "C" fn malloc(n: usize) -> *mut c_void {
    calloc(1, n)
}
pub(super) extern "C" fn calloc(count: usize, n: usize) -> *mut c_void {
    let p = unsafe { libc::calloc(count, n) };
    record(&mut BLOCKS.lock().unwrap(), p, n.saturating_mul(count));
    p
}
pub(super) unsafe extern "C" fn free(p: *mut c_void) {
    if !p.is_null() {
        BLOCKS.lock().unwrap().remove(&(p as usize));
        unsafe { libc::free(p) }
    }
}
pub(super) unsafe extern "C" fn realloc(p: *mut c_void, n: usize) -> *mut c_void {
    if p.is_null() {
        return malloc(n);
    }
    if n == 0 {
        unsafe { free(p) };
        return std::ptr::null_mut();
    }
    let mut table = BLOCKS.lock().unwrap();
    let old = p as usize;
    let out = unsafe { libc::realloc(p, n) };
    if !out.is_null() {
        if let Some((previous, _)) = table.remove(&old) {
            if previous < n {
                unsafe { out.cast::<u8>().add(previous).write_bytes(0, n - previous) };
            }
            record(&mut table, out, n);
        }
    }
    out
}
pub(super) unsafe extern "C" fn aligned(out: *mut *mut c_void, align: usize, n: usize) -> i32 {
    let status = unsafe { libc::posix_memalign(out, align, n) };
    if status == 0 {
        let p = unsafe { *out };
        if !p.is_null() && n > 0 {
            unsafe { p.cast::<u8>().write_bytes(0, n) }
        }
        record(&mut BLOCKS.lock().unwrap(), p, n);
    }
    status
}
// 只統計此助手登記的 App 配置，不含宿主、橋接器和其他助手。
pub(crate) fn live_bytes() -> u64 {
    BLOCKS
        .lock()
        .unwrap()
        .values()
        .map(|(len, _)| *len as u64)
        .sum()
}
pub(crate) fn grant(value: u64) -> Option<[u64; 3]> {
    region(&BLOCKS.lock().unwrap(), value)
}
fn region(table: &BTreeMap<usize, (usize, u64)>, value: u64) -> Option<[u64; 3]> {
    let key = usize::try_from(value).ok()?;
    let (&base, &(len, number)) = table.range(..=key).next_back()?;
    (key - base < len).then_some([base as u64, len as u64, number])
}
pub(crate) fn access_link(
    address: u64,
    number: u64,
    width: u32,
    write: Option<u64>,
) -> Option<(u64, Option<[u64; 3]>)> {
    let key = usize::try_from(address).ok()?;
    if !matches!(width, 1 | 2 | 4 | 8) {
        return None;
    }
    let table = BLOCKS.lock().unwrap();
    let (&base, &(len, current)) = table.range(..=key).next_back()?;
    if number != current || (key - base).checked_add(width as usize)? > len {
        return None;
    }
    let mut bytes = write.unwrap_or(0).to_le_bytes();
    // 配置表鎖定至拷貝完成，free 和 realloc 不能在檢查後撤銷這個區塊。
    unsafe {
        if write.is_some() {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), key as *mut u8, width as usize)
        } else {
            std::ptr::copy_nonoverlapping(key as *const u8, bytes.as_mut_ptr(), width as usize)
        }
    }
    let bits = u64::from_le_bytes(bytes);
    // 鎖內查表，來源與子配置屬同一助手。只從對齊的原生寬度讀取辨識連結。
    let link = if write.is_none()
        && width as usize == size_of::<usize>()
        && key.is_multiple_of(size_of::<usize>())
    {
        region(&table, bits).filter(|v| v[0] != base as u64)
    } else {
        None
    };
    Some((bits, link))
}
#[cfg(test)]
fn access(address: u64, number: u64, width: u32, write: Option<u64>) -> Option<u64> {
    access_link(address, number, width, write).map(|v| v.0)
}
#[test]
fn many_live_regions() {
    // 用區域表重現大型資料反序列化的壓力，不污染其他測試的配置表。
    let mut table = BTreeMap::new();
    let mut bytes = vec![0u8; 262_145 * 2];
    for slot in bytes.chunks_exact_mut(2) {
        record(&mut table, slot.as_mut_ptr().cast(), 1);
    }
    let last = bytes.as_ptr() as u64 + bytes.len() as u64 - 2;
    assert_eq!(table.len(), 262_145);
    assert_eq!(region(&table, last).unwrap()[0], last);
    assert_eq!(region(&table, last + 1), None);
}
#[test]
fn nested_allocation_lifetime() {
    let w = size_of::<usize>();
    let root = malloc(w * 2);
    let child = malloc(12);
    let parent = grant(root as u64).unwrap();
    let target = grant(child as u64).unwrap();
    unsafe {
        root.cast::<usize>().write(child as usize + 4);
    }
    let read = |ptr| access_link(ptr, parent[2], w as u32, None).unwrap().1;
    assert_eq!(read(root as u64), Some(target));
    assert_eq!(read(root as u64 + 1), None);
    unsafe {
        free(child);
    }
    assert_eq!(read(root as u64), None);
    assert_eq!(access(child as u64, target[2], 1, None), None);
    unsafe {
        free(root);
    }
}
#[test]
fn live_allocation_bounds() {
    let p = malloc(10);
    let a = p as u64;
    let [_, _, n] = grant(a + 1).unwrap();
    assert_eq!(access(a + 1, n, 8, Some(0x1357)), Some(0x1357));
    assert_eq!(access(a + 2, n, 1, None), Some(0x13));
    assert_eq!(access(a + 3, n, 8, None), None);
    assert_eq!(access(a, n + 1, 1, Some(1)), None);
    let new = unsafe { realloc(p, 16) };
    assert!(!new.is_null());
    assert_eq!(access(a, n, 1, None), None);
    let [_, _, next] = grant(new as u64).unwrap();
    assert_eq!(access(new as u64 + 1, next, 2, None), Some(0x1357));
    unsafe { free(new) }
    assert_eq!(access(new as u64, next, 1, None), None);
    assert_eq!(grant(&a as *const _ as u64), None);
}
