#define _GNU_SOURCE
#include "video-frame.h"
#include "../webview/dma-frame.h"
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#if defined(VIDEO_CUDA)
#include <ffnvcodec/dynlink_cuda.h>
#include <libavutil/hwcontext_cuda.h>
#include <dlfcn.h>
#else
#include <libavutil/hwcontext_drm.h>
#include <libavutil/hwcontext_vaapi.h>
#include <va/va_drmcommon.h>
#include <va/va_vpp.h>
#endif

enum { DRM_R8 = DMA_FOURCC('R','8',' ',' '), DRM_GR88 = DMA_FOURCC('G','R','8','8'),
       DRM_RG88 = DMA_FOURCC('R','G','8','8') };

static enum AVPixelFormat hardware_format(AVCodecContext *decoder,const enum AVPixelFormat *formats) {
  const enum AVPixelFormat wanted = *(const enum AVPixelFormat *)decoder->opaque;
  for (; *formats != AV_PIX_FMT_NONE; ++formats)
    if (*formats == wanted) return wanted;
  return AV_PIX_FMT_NONE;
}

static bool send_frame(struct VideoFrame *frame,int fd) {
  struct iovec payload = {frame,sizeof *frame};
  if (!video_frame_valid(frame)) return false;
  ssize_t sent = fd < 0 ? send(STDOUT_FILENO,frame,sizeof *frame,MSG_NOSIGNAL)
                        : dma_send_fd(STDOUT_FILENO,&payload,1,fd,0);
  if (sent != sizeof *frame) return false;
  unsigned char ack;
  ssize_t bytes;
  do { bytes = read(STDIN_FILENO,&ack,1); } while (bytes < 0 && errno == EINTR);
  return bytes == 1 && ack == VIDEO_FRAME_ACK;
}

