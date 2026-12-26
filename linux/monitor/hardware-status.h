#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
void linux_battery_sample(uint64_t now, char *level, size_t cap, char *status, size_t status_cap);
bool linux_battery_host(const char *message);
int linux_battery_estimate_fd(void);
bool linux_battery_estimate_pending(void);
bool linux_battery_estimate_poll(uint64_t now, bool visible, short events);
const char *linux_battery_estimate_text(bool *loading);
