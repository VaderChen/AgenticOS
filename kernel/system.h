#pragma once
#include "kernel.h"
void *memset(void *, int, size_t);
void *memcpy(void *, const void *, size_t);
enum { SECTOR = 512, FILE_BYTES = 4096, FS_SLOTS = 64, PATH_BYTES = 96, RESULT_BYTES = 12288 };
enum { SYSTEM_TOOLS_BYTES = 2048 };
typedef struct {
    uint64_t sectors;
    bool (*transfer)(bool write, uint64_t lba, unsigned sectors, void *buffer);
    bool (*flush)(void);
} BlockDevice;
const BlockDevice *platform_disk(void);
void fs_mount(const BlockDevice *);
const char *fs_command(const char *command, const char *path, const char *content, char *out);
const char *system_tools(void);
const char *system_run(const char *command, const char *path, const char *content, char *out);
void system_request(const char *request);
uint64_t memory_pages(bool available);
bool release_pages(void *);
void append_u64(char *, size_t, uint64_t);
bool task_register(const char *, void (*)(void));
void task_list(char *, size_t);
void scheduler_run(void) __attribute__((noreturn));
