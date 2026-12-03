#include "system.h"
/* 每個項目各有兩份資料與索引。先落盤資料，再提交有世代號及 CRC 的索引。 */
enum { SLOT_MAGIC = 0x31534641, UNUSED = 0, FILE_NODE = 1, DIRECTORY = 2, BANK_SECTORS = 9 };
typedef struct {
    uint32_t magic, crc;
    uint64_t generation;
    uint32_t kind, size, payload_crc;
    char path[PATH_BYTES];
    uint8_t reserved[SECTOR - 28 - PATH_BYTES];
} Record;
_Static_assert(sizeof(Record) == SECTOR, "索引必須佔用一個磁區");
typedef struct {
    Record record;
    unsigned bank;
} Node;
static Node nodes[FS_SLOTS];
static uint8_t data[FILE_BYTES];
static const BlockDevice *dev;
static bool mounted;
static bool equal(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}
static uint32_t crc(const void *bytes, size_t n) {
    /* 每次處理四個位元。新舊磁碟皆使用相同的 IEEE CRC-32。 */
    static const uint32_t nibble[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
        0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
        0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c
    };
    const uint8_t *p = bytes;
    uint32_t c = ~0u;
    while (n--) {
        c ^= *p++;
        c = (c >> 4) ^ nibble[c & 15];
        c = (c >> 4) ^ nibble[c & 15];
    }
    return ~c;
}
static uint64_t sector(unsigned slot, unsigned bank) {
    return 1 + (slot * 2 + bank) * BANK_SECTORS;
}
static bool valid_path(const char *path) {
    if (*path != '/' || length(path) >= PATH_BYTES)
        return false;
    const char *part = path + 1;
    if (!*part)
        return true;
    for (const char *p = part;; p++) {
        if (*p && (uint8_t)*p < 32)
            return false;
        if (*p && *p != '/')
            continue;
        size_t n = p - part;
        if (!n || (n == 1 && *part == '.') || (n == 2 && *part == '.' && part[1] == '.'))
            return false;
        if (!*p)
            break;
        part = p + 1;
    }
    return true;
}
static bool child(const char *parent, const char *path) {
    if (equal(parent, "/"))
        return path[0] == '/' && path[1];
    while (*parent && *parent == *path) {
        parent++;
        path++;
    }
    return !*parent && *path == '/' && path[1];
}
static int lookup(const char *path) {
    for (unsigned i = 0; i < FS_SLOTS; i++)
        if (nodes[i].record.kind && equal(nodes[i].record.path, path))
            return (int)i;
    return -1;
}
static bool parent_exists(const char *path) {
    char parent[PATH_BYTES] = {0};
    size_t last = 0;
    for (size_t i = 0; path[i]; i++)
        if (path[i] == '/')
            last = i;
    if (!last)
        return true;
    memcpy(parent, path, last);
    int index = lookup(parent);
    return index >= 0 && nodes[index].record.kind == DIRECTORY;
}
static bool valid_record(Record *r) {
    uint32_t expected = r->crc;
    r->crc = 0;
    bool ok = expected == crc(r, sizeof *r);
    r->crc = expected;
    return ok && r->magic == SLOT_MAGIC && r->generation && r->kind <= DIRECTORY &&
           r->size <= FILE_BYTES && (r->kind == FILE_NODE || !r->size) &&
           r->path[PATH_BYTES - 1] == 0 &&
           (r->kind == UNUSED || (valid_path(r->path) && !equal(r->path, "/")));
}
void fs_mount(const BlockDevice *disk) {
    mounted = false;
    dev = disk;
    memset(nodes, 0, sizeof nodes);
    if (!dev || dev->sectors < sector(FS_SLOTS, 0) || !dev->transfer(false, 0, 1, data))
        return;
    const char signature[] = "AgenticFS-v1";
    for (unsigned i = 0; i < sizeof signature; i++)
        if (data[i] != (uint8_t)signature[i])
            return;
    for (unsigned slot = 0; slot < FS_SLOTS; slot++) {
        bool damaged = false;
        for (unsigned bank = 0; bank < 2; bank++) {
            Record r;
            uint64_t lba = sector(slot, bank);
            if (!dev->transfer(false, lba, 1, &r))
                return;
            if (!r.magic && !r.generation && !r.crc)
                continue;
            if (!valid_record(&r)) {
                damaged = true;
                continue;
            }
            if (r.size) {
                if (!dev->transfer(false, lba + 1, (r.size + 511) / 512, data))
                    return;
                if (crc(data, r.size) != r.payload_crc) {
                    damaged = true;
                    continue;
                }
            }
            if (r.generation > nodes[slot].record.generation)
                nodes[slot] = (Node){r, bank};
        }
        if (damaged && !nodes[slot].record.generation)
            return;
    }
    for (unsigned i = 0; i < FS_SLOTS; i++) {
        Record *r = &nodes[i].record;
        if (r->kind && (lookup(r->path) != (int)i || !parent_exists(r->path)))
            return;
    }
    mounted = true;
}
static const char *commit(unsigned slot, unsigned kind, const char *path, const char *text) {
    Node *node = &nodes[slot];
    if (node->record.generation == UINT64_MAX)
        return "generation_limit";
    unsigned bank = node->bank ^ 1;
    uint64_t lba = sector(slot, bank);
    Record r = {.magic = SLOT_MAGIC, .generation = node->record.generation + 1, .kind = kind};
    append(r.path, sizeof r.path, path);
    r.size = length(text);
    if (r.size) {
        memset(data, 0, FILE_BYTES);
        memcpy(data, text, r.size);
        r.payload_crc = crc(data, r.size);
        if (!dev->transfer(true, lba + 1, (r.size + 511) / 512, data) || !dev->flush())
            goto uncertain;
    }
    r.crc = crc(&r, sizeof r);
    if (!dev->transfer(true, lba, 1, &r) || !dev->flush())
        goto uncertain;
    *node = (Node){r, bank};
    return 0;
uncertain:
    mounted = false;
    return "disk_io_error";
}
static bool read_payload(unsigned slot) {
    const Node *n = &nodes[slot];
    unsigned size = n->record.size;
    return (!size || dev->transfer(false, sector(slot, n->bank) + 1, (size + 511) / 512, data)) &&
           crc(data, size) == n->record.payload_crc;
}

