/* 核對 Mesa Fossilize v6 資料與索引，並合併同一客體的訓練結果。 */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { key_size = 40, max_bytes = 16 * 1024 * 1024 };
static const unsigned char magic[16] = {0x81, 'F', 'O', 'S', 'S', 'I', 'L', 'I',
                                        'Z',  'E', 'D', 'B', 0,   0,   0,   6};

static uint32_t le32(const unsigned char *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
         (uint32_t)p[3] << 24;
}
static void store32(unsigned char *p, uint32_t value) {
  for (unsigned i = 0; i < 4; ++i)
    p[i] = (unsigned char)(value >> (8 * i));
}
static uint32_t offset_crc(const unsigned char *offset) {
  uint32_t crc = UINT32_MAX;
  for (unsigned i = 0; i < 8; ++i) {
    crc ^= offset[i];
    for (unsigned b = 0; b < 8; ++b)
      crc = (crc >> 1) ^ ((0u - (crc & 1u)) & 0xedb88320u);
  }
  return ~crc;
}
static int header(FILE *file) {
  unsigned char bytes[sizeof magic];
  return file && fread(bytes, 1, sizeof bytes, file) == sizeof bytes &&
         !memcmp(bytes, magic, sizeof bytes);
}

struct cache {
  FILE *data, *index;
  size_t count;
};
static int validate(struct cache *cache, const char *data_path,
                    const char *index_path) {
  cache->data = fopen(data_path, "rb");
  cache->index = fopen(index_path, "rb");
  if (!header(cache->data) || !header(cache->index) ||
      fseek(cache->data, 0, SEEK_END))
    return 0;
  long extent = ftell(cache->data);
  if (extent < 16 || extent > max_bytes || fseek(cache->data, 16, SEEK_SET))
    return 0;
  unsigned char entry[64], record[56];
  size_t n;
  while ((n = fread(entry, 1, sizeof entry, cache->index))) {
    if (n != sizeof entry || le32(entry + 40) != 8 || le32(entry + 44) != 1 ||
        le32(entry + 52) != 8 || le32(entry + 60) != 0 ||
        (long)le32(entry + 56) != ftell(cache->data) + key_size)
      return 0;
    if (le32(entry + 48) && le32(entry + 48) != offset_crc(entry + 56))
      return 0;
    for (size_t i = 0; i < key_size; ++i)
      if (!isxdigit(entry[i]))
        return 0;
    if (fread(record, 1, sizeof record, cache->data) != sizeof record ||
        memcmp(entry, record, key_size))
      return 0;
    uint32_t bytes = le32(record + 40);
    if ((long)bytes > extent - ftell(cache->data) ||
        fseek(cache->data, (long)bytes, SEEK_CUR))
      return 0;
    ++cache->count;
  }
  return cache->count && !ferror(cache->index) && ftell(cache->data) == extent;
}

struct item {
  unsigned char entry[64];
  unsigned source;
};
static int compare(const void *a, const void *b) {
  const struct item *left = a, *right = b;
  int by_key = memcmp(left->entry, right->entry, key_size);
  return by_key ? by_key : (int)left->source - (int)right->source;
}
static int collect(struct cache caches[2], struct item *items) {
  for (unsigned s = 0; s < 2; ++s) {
    if (fseek(caches[s].index, 16, SEEK_SET))
      return 0;
    for (size_t i = 0; i < caches[s].count; ++i, ++items) {
      if (fread(items->entry, 1, sizeof items->entry, caches[s].index) !=
          sizeof items->entry)
        return 0;
      items->source = s;
    }
  }
  return 1;
}
static int append(FILE *data, FILE *index, FILE *source,
                  unsigned char entry[64]) {
  unsigned char record[56], buffer[8192];
  if (fseek(source, le32(entry + 56) - key_size, SEEK_SET) ||
      fread(record, 1, sizeof record, source) != sizeof record)
    return 0;
  uint32_t bytes = le32(record + 40);
  long pos = ftell(data);
  if (pos < 0 || pos + (long)sizeof record + bytes > max_bytes)
    return 0;
  store32(entry + 56, (uint32_t)pos + key_size);
  /* Mesa 的索引以原始八位元組偏移寫入，保留可選的 Fossilize CRC32。 */
  if (le32(entry + 48))
    store32(entry + 48, offset_crc(entry + 56));
  if (fwrite(entry, 1, 64, index) != 64 ||
      fwrite(record, 1, sizeof record, data) != sizeof record)
    return 0;
  while (bytes) {
    size_t chunk = bytes < sizeof buffer ? bytes : sizeof buffer;
    if (fread(buffer, 1, chunk, source) != chunk ||
        fwrite(buffer, 1, chunk, data) != chunk)
      return 0;
    bytes -= (uint32_t)chunk;
  }
  return 1;
}
static int merge(struct cache caches[2], const char *out_data,
                 const char *out_index) {
  size_t count = caches[0].count + caches[1].count;
  struct item *items = malloc(count * sizeof *items);
  if (!items)
    return 0;
  int ok = collect(caches, items);
  if (ok)
    qsort(items, count, sizeof *items, compare);
  FILE *data = ok ? fopen(out_data, "wbx") : NULL;
  FILE *index = data ? fopen(out_index, "wbx") : NULL;
  int created_data = data != NULL, created_index = index != NULL;
  ok = index && fwrite(magic, 1, sizeof magic, data) == sizeof magic &&
       fwrite(magic, 1, sizeof magic, index) == sizeof magic;
  size_t unique = 0;
  for (size_t i = 0; ok && i < count; ++i) {
    if (i && !memcmp(items[i - 1].entry, items[i].entry, key_size))
      continue;
    ok = append(data, index, caches[items[i].source].data, items[i].entry);
    ++unique;
  }
  if (data && fclose(data))
    ok = 0;
  if (index && fclose(index))
    ok = 0;
  if (!ok) {
    if (created_data)
      remove(out_data);
    if (created_index)
      remove(out_index);
  } else {
    printf("兩種分塊各有 %zu、%zu 筆，封裝共 %zu 筆不重複的著色器。\n",
           caches[0].count, caches[1].count, unique);
  }
  free(items);
  return ok;
}
int main(int argc, char **argv) {
  struct cache caches[2] = {0};
  int combining = argc == 8 && !strcmp(argv[1], "--merge");
  if (!combining && argc != 3)
    return 2;
  char **files = argv + (combining ? 2 : 1);
  int ok = validate(&caches[0], files[0], files[1]);
  if (combining)
    ok = ok && validate(&caches[1], files[2], files[3]) &&
         merge(caches, files[4], files[5]);
  else if (ok)
    printf("已驗證 %zu 筆著色器快取資料。\n", caches[0].count);
  for (unsigned s = 0; s < 2; ++s) {
    if (caches[s].data)
      fclose(caches[s].data);
    if (caches[s].index)
      fclose(caches[s].index);
  }
  return ok ? 0 : 1;
}