#if defined(VIDEO_CUDA)
struct Export {
  void *library;
  tcuCtxPushCurrent_v2 *push;
  tcuCtxPopCurrent_v2 *pop;
  tcuMemFree_v2 *release;
  tcuMemcpy2D_v2 *copy;
  tcuDestroyExternalMemory *destroy;
  CUexternalMemory memory;
  CUcontext context;
  CUdeviceptr address;
  size_t bytes;
};
static bool select_cuda(const char *pci,char target[16]) {
  if (!strchr(pci,':')) {
    unsigned index;
    char extra;
    if (sscanf(pci,"%u%c",&index,&extra) != 1 || index > 31) return false;
    snprintf(target,16,"%u",index);
    return true;
  }
  void *library = dlopen("libcuda.so.1",RTLD_NOW|RTLD_LOCAL);
  if (!library) return false;
  tcuInit *init = dlsym(library,"cuInit");
  CUresult (CUDAAPI *find)(CUdevice *,const char *) = dlsym(library,"cuDeviceGetByPCIBusId");
  CUdevice device;
  bool ok = init && find && !init(0) && !find(&device,pci);
  if (ok) snprintf(target,16,"%d",device);
  dlclose(library);
  return ok;
}
static bool open_export(struct Export *output,const AVBufferRef *device) {
  AVHWDeviceContext *hardware = (AVHWDeviceContext *)device->data;
  output->context = ((AVCUDADeviceContext *)hardware->hwctx)->cuda_ctx;
  output->library = dlopen("libcuda.so.1",RTLD_NOW|RTLD_LOCAL);
  if (!output->library) return false;
  output->push = dlsym(output->library,"cuCtxPushCurrent_v2");
  output->pop = dlsym(output->library,"cuCtxPopCurrent_v2");
  output->release = dlsym(output->library,"cuMemFree_v2");
  output->copy = dlsym(output->library,"cuMemcpy2D_v2");
  output->destroy = dlsym(output->library,"cuDestroyExternalMemory");
  tcuImportExternalMemory *import = dlsym(output->library,"cuImportExternalMemory");
  tcuExternalMemoryGetMappedBuffer *map = dlsym(output->library,"cuExternalMemoryGetMappedBuffer");
  if (!output->push || !output->pop || !output->release || !output->copy || !output->destroy || !import || !map)
    return false;
  struct VideoMemory wire;
  int fd = -1;
  if (dma_recv_fd(STDIN_FILENO,&wire,sizeof wire,MSG_WAITALL,&fd) != sizeof wire || fd < 0 ||
      wire.status || wire.bytes < VIDEO_CUDA_CAPACITY || wire.bytes > 2*VIDEO_CUDA_CAPACITY ||
      output->push(output->context)) {
    if (fd >= 0) close(fd);
    return false;
  }
  CUDA_EXTERNAL_MEMORY_HANDLE_DESC handle = {.type=CU_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD,
    .handle.fd=fd,.size=wire.bytes,.flags=1};
  CUresult error = import(&output->memory,&handle);
  if (error) close(fd);
  else {
    CUDA_EXTERNAL_MEMORY_BUFFER_DESC buffer = {.size=VIDEO_CUDA_CAPACITY};
    error = map(&output->address,output->memory,&buffer);
  }
  CUcontext previous;
  if (output->pop(&previous)) return false;
  if (error) fprintf(stderr,"CUDA Vulkan buffer import: %d\n",error);
  output->bytes = VIDEO_CUDA_CAPACITY;
  return !error;
}
static void close_export(struct Export *output) {
  if (output->memory && !output->push(output->context)) {
    CUcontext previous;
    if (output->address) output->release(output->address);
    output->destroy(output->memory);
    output->pop(&previous);
  }
  if (output->library) dlclose(output->library);
}
static bool present(struct Export *output,const AVFrame *decoded,struct VideoFrame *frame) {
  AVHWFramesContext *hardware = (AVHWFramesContext *)decoded->hw_frames_ctx->data;
  if (hardware->sw_format != AV_PIX_FMT_NV12 || output->push(output->context)) return false;
  const unsigned pitch = (frame->width+255u)&~255u;
  const unsigned uv_offset = pitch*frame->height;
  const size_t bytes = uv_offset + pitch*(frame->height/2);
  if (bytes > output->bytes) {
    CUcontext previous;
    output->pop(&previous);
    return false;
  }
  CUresult error = CUDA_SUCCESS;
  for (unsigned plane = 0; !error && plane < 2; ++plane) {
    CUDA_MEMCPY2D copy = {
      .srcMemoryType=CU_MEMORYTYPE_DEVICE,.srcDevice=(CUdeviceptr)(uintptr_t)decoded->data[plane],
      .srcPitch=(size_t)decoded->linesize[plane],.dstMemoryType=CU_MEMORYTYPE_DEVICE,
      .dstDevice=output->address+(plane ? uv_offset : 0),.dstPitch=pitch,
      .WidthInBytes=frame->width,.Height=plane ? frame->height/2 : frame->height
    };
    error = output->copy(&copy);
  }
  CUcontext previous;
  if (output->pop(&previous)) return false;
  if (error) {
    fprintf(stderr,"CUDA NV12 export: %d\n",error);
    return false;
  }
  frame->y_stride = frame->uv_stride = pitch;
  frame->uv_offset = uv_offset;
  frame->modifier = VIDEO_SHARED_CUDA;
  return send_frame(frame,-1);
}
#else
struct Export {
  AVFrame *mapped;
  bool linear;
  VADisplay display;
  VAConfigID config;
  VAContextID context;
  VASurfaceID surface;
  unsigned width, height;
};
static bool open_export(struct Export *output,const AVBufferRef *device) {
  const AVHWDeviceContext *hardware = (const AVHWDeviceContext *)device->data;
  output->display = ((const AVVAAPIDeviceContext *)hardware->hwctx)->display;
  output->config = output->context = output->surface = VA_INVALID_ID;
  return (output->mapped = av_frame_alloc()) != NULL;
}
static void close_export(struct Export *output) {
  if (output->display) {
    if (output->context != VA_INVALID_ID) vaDestroyContext(output->display,output->context);
    if (output->surface != VA_INVALID_ID) vaDestroySurfaces(output->display,&output->surface,1);
    if (output->config != VA_INVALID_ID) vaDestroyConfig(output->display,output->config);
  }
  av_frame_free(&output->mapped);
}

