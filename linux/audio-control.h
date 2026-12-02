#pragma once
#include <stdbool.h>
#include <stdint.h>
int linux_volume(void);
int linux_volume_sample(uint64_t now);
bool linux_volume_set(int percent);
bool linux_volume_step(int direction);
bool linux_volume_mute(void);
