// 僅在測試建置連結，驗證原生 YourDesk 封包直接在硬體編解碼器間往返。
#import <Foundation/Foundation.h>
void *aos_encoder_open(int);
void *aos_video_open(int);
void aos_encoder_close(void *);
void aos_video_close(void *);
int aos_video_encode(void *,const uint8_t *,size_t,int,int,uint8_t *,size_t,int);
int aos_video_decode(void *,const uint8_t *,size_t,int,int,void *,size_t,int);

int aos_video_smoke(int hevc) {
    void *enc=aos_encoder_open(hevc),*dec=aos_video_open(hevc);
    uint8_t *rgb=malloc(1280*720*3),*pixels=malloc(1280*720*4),*wire=malloc(4194304);
    int count=0;
    if (enc && dec && rgb && pixels && wire) {
        for (int i=0;i<15;i++) {
            int w=i<12?1280:640,h=i<12?720:360;
            for (int n=0;n<w*h;n++) {
                rgb[n*3]=(i&1)?20:230;
                rgb[n*3+1]=40;
                rgb[n*3+2]=(i&1)?230:20;
            }
            int force=i==0 || i==7 || i==12;
            int len=aos_video_encode(enc,rgb,w*h*3,w,h,wire,4194304,2|force);
            if (len<6 || wire[0]!=(hevc?3:2)) break;
            int key=0;
            for (int off=1;off<len;) {
                if (len-off<5) goto done;
                uint32_t size;
                memcpy(&size,wire+off,4);
                size=CFSwapInt32BigToHost(size);
                off+=4;
                if (!size || size>(unsigned)(len-off)) goto done;
                int type=hevc?((wire[off]>>1)&63):(wire[off]&31);
                key|=hevc?(type>=16 && type<=21):type==5;
                off+=size;
            }
            if (force && !key) break;
            if (!aos_video_decode(dec,wire+1,len-1,w,h,pixels,w*h*4,key)) break;
            if (abs(pixels[2]-rgb[0])>35 || abs(pixels[0]-rgb[2])>35 || pixels[3]) break;
            count++;
        }
    }
done:
    free(rgb);free(pixels);free(wire);
    aos_video_close(dec);aos_encoder_close(enc);
    return count;
}

#ifdef GUEST_VIDEO_TEST_MAIN
int main(void) {
    int hevc=aos_video_smoke(1),h264=aos_video_smoke(0);
    printf("VideoToolbox HEVC %d/15, H.264 %d/15\n",hevc,h264);
    return hevc!=15 || h264!=15;
}
#endif
