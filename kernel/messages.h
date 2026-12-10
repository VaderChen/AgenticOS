#pragma once
#include <stddef.h>
#include <stdint.h>

/* 每筆通知代表狀態已改變。接收端從擁有該狀態的元件取得最新快照。 */
enum DesktopMessageTopic {
    DESKTOP_MODE_CHANGED   = 1u << 0, /* HomeMode 位元 */
    DESKTOP_WINDOW_CHANGED = 1u << 1, /* WinId 位元 */
    DESKTOP_STATUS_CHANGED = 1u << 2, /* StatusParts 位元 */
    DESKTOP_THEME_CHANGED  = 1u << 3, /* 外觀需要重新套用 */
    DESKTOP_WIDGET_CHANGED = 1u << 4, /* ThemeWidget 位元 */
    DESKTOP_CONTENT_CHANGED = 1u << 5, /* DesktopContentParts 位元 */
};

enum DesktopContentParts {
    DESKTOP_CLIPBOARD_ENTRIES = 1u << 0, /* 歷史項目、內容或順序 */
    DESKTOP_CLIPBOARD_SUMMARY = 1u << 1, /* 啟用狀態或筆數 */
};

struct DesktopSubscription {
    uint32_t topics;
    uint64_t parts; /* 同一主題下需要的變更位元，UINT64_MAX 代表全部。 */
    void (*receive)(uint32_t topic,uint64_t changed);
};
void desktop_message_publish(uint32_t topic,uint64_t changed);
void desktop_messages_deliver(const struct DesktopSubscription *entries,size_t count);
