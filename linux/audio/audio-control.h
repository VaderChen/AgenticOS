#pragma once
#include <stdbool.h>
#include <stdint.h>
int linux_volume(void);
/* 讀取已連線的混音器，不啟動裝置或重套已儲存的音量。 */
int linux_volume_status(void);
int linux_volume_sample(uint64_t now);
void linux_volume_refresh_route(void);
bool linux_volume_set(int percent);
bool linux_volume_step(int direction);
bool linux_volume_mute(void);
bool linux_volume_set_muted(bool muted);
