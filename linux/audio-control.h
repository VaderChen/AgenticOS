#pragma once
#include <stdbool.h>
int linux_volume(void);
bool linux_volume_set(int percent);
bool linux_volume_step(int direction);
bool linux_volume_mute(void);