static bool linear_surface(struct Export *output,unsigned w,unsigned h) {
  VADisplay display = output->display;
  uint64_t linear = 0;
  VADRMFormatModifierList modifiers = {.num_modifiers=1,.modifiers=&linear};
  VASurfaceAttrib attributes[] = {
    {VASurfaceAttribPixelFormat,VA_SURFACE_ATTRIB_SETTABLE,{VAGenericValueTypeInteger,{.i=VA_FOURCC_NV12}}},
    {VASurfaceAttribUsageHint,VA_SURFACE_ATTRIB_SETTABLE,{VAGenericValueTypeInteger,
      {.i=VA_SURFACE_ATTRIB_USAGE_HINT_VPP_WRITE | VA_SURFACE_ATTRIB_USAGE_HINT_EXPORT}}},
    {VASurfaceAttribDRMFormatModifiers,VA_SURFACE_ATTRIB_SETTABLE,{VAGenericValueTypePointer,{.p=&modifiers}}}
  };
  if (vaCreateConfig(display,VAProfileNone,VAEntrypointVideoProc,NULL,0,&output->config) != VA_STATUS_SUCCESS ||
      vaCreateSurfaces(display,VA_RT_FORMAT_YUV420,w,h,&output->surface,1,attributes,3) != VA_STATUS_SUCCESS ||
      vaCreateContext(display,output->config,w,h,VA_PROGRESSIVE,&output->surface,1,&output->context) != VA_STATUS_SUCCESS)
    return false;
  output->width = w;
  output->height = h;
  return true;
}

static bool present_linear(struct Export *output,const AVFrame *decoded,struct VideoFrame *frame) {
  VADisplay display = output->display;
  if (output->surface == VA_INVALID_ID && !linear_surface(output,frame->width,frame->height)) {
    fprintf(stderr,"VA-API linear NV12 surface unavailable\n");
    return false;
  }
  if (output->width != frame->width || output->height != frame->height) return false;
  VARectangle area = {0,0,frame->width,frame->height};
  VAProcPipelineParameterBuffer pipeline = {.surface=(VASurfaceID)(uintptr_t)decoded->data[3],
    .surface_region=&area,.output_region=&area};
  VABufferID parameters;
  if (vaCreateBuffer(display,output->context,VAProcPipelineParameterBufferType,sizeof pipeline,1,&pipeline,
                     &parameters) != VA_STATUS_SUCCESS) return false;
  bool rendered = false;
  if (vaBeginPicture(display,output->context,output->surface) == VA_STATUS_SUCCESS) {
    VAStatus processed = vaRenderPicture(display,output->context,&parameters,1);
    rendered = vaEndPicture(display,output->context) == VA_STATUS_SUCCESS && processed == VA_STATUS_SUCCESS;
  }
  vaDestroyBuffer(display,parameters);
  VADRMPRIMESurfaceDescriptor drm;
  if (!rendered || vaSyncSurface(display,output->surface) != VA_STATUS_SUCCESS ||
      vaExportSurfaceHandle(display,output->surface,VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
        VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_COMPOSED_LAYERS,&drm) != VA_STATUS_SUCCESS) return false;
  bool sent = false;
  if (drm.fourcc == VA_FOURCC_NV12 && drm.num_objects == 1 && drm.num_layers == 1 &&
      drm.objects[0].drm_format_modifier == 0 && drm.layers[0].num_planes == 2 &&
      !drm.layers[0].object_index[0] && !drm.layers[0].object_index[1]) {
    frame->y_stride = drm.layers[0].pitch[0];
    frame->uv_stride = drm.layers[0].pitch[1];
    frame->y_offset = drm.layers[0].offset[0];
    frame->uv_offset = drm.layers[0].offset[1];
    sent = send_frame(frame,drm.objects[0].fd);
  }
  for (unsigned i = 0; i < drm.num_objects && i < 4; ++i) close(drm.objects[i].fd);
  return sent;
}

