//! Android NDK bits/sysconf.h 的編號，供原生與 DEX 兩條路徑查詢。
const CLOCK: i32 = 0x06;
const PAGE: i32 = 0x27;
const PAGE_ALT: i32 = 0x28;
const CONFIGURED: i32 = 0x60;
const ONLINE: i32 = 0x61;
#[allow(dead_code)]
pub fn constant(name: &str) -> Option<i32> {
    Some(match name {
        "_SC_CLK_TCK" => CLOCK,
        "_SC_PAGESIZE" => PAGE,
        "_SC_PAGE_SIZE" => PAGE_ALT,
        "_SC_NPROCESSORS_CONF" => CONFIGURED,
        "_SC_NPROCESSORS_ONLN" => ONLINE,
        _ => return None,
    })
}
pub fn query(key: i32, cpus: usize) -> Option<libc::c_long> {
    Some(match key {
        CLOCK => unsafe { libc::sysconf(libc::_SC_CLK_TCK) },
        PAGE | PAGE_ALT => unsafe { libc::sysconf(libc::_SC_PAGESIZE) },
        CONFIGURED | ONLINE => cpus.max(1) as libc::c_long,
        _ => return None,
    })
}
