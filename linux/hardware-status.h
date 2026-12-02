#pragma once
#include <stddef.h>
#include <stdint.h>
void linux_battery_sample(uint64_t now, char *level, size_t cap, char *status, size_t status_cap);
