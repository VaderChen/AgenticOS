#pragma once
#include <stdbool.h>
#include <stdint.h>
bool linux_host_aquarium(const uint64_t request[8]);

enum { HOST_FULLSCREEN_FRAME = 0x82, HOST_OTA_FRAME = 0x83, HOST_CLIPBOARD_FRAME = 0x84,
       HOST_DISPLAY_VISIBILITY_FRAME = 0x85, HOST_VOLUME_PICKER_FRAME = 0x86, HOST_VOLUME_REPLY_FRAME = 0x87,
       HOST_MEDIA_FRAME = 0x88, HOST_SHARE_FRAME = 0x89, HOST_BATTERY_FRAME = 0x8b };
bool linux_host_fullscreen_supported(void);
