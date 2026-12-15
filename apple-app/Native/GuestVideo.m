// 客體交付一個長度前綴的 存取單元。只接受硬體解碼，同步回傳桌面的 BGR0 像素。
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>
#include <string.h>

typedef struct {
    VTDecompressionSessionRef session;
    CMVideoFormatDescriptionRef format;
    uint8_t *parameters;
    size_t length;
    bool hevc;
} GuestVideo;

static void reset_video(GuestVideo *v) {
    if (v->session) {
        VTDecompressionSessionInvalidate(v->session);
        CFRelease(v->session);
    }
    if (v->format) CFRelease(v->format);
    free(v->parameters);
    *v=(GuestVideo){.hevc=v->hevc};
}

void *aos_video_open(int hevc) {
    if (!VTIsHardwareDecodeSupported(hevc ? kCMVideoCodecType_HEVC:kCMVideoCodecType_H264)) return NULL;
    GuestVideo *v=calloc(1,sizeof(GuestVideo));
    if (v) v->hevc=hevc;
    return v;
}

void aos_video_close(GuestVideo *v) {
    if (v) reset_video(v);
    free(v);
}

static bool configure_video(GuestVideo *v,const uint8_t *data,size_t length,
                            const uint8_t **sets,size_t *sizes,int w,int h,bool key) {
    if (v->session && v->length==length && !memcmp(v->parameters,data,length)) {
        CMVideoDimensions size=CMVideoFormatDescriptionGetDimensions(v->format);
        return size.width==w && size.height==h;
    }
    if (!key) return false;
    reset_video(v);
    if (v->hevc) {
        if (CMVideoFormatDescriptionCreateFromHEVCParameterSets(NULL,3,sets,sizes,4,NULL,&v->format)) return false;
    } else if (CMVideoFormatDescriptionCreateFromH264ParameterSets(NULL,2,sets,sizes,4,&v->format)) return false;
    CMVideoDimensions size=CMVideoFormatDescriptionGetDimensions(v->format);
    if (size.width!=w || size.height!=h) return false;
    NSDictionary *spec=@{(__bridge NSString *)kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder:@YES};
    NSDictionary *attrs=@{(__bridge NSString *)kCVPixelBufferPixelFormatTypeKey:@(kCVPixelFormatType_32BGRA),
                          (__bridge NSString *)kCVPixelBufferIOSurfacePropertiesKey:@{}};
    if (VTDecompressionSessionCreate(NULL,v->format,(__bridge CFDictionaryRef)spec,
        (__bridge CFDictionaryRef)attrs,NULL,&v->session)) return false;
    v->parameters=malloc(length);
    if (!v->parameters) {reset_video(v);return false;}
    memcpy(v->parameters,data,length);
    v->length=length;
    VTSessionSetProperty(v->session,kVTDecompressionPropertyKey_RealTime,kCFBooleanTrue);
    return true;
}

