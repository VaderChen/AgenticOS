// 連結與桌面相同的礁岩與魚群素材，檢查高刷新率下的幀快取及暫停。
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../linux/aquarium.inc"

int main(void){
  const size_t bytes=AQUA_SIZE*sizeof(uint32_t);
  uint32_t *snapshot=malloc(bytes);
  assert(snapshot && AQUA_FPS==30);
  for(unsigned scene=1;scene<=2;scene++){
    assert(aq_still(scene) && tank.type==scene && tank.frame==0);
    if(scene==2)assert(tank.depth);
    unsigned changes=0;
    for(unsigned ms=1;ms<=1000;ms++){
      uint64_t previous=tank.frame;
      assert(aq_render(scene,ms));
      if(tank.frame!=previous)changes++;
    }
    assert(changes==30 && tank.frame==30);
    memcpy(snapshot,tank.image,bytes);
    for(unsigned i=0;i<120;i++)assert(aq_still(scene)==tank.image);
    assert(tank.frame==30 && !memcmp(snapshot,tank.image,bytes));
    assert(aq_render(scene,1033) && tank.frame==30);
    assert(aq_render(scene,1034) && tank.frame==31 && memcmp(snapshot,tank.image,bytes));
    assert(aq_render(scene,5000) && tank.frame==150);
  }
  free(snapshot);
  free(tank.depth);
  free(tank.base);
}
