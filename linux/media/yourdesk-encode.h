// RGB24 影格輸入，低延遲 Annex B 輸出。連線結束或解析度改變時釋放。
#include <libavutil/opt.h>
struct Encoder {
  AVCodecContext *codec;
  AVFrame *src,*gpu;
  AVBufferRef *device;
  struct SwsContext *scale;
  uint32_t backend;
  int64_t pts;
  int xrgb;
};

static void encoder_close(struct Encoder *e) {
  av_frame_free(&e->gpu);
  av_frame_free(&e->src);
  avcodec_free_context(&e->codec);
  av_buffer_unref(&e->device);
  sws_freeContext(e->scale);
  *e=(struct Encoder){.xrgb=e->xrgb};
}

static int encoder_open(struct Encoder *e,int w,int h,int gop,unsigned backend,const char *node) {
  if (hevc && !backend) return 0;
  const char *name=hevc ? (backend==1 ? "hevc_vaapi":"hevc_nvenc"):
      backend==1 ? "h264_vaapi":backend==2 ? "h264_nvenc":"libx264";
  const AVCodec *codec=avcodec_find_encoder_by_name(name);
  if (!codec) return 0;
  AVCodecContext *c=e->codec=avcodec_alloc_context3(codec);
  e->backend=backend;
  AVFrame *s=e->src=av_frame_alloc();
  if (!c || !s) return 0;
  c->width=s->width=w;
  c->height=s->height=h;
  c->time_base=(AVRational){1,30};
  c->framerate=(AVRational){30,1};
  c->max_b_frames=0;
  c->gop_size=gop;
  c->thread_count=2;
  c->flags|=AV_CODEC_FLAG_LOW_DELAY;
  c->bit_rate=(int64_t)w*h*4+500000;
  s->format=AV_PIX_FMT_NV12;
  c->pix_fmt=AV_PIX_FMT_NV12;
  if (backend==1) {
    if (av_hwdevice_ctx_create(&e->device,AV_HWDEVICE_TYPE_VAAPI,node,NULL,0)<0) return 0;
    c->pix_fmt=AV_PIX_FMT_VAAPI;
    c->hw_frames_ctx=av_hwframe_ctx_alloc(e->device);
    e->gpu=av_frame_alloc();
    if (!c->hw_frames_ctx || !e->gpu) return 0;
    AVHWFramesContext *f=(AVHWFramesContext *)c->hw_frames_ctx->data;
    f->format=c->pix_fmt;
    f->sw_format=s->format;
    f->width=w;
    f->height=h;
    f->initial_pool_size=4;
    if (av_hwframe_ctx_init(c->hw_frames_ctx)<0) return 0;
    av_opt_set(c->priv_data,"async_depth","1",0);
  } else if (backend==2) {
    av_opt_set(c->priv_data,"tune","ull",0);
    av_opt_set(c->priv_data,"delay","0",0);
    av_opt_set(c->priv_data,"zerolatency","1",0);
    av_opt_set(c->priv_data,"forced-idr","1",0);
  } else {
    av_opt_set(c->priv_data,"preset","veryfast",0);
    av_opt_set(c->priv_data,"tune","zerolatency",0);
    av_opt_set(c->priv_data,"crf","21",0);
    av_opt_set(c->priv_data,"x264-params","repeat-headers=1:annexb=1:scenecut=0",0);
  }
  e->scale=sws_getContext(w,h,e->xrgb ? AV_PIX_FMT_BGR0:AV_PIX_FMT_RGB24,w,h,s->format,SWS_FAST_BILINEAR,NULL,NULL,NULL);
  return e->scale && av_frame_get_buffer(s,32)>=0 && avcodec_open2(c,codec,NULL)>=0;
}

static int encode(struct Encoder *e,AVPacket *pkt,const uint8_t *rgb,int force) {
  AVFrame *s=e->src;
  const uint8_t *planes[4]={rgb};
  int stride[4]={s->width*(e->xrgb ? 4:3)};
  if (av_frame_make_writable(s)<0 ||
      sws_scale(e->scale,planes,stride,0,s->height,s->data,s->linesize)!=s->height) return 0;
  if (e->gpu) {
    av_frame_unref(e->gpu);
    if (av_hwframe_get_buffer(e->codec->hw_frames_ctx,e->gpu,0)<0 ||
        av_hwframe_transfer_data(e->gpu,s,0)<0) return 0;
    s=e->gpu;
  }
  s->pts=e->pts++;
  s->pict_type=force ? AV_PICTURE_TYPE_I:AV_PICTURE_TYPE_NONE;
  av_packet_unref(pkt);
  return avcodec_send_frame(e->codec,s)>=0 && avcodec_receive_packet(e->codec,pkt)>=0 &&
         pkt->size>0 && pkt->size<=4*1024*1024;
}

static int first_encode(struct Encoder *e,AVPacket *pkt,const uint8_t *rgb,int w,int h,int gop,int cpu_only) {
  glob_t nodes={0};
  if (!cpu_only) glob("/dev/dri/renderD[0-9]*",0,NULL,&nodes);
  for (size_t i=cpu_only ? 1:0;i<nodes.gl_pathc+2;i++) {
    unsigned backend=!i ? 2:i<=nodes.gl_pathc ? 1:0;
    if (encoder_open(e,w,h,gop,backend,backend==1 ? nodes.gl_pathv[i-1]:NULL) &&
        encode(e,pkt,rgb,1)) break;
    encoder_close(e);
  }
  globfree(&nodes);
  return e->codec!=NULL;
}

static int encode_stream(AVPacket *pkt) {
  struct Encoder e={0};
  uint32_t header[3];
  uint8_t *rgb=NULL;
  int result=1;
  while (fread(header,1,sizeof header,stdin)==sizeof header) {
    uint32_t options=header[0],w=header[1],h=header[2];
    int gop=(options&2) ? 10:1;
    if (!w || w>4096 || !h || h>2160 || ((w|h)&1) || options>3) goto done;
    if (e.codec && ((int)w!=e.codec->width || (int)h!=e.codec->height || gop!=e.codec->gop_size))
      encoder_close(&e);
    if (!e.codec) {
      av_freep(&rgb);
      rgb=av_mallocz(w*h*3+AV_INPUT_BUFFER_PADDING_SIZE);
      if (!rgb) goto done;
    }
    if (fread(rgb,1,w*h*3,stdin)!=w*h*3) goto done;
    if (!e.codec) {
      if (!first_encode(&e,pkt,rgb,w,h,gop,0)) goto done;
    } else if (!encode(&e,pkt,rgb,options&1)) goto done;
    uint32_t reply[]={e.backend,(uint32_t)pkt->size};
    if (fwrite(reply,1,sizeof reply,stdout)!=sizeof reply ||
        fwrite(pkt->data,1,pkt->size,stdout)!=(size_t)pkt->size || fflush(stdout)) goto done;
  }
  result=feof(stdin) ? 0:1;
done:
  encoder_close(&e);
  av_free(rgb);
  return result;
}