int aos_video_decode(GuestVideo *v,const uint8_t *data,size_t length,int w,int h,void *pixels,size_t capacity,int expectedKey) {
  @autoreleasepool {
    if (!v || !data || !pixels || length>4194304 || w<1 || w>4096 || h<1 || h>2160 ||
        capacity!=(size_t)w*h*4) return 0;
    const uint8_t *sets[3];
    size_t sizes[3],offset=0,header=0;
    bool key=false,picture=false;
    for (unsigned i=0;offset<length;i++) {
        if (i>=4096 || length-offset<5) return 0;
        uint32_t n;
        memcpy(&n,data+offset,4);
        n=CFSwapInt32BigToHost(n);
        offset+=4;
        if (!n || n>length-offset || data[offset]&128) return 0;
        if (v->hevc) {
            unsigned type=(data[offset]>>1)&63;
            if (n<2 || !(data[offset+1]&7)) return 0;
            if (i<3) {
                if (type!=32+i || n>65535) return 0;
                sets[i]=data+offset; sizes[i]=n; header=offset+n;
            } else if (type>=32 && type<=34) return 0;
            key|=type>=16 && type<=21; picture|=type<=31;
            offset+=n;
            continue;
        }
        unsigned type=data[offset]&31;
        if (i<2) {
            if (type!=7+i || n>65535) return 0;
            sets[i]=data+offset; sizes[i]=n; header=offset+n;
        } else if (type==7 || type==8) return 0;
        key|=type==5; picture|=type==1 || type==5;
        offset+=n;
    }
    if (key!=expectedKey || !picture || !configure_video(v,data,header,sets,sizes,w,h,key)) return 0;
    size_t bytes=length-header;
    CMBlockBufferRef block=NULL;
    if (CMBlockBufferCreateWithMemoryBlock(NULL,NULL,bytes,NULL,NULL,0,bytes,0,&block)) return 0;
    CMSampleBufferRef sample=NULL;
    OSStatus status=CMBlockBufferReplaceDataBytes(data+header,block,0,bytes);
    if (!status) status=CMSampleBufferCreateReady(NULL,block,v->format,1,0,NULL,1,&bytes,&sample);
    CFRelease(block);
    if (status) return 0;
    __block bool done=false;
    // 不啟用非同步或重排，客體指標僅在這次呼叫有效。
    status=VTDecompressionSessionDecodeFrameWithOutputHandler(v->session,sample,0,NULL,
        ^(OSStatus result,VTDecodeInfoFlags flags,CVImageBufferRef image,CMTime pts,CMTime duration) {
            (void)pts; (void)duration;
            if (result || (flags&kVTDecodeInfo_FrameDropped) || !image ||
                CVPixelBufferGetPixelFormatType(image)!=kCVPixelFormatType_32BGRA ||
                CVPixelBufferGetWidth(image)!=(size_t)w || CVPixelBufferGetHeight(image)!=(size_t)h ||
                CVPixelBufferLockBaseAddress(image,kCVPixelBufferLock_ReadOnly)) return;
            const uint8_t *src=CVPixelBufferGetBaseAddress(image);
            size_t pitch=CVPixelBufferGetBytesPerRow(image);
            if (src && pitch>=(size_t)w*4) {
                for (int y=0;y<h;y++) {
                    const uint32_t *row=(const uint32_t *)(src+pitch*y);
                    uint32_t *out=(uint32_t *)pixels+(size_t)y*w;
                    for (int x=0;x<w;x++) out[x]=row[x]&0x00ffffff;
                }
                done=true;
            }
            CVPixelBufferUnlockBaseAddress(image,kCVPixelBufferLock_ReadOnly);
        });
    CFRelease(sample);
    return !status && done;
  }
}

// 以低延遲模式壓縮桌面。回傳原生 YourDesk 使用的長度前綴封包。
typedef struct {
    VTCompressionSessionRef session;
    int width,height,gop;
    int64_t index;
    bool hevc;
} GuestEncoder;

void *aos_encoder_open(int hevc) {
    if (@available(iOS 17.4, macOS 14.0, *)) {
        GuestEncoder *e=calloc(1,sizeof(GuestEncoder));
        if (e) e->hevc=hevc;
        return e;
    }
    return NULL;
}

static void encoder_reset(GuestEncoder *e) {
    if (e->session) {
        VTCompressionSessionInvalidate(e->session);
        CFRelease(e->session);
    }
    *e=(GuestEncoder){.hevc=e->hevc};
}

void aos_encoder_close(GuestEncoder *e) {
    if (e) encoder_reset(e);
    free(e);
}

static bool encoder_start(GuestEncoder *e,int w,int h,int gop) {
    encoder_reset(e);
    if (@available(iOS 17.4, macOS 14.0, *)) {
        NSDictionary *spec=@{(__bridge NSString *)kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder:@YES};
        NSDictionary *attrs=@{(__bridge NSString *)kCVPixelBufferPixelFormatTypeKey:@(kCVPixelFormatType_32BGRA),
                              (__bridge NSString *)kCVPixelBufferIOSurfacePropertiesKey:@{}};
        if (VTCompressionSessionCreate(NULL,w,h,e->hevc?kCMVideoCodecType_HEVC:kCMVideoCodecType_H264,
            (__bridge CFDictionaryRef)spec,(__bridge CFDictionaryRef)attrs,NULL,NULL,NULL,&e->session)) return false;
        if (VTSessionSetProperty(e->session,kVTCompressionPropertyKey_RealTime,kCFBooleanTrue) ||
            VTSessionSetProperty(e->session,kVTCompressionPropertyKey_AllowFrameReordering,kCFBooleanFalse) ||
            VTSessionSetProperty(e->session,kVTCompressionPropertyKey_MaxKeyFrameInterval,(__bridge CFNumberRef)@(gop)))
            return false;
        VTSessionSetProperty(e->session,kVTCompressionPropertyKey_ExpectedFrameRate,(__bridge CFNumberRef)@30);
        VTSessionSetProperty(e->session,kVTCompressionPropertyKey_AverageBitRate,(__bridge CFNumberRef)@(w*h*4+500000));
        if (VTCompressionSessionPrepareToEncodeFrames(e->session)) return false;
        e->width=w; e->height=h; e->gop=gop;
        return true;
    }
    return false;
}