static const char *file_search(const char *path, int file, const char *query, char *out) {
    size_t n = length(query);
    if (!n || n > FILE_BYTES)
        return "invalid_search_query";
    for (size_t i = 0; i < n; i++)
        if (query[i] == '\n' || query[i] == '\r')
            return "invalid_search_query";

    /* 同一份前綴表供整個搜尋使用，重複字元也只掃描一次檔案內容。 */
    uint16_t prefix[FILE_BYTES];
    prefix[0] = 0;
    for (size_t i = 1, matched = 0; i < n; i++) {
        while (matched && query[matched] != query[i])
            matched = prefix[matched - 1];
        if (query[matched] == query[i])
            matched++;
        prefix[i] = (uint16_t)matched;
    }

    append(out, RESULT_BYTES, "path\tfirst_line\tmatched_lines");
    for (unsigned slot = 0; slot < FS_SLOTS; slot++) {
        const Record *r = &nodes[slot].record;
        if (r->kind != FILE_NODE || r->size < n ||
            (file >= 0 ? slot != (unsigned)file : !child(path, r->path)))
            continue;
        if (!read_payload(slot))
            return "disk_io_error";
        unsigned line = 1, first = 0, hits = 0;
        size_t matched = 0;
        for (unsigned pos = 0; pos < r->size; pos++) {
            uint8_t byte = data[pos];
            if (byte == '\n') {
                line++;
                matched = 0;
            } else if (matched < n) {
                while (matched && (uint8_t)query[matched] != byte)
                    matched = prefix[matched - 1];
                if ((uint8_t)query[matched] == byte) {
                    matched++;
                    if (matched == n) {
                        if (!hits)
                            first = line;
                        hits++;
                    }
                }
            }
        }
        if (hits) {
            append(out, RESULT_BYTES, "\n");
            append(out, RESULT_BYTES, r->path);
            append(out, RESULT_BYTES, "\t");
            append_number(out, RESULT_BYTES, first);
            append(out, RESULT_BYTES, "\t");
            append_number(out, RESULT_BYTES, hits);
        }
    }
    return 0;
}

