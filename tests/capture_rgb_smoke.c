#include "../linux/graphics/pixels.h"
#include <assert.h>
#include <string.h>

// 涵蓋 16 像素向量邊界、尾段和非對齊的封包起點。
int main(void) {
  uint32_t src[259];
  uint8_t dst[sizeof src];
  for (unsigned i=0;i<259;i++) src[i]=0xa5917cf3u*(i+1);
  for (unsigned offset=0;offset<4;offset++)
    for (unsigned n=0;n<=256;n++)
      for (unsigned swap=0;swap<2;swap++) {
        memset(dst,0xcd,sizeof dst);
        uint8_t *out=dst+offset+1;
        graphics_pack_24(out,src+offset,n,swap);
        assert(out[-1]==0xcd && out[3*n]==0xcd);
        for (unsigned i=0;i<n;i++)
          for (unsigned c=0;c<3;c++)
            assert(out[3*i+c]==(uint8_t)(src[i+offset]>>(8*(swap ? 2-c:c))));
      }
  return 0;
}
