// 與正常串流共用編解碼器，只處理記憶體內產生的色塊，無需桌面或網路。
#include <libavutil/time.h>
#include <inttypes.h>
#include <unistd.h>
#include "../graphics/pixels.h"

enum { BENCH_WIDTH=1280, BENCH_HEIGHT=720, BENCH_FRAMES=30 };

static void bench_pattern(uint8_t *rgb,unsigned frame) {
  for (unsigned y=0;y<BENCH_HEIGHT;y++) {
    for (unsigned x=0;x<BENCH_WIDTH;x++,rgb+=3) {
      int bar=x>=frame*32 && x<frame*32+192;
      rgb[0]=bar ? 224:32+(x/64)*6;
      rgb[1]=bar ? 48:60+(y/48)*8;
      rgb[2]=bar ? 20:192;
    }
  }
}

static int bench_check(const uint8_t *rgb,const AVFrame *out,unsigned frame) {
  // 每幀同時檢查移動區和固定背景，避免重複舊畫面或錯誤色序也算成功。
  const unsigned xs[]={frame*32+16,frame*32+152,1200};
  for (unsigned y=16;y<BENCH_HEIGHT;y+=96) {
    for (unsigned i=0;i<sizeof xs/sizeof *xs;i++) {
      const uint8_t *src=rgb+3*(y*BENCH_WIDTH+xs[i]);
      const uint8_t *dest=out->data[0]+y*out->linesize[0]+4*xs[i];
      if (dest[3]) return 0;
      for (unsigned c=0;c<3;c++) if (abs(src[c]-dest[2-c])>35) return 0;
    }
  }
  return 1;
}

static int bench_round(int cpu_only,int direct,char *json,size_t size) {
  struct Decoder d={0};
  struct Encoder e={.xrgb=direct};
  AVPacket *pkt=av_packet_alloc();
  uint8_t *rgb=av_mallocz(BENCH_WIDTH*BENCH_HEIGHT*3+AV_INPUT_BUFFER_PADDING_SIZE);
  uint32_t *panel=av_mallocz(BENCH_WIDTH*BENCH_HEIGHT*4+AV_INPUT_BUFFER_PADDING_SIZE);
  uint8_t *packed=av_mallocz(BENCH_WIDTH*BENCH_HEIGHT*3+AV_INPUT_BUFFER_PADDING_SIZE);
  int ok=0;
  int64_t encode_us=0,decode_us=0,startup_us=0,bytes=0,worst_us=0;
  if (!rgb || !pkt || !panel || !packed) goto end;
  for (unsigned i=0;i<=BENCH_FRAMES;i++) {
    bench_pattern(rgb,i);
    for (int p=0;p<BENCH_WIDTH*BENCH_HEIGHT;p++)
      panel[p]=((uint32_t)rgb[3*p]<<16)|((uint32_t)rgb[3*p+1]<<8)|rgb[3*p+2];
    int64_t start_us=av_gettime_relative();
    if (!direct) {
      for (unsigned y=0;y<BENCH_HEIGHT;y++)
        graphics_pack_24(packed+3*y*BENCH_WIDTH,panel+y*BENCH_WIDTH,BENCH_WIDTH,true);
    }
    const uint8_t *input=direct ? (const uint8_t *)panel:packed;
    if (i ? !encode(&e,pkt,input,0):!first_encode(&e,pkt,input,BENCH_WIDTH,BENCH_HEIGHT,10,cpu_only)) goto end;
    int64_t mid=av_gettime_relative();
    if (i ? !decode(&d,pkt,BENCH_WIDTH,BENCH_HEIGHT):!first_decode(&d,pkt,BENCH_WIDTH,BENCH_HEIGHT,cpu_only)) goto end;
    int64_t stop=av_gettime_relative();
    if (!bench_check(rgb,d.output,i)) goto end;
    if (!i) { startup_us=stop-start_us; continue; }
    encode_us+=mid-start_us;
    decode_us+=stop-mid;
    bytes+=pkt->size;
    if (stop-start_us>worst_us) worst_us=stop-start_us;
  }
  int n=snprintf(json,size,
      "{\"encoder\":\"%s\",\"decoder\":\"%s\",\"conversion\":\"%s\",\"startup_us\":%" PRId64
      ",\"encode_us\":%" PRId64 ",\"decode_us\":%" PRId64 ",\"worst_frame_us\":%" PRId64
      ",\"encoded_bytes\":%" PRId64 "}",
      e.backend==2?"NVENC":e.backend==1?"VA-API":"CPU",
      d.backend==2?"NVDEC":d.backend==1?"VA-API":"CPU",
      d.vpp.used?"VA-API VPP":"CPU",startup_us,encode_us,decode_us,worst_us,bytes);
  ok=n>0 && (size_t)n<size;
end:
  av_free(rgb);
  av_free(panel);
  av_free(packed);
  av_packet_free(&pkt);
  release(&d);
  encoder_close(&e);
  return ok;
}

static int benchmark_video(void) {
  char transfer[320],cpu[320],automatic[320],direct[320];
  alarm(15);
  int baseline=!hevc && bench_round(1,0,cpu,sizeof cpu);
  int selected=bench_round(0,0,automatic,sizeof automatic);
  int xrgb=bench_round(0,1,direct,sizeof direct);
  benchmark_no_vpp=1;
  int baseline_transfer=bench_round(0,0,transfer,sizeof transfer);
  benchmark_no_vpp=0;
  alarm(0);
  if (!baseline && !selected && !xrgb) return 1;
  printf("{\"codec\":\"%s\",\"width\":%d,\"height\":%d,\"frames\":%d,\"cpu\":%s,\"auto\":%s,\"direct_xrgb\":%s,\"cpu_conversion\":%s}\n",
         hevc?"HEVC":"H.264",BENCH_WIDTH,BENCH_HEIGHT,BENCH_FRAMES,baseline?cpu:"null",selected?automatic:"null",xrgb?direct:"null",baseline_transfer?transfer:"null");
  return 0;
}