const char *fs_command(const char *cmd, const char *path, const char *content, char *out) {
    if (equal(cmd, "lsblk")) {
        if (!dev)
            return "no_data_device";
        append(out, RESULT_BYTES, 
#ifdef AGENTICOS_LINUX
               "agenticfs-file sector_bytes=512 sectors="
#else
               "nvme0n1 sector_bytes=512 sectors="
#endif
        );
        append_u64(out, RESULT_BYTES, dev->sectors);
        append(out, RESULT_BYTES, mounted ? " mount=/ type=AgenticFS-v1" : " mount=unavailable");
        return 0;
    }
    if (!mounted)
        return "filesystem_unavailable";
    if (equal(cmd, "df")) {
        unsigned used = 0, bytes = 0;
        for (unsigned i = 0; i < FS_SLOTS; i++) {
            used += nodes[i].record.kind != 0;
            bytes += nodes[i].record.size;
        }
        append(out, RESULT_BYTES, "AgenticFS-v1 / entries=");
        append_number(out, RESULT_BYTES, used);
        append(out, RESULT_BYTES, "/64 payload_used_bytes=");
        append_number(out, RESULT_BYTES, bytes);
        append(out, RESULT_BYTES, " free_entries=");
        append_number(out, RESULT_BYTES, FS_SLOTS - used);
        append(out, RESULT_BYTES, " file_limit_bytes=4096");
        return 0;
    }
    if (!valid_path(path))
        return "invalid_absolute_path";
    bool root = equal(path, "/");
    int i = lookup(path);
    unsigned kind = root ? DIRECTORY : (i < 0 ? UNUSED : nodes[i].record.kind);
    if (equal(cmd, "file_search"))
        return kind ? file_search(path, kind == FILE_NODE ? i : -1, content, out) : "not_found";
    if (equal(cmd, "ls")) {
        if (kind != DIRECTORY)
            return "not_directory";
        for (unsigned j = 0; j < FS_SLOTS; j++) {
            Record *r = &nodes[j].record;
            if (!r->kind || !child(path, r->path))
                continue;
            const char *name = r->path + length(path) + (!root);
            bool direct = true;
            for (const char *p = name; *p; p++)
                if (*p == '/')
                    direct = false;
            if (!direct)
                continue;
            if (*out)
                append(out, RESULT_BYTES, "\n");
            append(out, RESULT_BYTES, name);
            if (r->kind == DIRECTORY)
                append(out, RESULT_BYTES, "/");
        }
        return 0;
    }
    if (equal(cmd, "stat")) {
        if (!kind)
            return "not_found";
        append(out, RESULT_BYTES, kind == DIRECTORY ? "directory " : "file ");
        append(out, RESULT_BYTES, path);
        append(out, RESULT_BYTES, " bytes=");
        append_number(out, RESULT_BYTES, i < 0 ? 0 : nodes[i].record.size);
        return 0;
    }
    bool checksum = equal(cmd, "crc32");
    if (checksum || equal(cmd, "cat")) {
        if (kind != FILE_NODE)
            return "not_file";
        const Record *r = &nodes[i].record;
        if (!read_payload(i))
            return "disk_io_error";
        if (checksum) {
            uint32_t value = r->payload_crc;
            for (unsigned digit = 0; digit < 8; digit++) {
                out[digit] = "0123456789abcdef"[value >> 28];
                value <<= 4;
            }
            out[8] = 0;
            return 0;
        }
        memcpy(out, data, r->size);
        out[r->size] = 0;
        return 0;
    }
    if (root)
        return "root_directory";
    if (equal(cmd, "rm")) {
        if (!kind)
            return "not_found";
        for (unsigned j = 0; j < FS_SLOTS; j++)
            if (nodes[j].record.kind && child(path, nodes[j].record.path))
                return "directory_not_empty";
        return commit(i, UNUSED, "", "");
    }
    bool mkdir = equal(cmd, "mkdir");
    if (!mkdir && !equal(cmd, "write"))
        return "unknown_command";
    if (!parent_exists(path))
        return "parent_not_directory";
    if ((mkdir && kind) || kind == DIRECTORY)
        return "already_exists";
    if (length(content) > FILE_BYTES)
        return "file_too_large";
    if (i < 0) {
        for (i = 0; i < FS_SLOTS; i++)
            if (!nodes[i].record.kind)
                break;
        if (i == FS_SLOTS)
            return "no_free_entries";
    }
    return commit(i, mkdir ? DIRECTORY : FILE_NODE, path, mkdir ? "" : content);
}