static int pack_sample(CMSampleBufferRef sample,bool hevc,uint8_t *wire,size_t capacity) {
    CMFormatDescriptionRef format=CMSampleBufferGetFormatDescription(sample);
    CMBlockBufferRef block=CMSampleBufferGetDataBuffer(sample);
    if (!block || !format) return 0;
    size_t offset=1;
    wire[0]=hevc?3:2;
    for (int i=0;i<wire[0];i++) {
        const uint8_t *set=NULL;
        size_t size=0;
        int header=0;
        OSStatus status=hevc?CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(format,i,&set,&size,NULL,&header):
                            CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format,i,&set,&size,NULL,&header);
        if (status || header!=4 || !size || size>65535 || offset+4+size>capacity) return 0;
        uint32_t be=CFSwapInt32HostToBig((uint32_t)size);
        memcpy(wire+offset,&be,4);
        memcpy(wire+offset+4,set,size);
        offset+=4+size;
    }
    size_t size=CMBlockBufferGetDataLength(block);
    if (!size || size>capacity-offset || CMBlockBufferCopyDataBytes(block,0,size,wire+offset)) return 0;
    return (int)(offset+size);
}

int aos_video_encode(GuestEncoder *e,const uint8_t *rgb,size_t length,int w,int h,
                     uint8_t *wire,size_t capacity,int options) {
  @autoreleasepool {
    if (!e || !rgb || !wire || !capacity || w<1 || h<1 || w>4096 || h>2160 ||
        ((w|h)&1) || length!=(size_t)w*h*3 || options<0 || options>3) return 0;
    int gop=(options&2)?10:1;
    if ((e->width!=w || e->height!=h || e->gop!=gop) && !encoder_start(e,w,h,gop)) return 0;
    CVPixelBufferPoolRef pool=VTCompressionSessionGetPixelBufferPool(e->session);
    CVPixelBufferRef image=NULL;
    if (!pool || CVPixelBufferPoolCreatePixelBuffer(NULL,pool,&image)) return 0;
    if (CVPixelBufferLockBaseAddress(image,0)) {CVPixelBufferRelease(image);return 0;}
    size_t pitch=CVPixelBufferGetBytesPerRow(image);
    uint8_t *dst=CVPixelBufferGetBaseAddress(image);
    if (!dst || pitch<(size_t)w*4 || CVPixelBufferGetPixelFormatType(image)!=kCVPixelFormatType_32BGRA) {
        CVPixelBufferUnlockBaseAddress(image,0);CVPixelBufferRelease(image);return 0;
    }
    for (int y=0;y<h;y++) {
        uint8_t *row=dst+pitch*y;
        for (int x=0;x<w;x++,rgb+=3) {
            row[4*x]=rgb[2]; row[4*x+1]=rgb[1]; row[4*x+2]=rgb[0]; row[4*x+3]=255;
        }
    }
    CVPixelBufferUnlockBaseAddress(image,0);
    NSDictionary *props=(options&1)?@{(__bridge NSString *)kVTEncodeFrameOptionKey_ForceKeyFrame:@YES}:nil;
    __block NSData *packet=nil;
    bool hevc=e->hevc;
    OSStatus status=VTCompressionSessionEncodeFrameWithOutputHandler(e->session,image,CMTimeMake(e->index++,30),
        CMTimeMake(1,30),(__bridge CFDictionaryRef)props,NULL,
        ^(OSStatus result,VTEncodeInfoFlags flags,CMSampleBufferRef sample) {
            if (result || !sample || (flags&kVTEncodeInfo_FrameDropped)) return;
            size_t size=CMSampleBufferGetTotalSampleSize(sample);
            if (size>capacity) return;
            NSMutableData *data=[NSMutableData dataWithLength:MIN(capacity,size+196624)];
            int n=pack_sample(sample,hevc,data.mutableBytes,data.length);
            if (n>0) {data.length=n;packet=data;}
        });
    CVPixelBufferRelease(image);
    if (status || VTCompressionSessionCompleteFrames(e->session,kCMTimeInvalid) || !packet.length) return 0;
    memcpy(wire,packet.bytes,packet.length);
    return (int)packet.length;
  }
}
