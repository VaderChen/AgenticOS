// 將 VA-API 解碼表面直接交給視訊處理器。桌面只讀取已轉好的 BGR 像素。
#include <libavutil/hwcontext_vaapi.h>
#include <va/va_vpp.h>

struct YDVpp {
  VADisplay display;
  VAConfigID config;
  VAContextID context;
  VASurfaceID surface;
  int w,h,disabled,used;
};

static void yd_vpp_close(struct YDVpp *v) {
  if (v->display) {
    if (v->context!=VA_INVALID_ID) vaDestroyContext(v->display,v->context);
    if (v->surface!=VA_INVALID_ID) vaDestroySurfaces(v->display,&v->surface,1);
    if (v->config!=VA_INVALID_ID) vaDestroyConfig(v->display,v->config);
  }
  *v=(struct YDVpp){0};
}

static int yd_vpp_open(struct YDVpp *v,const AVFrame *src) {
  const AVHWFramesContext *pool=(const AVHWFramesContext *)src->hw_frames_ctx->data;
  v->display=((const AVVAAPIDeviceContext *)pool->device_ctx->hwctx)->display;
  v->config=v->context=v->surface=VA_INVALID_ID;
  v->w=src->width;
  v->h=src->height;
  VASurfaceAttrib format={VASurfaceAttribPixelFormat,VA_SURFACE_ATTRIB_SETTABLE,
    {VAGenericValueTypeInteger,{.i=VA_FOURCC_BGRA}}};
  return vaCreateConfig(v->display,VAProfileNone,VAEntrypointVideoProc,NULL,0,&v->config)==VA_STATUS_SUCCESS &&
    vaCreateSurfaces(v->display,VA_RT_FORMAT_RGB32,v->w,v->h,&v->surface,1,&format,1)==VA_STATUS_SUCCESS &&
    vaCreateContext(v->display,v->config,v->w,v->h,VA_PROGRESSIVE,&v->surface,1,&v->context)==VA_STATUS_SUCCESS;
}

static int yd_vpp_convert(struct YDVpp *v,const AVFrame *src,AVFrame *dst) {
  if (v->display && (v->w!=src->width || v->h!=src->height)) yd_vpp_close(v);
  if (!src->hw_frames_ctx || (!v->display && !yd_vpp_open(v,src))) return 0;
  VADisplay display=v->display;
  VARectangle area={0,0,v->w,v->h};
  VAProcPipelineParameterBuffer params={
    .surface=(VASurfaceID)(uintptr_t)src->data[3],.surface_region=&area,.output_region=&area,
    .surface_color_standard=src->colorspace==AVCOL_SPC_BT709 ? VAProcColorStandardBT709:VAProcColorStandardBT601,
    .output_color_standard=VAProcColorStandardSRGB
  };
  VABufferID id;
  if (vaCreateBuffer(display,v->context,VAProcPipelineParameterBufferType,sizeof params,1,&params,&id)) return 0;
  int ok=0;
  if (!vaBeginPicture(display,v->context,v->surface)) {
    VAStatus result=vaRenderPicture(display,v->context,&id,1);
    ok=!vaEndPicture(display,v->context) && result==VA_STATUS_SUCCESS;
  }
  vaDestroyBuffer(display,id);
  VAImage img;
  if (!ok || vaSyncSurface(display,v->surface) || vaDeriveImage(display,v->surface,&img)) return 0;
  void *data=NULL;
  ok=0;
  if ((img.format.fourcc==VA_FOURCC_BGRA || img.format.fourcc==VA_FOURCC_BGRX) &&
      img.num_planes==1 && img.width>=v->w && img.height>=v->h && img.pitches[0]>=4u*v->w &&
      (uint64_t)img.offsets[0]+(uint64_t)(v->h-1)*img.pitches[0]+4u*v->w<=img.data_size &&
      !vaMapBuffer(display,img.buf,&data)) {
    for (int y=0;y<v->h;y++) {
      const uint8_t *row=(const uint8_t *)data+img.offsets[0]+(size_t)y*img.pitches[0];
      uint32_t *out=(uint32_t *)(dst->data[0]+(size_t)y*dst->linesize[0]);
      for (int x=0;x<v->w;x++) {
        uint32_t pixel;
        memcpy(&pixel,row+4*x,4);
        out[x]=pixel&0x00ffffffu;
      }
    }
    ok=!vaUnmapBuffer(display,img.buf);
  }
  vaDestroyImage(display,img.image_id);
  return ok;
}
