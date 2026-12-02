/* 與封裝客體以匿名 socketpair 通訊。只有固定名稱與大小範圍的檔案可被建立。 */
static int cache_channel[2];

static int capture_cache(int fd, const char *output) {
  char sizes[17] = {0};
  if (!transfer(fd, "B", 1, 1) || !transfer(fd, sizes, 16, 0)) return 0;
  const char *const names[] = {"stock.foz", "stock_idx.foz"};
  for (unsigned n = 0; n < 2; ++n) {
    char size[9] = {0}, path[1024], bytes[8192];
    memcpy(size,sizes + n * 8,8);
    if (strspn(size,"0123456789abcdef") != 8) return 0;
    unsigned long count = strtoul(size,NULL,16);
    if (count <= 16 || count > 16 * 1024 * 1024) return 0;
    int len = snprintf(path,sizeof path,"%s/%s",output,names[n]);
    if (len < 0 || (size_t)len >= sizeof path) return 0;
    FILE *file = fopen(path,"wb");
    if (!file) return 0;
    int ok = 1;
    while (count && ok) {
      size_t chunk = count > sizeof bytes ? sizeof bytes : count;
      ok = transfer(fd,bytes,chunk,0) && fwrite(bytes,1,chunk,file) == chunk;
      count -= chunk;
    }
    if (fclose(file) || !ok) return 0;
  }
  return 1;
}
