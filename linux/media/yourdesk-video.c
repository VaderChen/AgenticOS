// 單一連線沿用同一個硬體解碼器。接收本機橋接已檢查大小的 JPEG、HEVC 或 H.264。
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libswscale/swscale.h>
#include <glob.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int hevc;
#include "yourdesk-encode.h"

#include "yourdesk-vpp.h"
static int video_codec,benchmark_no_vpp;
struct Decoder {
  struct YDVpp vpp;
  AVCodecContext *codec;
  AVFrame *frame, *cpu, *output;
  struct SwsContext *scale;
  enum AVPixelFormat format;
  uint32_t backend;
};

static enum AVPixelFormat choose(AVCodecContext *ctx,const enum AVPixelFormat *formats) {
  struct Decoder *d=ctx->opaque;
  for (;*formats!=AV_PIX_FMT_NONE;++formats)
    if (*formats==d->format) return *formats;
  return AV_PIX_FMT_NONE;
}

static void release(struct Decoder *d) {
  yd_vpp_close(&d->vpp);
  avcodec_free_context(&d->codec);
  av_frame_free(&d->frame);
  av_frame_free(&d->cpu);
  av_frame_free(&d->output);
  sws_freeContext(d->scale);
  *d=(struct Decoder){0};
}

static int start(struct Decoder *d,unsigned backend,const char *node) {
  enum AVHWDeviceType type=backend==1 ? AV_HWDEVICE_TYPE_VAAPI:AV_HWDEVICE_TYPE_CUDA;
  const AVCodec *codec=video_codec ? avcodec_find_decoder(hevc ? AV_CODEC_ID_HEVC:AV_CODEC_ID_H264):
                         backend==1 ? avcodec_find_decoder(AV_CODEC_ID_MJPEG):avcodec_find_decoder_by_name("mjpeg_cuvid");
  if (!codec) return 0;
  d->backend=backend;
  d->format=backend==1 ? AV_PIX_FMT_VAAPI:AV_PIX_FMT_CUDA;
  d->codec=avcodec_alloc_context3(codec);
  d->frame=av_frame_alloc();
  d->cpu=av_frame_alloc();
  d->output=av_frame_alloc();
  if (!d->codec || !d->frame || !d->cpu || !d->output) return 0;
  d->codec->opaque=d;
  if (backend) d->codec->get_format=choose;
  d->codec->max_pixels=4096*2160;
  d->codec->thread_count=1;
  d->codec->flags|=AV_CODEC_FLAG_LOW_DELAY;
  return (!backend || av_hwdevice_ctx_create(&d->codec->hw_device_ctx,type,node,NULL,0)>=0) &&
         avcodec_open2(d->codec,codec,NULL)>=0;
}

static int convert(struct Decoder *d,int w,int h) {
  AVFrame *src=d->cpu,*out=d->output;
  if (src->width!=w || src->height!=h) return 0;
  d->scale=sws_getCachedContext(d->scale,w,h,src->format,w,h,out->format,SWS_BILINEAR,NULL,NULL,NULL);
  const int *matrix=sws_getCoefficients(src->colorspace==AVCOL_SPC_BT709 ? SWS_CS_ITU709:SWS_CS_ITU601);
  if (!d->scale || sws_setColorspaceDetails(d->scale,matrix,!video_codec || src->color_range==AVCOL_RANGE_JPEG,matrix,1,0,65536,65536)<0 ||
      sws_scale(d->scale,(const uint8_t *const *)src->data,src->linesize,0,h,out->data,out->linesize)!=h) return 0;
  // 桌面封包保留最高位元組作為圖層標記，一律清零。
  for (int y=0;y<h;y++) {
    uint8_t *row=out->data[0]+(size_t)y*out->linesize[0];
    for (int x=0;x<w;x++) row[4*x+3]=0;
  }
  return 1;
}

