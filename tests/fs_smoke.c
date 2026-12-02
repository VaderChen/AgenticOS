/* 記憶體區塊裝置可在任一寫入／flush 注入失敗，再以持久化副本冷掛載。 */
#include "../kernel/system.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
const Hardware hal = {0};
enum { SECTORS = 2048 };
static uint8_t bytes[SECTORS][SECTOR], persisted[SECTORS][SECTOR], baseline[SECTORS][SECTOR];
static int countdown = -1;
static bool fault(void) { return countdown >= 0 && countdown-- == 0; }
static bool transfer(bool write, uint64_t start, unsigned n, void *p) {
    if (start + n > SECTORS)
        return false;
    if (write && fault())
        return false;
    if (write)
        memcpy(bytes[start], p, n * SECTOR);
    else
        memcpy(p, bytes[start], n * SECTOR);
    return true;
}
static bool flush(void) {
    if (fault())
        return false;
    memcpy(persisted, bytes, sizeof bytes);
    return true;
}
static BlockDevice disk = {SECTORS, transfer, flush};
static char out[RESULT_BYTES];
static const char *run(const char *name, const char *path, const char *value) {
    out[0] = 0;
    return fs_command(name, path, value, out);
}
int main(void) {
    memcpy(bytes, "AgenticFS-v1", 13);
    fs_mount(&disk);
    assert(!run("mkdir", "/工作", ""));
    assert(!run("write", "/工作/筆記", "第一版"));
    assert(run("mkdir", "/工作/..", ""));
    assert(run("rm", "/工作", ""));
    memcpy(baseline, persisted, sizeof baseline);
    for (int i = 0; i <= 4; i++) {
        memcpy(bytes, baseline, sizeof bytes);
        memcpy(persisted, baseline, sizeof bytes);
        fs_mount(&disk);
        countdown = i;
        const char *error = run("write", "/工作/筆記", "第二版");
        assert((i < 4) == (error != NULL));
        countdown = -1;
        memcpy(bytes, persisted, sizeof bytes);
        fs_mount(&disk);
        assert(!run("cat", "/工作/筆記", ""));
        assert(!strcmp(out, i < 4 ? "第一版" : "第二版"));
    }
    /* 損壞最新資料後，選回同一項目的前一份有效索引與內容。 */
    bytes[20][0] ^= 1;
    assert(!strcmp(run("crc32", "/工作/筆記", ""), "disk_io_error"));
    fs_mount(&disk);
    assert(!run("cat", "/工作/筆記", "") && !strcmp(out, "第一版"));
    char path[64];
    for (int i = 2; i < FS_SLOTS; i++) {
        snprintf(path, sizeof path, "/file%d", i);
        assert(!run("write", path, "x"));
    }
    assert(!strcmp(run("write", "/overflow", "x"), "no_free_entries"));
    assert(!run("rm", "/file2", ""));
    assert(!run("write", "/reused", "x"));
    assert(!run("write", "/reused", "123456789"));
    assert(!run("crc32", "/reused", "") && !strcmp(out, "cbf43926"));
    assert(!run("write", "/reused", ""));
    assert(!run("crc32", "/reused", "") && !strcmp(out, "00000000"));
    assert(!strcmp(run("crc32", "/", ""), "not_file"));
    puts("通過雙份索引、故障注入、中文路徑、目錄保護與滿碟回收。");
}
