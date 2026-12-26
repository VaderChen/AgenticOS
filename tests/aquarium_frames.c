// 連結與桌面相同的礁岩與魚群素材，檢查高刷新率下的幀快取及暫停。
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../linux/wallpaper/aquarium.inc"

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
  // 第 26 秒，後排黃倒吊跨過右側珊瑚上緣。水域不得有矩形遮擋。
  assert(aq_render(2,26000));
  unsigned below=0,above=0;
  for(int y=218;y<258;y++)for(int x=912;x<954;x++){
    int i=y*AQUA_W+x;
    assert(!(tank.base[i]>>24));
    if(tank.depth[i] && tank.depth[i]<(124<<8)){
      if(y<242)above++;else below++;
    }
  }
  assert(above>150 && below>150);
  // 左側枝條間的水隙也要透出。實體礁岩仍遮住後排。
  assert(!(tank.base[148*AQUA_W+9]>>24));
  assert((tank.base[330*AQUA_W+1010]>>24)==124);
  assert(tank.depth[330*AQUA_W+1010]>=(124<<8));
  // 取樣完整日循環，檢查每條路線都由畫外進出、方向不突變且不超出沙床。
  for(unsigned lane=0;lane<3;lane++){
    struct ReefCrab a={0},b;
    bool active=reef_crab_pose(lane,0,&a);
    unsigned left=0,right=0;
    for(unsigned tick=1;tick<=864000;tick++){
      bool visible=reef_crab_pose(lane,tick*.1f,&b);
      if(visible){
        assert(b.y>668 && b.y<712);
        if(!active){
          assert(b.dir>0?b.x<0:b.x>AQUA_W);
          if(b.dir>0)left++;else right++;
        }else{
          float delta=(b.x-a.x)*b.dir;
          assert(b.dir==a.dir && delta>=-.01f && delta<12);
        }
        a=b;
      }else if(active)assert(a.dir>0?a.x>AQUA_W:a.x<0);
      active=visible;
    }
    assert(left>0 && right>0 && left+right==1800);
  }
  free(snapshot);
  free(tank.depth);
  free(tank.base);
}
