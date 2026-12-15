// 在無 GPU 的建置容器中驗證轉色表面的列距、圖層位元及同幀回退。
#include <assert.h>
#include <string.h>
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_vaapi.h>
#include <va/va_vpp.h>

enum { W=64,H=32,PITCH=W*4+32 };
static unsigned char surface[8+H*PITCH];
static int transfers,reads,submits,images,failed;
static int receive_frame(AVFrame *f) {
  f->format=AV_PIX_FMT_VAAPI;
  f->width=W; f->height=H;
  f->hw_frames_ctx=av_buffer_allocz(sizeof(AVHWFramesContext));
  return f->hw_frames_ctx ? 0:-1;
}
static int transfer_frame(AVFrame *f) {
  ++transfers;
  f->format=AV_PIX_FMT_NV12;
  f->width=W; f->height=H;
  if (av_frame_get_buffer(f,32)<0) return -1;
  memset(f->data[0],235,H*f->linesize[0]);
  memset(f->data[1],128,H/2*f->linesize[1]);
  return 0;
}
static int derive(VAImage *img) {
  ++images;
  *img=(VAImage){.format.fourcc=VA_FOURCC_BGRA,.width=W,.height=H,.num_planes=1,
    .offsets={8},.pitches={PITCH},.data_size=failed ? 8:sizeof surface};
  return 0;
}
#define avcodec_send_packet(c,p) ((void)(p),++submits,0)
#define avcodec_receive_frame(c,f) receive_frame(f)
#define av_hwframe_transfer_data(f,s,o) transfer_frame(f)
#define vaCreateBuffer(d,c,t,s,n,p,i) ((void)(p),*(i)=1,0)
#define vaBeginPicture(d,c,s) 0
#define vaRenderPicture(d,c,i,n) ((void)(i),0)
#define vaEndPicture(d,c) 0
#define vaDestroyBuffer(d,i) ((void)(i))
#define vaSyncSurface(d,s) ((void)(d),0)
#define vaDeriveImage(d,s,i) derive(i)
#define vaMapBuffer(d,b,p) (++reads,*(p)=surface,0)
#define vaUnmapBuffer(d,b) 0
#define vaDestroyImage(d,i) (--images)
#define vaDestroyContext(d,c) ((void)0)
#define vaDestroySurfaces(d,s,n) ((void)0)
#define vaDestroyConfig(d,c) ((void)0)
#define main worker_main
#include "../linux/media/yourdesk-video.c"
#undef main

int main(void) {
  video_codec=1;
  struct Decoder d={.backend=1,.format=AV_PIX_FMT_VAAPI,
    .vpp={.display=(VADisplay)surface,.w=W,.h=H},
    .cpu=av_frame_alloc(),.frame=av_frame_alloc(),.output=av_frame_alloc()};
  for (int y=0;y<H;y++) memset(surface+8+y*PITCH,y+1,W*4);
  assert(decode(&d,NULL,W,H) && d.vpp.used && !transfers && reads==1 && !images);
  for (int y=0;y<H;y++) {
    unsigned char *row=d.output->data[0]+y*d.output->linesize[0];
    assert(row[0]==y+1 && row[W*4-2]==y+1 && !row[W*4-1]);
  }
  failed=1;
  assert(decode(&d,NULL,W,H) && d.vpp.disabled && submits==2 && transfers==1 && !images);
  assert(d.output->data[0][0]>245 && !d.output->data[0][3]);
  assert(decode(&d,NULL,W,H) && submits==3 && transfers==2 && reads==1);
  release(&d);
  puts("VA-API 模擬表面轉色、列距、截短資料與同幀回退通過");
}