static bool present(struct Export *output,const AVFrame *decoded,struct VideoFrame *frame) {
  const AVHWFramesContext *hardware = (const AVHWFramesContext *)decoded->hw_frames_ctx->data;
  if (hardware->sw_format != AV_PIX_FMT_NV12) return false;
  if (output->linear) return present_linear(output,decoded,frame);
  AVFrame *mapped = output->mapped;
  mapped->format = AV_PIX_FMT_DRM_PRIME;
  if (av_hwframe_map(mapped,decoded,AV_HWFRAME_MAP_READ | AV_HWFRAME_MAP_DIRECT) < 0) return false;
  const AVDRMFrameDescriptor *drm = (const AVDRMFrameDescriptor *)mapped->data[0];
  bool sent = false;
  if (drm && drm->nb_objects == 1 && drm->nb_layers == 2 &&
      drm->layers[0].format == DRM_R8 &&
      (drm->layers[1].format == DRM_GR88 || drm->layers[1].format == DRM_RG88) &&
      drm->layers[0].nb_planes == 1 && drm->layers[1].nb_planes == 1) {
    const AVDRMPlaneDescriptor *y = &drm->layers[0].planes[0], *uv = &drm->layers[1].planes[0];
    if (!y->object_index && !uv->object_index && (uint64_t)y->offset <= UINT32_MAX &&
        (uint64_t)uv->offset <= UINT32_MAX && (uint64_t)y->pitch <= UINT32_MAX && (uint64_t)uv->pitch <= UINT32_MAX) {
      frame->modifier = drm->objects[0].format_modifier;
      frame->y_offset = y->offset;
      frame->uv_offset = uv->offset;
      frame->y_stride = y->pitch;
      frame->uv_stride = uv->pitch;
      sent = send_frame(frame,drm->objects[0].fd);
    }
  }
  av_frame_unref(mapped);
  return sent;
}
#endif

static int64_t monotonic_ns(void) {
  struct timespec time;
  if (clock_gettime(CLOCK_MONOTONIC,&time)) return 0;
  return (int64_t)time.tv_sec*1000000000 + time.tv_nsec;
}

static void wait_until(int64_t deadline) {
  struct timespec time = {.tv_sec=deadline/1000000000,.tv_nsec=deadline%1000000000};
  while (clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&time,NULL) == EINTR) {}
}

