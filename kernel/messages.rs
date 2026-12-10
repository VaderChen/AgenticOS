//! 桌面狀態變更的信箱。同一輪、同一主題的變更位元會合併。
//! 先取出整批快照再呼叫訂閱者，回呼中發布的通知留給下一輪。
#![cfg_attr(target_os = "uefi", no_std)]
use core::sync::atomic::{AtomicU32, AtomicU64, Ordering};

const CAPACITY: usize = u32::BITS as usize;
struct Mailbox {
    pending: AtomicU32,
    changes: [AtomicU64; CAPACITY],
}

impl Mailbox {
    const fn new() -> Self {
        Self {
            pending: AtomicU32::new(0),
            changes: [const { AtomicU64::new(0) }; CAPACITY],
        }
    }

    fn publish(&self, topic: u32, changed: u64) {
        if !topic.is_power_of_two() || changed == 0 {
            return;
        }
        self.changes[topic.trailing_zeros() as usize].fetch_or(changed, Ordering::Relaxed);
        self.pending.fetch_or(topic, Ordering::Release);
    }

    fn deliver(&self, mut notify: impl FnMut(u32, u64)) {
        if self.pending.load(Ordering::Acquire) == 0 {
            return;
        }
        let topics = self.pending.swap(0, Ordering::Acquire);
        let mut snapshot = [0u64; CAPACITY];
        let mut remaining = topics;
        while remaining != 0 {
            let slot = remaining.trailing_zeros() as usize;
            snapshot[slot] = self.changes[slot].swap(0, Ordering::AcqRel);
            remaining &= remaining - 1;
        }
        remaining = topics;
        while remaining != 0 {
            let slot = remaining.trailing_zeros() as usize;
            if snapshot[slot] != 0 {
                notify(1u32 << slot, snapshot[slot]);
            }
            remaining &= remaining - 1;
        }
    }
}

static MAILBOX: Mailbox = Mailbox::new();

#[repr(C)]
pub struct Subscription {
    topics: u32,
    parts: u64,
    receive: extern "C" fn(u32, u64),
}

#[unsafe(no_mangle)]
pub extern "C" fn desktop_message_publish(topic: u32, changed: u64) {
    MAILBOX.publish(topic, changed);
}

/// 由桌面主迴圈派送，訂閱表須在本次呼叫期間有效。
#[unsafe(no_mangle)]
pub unsafe extern "C" fn desktop_messages_deliver(entries: *const Subscription, count: usize) {
    if entries.is_null() {
        return;
    }
    let subscribers = unsafe { core::slice::from_raw_parts(entries, count) };
    MAILBOX.deliver(|topic, changed| {
        for listener in subscribers {
            let selected = changed & listener.parts;
            if listener.topics & topic != 0 && selected != 0 {
                (listener.receive)(topic, selected);
            }
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn snapshot_merges_changes_and_defers_replies() {
        let bus = Mailbox::new();
        bus.publish(1, 1);
        bus.publish(1, 4);
        bus.publish(2, 2);
        bus.publish(3, 8);
        bus.publish(4, 0);
        let mut first = Vec::new();
        bus.deliver(|topic, changed| {
            first.push((topic, changed));
            if topic == 1 {
                bus.publish(2, 4);
                bus.publish(8, 1);
            }
        });
        assert_eq!(first, [(1, 5), (2, 2)]);
        let mut next = Vec::new();
        bus.deliver(|t, c| next.push((t, c)));
        assert_eq!(next, [(2, 4), (8, 1)]);
        bus.deliver(|_, _| panic!("重複派送"));
    }
}

#[cfg(test)]
mod subscriptions {
    use super::*;

    #[test]
    fn subscribers_receive_only_matching_topics_and_parts() {
        static SEEN: AtomicU64 = AtomicU64::new(0);
        extern "C" fn primary(_: u32, value: u64) {
            SEEN.fetch_or(value, Ordering::Relaxed);
        }
        extern "C" fn secondary(_: u32, value: u64) {
            SEEN.fetch_or(value << 8, Ordering::Relaxed);
        }
        let entries = [
            Subscription {
                topics: 1,
                parts: u64::MAX,
                receive: primary,
            },
            Subscription {
                topics: 3,
                parts: 4,
                receive: secondary,
            },
        ];
        desktop_message_publish(1, 1);
        desktop_message_publish(2, 6);
        unsafe {
            desktop_messages_deliver(entries.as_ptr(), entries.len());
        }
        assert_eq!(SEEN.load(Ordering::Relaxed), 0x0401);
    }
}