static int decode(struct Decoder *d,AVPacket *pkt,int w,int h) {
  av_frame_unref(d->frame);
  av_frame_unref(d->cpu);
  if (avcodec_send_packet(d->codec,pkt)<0 || avcodec_receive_frame(d->codec,d->frame)<0 ||
      d->frame->width!=w || d->frame->height!=h || d->frame->decode_error_flags) return 0;
  if (d->output->width!=w || d->output->height!=h) {
    av_frame_unref(d->output);
    d->output->format=AV_PIX_FMT_BGRA;
    d->output->width=w;
    d->output->height=h;
    if (av_frame_get_buffer(d->output,32)<0) return 0;
  }
  if (d->backend==1 && video_codec && !benchmark_no_vpp && !d->vpp.disabled &&
      d->frame->format==AV_PIX_FMT_VAAPI && d->frame->color_range!=AVCOL_RANGE_JPEG) {
    if (yd_vpp_convert(&d->vpp,d->frame,d->output)) {
      d->vpp.used=1;
      return 1;
    }
    // 轉色不支援時，保留已解碼的同一幀與後續參考幀。
    yd_vpp_close(&d->vpp);
    d->vpp.disabled=1;
  }
  if (d->backend) {
    if (d->frame->format!=d->format || av_hwframe_transfer_data(d->cpu,d->frame,0)<0) return 0;
    d->cpu->color_range=d->frame->color_range;
    d->cpu->colorspace=d->frame->colorspace;
  } else av_frame_move_ref(d->cpu,d->frame);
  return convert(d,w,h);
}

static int first_decode(struct Decoder *d,AVPacket *pkt,int w,int h,int cpu_only) {
  if (cpu_only) return start(d,0,NULL) && decode(d,pkt,w,h);
  if (!start(d,2,NULL) || !decode(d,pkt,w,h)) {
    release(d);
    glob_t nodes={0};
    if (!glob("/dev/dri/renderD[0-9]*",0,NULL,&nodes)) {
      for (size_t i=0;i<nodes.gl_pathc;i++) {
        if (start(d,1,nodes.gl_pathv[i]) && decode(d,pkt,w,h)) break;
        release(d);
      }
    }
    globfree(&nodes);
  }
  return d->codec || (video_codec && !hevc && start(d,0,NULL) && decode(d,pkt,w,h));
}

#include "yourdesk-benchmark.h"

static int process(struct Decoder *d,AVPacket *pkt) {
  uint32_t header[3];
  while (fread(header,1,sizeof header,stdin)==sizeof header) {
    uint32_t n=header[0],w=header[1],h=header[2];
    if (!n || n>4*1024*1024 || !w || w>4096 || !h || h>2160 || av_new_packet(pkt,n)<0 ||
        fread(pkt->data,1,n,stdin)!=n) return 1;
    if (!d->codec) {
      if (!first_decode(d,pkt,w,h,0)) return 1;
    } else if (!decode(d,pkt,w,h)) return 1;
    av_packet_unref(pkt);
    if (fwrite(&d->backend,1,4,stdout)!=4) return 1;
    for (unsigned y=0;y<h;y++)
      if (fwrite(d->output->data[0]+(size_t)y*d->output->linesize[0],1,4*w,stdout)!=4*w) return 1;
    if (fflush(stdout)) return 1;
  }
  return feof(stdin) ? 0:1;
}

int main(int argc,char **argv) {
  if (argc==2 && (!strcmp(argv[1],"--benchmark-h264") || !strcmp(argv[1],"--benchmark-hevc"))) {
    hevc=!strcmp(argv[1],"--benchmark-hevc");
    av_log_set_level(AV_LOG_ERROR);
    video_codec=1;
    return benchmark_video();
  }
  if (argc==2 && !strcmp(argv[1],"--probe-h264")) return !avcodec_find_decoder(AV_CODEC_ID_H264);
  if (argc==2 && !strcmp(argv[1],"--probe-hevc")) return !avcodec_find_decoder(AV_CODEC_ID_HEVC);
  hevc=argc==2 && (!strcmp(argv[1],"--decode-hevc") || !strcmp(argv[1],"--encode-hevc"));
  video_codec=argc==2 && (!strcmp(argv[1],"--decode-h264") || !strcmp(argv[1],"--decode-hevc"));
  int encode_mode=argc==2 && (!strcmp(argv[1],"--encode-h264") || !strcmp(argv[1],"--encode-hevc"));
  if (argc!=1 && !video_codec && !encode_mode) return 2;
  av_log_set_level(AV_LOG_ERROR);
  struct Decoder d={0};
  AVPacket *pkt=av_packet_alloc();
  int result=!pkt ? 1:encode_mode ? encode_stream(pkt):process(&d,pkt);
  release(&d);
  av_packet_free(&pkt);
  return result;
}
