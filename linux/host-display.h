#pragma once
#include <stdbool.h>

enum { HOST_FULLSCREEN_FRAME = 0x82, HOST_OTA_FRAME = 0x83, HOST_CLIPBOARD_FRAME = 0x84,
       HOST_DISPLAY_VISIBILITY_FRAME = 0x85, HOST_VOLUME_PICKER_FRAME = 0x86, HOST_VOLUME_REPLY_FRAME = 0x87,
       HOST_MEDIA_FRAME = 0x88 };
bool linux_host_fullscreen_supported(void);
