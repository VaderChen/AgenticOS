#pragma once
#include <poll.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

enum { DESKTOP_FOLDER_WAITERS = 2 };
struct DesktopItem { char kind, name[256], label[768]; };

int desktop_folder_count(void);
bool desktop_folder_path(int index,char *path,size_t capacity);
const struct DesktopItem *desktop_folder_item(int index);
unsigned desktop_folder_revision(void);
bool desktop_folder_waiting(void);
bool desktop_folder_failed(void);
bool desktop_folder_available(void);
bool desktop_folder_open(void);
bool desktop_folder_open_item(int index);
void desktop_folder_refresh(void);
void desktop_folder_prepare(bool active,uint64_t now,struct pollfd waiters[DESKTOP_FOLDER_WAITERS]);
unsigned desktop_folder_wait(uint64_t now,unsigned wait_ms);
void desktop_folder_poll(const struct pollfd waiters[DESKTOP_FOLDER_WAITERS],uint64_t now);