int main(int argc,char **argv) {
  if (argc != 4 || argv[1][0] != '/' || strncmp(argv[2],"/dev/dri/renderD",16)) return 2;
  struct stat source;
  if (stat(argv[1],&source) || !S_ISREG(source.st_mode)) return 2;
  unsigned render_minor;
  char extra;
  if (sscanf(argv[2]+16,"%u%c",&render_minor,&extra) != 1 || render_minor < 128 || render_minor > 255) return 2;
#if defined(VIDEO_CUDA)
  enum AVHWDeviceType type = AV_HWDEVICE_TYPE_CUDA;
  enum AVPixelFormat pixels = AV_PIX_FMT_CUDA;
  char device_name[16];
  if (!select_cuda(argv[3],device_name)) return 2;
  struct Export output = {0};
#else
  enum AVHWDeviceType type = AV_HWDEVICE_TYPE_VAAPI;
  enum AVPixelFormat pixels = AV_PIX_FMT_VAAPI;
  const char *device_name = argv[2];
  struct Export output = {.linear=!strcmp(argv[3],"linear")};
#endif
  AVFormatContext *input = NULL;
  AVCodecContext *decoder = NULL;
  AVBufferRef *device = NULL;
  AVPacket *packet = av_packet_alloc();
  AVFrame *frame = av_frame_alloc();
  const AVInputFormat *mp4 = av_find_input_format("mov");
  AVDictionary *options = NULL;
  int result = 1;
  av_dict_set(&options,"protocol_whitelist","file",0);
  if (!packet || !frame || !mp4 || avformat_open_input(&input,argv[1],mp4,&options) < 0 ||
      avformat_find_stream_info(input,NULL) < 0) goto done;
  int stream = av_find_best_stream(input,AVMEDIA_TYPE_VIDEO,-1,-1,NULL,0);
  if (stream < 0) goto done;
  AVStream *video = input->streams[stream];
  const AVCodec *codec = avcodec_find_decoder(video->codecpar->codec_id);
  if (!codec || codec->id != AV_CODEC_ID_H264 || video->codecpar->width <= 0 || video->codecpar->height <= 0 ||
      video->codecpar->width > VIDEO_MAX_WIDTH || video->codecpar->height > VIDEO_MAX_HEIGHT ||
      (video->sample_aspect_ratio.num > 0 && video->sample_aspect_ratio.num != video->sample_aspect_ratio.den) ||
      video->codecpar->color_trc == AVCOL_TRC_SMPTE2084 || video->codecpar->color_trc == AVCOL_TRC_ARIB_STD_B67 ||
      av_packet_side_data_get(video->codecpar->coded_side_data,video->codecpar->nb_coded_side_data,AV_PKT_DATA_DISPLAYMATRIX))
    goto done;
  if (av_hwdevice_ctx_create(&device,type,device_name,NULL,0) < 0 || !open_export(&output,device)) goto done;
  decoder = avcodec_alloc_context3(codec);
  if (!decoder || avcodec_parameters_to_context(decoder,video->codecpar) < 0) goto done;
  decoder->hw_device_ctx = av_buffer_ref(device);
  decoder->opaque = &pixels;
  decoder->get_format = hardware_format;
  decoder->thread_count = 1;
  if (!decoder->hw_device_ctx || avcodec_open2(decoder,codec,NULL) < 0) goto done;
  const int64_t minimum = 1000000000 / 24;
  bool logged = false;
  for (;;) {
    int64_t start = monotonic_ns(), first = AV_NOPTS_VALUE, due = start, shown = 0;
    bool draining = false;
    while (true) {
      int status = avcodec_receive_frame(decoder,frame);
      if (status == AVERROR_EOF) break;
      if (status == AVERROR(EAGAIN) && !draining) {
        do {
          av_packet_unref(packet);
          status = av_read_frame(input,packet);
        } while (status >= 0 && packet->stream_index != stream);
        draining = status < 0;
        if (avcodec_send_packet(decoder,draining ? NULL : packet) < 0) goto done;
        continue;
      }
      if (status < 0 || frame->format != pixels || !frame->hw_frames_ctx) goto done;
      const int64_t pts = frame->best_effort_timestamp;
      if (first == AV_NOPTS_VALUE) first = pts;
      if (pts != AV_NOPTS_VALUE && first != AV_NOPTS_VALUE) {
        int64_t offset = av_rescale_q(av_sat_sub64(pts,first),video->time_base,(AVRational){1,1000000000});
        if (offset < 0 || offset > INT64_MAX-start) goto done;
        due = start+offset;
      } else due = shown ? shown+minimum : start;
      if (!shown || due-shown >= minimum) {
        if (shown) wait_until(due);
        struct VideoFrame wire = {.width=frame->width,.height=frame->height,.render_minor=render_minor};
        if (frame->color_range == AVCOL_RANGE_JPEG) wire.color |= VIDEO_FULL_RANGE;
        if (frame->colorspace == AVCOL_SPC_BT709 || (frame->colorspace == AVCOL_SPC_UNSPECIFIED && frame->height >= 720))
          wire.color |= VIDEO_BT709;
        else if (frame->colorspace == AVCOL_SPC_BT2020_NCL) wire.color |= VIDEO_BT2020;
        if (!present(&output,frame,&wire)) goto done;
        if (!logged) {
          fprintf(stderr,"wallpaper_video=%s nv12 renderD%u modifier=%llx\n",av_hwdevice_get_type_name(type),
                  render_minor,(unsigned long long)wire.modifier);
          logged = true;
        }
        shown = due;
      }
      av_frame_unref(frame);
    }
    if (shown) wait_until(shown+minimum);
    if (!shown || av_seek_frame(input,stream,video->start_time == AV_NOPTS_VALUE ? 0 : video->start_time,AVSEEK_FLAG_BACKWARD) < 0)
      goto done;
    avcodec_flush_buffers(decoder);
  }
done:
  close_export(&output);
  av_frame_free(&frame);
  av_packet_free(&packet);
  avcodec_free_context(&decoder);
  av_buffer_unref(&device);
  avformat_close_input(&input);
  av_dict_free(&options);
  return result;
}
