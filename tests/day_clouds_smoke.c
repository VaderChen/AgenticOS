// 從標準輸入讀取 --day-cycle-render 的畫格，輸出合成後的 RGB24。
#include <stdio.h>
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../linux/wallpaper/day-clouds.h"

static struct DayClouds clouds;
static uint32_t pixels[DAY_PIXELS],base[DAY_PIXELS];
static uint8_t rgb[3*DAY_PIXELS];

static int write_frame(void);

int main(int argc,char **argv) {
    if(argc<3 || argc>4)return 2;
    unsigned frames=argc==4?strtoul(argv[3],NULL,10):1;
    if(!frames || frames>2400)return 2;
    unsigned seed=strtoul(argv[1],NULL,10);
    uint64_t ms=strtoull(argv[2],NULL,10);
    uint32_t count;
    if(fread(&count,4,1,stdin)!=1 || !count || fread(rgb,1,sizeof rgb,stdin)!=sizeof rgb)return 3;
    while(getchar()!=EOF){}
    for(unsigned i=0;i<DAY_PIXELS;i++)
        pixels[i]=0xff000000u|(rgb[i*3]<<16)|(rgb[i*3+1]<<8)|rgb[i*3+2];
    clock_t start=clock();
    for(unsigned i=0;i<32;i++)clouds_init(&clouds,seed+31-i);
    fprintf(stderr,"%.3f ms\n",1000.*(clock()-start)/CLOCKS_PER_SEC/32);
    // 任一方向穿越建物輪廓都應逐像素淡出，且不能把雲畫在前景。
    unsigned full=0;
    for(int y=0;y<SKY_ROWS;y++){
        for(int x=0;x<SKY_WIDTH;x++){
            int value=clouds.coverage[y][x];
            assert(value<=SKY_FADE);
            if(y>=clouds.sky[x+SKY_LEFT])assert(!value);
            if(x)assert(abs(value-clouds.coverage[y][x-1])<=2);
            if(y)assert(abs(value-clouds.coverage[y-1][x])<=2);
            full+=value==SKY_FADE;
        }
    }
    assert(full>100000);
    memcpy(base,pixels,sizeof base);
    for(unsigned frame=0;frame<frames;frame++){
        memcpy(pixels,base,sizeof base);
        clouds_draw(&clouds,pixels,ms+frame*125);
        if(write_frame())return 5;
    }
    return 0;
}

static int write_frame(void) {
    unsigned changed=0;
    for(unsigned i=0;i<DAY_PIXELS;i++){
        for(unsigned c=0;c<3;c++){
            uint8_t value=pixels[i]>>(16-c*8);
            if(((base[i]>>(16-c*8))&255)!=value){
                if(i/DAY_W>=clouds.sky[i%DAY_W])return 4;
                changed++;
            }
            rgb[3*i+c]=value;
        }
    }
    return changed && fwrite(rgb,1,sizeof rgb,stdout)==sizeof rgb?0:5;
}
