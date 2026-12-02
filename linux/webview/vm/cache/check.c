/* 驗證 Mesa Fossilize v6 索引中的每一筆 SHA-1 鍵、偏移、長度與資料檔相符。 */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define KEY 40
static uint32_t le32(const unsigned char *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static int header(FILE *f) {
  unsigned char b[16];
  const unsigned char magic[16] = {0x81,'F','O','S','S','I','L','I','Z','E','D','B',0,0,0,6};
  return f && fread(b,1,sizeof b,f) == sizeof b && !memcmp(b,magic,sizeof b);
}
int main(int argc, char **argv) {
  if (argc != 3) return 2;
  FILE *data=fopen(argv[1],"rb"), *index=fopen(argv[2],"rb");
  if (!header(data) || !header(index)) return 1;
  if (fseek(data,0,SEEK_END)) return 1;
  long extent=ftell(data);
  if (extent < 16 || extent > 16 * 1024 * 1024 || fseek(data,16,SEEK_SET)) return 1;
  unsigned char entry[64], record[56];
  size_t n; unsigned count=0;
  while ((n=fread(entry,1,sizeof entry,index))) {
    if (n != sizeof entry || le32(entry+40)!=8 || le32(entry+44)!=1 || le32(entry+52)!=8 ||
        le32(entry+60)!=0 || (long)le32(entry+56)!=ftell(data)+KEY) return 1;
    for (size_t i=0;i<KEY;++i) if (!isxdigit(entry[i])) return 1;
    if (fread(record,1,sizeof record,data)!=sizeof record || memcmp(entry,record,KEY)) return 1;
    uint32_t bytes=le32(record+40);
    if ((long)bytes > extent-ftell(data) || fseek(data,(long)bytes,SEEK_CUR)) return 1;
    ++count;
  }
  if (!count || ferror(index) || ftell(data)!=extent) return 1;
  printf("已驗證 %u 筆著色器快取資料。\n",count);
  return 0;
}
