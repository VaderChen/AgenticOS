#include "system.h"
#ifdef AGENTICOS_LINUX
#include "../linux/ui/surface.h"
#include "../linux/monitor/monitor-view.h"
#endif
typedef struct {
    const char *name, *args, *description;
} Tool;
/* 參數規格用於客體輸入檢查，也會傳給 Agent 產生同一份工具結構。 */
static const Tool registry[] = {
#ifdef AGENTICOS_LINUX
    {"netinfo", "", "Read network interface names and current IP addresses on this device."},
    {"metrics", "", "Read the local CPU, RAM, GPU and available temperature sensors."},
#endif
    {"help", "", "List available kernel console commands."},
    {"uname", "", "Read the guest kernel name and architecture."},
    {"cpuinfo", "", "Read hardware CPU identity and the number of online processors."},
    {"uptime", "", "Read guest kernel monotonic uptime in milliseconds."},
    {"ps", "", "List scheduled guest kernel tasks, state, dispatch counts and run time."},
    {"free", "", "Read guest managed, allocated and available physical memory in pages."},
    {"memtest", "", "Test allocation, write and release of two temporary pages."},
    {"lsblk", "", "Inspect the guest data block device and its filesystem mount."},
    {"df", "", "Read filesystem entry capacity and file payload usage."},
    {"ls", "path", "List children of an absolute guest directory, starting at /."},
    {"stat", "path", "Read the type and size of an absolute guest file or directory."},
    {"cat", "path", "Read a UTF-8 file from the guest filesystem."},
    {"file_search", "path query", "Search AgenticFS file contents for literal case-sensitive text. Give an absolute file or recursively searched directory such as /. Returns tab-separated path, first matching line (1-based), and matching line count per file."},
    {"crc32", "path", "Verify a guest file against its stored checksum and return its IEEE CRC-32 in hexadecimal."},
    {"mkdir", "path", "Create a directory inside the guest filesystem when requested."},
    {"write", "path content",
     "Create or replace a UTF-8 guest file with the supplied content when requested."},
    {"rm", "path", "Remove one guest file or empty directory when requested."},
};
static bool eq(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}
const char *system_tools(void) {
    static char manifest[SYSTEM_TOOLS_BYTES];
    if (*manifest)
        return manifest;
    for (unsigned i = 0; i < sizeof registry / sizeof *registry; i++) {
        if (i)
            append(manifest, sizeof manifest, "\n");
        append(manifest, sizeof manifest, registry[i].name);
        append(manifest, sizeof manifest, "\t");
        append(manifest, sizeof manifest, registry[i].args);
        append(manifest, sizeof manifest, "\t");
        append(manifest, sizeof manifest, registry[i].description);
    }
    return manifest;
}
const char *system_run(const char *cmd, const char *path, const char *content, char *out) {
    out[0] = 0;
    const Tool *t = 0;
    for (unsigned i = 0; i < sizeof registry / sizeof *registry; i++)
        if (eq(cmd, registry[i].name)) {
            t = &registry[i];
            break;
        }
    if (!t)
        return "unknown_command";
    if ((!*t->args && *path) || (*content && !eq(t->args, "path content") && !eq(t->args, "path query")))
        return "invalid_arguments";
#ifdef AGENTICOS_LINUX
    if (eq(cmd,"metrics")) return monitor_local_snapshot(out,RESULT_BYTES) ? 0 : "sensor_read_failed";
    if (linux_system_value(cmd, out)) return 0;
#endif
    if (eq(cmd, "help")) {
        for (unsigned i = 0; i < sizeof registry / sizeof *registry; i++) {
            if (i)
                append(out, RESULT_BYTES, "\n");
            append(out, RESULT_BYTES, registry[i].name);
            if (*registry[i].args) {
                append(out, RESULT_BYTES, " ");
                append(out, RESULT_BYTES, registry[i].args);
            }
        }
    } else if (eq(cmd, "uname") || eq(cmd, "cpuinfo")) {
        append(out, RESULT_BYTES, "AgenticOS ");
        append(out, RESULT_BYTES, hal.arch);
        if (eq(cmd, "cpuinfo")) {
            append(out, RESULT_BYTES, " online_cpus=1 ");
            hal.cpu_info(out, RESULT_BYTES);
        }
    } else if (eq(cmd, "ps")) {
        task_list(out, RESULT_BYTES);
    } else if (eq(cmd, "uptime")) {
        append(out, RESULT_BYTES, "uptime_ms=");
        append_u64(out, RESULT_BYTES, hal.millis());
    } else if (eq(cmd, "free")) {
        uint64_t total = memory_pages(false), available = memory_pages(true);
        append(out, RESULT_BYTES, "page_bytes=4096 managed=");
        append_u64(out, RESULT_BYTES, total);
        append(out, RESULT_BYTES, " allocated=");
        append_u64(out, RESULT_BYTES, total - available);
        append(out, RESULT_BYTES, " free=");
        append_u64(out, RESULT_BYTES, available);
    } else if (eq(cmd, "memtest")) {
        uint64_t before = memory_pages(true);
        uint8_t *p = allocate_pages(2);
        if (!p)
            return "allocation_failed";
        volatile uint8_t *data = p;
        for (unsigned i = 0; i < 8192; i++)
            data[i] = (uint8_t)i;
        bool ok = true;
        for (unsigned i = 0; i < 8192; i++)
            if (data[i] != (uint8_t)i)
                ok = false;
        if (!release_pages(p) || !ok || memory_pages(true) != before)
            return "memory_test_failed";
        append(out, RESULT_BYTES, "allocated_verified_released_pages=2");
    } else
        return fs_command(cmd, eq(cmd, "ls") && !*path ? "/" : path, content, out);
    return 0;
}
/* 線路傳輸格式：序號、命令、路徑、內容，以 tab 分隔；最後一欄可包含 tab 與換行。 */
void system_request(const char *request) {
    char id[24] = {0}, cmd[24] = {0}, path[PATH_BYTES] = {0};
    char *fields[] = {id, cmd, path};
    size_t caps[] = {sizeof id, sizeof cmd, sizeof path};
    static char output[RESULT_BYTES], response[RESULT_BYTES + 64];
    const char *err = 0;
    for (unsigned i = 0; i < 3; i++) {
        size_t n = 0;
        while (*request && *request != '\t') {
            if (n + 1 >= caps[i]) {
                err = "argument_too_long";
                break;
            }
            fields[i][n++] = *request++;
        }
        if (err)
            break;
        if (*request != '\t') {
            err = "invalid_arguments";
            break;
        }
        request++;
    }
    if (!err)
        err = system_run(cmd, path, request, output);
    response[0] = 0;
    append(response, sizeof response, id);
    append(response, sizeof response, err ? "\terror\t" : "\tok\t");
    append(response, sizeof response, err ? err : output);
    send_frame('r', response);
}
